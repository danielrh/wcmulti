/*
 *  TIE Fighter's session (wcnet_tie_session.h).
 *
 *  The host is player 0 (the room's, or the TCP listener); a guest opens a
 *  stream to it and says hello, and the host answers with the guest's
 *  player number and the room's seats.  Every machine runs the same mission
 *  from its own game; at create_createmission the player's flight group is
 *  given a craft a seat, and a guest's game is told that the guest flies
 *  its own craft of the group (the record's player-craft number), so that
 *  the mission's own setup makes everybody's craft in the same object slots
 *  everywhere.  In flight each machine sends its own craft every frame
 *  (best effort, a reliable one a second) and writes the others' craft into
 *  its own objects table (puppets); the host relays a guest's frames to the
 *  other guests.  Ownership of the AI craft, shots, hits, deaths and the
 *  mission's events: docs/tiefighter.md, sections 5 and 6.  Every message
 *  names a craft by its identity (its flight group and its arrival in it,
 *  wcnet_tie_ident.h, shared with the demo's session), not its object slot:
 *  the slots part between machines as craft die and arrive a frame apart.
 */
#include <stdio.h>
#include <math.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <string>
#include <vector>
#include <algorithm>
#include "wcnet_tie_session.h"
#include "keyboard.h"
#include "mouse.h"
#include "wcnet_tie.h"
#include "wcnet_lab.h"
#include "wcnet_tie_ident.h"
#include "wcnet_transport.h"
#include "wcnet_lobby.h"
#include "wcnet_session.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "net_config.h"
#include "pic.h"
#include "mem.h"
#include "regs.h"

extern std::string incoming_text;   // the line the emulator draws over the picture (sdlmain.cpp)

namespace wc {

namespace {

// (kPollMs: the sockets are looked at that often outside a flight frame, in emulated ms; the periodic tick comes every
// 999 instructions, some 60 times an emulated ms at the game's 60,000 cycles, and a select() each time slowed the
// emulator to 85%: measured, docs/tiefighter.md section 7)
enum { kPlayerFgNone = -1, kRetryMs = 10000, kReliableEveryMs = 1000, kNoticeMs = 12000, kHelloWaitMs = 20000, kPollMs = 4 };

struct Peer {
    Connection conn;
    int player;                 // the seat it flies (the host's guests: 1..; a guest's one peer: the host, 0)
    std::string callsign;
    bool hello;                 // the hello exchanged
    bool flying;                // by its last frame
    Bit64u lastFrame;
    double lastFrameAt;
    Peer() : player(-1), hello(false), flying(false), lastFrame(0), lastFrameAt(-1) {}
};

struct Puppet {
    bool used;
    int owner;
    bool fresh;                 // a report not yet written into the game
    TieCraft state;
    double at;
    double prevAt;              // the report before it
    // Far from this machine's pilot a puppet is flown by this machine's AI (the user, 2026-11-06: "have the AIs control
    // them and let them diverge a bit, but smoothly snap to the right place over ten+ seconds between updates"), its
    // shots made here for show; its owner's reports pull its place over (the error left to blend in, and the ticks).
    bool localAi;
    double ex, ey, ez;
    double blendTicks;
};

// A hit of ours shown on a craft another machine flies (its owner applies it for good): kept until the owner's
// figures have it (show_hit, reshow).
struct Shown {
    Bit32u serial;              // its TieHit's (0: none)
    Bit32u ident;               // the craft
    long dmg;
    int side;
    bool ion;                   // (an ion bolt: nothing past the shields here)
    double at;
};

// Where each pilot of the room is (its TiePresence), by seat.
struct Pilot {
    bool known;
    std::string callsign;
    int scene;
    bool flying;
    std::string mission;
    bool challenge = false;     // its mission flown as the Z-95 challenge (step 14)
    Pilot() : known(false), scene(-1), flying(false) {}
};
enum { kMaxSeats = 8, kPresenceEveryMs = 3000, kPaEveryMs = 20000, kPaShownMs = 6000 };

// Step 5 (docs/tiefighter.md): who flies each craft, and how often its owner reports it.  Distances in world units
// (40,960 a km).
enum {
    kCraftSlots = 32,
    kReach = 102400,            // 2.5 km, the lasers' reach: within it a craft is near
    kTargetReach = 163840,      // 4 km: a pilot's target within it is that pilot's to fly
    kMidReach = 409600,         // 10 km: a craft within it is reported every kMidEvery frames
    kMidEvery = 10,
    kFarEvery = 30,             // one far craft every this many frames, in turn: 30 far craft, each every 15 s
    kOwnerHoldMs = 1000,        // a craft changes owner at most this often
    kOwnersEveryMs = 2000,      // the host's whole table, this often
    kDecideEveryMs = 250,
    kPilotStaleMs = 3000,       // a pilot whose frames stopped this long is not counted
    // Far craft (the user's design): this machine's AI flies another machine's craft beyond kLocalAiOut from our pilot,
    // and holds it again within kLocalAiIn (there the owner's shots come over).
    kLocalAiIn = 204800,        // 5 km
    kLocalAiOut = 225280,       // 5.5 km
    kExactError = 400,          // a near craft's report this close is written as it is (10 m)
    kPairOffset = 64,
    kZ95 = 14,                  // the Z-95 Headhunter's craft type
    kPilotRecord = 0xFABC8,     // the pilot record in memory: +0x66 the Combat Chamber's craft row, +0x67 each row's mission
    kRadioMsg = 0xE2F24,        // the mission's radio messages, 90 bytes each: the text (64), two triggers (+64, +68), the delay (+88), and/or (+89)
    kVoiceA = 0xD4190,          // the radio voices' bank: the Combat Chamber's craft row (an index of "FIBAGDM"), at each launch
    kVoiceB = 0xD418E,          // from the pilot record, and the row's mission (VOICE\<letter>M<mission + 1>)
    kSpeciesConvertImage = 0xC1834,
    kSpeciesTableImage = 0xCBBC4,
    // The room's end of a flight (the user, 2026-11-06: "it just delivers you to the debrief room with mission failed and
    // you can quickly try again with your friends"): RUNTIME_MissionState mission, +0x248 the player's status (0 dead,
    // 1 captured, 2 rescued, 3 the mission ended: what create_createmission sets and the game's own quit), +0x249 the
    // end flag the flight's loop runs until.
    kMission = 0xEB29C,
    kMissionStatus = 0x248,
    kMissionEnd = 0x249,
    kRoomEndMs = 3000,          // (a moment to see the explosion)           // a pairing's second flight group starts and flies 0.4 km to the side (waypoints: 160 a km)
    kFgStatus = 0xDEDCC,        // FGStatus fgstatus[48], 0x30 each: +6 its place's reference
    kFgStatusSize = 0x30,
    kShownMaxMs = 2000,         // a hit of ours shown on another's craft is kept over its owner's figures until the
    kShownOldPeerMs = 600,      //   owner has dealt with it (its frames' hit_acks), this long at most; an owner that
                                //   sends none (a machine of before them): this long
    kAckStuckMs = 1000,         // hits queued for the game's call and not come back this long: counted dealt with
};
const double kCorrectSpeed = 12288.0;       // a place pulled to its owner's at most this fast, units a second (300 m/s)
const double kFarBlendS = 10.0;             // a craft our AI flies: its first report blended in over this many seconds,
const double kFarBlendMinS = 1.0;           // ... the next ones over the time since the one before, at least this
const double kFarBlendMaxS = 15.0;          // ... and at most this
const double kTicksPerSecond = 236.0;       // (the game's clock: frameticks)

struct TieNet {
    bool host;
    int self;                   // our player number (a guest: -1 until the host's hello)
    int seats;
    std::string callsign;
    Listener *listener;         // the host's
    std::vector<Peer *> peers;
    Bit64u frame;
    double lastReliableAt;
    Puppet puppets[120];
    double endAt = 0;           // this machine's flight ends for the room then (0: not)
    // the Z-95 challenge (step 14): this flight's mission flown as it, its source's file; the presence's last word of it
    bool challenge = false, sentChallenge = false;
    std::string challengeFile;
    // a guest's launch waiting for the host (step 13): waiting, Esc said to fly alone, the room's last mission (a launch
    // of it again, Fly Mission Again, waits too), the notice's last time
    bool waiting = false, waitCancelled = false;
    // a guest's launch click held while the host was not flying, given to the game once the host flies (its scene
    // and the pointer's place; scene -1: none) and its button let go after
    int heldScene = -1, heldX = 0, heldY = 0;
    double heldReleaseAt = -1;
    std::string roomMission;
    double waitSaidAt = -1e9;
    int pairedFg = -1;          // this mission's second flight group, the guests' (step 9), or -1
    int pairedType = 0;         // ... the pairing's craft (the guests'), 0: none
    int hostFg = -1;            // ... and the host's, the mission's player group
    int playerFg;               // this mission's player flight group, and the number (1-based) of the host's craft in it
    int hostCraft;
    std::vector<int> fgObjects; // the group's craft by number (1-based -> index 0..), as object slots
    bool wasFlying;
    Pilot pilots[kMaxSeats];
    int sentScene;              // (our presence as last sent, and when)
    bool sentFlying;
    std::string sentMission;
    double sentAt;
    std::string callToAction;   // the line shown while the host flies and we do not ("": none)
    // Step 5: the owner of each craft slot (a seat; the host's word), when it last changed, each pilot's own craft and
    // target and when its frames were last seen (this mission's), the far craft's turn, and what was sent (the report).
    int owner[kCraftSlots];
    double ownerAt[kCraftSlots];
    int pilotObj[kMaxSeats];
    int pilotTarget[kMaxSeats];
    double pilotSeenAt[kMaxSeats];
    double decidedAt, ownersSentAt;
    int farCursor;
    unsigned sentCraft, sentNear, sentMid, sentFar, sentBytes, ownerChanges;
    // Step 6: shots and hits for the next frame, hits taken in for this game to apply, deaths being applied.
    std::vector<TieShot> shotsOut;
    std::vector<TieHit> hitsOut;
    std::vector<TieEvent> eventsOut;    // the mission's events of ours to send (watch_events)
    bool reinforcedKnown = false;       // reinforcements called this flight, here or by another pilot
    bool inspectKnown[kCraftSlots];     // each craft slot's last-seen state: there, its idnumber, inspected
    Bit16u inspectId[kCraftSlots];
    Bit8u inspectWas[kCraftSlots];
    // Which craft a message names: each craft slot's identity (wcnet_tie_ident.h, the demo's session's too), the one
    // whose death was sent, the one a kill under way here is for
    TieIdents ids;
    bool identsBegun = false, identsOff = false;    // (this flight's first look made; a hyperspace arrival's: none)
    // A carrier's drop-off: the drops made here this frame whose craft the scan has yet to see (their identities given),
    // and the others' drops to make here
    struct PendingDrop { int fg; Bit32u ident; };
    std::vector<PendingDrop> pendingDrops;
    struct DropIn { int fg, number; Bit32u anchor, ident; };
    DropIn dropsIn[16];
    int dropsInNext = 0;
    Bit8u savedAi[0x34];                // (the game's AI context and globals around a drop made here)
    Bit32u savedCraftPtr = 0;
    Bit16u savedFgCnt = 0;
    Bit8u savedLeader = 0;
    unsigned dropsSent = 0, dropsMade = 0;
    // Dockings (paiman_boardmaneuver, its owner's AI's): a craft of ours seen aligning at its dock point, checked at the
    // next frame (its identity), the others' docks and transfers to make here (the AI's context saved around each), a
    // pilot's call of a reload craft sent (its identity), each craft's tow seen last frame; on the host, the craft
    // serving a guest's call: its seat, its identity, since when, when it had served (-1: not yet)
    Bit32u dockWatch[kCraftSlots];
    struct BoardIn { int kind; Bit32u boarder, target; int order; bool saved; Bit8u ai[0x34]; Bit32u craftPtr; };
    BoardIn boardsIn[16];
    int boardsInNext = 0;
    Bit32u callSent[kCraftSlots];
    bool towed[kCraftSlots];
    int servingSeat[kCraftSlots];
    Bit32u servingIdent[kCraftSlots];
    double servingSince[kCraftSlots], servingDoneAt[kCraftSlots];
    unsigned docksSent = 0, transfersSent = 0, boardsMade = 0, boardsLeft = 0;
    Bit32u deathSent[kCraftSlots];
    Bit32u killIdent[kCraftSlots];
    Bit8u exitCounts[48][2];            // each flight group's hyperspaced and hangar counts last frame
    TieHit hitsIn[64];                  // (target and shooter as this machine's slots)
    Bit32u hitsInIdent[64];             // ... the target's identity, checked when the hit is applied
    int hitsInFrom[64];                 // ... and the seat that sent it
    int hitsInNext;
    // Our hits on the others' craft and theirs on ours, counted (TieHit.serial, TieFrame.hit_acks: the demo's session's
    // way, docs/tiedemo.md section 5)
    std::vector<Shown> shown;
    Bit32u hitSerial;                   // the hits we have sent (never reset: a later flight's are higher)
    int lastHitBolt, lastHitTarget;     // the hit just sent (collide_laserhitcraft's entry): its damage call follows
    Bit32u ackLatest[kMaxSeats];        // by sender: the highest serial taken in here,
    Bit32u ackDone[kMaxSeats];          //   and the highest dealt with (sent back with our frames)
    int ackPending[kMaxSeats];          //   (hits queued for the game's call)
    double ackPendingAt[kMaxSeats];
    Bit32u ackSeen[kMaxSeats];          // by owner: the highest of our serials it says it has dealt with
    bool ackKnown[kMaxSeats];           //   (it sends them)
    Bit32u ammoIdent[kCraftSlots];      // the craft (its identity) seen with warheads: its reports carry their counts
    int killing[kCraftSlots];   // calls made to kill a copy whose owner reported it dying (0: none)
    int killer[kCraftSlots];    // a craft of ours: the shooter whose hit, applied here, began its death, + 1 (0: none)
    unsigned shotsSent, shotsMade, hitsSent, hitsApplied, damageSkipped, kills, credited;
    // far craft and hits shown here (the report)
    unsigned localAiNow = 0, localAiStarts = 0, localAiEnds = 0, localShots = 0, farReports = 0, nearBlends = 0, hitsShown = 0, phantoms = 0;
    double farErrSum = 0, farErrMax = 0;
    TieNet() : host(false), self(-1), seats(2), listener(NULL), frame(0), lastReliableAt(0), playerFg(kPlayerFgNone),
               hostCraft(1), wasFlying(false), sentScene(-2), sentFlying(false), sentAt(-1e9), decidedAt(-1e9), ownersSentAt(-1e9),
               farCursor(0), sentCraft(0), sentNear(0), sentMid(0), sentFar(0), sentBytes(0), ownerChanges(0), hitsInNext(0),
               hitSerial(0), lastHitBolt(-1), lastHitTarget(-1),
               shotsSent(0), shotsMade(0), hitsSent(0), hitsApplied(0), damageSkipped(0), kills(0), credited(0) {
        clear_flight();
    }
    // A puppet table and owners for a new flight (a Puppet holds a protobuf message: never memset).
    void clear_flight() {
        for (int o = 0; o < 120; o++) {
            puppets[o].used = false;
            puppets[o].owner = -1;
            puppets[o].fresh = false;
            puppets[o].state.Clear();
            puppets[o].at = 0;
            puppets[o].prevAt = 0;
            puppets[o].localAi = false;
            puppets[o].ex = puppets[o].ey = puppets[o].ez = 0;
            puppets[o].blendTicks = 0;
        }
        shown.clear();
        lastHitBolt = lastHitTarget = -1;
        for (int k = 0; k < kMaxSeats; k++) {
            ackLatest[k] = ackDone[k] = ackSeen[k] = 0;
            ackPending[k] = 0;
            ackPendingAt[k] = 0;
            ackKnown[k] = false;
        }
        for (int o = 0; o < kCraftSlots; o++) {
            owner[o] = 0;
            ownerAt[o] = -1e9;
            ammoIdent[o] = 0;
        }
        for (int k = 0; k < kMaxSeats; k++) {
            pilotObj[k] = -1;
            pilotTarget[k] = 0xFFFF;
            pilotSeenAt[k] = -1e9;
        }
        farCursor = 0;
        shotsOut.clear();
        hitsOut.clear();
        eventsOut.clear();
        reinforcedKnown = false;
        for (int o = 0; o < kCraftSlots; o++) {
            inspectKnown[o] = false;
            deathSent[o] = killIdent[o] = 0;
        }
        ids.clear();
        identsBegun = identsOff = false;
        pendingDrops.clear();
        for (int o = 0; o < kCraftSlots; o++) {
            dockWatch[o] = callSent[o] = servingIdent[o] = 0;
            towed[o] = false;
            servingSeat[o] = -1;
            servingSince[o] = servingDoneAt[o] = -1;
        }
        memset(exitCounts, 0, sizeof(exitCounts));
        for (int o = 0; o < kCraftSlots; o++) {
            killing[o] = 0;
            killer[o] = 0;
        }
    }
    ~TieNet() {
        for (size_t i = 0; i < peers.size(); i++) {
            delete peers[i];
        }
        delete listener;
    }
};

TieNet *g_net = NULL;
double g_nextTryMs = 0;
double g_noticeAt = -1;

void take_owners(const TieOwners &t);
void begin_kill(int obj, int killer);
int local(Bit32u id);
Bit32u wire(int o);
void scan_idents();
void room_end(int seat, const char *what);
void make_shot(const TieShot &shot, int owner);
void take_hit(const TieHit &hit, int from);
bool old_figures();

// What happens in the room: to the log.  Over the picture (show) only the PA's call, the pilots' own words and a launch
// held for the host (the user, 2026-11-15: "We need to minimize the added output text using the overlay in the game
// except for 'All pilots report to briefing'").
void notice(const std::string &text) {
    wclog(1, "TIE: %s", text.c_str());
}
void show(const std::string &text) {
    incoming_text = text;
    g_noticeAt = PIC_FullIndex();
    wclog(1, "TIE: %s", text.c_str());
}

std::string own_callsign() {
    const char *env = getenv("WCCALLSIGN");
    if (env && env[0]) {
        return env;
    }
    return "Pilot";
}

bool configured() {
    const char *off = getenv("WCNET");
    if (off && off[0] == '0') {
        return false;
    }
    return getenv("WCROOM") || getenv("WCHOST") || getenv("WCPORT");
}

// The room joined or the port opened; the hello sent (a guest).
bool start() {
    net_config.reset_from_env();
    TieNet *n = new TieNet();
    n->callsign = own_callsign();
    n->seats = net_config.lobby_players;
    std::string where;
    bool client;
    if (net_config.use_lobby()) {
#ifdef C_LOBBYLINK
        if (!g_lobby) {
            g_lobby = LobbyHub::join(net_config);
        }
        if (!g_lobby) {
            delete n;
            return false;
        }
        client = !g_lobby->is_host();
        if (g_lobby->max_players() > 0) {
            n->seats = g_lobby->max_players();
        }
        where = "room " + g_lobby->code();
#else
        wclog(0, "WCROOM is set but this build has no lobbylink support");
        delete n;
        return false;
#endif
    } else {
#ifdef __EMSCRIPTEN__
        wclog(0, "the browser build has no TCP transport: set WCROOM (a room code) to play");
        delete n;
        return false;
#endif
        client = net_config.host && net_config.host[0];
        where = client ? std::string(net_config.host) + ":" + net_config.portstr : std::string("port ") + net_config.portstr;
    }
    // (the room's seats, from the page's Players box or WCPLAYERS: 2 to kMaxSeats, the tables' size; the page lets TIE
    // Fighter's rooms have 4, 3 and 4 in beta)
    n->seats = std::max(2, std::min((int)kMaxSeats, n->seats));
    if (client) {
        Stream *s = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) {
            // (the wait for the host's channel, the emulator standing still, is made once: after it a host that is
            // not connected is only looked for, or a guest whose host has gone would stop for 20 s out of every 30:
            // the demo's session's, docs/tiedemo.md)
            static bool waited = false;
            if (waited && !g_lobby->peer_up(0)) {
                delete n;
                return false;
            }
            waited = true;
            s = g_lobby->open_peer(0, kHelloWaitMs);
        } else
#endif
        {
            s = tcp_connect(net_config.host, net_config.portstr);
        }
        if (!s) {
            wclog(0, "TIE: could not reach the host at %s", where.c_str());
            delete n;
            return false;
        }
        Peer *p = new Peer();
        p->conn.adopt(s);
        p->player = 0;
        n->peers.push_back(p);
        n->host = false;
        NetworkMessage msg;
        msg.mutable_tie_hello()->set_callsign(n->callsign);
        p->conn.send(msg);
    } else {
        Listener *l = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) {
            l = g_lobby->make_listener();
        } else
#endif
        {
            l = tcp_listen(net_config.portstr);
        }
        if (!l) {
            wclog(0, "TIE: could not listen on %s", where.c_str());
            delete n;
            return false;
        }
        n->listener = l;
        n->host = true;
        n->self = 0;
    }
    g_net = n;
    wclog(1, "TIE: %s at %s, %d seats, callsign %s", n->host ? "HOST" : "GUEST", where.c_str(), n->seats, n->callsign.c_str());
    if (n->host) {
        notice("Room open: your flight is the host's; guests fly the same mission with you");
    }
    return true;
}

int free_player() {
    for (int p = 1; p < g_net->seats; p++) {
        bool taken = false;
        for (size_t i = 0; i < g_net->peers.size() && !taken; i++) {
            taken = g_net->peers[i]->player == p;
        }
        if (!taken) {
            return p;
        }
    }
    return -1;
}

// A frame of craft from a peer: into the puppets, and (the host) on to the
// other guests with the sender's number.
void take_event(const TieEvent &e, int from);   // (below: the game's functions' addresses)

void take_frame(Peer *from, const TieFrame &f) {
    const int owner = g_net->host ? from->player : (f.has_player() ? (int)f.player() : 0);
    if (owner == g_net->self) {
        return;
    }
    from->lastFrame = f.frame();
    from->lastFrameAt = PIC_FullIndex();
    // (the host's flight over: every guest's ends too)
    const bool hostEnded = owner == 0 && !g_net->host && from->flying && !f.flying() && from->player == 0;
    if (!g_net->host || owner == from->player) {
        from->flying = f.flying();
    }
    if (hostEnded) {
        room_end(0, "'s flight is over");
    }
    // (a pilot flying another mission: its craft are not this mission's; the host still relays them)
    const bool sameMission = !f.has_mission() || !tie_in_flight() || f.mission() == tie_mission_name();
    // (craft by their identities: each its slot here, wcnet_tie_ident.h)
    const int theirs = sameMission && f.has_own() && tie_in_flight() ? local(f.own()) : -1;    // (the pilot's own craft, here)
    if (sameMission && f.flying() && owner >= 0 && owner < kMaxSeats && theirs >= 0) {
        g_net->pilotObj[owner] = theirs;
        const int target = f.has_target() ? local(f.target()) : -1;
        g_net->pilotTarget[owner] = target >= 0 ? target : 0xFFFF;
        g_net->pilotSeenAt[owner] = PIC_FullIndex();
        g_net->owner[theirs] = owner;       // (a pilot's own craft is its own)
    }
    // (how far this pilot's machine has dealt with our hits: this frame's figures have those)
    if (owner >= 0 && owner < kMaxSeats && f.hit_acks_size() > 0) {
        g_net->ackKnown[owner] = true;
        if (g_net->self < f.hit_acks_size() && f.hit_acks(g_net->self) > g_net->ackSeen[owner]) {
            g_net->ackSeen[owner] = f.hit_acks(g_net->self);
        }
    }
    // (a frame's lists: a game sends a craft for each of its kCraftSlots slots at most, 32 shots and 32 hits, and its
    // events are a few; what a frame holds past kListMost of each is no game's, and is left -- each goes to the calls'
    // queue, which drops what it cannot hold)
    enum { kListMost = 8 * kCraftSlots };
    for (int i = 0; i < f.craft_size() && i < kListMost && sameMission && tie_in_flight(); i++) {
        const TieCraft &c = f.craft(i);
        const int o = local(c.obj());
        if (o < 0) {
            continue;   // (not here: arrived only there so far, or gone here)
        }
        if (c.axes().size() > 18 || c.warheads_size() > 16) {
            continue;   // (kept whole below: its axes are 18 bytes, its warheads a count for each of 16 weapon slots)
        }
        if (g_net->owner[o] != owner && o != theirs) {
            continue;   // (not its craft by the owners we have: a report of a former owner's, or ahead of the host's word)
        }
        Puppet &p = g_net->puppets[o];
        p.used = true;
        p.owner = owner;
        p.fresh = true;
        p.state = c;
        p.state.set_obj((Bit32u)o);         // (this machine's slot from here on)
        p.prevAt = p.at;
        p.at = PIC_FullIndex();
        // (a report's death only for the craft it was: once dying its owner's slot shows the explosion's type, and a new
        // craft may have this slot here by then, killed in the explosion's stead until 2026-11-07, as HG3M's B-wing was;
        // the death itself comes as an event, TieEvent kind 3, with the craft's type and group checked)
        const bool same = c.type() == tie_r8(tie::kObjects + (Bit32u)o * tie::kObjectSize + 4);
        if (c.dying() && (same || o == theirs)) {
            begin_kill(o, c.has_killer() ? local(c.killer()) : -1);
            if (o == theirs) {
                room_end(owner, " is down");
            }
        }
    }
    for (int i = 0; i < f.shots_size() && i < kListMost && sameMission && tie_in_flight(); i++) {
        make_shot(f.shots(i), owner);
    }
    for (int i = 0; i < f.hits_size() && i < kListMost && sameMission && tie_in_flight(); i++) {
        take_hit(f.hits(i), owner);
    }
    for (int i = 0; i < f.events_size() && i < kListMost && sameMission && tie_in_flight(); i++) {
        take_event(f.events(i), owner);
    }
    if (g_net->host) {
        NetworkMessage msg;
        *msg.mutable_tie_frame() = f;
        msg.mutable_tie_frame()->set_player((Bit32u)owner);
        for (size_t i = 0; i < g_net->peers.size(); i++) {
            Peer *to = g_net->peers[i];
            if (to != from && to->hello) {
                to->conn.send_best_effort(msg);
            }
        }
    }
}

// A mission file's name in words: the Combat Chamber's (H, the craft's letter, the number, W or M), a battle's (B<n>M<m>),
// the training course.
std::string mission_words(const std::string &raw) {
    std::string m;
    for (size_t i = 0; i < raw.size(); i++) {
        m += (char)toupper((unsigned char)raw[i]);
    }
    static const struct { char letter; const char *craft; } kCraft[] = {
        { 'F', "T/F" }, { 'I', "T/I" }, { 'B', "T/B" }, { 'A', "T/A" }, { 'D', "T/D" }, { 'G', "Gunboat" }, { 'M', "Missile Boat" },
    };
    if (m.size() >= 3 && m[0] == 'H' && isdigit((unsigned char)m[2])) {
        for (size_t k = 0; k < sizeof(kCraft) / sizeof(kCraft[0]); k++) {
            if (kCraft[k].letter == m[1]) {
                return std::string("the Combat Chamber's ") + kCraft[k].craft + " mission " + m[2];
            }
        }
    }
    int battle = 0, mission = 0;
    if (sscanf(m.c_str(), "B%dM%d", &battle, &mission) == 2) {
        char out[64];
        snprintf(out, sizeof(out), "battle %d, mission %d", battle, mission);
        return out;
    }
    if (m == "TRAIN") {
        return "the training course";
    }
    return m.empty() ? std::string("a mission") : "mission " + m;
}

// Where a scene is, in words ("" for the scenes nobody needs told of: the opening, a cutscene).
const char *scene_words(int scene) {
    if (scene >= 2 && scene <= 4) return "flying";
    if (scene == 100) return "at the registration desk";
    if (scene == 110) return "on the concourse";
    if (scene >= 120 && scene <= 123) return "in the training simulator";
    if (scene >= 130 && scene <= 132) return "in the Combat Chamber";
    if (scene >= 133 && scene <= 137) return "at a Combat Chamber briefing";
    if (scene == 140) return "in the film room";
    if (scene == 150) return "in the tech room";
    if (scene == 160 || scene == 170) return "at the tour desk";
    if (scene >= 179 && scene <= 183) return "at a briefing";
    if (scene >= 190 && scene <= 192) return "at a debriefing";
    if (scene == 275) return "arming a ship";
    return "";
}

// The room's mission (docs/tiefighter.md, step 8): the file the page's menu picked for everybody, flown whenever a pilot
// launches a Combat Chamber mission; none, the Combat Chamber's own.  WCNET_TIE_MISSION at the launch,
// wc_web_tie_mission while the game runs (the host may change it between flights; its guests' pages follow).
std::string g_pick;
bool g_pickRead;

// A mission file's name as the front end keeps it: the Combat Chamber's (h, the craft's letter, its number, w or m)
// or a battle's (b<n>m<m>, the craft's letter, w or m), lower case.
bool mission_file_name(const std::string &m) {
    if (m.size() < 4 || m.size() > 13 || (m[0] != 'h' && m[0] != 'b')) {
        return false;
    }
    for (size_t i = 0; i < m.size(); i++) {
        if (!islower((unsigned char)m[i]) && !isdigit((unsigned char)m[i])) {
            return false;
        }
    }
    return true;
}

const std::string &picked_mission() {
    if (!g_pickRead) {
        g_pickRead = true;
        const char *env = getenv("WCNET_TIE_MISSION");
        if (env && env[0]) {
            tie_session_set_mission(env);
        }
    }
    return g_pick;
}

std::string pilot_name(int seat) {
    if (seat >= 0 && seat < kMaxSeats && !g_net->pilots[seat].callsign.empty()) {
        return g_net->pilots[seat].callsign;
    }
    char n[32];
    snprintf(n, sizeof(n), seat == 0 ? "The host" : "Pilot %d", seat + 1);
    return n;
}

// Another pilot's presence: kept, and its changes said (a launch, a flight over, a newcomer).
void take_presence(const TiePresence &pr, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) {
        return;
    }
    Pilot &p = g_net->pilots[seat];
    const bool first = !p.known;
    const bool launched = pr.flying() && (!p.flying || first);
    const bool landed = !pr.flying() && p.flying && !first;
    p.known = true;
    if (!pr.callsign().empty()) {
        p.callsign = wc_shown_text(pr.callsign(), kWcCallsignMost);
    }
    p.scene = pr.scene();
    p.flying = pr.flying();
    p.mission = wc_shown_text(pr.mission(), 14);     // (a mission's name as a game sends it: tie_mission_name's 14 at most)
    p.challenge = pr.challenge();
    if (launched) {
        notice(pilot_name(seat) + " launched: " + mission_words(p.mission));
    } else if (landed) {
        notice(pilot_name(seat) + "'s flight is over");
    } else if (first && !g_net->host && seat != 0) {
        const char *where = scene_words(p.scene);
        notice(pilot_name(seat) + " is in the room" + (where[0] ? std::string(", ") + where : std::string("")));
    }
}

// Ours, when it changes and every few seconds: the host's to every guest, a guest's to the host (who relays it).
void presence_tick(double now) {
    if (g_net->self < 0) {
        return;
    }
    const int scene = tie_scene();
    const bool flying = tie_in_flight();
    const std::string mission = tie_mission_name();
    if (scene == g_net->sentScene && flying == g_net->sentFlying && mission == g_net->sentMission && g_net->challenge == g_net->sentChallenge &&
        now - g_net->sentAt < kPresenceEveryMs) {
        return;
    }
    g_net->sentChallenge = g_net->challenge;
    g_net->sentScene = scene;
    g_net->sentFlying = flying;
    g_net->sentMission = mission;
    g_net->sentAt = now;
    NetworkMessage msg;
    TiePresence *pr = msg.mutable_tie_presence();
    pr->set_player((Bit32u)g_net->self);
    pr->set_callsign(g_net->callsign);
    pr->set_scene(scene);
    pr->set_flying(flying);
    pr->set_mission(mission);
    pr->set_challenge(g_net->challenge);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
}

// The call to action: a guest out of the flight while the host flies, or is at a briefing, is called by the ship's
// address system (RetroVega's call, every kPaEveryMs while the guest is not at a briefing itself), its line over the
// picture while it speaks; which mission, in the log (any Combat Chamber launch flies the host's).
void call_to_action(double now) {
    if (g_net->host) {
        return;
    }
    const Pilot &h = g_net->pilots[0];
    const bool briefing = h.known && ((h.scene >= 133 && h.scene <= 137) || (h.scene >= 179 && h.scene <= 183));
    const bool called = h.known && !tie_in_flight() && (h.flying || briefing);
    const int mine = tie_scene();
    const bool atBriefing = (mine >= 133 && mine <= 137) || (mine >= 179 && mine <= 183);
    static double paAt = -1e9;
    std::string line;
    if (!called) {
        paAt = -1e9;                    // (the next call comes at once)
    } else if (!atBriefing) {
        if (now - paAt >= kPaEveryMs) {
            paAt = now;
            tie_pa_play();
            wclog(1, "TIE: PA: %s %s %s", pilot_name(0).c_str(), h.flying ? "is flying" : "is at the briefing for",
                  mission_words(h.mission).c_str());
        }
        if (now - paAt < kPaShownMs) {
            line = "PA: All pilots, report to the briefing room.";
        }
    }
    if (line.empty()) {
        if (!g_net->callToAction.empty() && incoming_text == g_net->callToAction) {
            incoming_text = "";
        }
        g_net->callToAction.clear();
        return;
    }
    if (line != g_net->callToAction) {
        g_net->callToAction = line;
        incoming_text = line;
        g_noticeAt = now;
    }
}

void handle(Peer *p, NetworkMessage &msg) {
    if (msg.has_tie_hello()) {
        const TieHello &h = msg.tie_hello();
        // (another player's bytes, of any length: kept, shown and logged as a callsign's printable characters)
        const std::string callsign = wc_shown_text(h.callsign(), kWcCallsignMost);
        if (g_net->host) {
            if (p->hello) {
                return;
            }
            int player = free_player();
            if (player < 0) {
                wclog(1, "TIE: %s came in with no seat left: turned away", callsign.c_str());
                p->conn.close();
                return;
            }
            p->player = player;
            p->callsign = callsign;
            p->hello = true;
            if (player < kMaxSeats) {
                g_net->pilots[player].callsign = callsign;
            }
            g_net->sentAt = -1e9;   // (our presence to the newcomer at once)
            NetworkMessage reply;
            reply.mutable_tie_hello()->set_callsign(g_net->callsign);
            reply.mutable_tie_hello()->set_player((Bit32u)player);
            reply.mutable_tie_hello()->set_seats((Bit32u)g_net->seats);
            p->conn.send(reply);
            char line[160];
            snprintf(line, sizeof(line), "%s joined as pilot %d of %d: everybody flies the same mission", p->callsign.c_str(), player + 1,
                     g_net->seats);
            notice(line);
        } else {
            if (h.has_player() && (h.player() < 1 || h.player() >= (Bit32u)kMaxSeats)) {
                wclog(1, "TIE: the host gave us seat %u, past the %d we keep: left", (unsigned)h.player(), (int)kMaxSeats);
                p->conn.close();
                return;
            }
            p->callsign = callsign;
            p->hello = true;
            g_net->self = h.has_player() ? (int)h.player() : 1;
            g_net->pilots[0].callsign = callsign;
            if (h.has_seats() && h.seats() >= 2) {
                g_net->seats = (int)std::min((Bit32u)kMaxSeats, h.seats());   // (compared unsigned: none negative after a cast)
            }
            char line[160];
            snprintf(line, sizeof(line), "In %s's room as pilot %d of %d: fly the mission the host flies", p->callsign.c_str(), g_net->self + 1,
                     g_net->seats);
            notice(line);
        }
    } else if (msg.has_tie_frame()) {
        static unsigned seen = 0;
        if (++seen <= 3) {
            wclog(2, "TIE: a frame from pilot %d (hello %d): frame %llu, %d craft, flying %d", p->player + 1, (int)p->hello,
                  (unsigned long long)msg.tie_frame().frame(), msg.tie_frame().craft_size(), (int)msg.tie_frame().flying());
        }
        if (p->hello) {
            take_frame(p, msg.tie_frame());
        }
    } else if (msg.has_tie_presence()) {
        if (!p->hello) {
            return;
        }
        const int seat = g_net->host ? p->player : (msg.tie_presence().has_player() ? (int)msg.tie_presence().player() : 0);
        take_presence(msg.tie_presence(), seat);
        if (g_net->host) {
            // relayed to the other guests with the sender's seat
            NetworkMessage out;
            *out.mutable_tie_presence() = msg.tie_presence();
            out.mutable_tie_presence()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send(out);
                }
            }
        }
    } else if (msg.has_tie_owners()) {
        if (p->hello && !g_net->host) {
            take_owners(msg.tie_owners());
        }
    } else if (msg.has_chat()) {
        if (!p->hello) {
            return;
        }
        // (the line as the others get it too: printable, a callsign's and a chat line's length)
        msg.mutable_chat()->set_callsign(wc_shown_text(msg.chat().callsign(), kWcCallsignMost));
        msg.mutable_chat()->set_message(wc_shown_text(msg.chat().message(), kWcChatMost));
        show(msg.chat().callsign() + ": " + msg.chat().message());
        if (g_net->host) {
            // (the other guests', as the presence is)
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send(msg);
                }
            }
        }
    }
}

void poll_peers() {
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        NetworkMessage msg;
        for (int n = 0; n < 64; n++) {
            RecvStatus st = p->conn.poll(CAT_GAME, msg);
            if (!st.ok()) {
                if (st.failed()) {
                    p->conn.close();
                }
                break;
            }
            handle(p, msg);
        }
        for (int n = 0; n < 64 && p->conn.is_open(); n++) {
            RecvStatus st = p->conn.poll(CAT_CHAT, msg);
            if (!st.ok()) {
                break;
            }
            handle(p, msg);
        }
        for (int n = 0; n < 64 && p->conn.is_open(); n++) {
            RecvStatus st = p->conn.poll_best_effort(msg);
            if (!st.ok()) {
                break;
            }
            handle(p, msg);
        }
    }
    // the gone
    for (size_t i = 0; i < g_net->peers.size();) {
        Peer *p = g_net->peers[i];
        if (p->conn.is_open()) {
            i++;
            continue;
        }
        if (p->hello) {
            notice(p->callsign + (g_net->host ? " left the room" : " (the host) is gone: flying on alone"));
            if (p->player >= 0 && p->player < kMaxSeats) {
                g_net->pilots[p->player] = Pilot();
            }
        }
        for (int o = 0; o < 120; o++) {
            if (g_net->puppets[o].used && g_net->puppets[o].owner == p->player) {
                g_net->puppets[o].used = false;
            }
        }
        delete p;
        g_net->peers.erase(g_net->peers.begin() + i);
    }
}

// The craft slots' state as this machine has them.
Bit32u obj_base(int obj) { return tie::kObjects + obj * tie::kObjectSize; }
bool is_craft(int obj) {
    const Bit32u o = obj_base(obj);
    return obj >= 0 && obj < kCraftSlots && tie_r8(o + 4) != 0 && tie_r8(o + 2) == 0;     // (a ship, not debris: category 0)
}
double distance(int a, int b) {
    const Bit32u oa = obj_base(a), ob = obj_base(b);
    const double dx = (double)(Bit32s)tie_r32(oa + 6) - (double)(Bit32s)tie_r32(ob + 6);
    const double dy = (double)(Bit32s)tie_r32(oa + 0xA) - (double)(Bit32s)tie_r32(ob + 0xA);
    const double dz = (double)(Bit32s)tie_r32(oa + 0xE) - (double)(Bit32s)tie_r32(ob + 0xE);
    return sqrt(dx * dx + dy * dy + dz * dz);
}
// The pilots flying this mission now (their frames seen lately), ourselves among them.
bool pilot_present(int seat, double now) {
    if (seat == g_net->self) {
        return tie_player_object() >= 0;
    }
    return seat >= 0 && seat < kMaxSeats && g_net->pilotObj[seat] >= 0 && now - g_net->pilotSeenAt[seat] < kPilotStaleMs;
}
int pilot_object(int seat) { return seat == g_net->self ? tie_player_object() : g_net->pilotObj[seat]; }

// Who flies a craft for this machine: the table's word, but a craft whose owner is not in this flight (gone, landed,
// another mission) is ours: a guest whose host stopped flying flies the rest alone.
int owner_of(int obj) {
    if (obj < 0 || obj >= kCraftSlots) {
        return g_net->self;
    }
    const int o = g_net->owner[obj];
    return o == g_net->self || pilot_present(o, PIC_FullIndex()) ? o : g_net->self;
}
bool mine(int obj) { return owner_of(obj) == g_net->self || obj == tie_player_object(); }

// A craft this machine is to fly from now on: its AI to plan at once (the countdown held full while another flew it).
void release_ai(int obj) {
    const Bit32u craft = tie_r32(obj_base(obj) + 0x54);
    if (obj < kCraftSlots && craft >= 0x100000) {
        mem_writew(craft + 0x2A, 0);
    }
    g_net->puppets[obj].used = false;
    // (our hits shown on it are in its figures here, which are the craft's from now on)
    const Bit32u id = obj < kCraftSlots ? g_net->ids.ident(obj) : 0;
    std::vector<Shown> &sh = g_net->shown;
    sh.erase(std::remove_if(sh.begin(), sh.end(), [id](const Shown &h) { return h.ident == id; }), sh.end());
}

// --- the guns (step 6) ---------------------------------------------------------------------------------------------

enum { kShotReach = 2 * kReach, kKillCalls = 12, kUnknownToHostMs = 4000 };
// The collision test's bolt segment (tie.c's laserx.. and laserxold..), which collide_laserhitcraft reads.
enum { kLaserX = 0xEAB94, kLaserY = 0xEAB98, kLaserZ = 0xEAB90, kLaserXOld = 0xEABD4, kLaserYOld = 0xEABD8, kLaserZOld = 0xEABD0 };
// The impact's place along the bolt's segment, from its start (laserxold..), as the collision test leaves it for
// collide_laserhitcraft, which puts the bolt's flash there (OpenTIE's tie.c: collidexoff 0xEAB7C, y 0xEAB78, z 0xEAB74).
enum { kCollideXOff = 0xEAB7C, kCollideYOff = 0xEAB78, kCollideZOff = 0xEAB74 };
enum { kFnCreateProjectile = 0x2E0E4, kFnLaserHit = 0x1433C, kFnDamage = 0x148F0, kFnUpdateKills = 0x16218, kWarheads = 0xE61FC };

// -- the mission's events a pilot causes on its own machine (the user, 2026-11-07: "If it fails to show up for a player
// that's a serious bug") ---------------------------------------------------------------------------------------------
// The mission's triggers run on every machine alike, and most of what they read is the same everywhere (the time, a
// craft's arrival or death: deaths are the owners' and sent).  Two things a pilot does are kept by its machine alone:
// reinforcements called (S, then Space: the mission's penalty flag, +0x2E0, which a "reinforced" arrival waits for;
// B5M1's frigate Osprey came only for the pilot who called) and a craft inspected (COLLIDE_collisions: the pilot's
// target near enough, the craft's +0xB8 set, its flight group's inspected count, +0x11 of its FGStatus, and the
// special craft's, +0x23; goals and arrivals read them).  Each is watched here every frame and sent; the others do the
// game's own bookkeeping and show its own message.
enum {
    kPenaltyFlag = 0x2E0,           // (of the mission's state, kMission)
    kInspected = 0xB8,              // (of a craft's CraftData)
    kCraftIndexInFg = 0x90,
    kFgSpecialCraft = 0x30,         // (of a flight group's record)
    kFgInspectedCount = 0x08 + 9,   // FGStatus counts[FG_COUNT_INSPECTED]
    kFgInspectedSpecial = 0x1A + 9, // ... special_counts[FG_COUNT_INSPECTED]
    kFnCraftMessage = 0x33D10,      // msg_craftmessage(obj, craft, template): 0xAB "has been inspected"
    kMsgInspected = 0xAB,
    kFnExitScoring = 0x52A9C,       // score_craftexitscoring(obj, fg, kind): a craft's leaving counted (kind: its count)
    kMsgHyperspaced = 0x61,         // (paiman's hyperspace exit's message)
    kMsgHangar = 0x6D,              // (paiorder's hangar exit's)
    kFgHyperspacedCount = 0x08 + 3, // FGStatus counts[FG_COUNT_HYPERSPACED], counts[FG_COUNT_HANGAR]
    kFgHangarCount = 0x08 + 4,
};

// The dockings' (below, paiman_boardmaneuver's): its address and the AI's, the static objects', a CraftData's fields
enum { kFnBoard = 0x3B350, kFnSetupAiVars = 0x3591C, kStaticObjects = 0xEA6D4, kStaticSize = 18, kStaticRefs = 0x3800 };
enum {
    kCdOrder = 0x23,            // current_order (the plan: 28 a Board to Deliver's, a reload craft's)
    kCdOrderLdr = 0x24,         // default_order_ldr: the boarding's kind (0x1C..0x22, 0x44)
    kCdTarget = 0x2C,           // ai_target_ref: an object slot, or 0x3800 + a static object's index
    kCdRadio = 0x3C,            // pending_radio_command: a called reload craft's caller (0xFF none)
    kCdBoardCount = 0x49,
    kCdMode = 0x61, kCdModeSub = 0x62, kCdTimer = 0x64, kCdPushX = 0x92,     // (+0x96, +0x9A the push's y and z)
    kCdDockFlags = 0xB7,        // 0x80 captured, 0x40 towed (its group | ...)
    kFgOrders = 0x68,           // a flight group's three orders, 18 bytes each (the order first)
};
// (a called reload craft serves its caller until 12 s after its transfer, or 20 minutes at most: HA1W's comes at some
// 4.5 m/s, its 0.9 km in over 5 minutes)
enum { kModeBoard = 18, kModeDropOff = 30, kOrderDeliver = 28, kServeAfterMs = 12000, kServeMostMs = 1200000 };
const Bit32u kStaticWire = 0x40000000;
void send_board(int kind, int b);

// A departure made here as its owner's machine made it: the game's message, then its exit scoring (the counts), then the
// object's slot freed (+4 = 0), each in turn through the call trampoline (the tag: the object, the exit kind above it).
void exit_freed(int tag, Bit32u eax) {
    (void)eax;
    const int o = tag & 0xFF;
    tie_w8(tie::kObjects + (Bit32u)o * tie::kObjectSize + 4, 0);
    wclog(1, "TIE: obj %d left as on its owner's machine (exit %d)", o, tag >> 8);
}
void exit_said(int tag, Bit32u eax) {
    (void)eax;
    const int o = tag & 0xFF;
    tie_queue_call(kFnExitScoring, (Bit32u)o, tie_r8(tie::kObjects + (Bit32u)o * tie::kObjectSize + 0x35), (Bit32u)(tag >> 8), 0, NULL,
                   exit_freed, tag);
}
// A craft towed out by the craft that picked it up (paiman_intohyperspacemaneuver's and paiorder_enterhangarorder's
// passenger): scored as carried (kind 7, its captured count), then its group's hyperspaced or hangar count raised by
// hand, the special craft's too, as the game does; no message.  (The tag's exit: 5 hyperspace, 6 a hangar.)
enum { kExitCarried = 7, kFgSpecialCounts = 0x1A };
void exit_carried(int tag, Bit32u eax) {
    (void)eax;
    const int o = tag & 0xFF, kind = (tag >> 8) == 6 ? 4 : 3;
    const Bit32u b = tie_linear(tie::kObjects + (Bit32u)o * tie::kObjectSize);
    const int fg = mem_readb(b + 0x35);
    const Bit32u craft = mem_readd(b + 0x54);
    if (fg < 48) {
        const Bit32u st = tie_linear(kFgStatus + (Bit32u)fg * kFgStatusSize);
        mem_writeb(st + 0x08 + (Bit32u)kind, (Bit8u)(mem_readb(st + 0x08 + (Bit32u)kind) + 1));
        if (craft >= 0x100000 &&
            (Bit8s)tie_r8(tie::kFlightGroups + (Bit32u)fg * tie::kFlightGroupSize + kFgSpecialCraft) == (Bit8s)mem_readb(craft + kCraftIndexInFg)) {
            mem_writeb(st + kFgSpecialCounts + (Bit32u)kind, 1);
        }
    }
    exit_freed(tag, 0);     // (logged as its exit: 5, 6)
}

// --- which craft: the identities (wcnet_tie_ident.h, the demo's session's too) ----------------------------------------

// A craft of ours gone from its slot without its death sent: through hyperspace or into a hangar (its group's count of
// those risen since the last frame) is gone everywhere, sent with its identity.
void departed(int o) {
    const Bit32u id = g_net->ids.ident(o);
    if (!id || g_net->deathSent[o] == id || o == tie_player_object() || owner_of(o) != g_net->self) {
        return;
    }
    const int fg = g_net->ids.fg(o);
    const Bit32u st = tie_linear(kFgStatus + (Bit32u)fg * kFgStatusSize);
    int exit = fg < 48 && mem_readb(st + kFgHyperspacedCount) > g_net->exitCounts[fg][0] ? 3
             : fg < 48 && mem_readb(st + kFgHangarCount) > g_net->exitCounts[fg][1] ? 4 : 0;
    if (!exit) {
        return;
    }
    if (g_net->towed[o]) {
        exit += 2;      // (towed out by the craft that picked it up: 5, 6)
    }
    TieEvent e;
    e.set_kind(4);
    e.set_obj(id);
    e.set_type((Bit32u)g_net->ids.type(o));
    e.set_fg((Bit32u)fg);
    e.set_exit((Bit32u)exit);
    g_net->eventsOut.push_back(e);
    wclog(1, "TIE: obj %d (type %d, flight group %d) of ours left (exit %d): sent", o, g_net->ids.type(o), fg, exit);
}

// Each craft slot as the game has it now: a new craft there (another object id) is given its identity, and nothing of
// the slot's last craft is kept (its owner the host's until the host says, its report, a kill under way).  Only where
// the game is between its own steps (the frame's top, a hooked call's entry), never from the clock's tick: a craft
// half made has its type and not yet its group.
//   A hyperspace arrival's scene holds only this machine's own pilot's craft, each machine's in its own slot, until the
// mission is made again (clear_flight begins the identities anew): no identities in it (measured, HG3M's opening: the
// host's craft in slot 0 and the guest's in slot 1, each counted its group's first).  Such a world is made with
// hyperspaceflag 2 (tie.c's create_createhyperin, before its first frame), 3 to 6 once in hyperspace; a pilot's own
// jump out passes 1 and 2 in the real world (it can be called off in 1), and 3 to 6 always ends in the mission made
// again.  So: a flight whose first look finds the flag at 2 or more is an arrival's, and 3 or more forgets them all.
void scan_idents() {
    const double now = PIC_FullIndex();
    const int hyper = tie_r8(tie::kHyperspaceFlag);
    if (hyper >= 3 || (hyper >= 2 && !g_net->identsBegun)) {
        if (!g_net->identsOff) {
            g_net->identsOff = true;
            g_net->ids.clear();
            wclog(2, "TIE: a hyperspace arrival's scene (flag %d): no craft named until the mission is made again", hyper);
        }
        return;
    }
    if (g_net->identsOff) {
        return;         // (until clear_flight)
    }
    g_net->identsBegun = true;
    for (int o = 0; o < kCraftSlots; o++) {
        const Bit32u b = obj_base(o);
        const Bit8u type = tie_r8(b + 4);
        TieSlotNow slot;
        slot.id = type ? (int)tie_r16(b) : -1;
        slot.type = type;
        slot.fg = type ? tie_r8(b + 0x35) : -1;
        slot.arrival = type && tie_r8(b + 2) == 0 && type < 127;     // (a ship: not debris, not an explosion)
        if (!g_net->ids.changed(o, slot)) {
            continue;       // (the same object: a craft dying keeps its id through its explosion)
        }
        departed(o);
        bool given = false;
        for (size_t k = 0; slot.arrival && k < g_net->pendingDrops.size(); k++) {
            if (g_net->pendingDrops[k].fg == slot.fg) {
                // (a dropped-off craft: the identity its dropper's machine gave it, not an arrival of its group)
                g_net->ids.takeAs(o, slot, now, g_net->pendingDrops[k].ident);
                g_net->pendingDrops.erase(g_net->pendingDrops.begin() + (long)k);
                given = true;
                wclog(1, "TIE: obj %d is the dropped-off craft of flight group %d (identity %08X)", o, slot.fg, (unsigned)g_net->ids.ident(o));
                break;
            }
        }
        if (!given) {
            g_net->ids.take(o, slot, now);
        }
        g_net->owner[o] = 0;
        g_net->ownerAt[o] = -1e9;
        Puppet &p = g_net->puppets[o];
        p.used = p.fresh = p.localAi = false;
        p.owner = -1;
        p.state.Clear();
        p.at = p.prevAt = 0;
        p.ex = p.ey = p.ez = p.blendTicks = 0;
        g_net->killing[o] = g_net->killer[o] = 0;
    }
    if (!g_net->pendingDrops.empty()) {
        wclog(1, "TIE: %d drop-off(s) made no craft slot's craft (a static group's: mines, probes; or its group full)", (int)g_net->pendingDrops.size());
        g_net->pendingDrops.clear();    // (the game's call made its craft at once, or none: the next arrival is no drop)
    }
}

// A craft named for the others (TieIdents::kNone: not a craft, or none known).
Bit32u wire(int o) {
    return o >= 0 && o < kCraftSlots ? g_net->ids.wire(o) : TieIdents::kNone;
}

// A craft another machine names: our slot for it (-1: none here, or its slot taken by another since the last scan).
int local(Bit32u id) {
    return g_net->ids.local(id, kCraftSlots, [](int o) {
        const Bit32u b = obj_base(o);
        return tie_r8(b + 4) ? (int)tie_r16(b) : -1;
    });
}

// The mission's events of ours: reinforcements called, a craft inspected, a craft's death begun (sent once, reliably;
// a craft's exit: departed, at the scan).
void watch_events() {
    const Bit32u m = tie_linear(kMission);
    if (!g_net->reinforcedKnown && mem_readb(m + kPenaltyFlag)) {
        g_net->reinforcedKnown = true;
        TieEvent e;
        e.set_kind(1);
        g_net->eventsOut.push_back(e);
        wclog(1, "TIE: we called for reinforcements: sent");
    }
    for (int o = 0; o < kCraftSlots; o++) {
        const Bit32u b = tie_linear(tie::kObjects + (Bit32u)o * tie::kObjectSize);
        const bool there = mem_readb(b + 4) != 0;
        const Bit16u id = mem_readw(b);
        const Bit32u craft = mem_readd(b + 0x54);
        const Bit8u inspected = there && craft >= 0x100000 ? mem_readb(craft + kInspected) : 0;
        const Bit32u ident = g_net->ids.ident(o);
        if (there && ident && g_net->inspectKnown[o] && g_net->inspectId[o] == id && !g_net->inspectWas[o] && inspected) {
            TieEvent e;
            e.set_kind(2);
            e.set_obj(ident);
            e.set_type(mem_readb(b + 4));
            e.set_fg(mem_readb(b + 0x35));
            g_net->eventsOut.push_back(e);
            wclog(1, "TIE: obj %d (type %u, flight group %u) inspected here: sent", o, mem_readb(b + 4), mem_readb(b + 0x35));
        }
        g_net->inspectKnown[o] = there;
        g_net->inspectId[o] = id;
        g_net->inspectWas[o] = inspected;
        // (towed: its exit, if it comes next, is its tug's; a reload craft another machine flies, called by our pilot
        // with Shift-B: the call sent, for the host to give it to us)
        g_net->towed[o] = there && craft >= 0x100000 && (mem_readb(craft + kCdDockFlags) & 0x40) != 0;
        if (there && craft >= 0x100000 && ident && (int)mem_readw(craft + kCdRadio) == tie_player_object() &&
            mem_readb(craft + kCdOrder) == kOrderDeliver) {
            if (!mine(o) && g_net->callSent[o] != ident) {
                g_net->callSent[o] = ident;
                TieEvent e;
                e.set_kind(8);
                e.set_obj(ident);
                e.set_type(mem_readb(b + 4));
                e.set_fg(mem_readb(b + 0x35));
                g_net->eventsOut.push_back(e);
                wclog(1, "TIE: our pilot called obj %d (flight group %u) to reload: sent", o, mem_readb(b + 0x35));
            }
        } else {
            g_net->callSent[o] = 0;
        }
        // (a craft of ours seen aligning at its dock point last frame, docked since: sent)
        if (g_net->dockWatch[o]) {
            if (there && craft >= 0x100000 && g_net->dockWatch[o] == ident && mem_readb(craft + kCdMode) == kModeBoard &&
                mem_readb(craft + kCdModeSub) == 2) {
                send_board(6, o);
            }
            g_net->dockWatch[o] = 0;
        }
        // (a death of a craft of ours begun: sent once, reliably)
        const Bit8u type = mem_readb(b + 4);
        const bool dying = there && (mem_readw(b + 0x2C) != 0 || type >= 127);
        if (dying && ident && mine(o) && o != tie_player_object() && g_net->deathSent[o] != ident) {
            g_net->deathSent[o] = ident;
            TieEvent e;
            e.set_kind(3);
            e.set_obj(ident);
            e.set_type((Bit32u)g_net->ids.type(o));
            e.set_fg((Bit32u)g_net->ids.fg(o));
            if (g_net->killer[o]) {
                e.set_killer(wire(g_net->killer[o] - 1));
            }
            g_net->eventsOut.push_back(e);
            wclog(2, "TIE: obj %d (type %d) of ours dying: sent", o, g_net->ids.type(o));
        }
    }
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    for (int i = 0; i < numFg && i < 48; i++) {
        const Bit32u st = tie_linear(kFgStatus + (Bit32u)i * kFgStatusSize);
        g_net->exitCounts[i][0] = mem_readb(st + kFgHyperspacedCount);
        g_net->exitCounts[i][1] = mem_readb(st + kFgHangarCount);
    }
}

// --- a carrier's drop-off ---------------------------------------------------------------------------------------
// paiman_dropoffmaneuver (0x3CA94): a carrier at its drop point makes a craft of the group it drops off with
// create_startflightgroup(the drop's number), fgcnt (0xD3576) the group, leaderflag (0xD3586) the group's leader it is
// placed by, the AI context (0xEB104, 52 bytes; its first word the carrier's slot) and craftptr (0xEB28C) saved around
// it.  That runs where the carrier's AI runs: its owner's machine, or one that flies it far off.  The owner's call is
// sent (TieEvent kind 5) and the others make the craft with the same call, their own carrier's drop left out.
enum { kFgCnt = 0xD3576, kLeaderFlag = 0xD3586, kAi = 0xEB104, kAiSize = 0x34, kCraftPtr = 0xEB28C, kFnStartGroup = 0x1706C,
       kDropOffFrom = 0x3CA94, kDropOffTo = 0x3CD04 };

bool drop_before(int tag) {
    const TieNet::DropIn &d = g_net->dropsIn[tag];
    if (local(d.ident) >= 0) {
        return false;       // (made here already)
    }
    const int anchor = local(d.anchor);
    for (int i = 0; i < kAiSize; i++) {
        g_net->savedAi[i] = tie_r8(kAi + (Bit32u)i);
    }
    g_net->savedCraftPtr = tie_r32(kCraftPtr);
    g_net->savedFgCnt = tie_r16(kFgCnt);
    g_net->savedLeader = tie_r8(kLeaderFlag);
    tie_w16(kFgCnt, (Bit16u)d.fg);
    tie_w8(kLeaderFlag, (Bit8u)(anchor >= 0 ? anchor : 0xFF));
    TieNet::PendingDrop pd = { d.fg, d.ident };
    g_net->pendingDrops.push_back(pd);
    return true;
}
void drop_done(int tag, Bit32u eax) {
    for (int i = 0; i < kAiSize; i++) {
        tie_w8(kAi + (Bit32u)i, g_net->savedAi[i]);
    }
    tie_w32(kCraftPtr, g_net->savedCraftPtr);
    tie_w16(kFgCnt, g_net->savedFgCnt);
    tie_w8(kLeaderFlag, g_net->savedLeader);
    g_net->dropsMade++;
    const TieNet::DropIn &d = g_net->dropsIn[tag];
    wclog(1, "TIE: craft %d of flight group %d dropped off as on its carrier's machine (returned %u)", d.number, d.fg, (unsigned)eax);
}
void take_drop(const TieEvent &e, int from) {
    if (!e.has_ident() || !e.has_fg() || e.fg() >= 48 || local(e.ident()) >= 0) {
        return;
    }
    // (a group of this mission's, the header's count of them; the craft's number a word, as the game's call has it and
    // the sender sends it)
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    if ((int)e.fg() >= numFg || e.craft() > 0xFFFF) {
        wclog(1, "TIE: pilot %d's drop-off of craft %u of flight group %u: no group or craft of this mission's (%d groups), left", from + 1,
              e.craft(), e.fg(), numFg);
        return;
    }
    const int tag = g_net->dropsInNext;
    g_net->dropsInNext = (g_net->dropsInNext + 1) % 16;
    TieNet::DropIn &d = g_net->dropsIn[tag];
    d.fg = (int)e.fg();
    d.number = (int)e.craft();
    d.anchor = e.has_anchor() ? e.anchor() : TieIdents::kNone;
    d.ident = e.ident();
    wclog(1, "TIE: pilot %d's carrier dropped off craft %d of flight group %d: made here", from + 1, d.number, d.fg);
    tie_queue_call(kFnStartGroup, (Bit32u)d.number, 0, 0, 0, drop_before, drop_done, tag);
}

// --- dockings: boarding, pick-ups, a reload craft's call ----------------------------------------------------------
// paiman_boardmaneuver (0x3B350, OpenTIE's paiman.c; MODE_Board, CraftData +0x61 = 18) flies a craft that boards
// another (the mission's orders 12 to 17, 31 and 32: Board to Deliver, Take, Exchange, Capture, Destroy, Pick Up, and
// two more; a reload craft a pilot called with Shift-B, "Board me to reload and repair", is a Board to Deliver whose
// pending_radio_command, +0x3C, is that pilot's craft).  Its step, +0x62: 0 to the dock point, 1 aligning there, docked
// within 16 units ("[*] has docked with [*]", the boarder's voice), 2 its delay (+0x64 counting down; a called reload
// craft rearms and repairs the pilot who called it meanwhile, a round at a time, the delay drawn out while it does), and
// at the delay's end the transfer: the cargo moved, the target captured (its side, its plan, the captured counts),
// picked up (towed: +0x3E tow_slave_ref, the target's dock flags +0xB7 |= 0xC0, moved with its tug from then on, and
// gone with it through hyperspace or into a hangar), repaired, set to blow; the inspected, boarded and docked counts
// the goals read.  Then 3, backing off.  All of it runs where the boarder's AI runs: its owner's machine (or one
// flying it far off).  So the owner sends its dock (kind 6) and its transfer (kind 7), and the others make the same
// call on their copy: the AI's context set up by the game's pai_setupcraftaivars, the copy's step, target and order
// written first (a dock: a first call finds the dock point, the copy is put there, a second docks).  A copy another
// machine flies neither docks nor transfers by itself here.
//   And the host flies every craft that docks, drops off or is docked (the user, 2026-11-16: "only the host can ever own
// ships that are doing docking operations or dropping or picking up craft ... most docking craft are in particularly
// predictable paths"), and the craft such a craft boards, but for one exception: a reload craft a guest called serves
// that guest from the guest's machine (the rearming is the caller's own craft's, on its machine alone), from the call
// (kind 8) until 12 s after its transfer.

Bit32u craft_of(int o) { return o >= 0 && o < kCraftSlots ? tie_r32(obj_base(o) + 0x54) : 0; }

// What a boarder boards, named for the others (a craft's identity; a static object by its index, the same everywhere),
// and our object reference for it (-1: none here).
Bit32u board_wire(int ref) {
    if (ref >= 0 && ref < kCraftSlots) {
        return wire(ref);
    }
    if (ref >= kStaticRefs && ref < kStaticRefs + 64) {
        return kStaticWire | (Bit32u)(ref - kStaticRefs);
    }
    return TieIdents::kNone;
}
int board_local(Bit32u w) {
    if ((w & 0xFFFF0000u) == kStaticWire) {
        const int i = (int)(w & 0xFFFF);
        return i < 64 && tie_r8(kStaticObjects + (Bit32u)i * kStaticSize + 3) ? kStaticRefs + i : -1;
    }
    return local(w);
}

// A craft the host alone flies: one docking or dropping off now, captured or towed, or of a group whose orders board,
// pick up or drop off.
bool docking_craft(int o) {
    const int fg = tie_r8(obj_base(o) + 0x35);
    for (int k = 0; fg < 48 && k < 3; k++) {
        const int order = tie_r8(tie::kFlightGroups + (Bit32u)fg * tie::kFlightGroupSize + kFgOrders + 18 * (Bit32u)k);
        if ((order >= 12 && order <= 18) || order == 31 || order == 32) {
            return true;
        }
    }
    const Bit32u craft = craft_of(o);       // (its record: none yet, just arrived)
    if (craft < 0x100000) {
        return false;
    }
    const int mode = mem_readb(craft + kCdMode);
    return mem_readb(craft + kCdDockFlags) || mode == kModeBoard || mode == kModeDropOff;
}

// The host: the guest a called reload craft serves now (-1: none; its service over once the guest is gone, the craft
// another, 12 s after its transfer or after 20 minutes).
int serving_seat(int o, double now) {
    if (o < 0 || o >= kCraftSlots || !g_net->servingIdent[o]) {
        return -1;
    }
    const int k = g_net->servingSeat[o];
    if (g_net->ids.ident(o) != g_net->servingIdent[o] || !pilot_present(k, now) || now - g_net->servingSince[o] > kServeMostMs ||
        (g_net->servingDoneAt[o] >= 0 && now - g_net->servingDoneAt[o] > kServeAfterMs)) {
        wclog(1, "TIE: obj %d's service of pilot %d over (%s)", o, k + 1, g_net->servingDoneAt[o] >= 0 ? "served" : "not served");
        g_net->servingIdent[o] = 0;
        g_net->servingSeat[o] = -1;
        return -1;
    }
    return k;
}

// A dock or transfer of a craft of ours, for the others.
void send_board(int kind, int b) {
    const Bit32u craft = craft_of(b);
    TieEvent e;
    e.set_kind((Bit32u)kind);
    e.set_obj(g_net->ids.ident(b));
    e.set_type(tie_r8(obj_base(b) + 4));
    e.set_fg(tie_r8(obj_base(b) + 0x35));
    e.set_target(board_wire(mem_readw(craft + kCdTarget)));
    e.set_order(mem_readb(craft + kCdOrderLdr));
    g_net->eventsOut.push_back(e);
    if (kind == 6) {
        g_net->docksSent++;
    } else {
        g_net->transfersSent++;
    }
    wclog(1, "TIE: obj %d (ours, flight group %u) %s obj %d (order %02X): sent", b, e.fg(), kind == 6 ? "docked with" : "transferred to",
          (int)mem_readw(craft + kCdTarget), e.order());
}

// The others' dock or transfer, made here: three calls in turn (or two), the AI's context put back after the last.
void board_restore(TieNet::BoardIn &d) {
    if (!d.saved) {
        return;
    }
    for (int i = 0; i < kAiSize; i++) {
        tie_w8(kAi + (Bit32u)i, d.ai[i]);
    }
    tie_w32(kCraftPtr, d.craftPtr);
    d.saved = false;
}
bool board_setup(int tag) {
    TieNet::BoardIn &d = g_net->boardsIn[tag];
    d.saved = false;
    const int b = local(d.boarder), t = board_local(d.target);
    const Bit32u craft = craft_of(b);
    if (b < 0 || t < 0 || craft < 0x100000 || !is_craft(b)) {
        g_net->boardsLeft++;
        wclog(1, "TIE: a %s of another machine's not made here (boarder obj %d, target %d)", d.kind == 6 ? "dock" : "transfer", b, t);
        return false;
    }
    reg_eax = (Bit32u)b;    // (pai_setupcraftaivars(the boarder): ai, its context, from its object)
    for (int i = 0; i < kAiSize; i++) {
        d.ai[i] = tie_r8(kAi + (Bit32u)i);
    }
    d.craftPtr = tie_r32(kCraftPtr);
    tie_w32(kCraftPtr, craft);
    d.saved = true;
    return true;
}
bool board_step(int tag) {
    TieNet::BoardIn &d = g_net->boardsIn[tag];
    if (!d.saved) {
        return false;
    }
    const Bit32u craft = tie_r32(kCraftPtr);
    mem_writew(craft + kCdTarget, (Bit16u)board_local(d.target));
    mem_writeb(craft + kCdOrderLdr, (Bit8u)d.order);
    if (d.kind == 7) {
        mem_writeb(craft + kCdModeSub, 2);      // (the delay run out: the transfer)
        mem_writed(craft + kCdTimer, 0);
    } else {
        mem_writeb(craft + kCdModeSub, 1);      // (aligning: this call finds the dock point, +0x92.. the way there)
    }
    return true;
}
bool board_dock(int tag) {
    TieNet::BoardIn &d = g_net->boardsIn[tag];
    if (!d.saved) {
        return false;
    }
    const Bit32u craft = tie_r32(kCraftPtr);
    if (mem_readb(craft + kCdModeSub) != 1) {
        const int b = tie_r16(kAi);
        board_restore(d);       // (docked at the first call: near enough already)
        g_net->boardsMade++;
        wclog(1, "TIE: obj %d docked as on its owner's machine (at the first call)", b);
        return false;
    }
    const Bit32u ob = obj_base(tie_r16(kAi));
    for (int k = 0; k < 3; k++) {   // (put at the dock point: the second call docks)
        tie_w32(ob + 6 + 4 * (Bit32u)k, tie_r32(ob + 6 + 4 * (Bit32u)k) + mem_readd(craft + kCdPushX + 4 * (Bit32u)k));
    }
    return true;
}
void board_done(int tag, Bit32u eax) {
    (void)eax;
    TieNet::BoardIn &d = g_net->boardsIn[tag];
    const int b = tie_r16(kAi);
    const Bit32u craft = tie_r32(kCraftPtr);
    const int step = craft >= 0x100000 ? mem_readb(craft + kCdModeSub) : -1;
    board_restore(d);
    g_net->boardsMade++;
    wclog(1, "TIE: obj %d %s as on its owner's machine (order %02X, its step now %d)", b, d.kind == 6 ? "docked" : "transferred", d.order, step);
}
void take_board(const TieEvent &e, int from) {
    const int b = local(e.obj());
    const int t = e.has_target() ? board_local(e.target()) : -1;
    if (b < 0 || t < 0) {
        g_net->boardsLeft++;
        wclog(1, "TIE: pilot %d's craft (flight group %u) %s: boarder or target not here (obj %d, target %d)", from + 1, e.fg(),
              e.kind() == 6 ? "docked" : "transferred", b, t);
        return;
    }
    // (the boarder's order is a byte of the game's, the boarding's kind: any byte the sender's game held is taken --
    // kCdOrderLdr names 0x1C..0x22 and 0x44, and no list here is proven complete -- and nothing that is no byte)
    if (e.order() > 0xFF) {
        g_net->boardsLeft++;
        wclog(1, "TIE: pilot %d's obj %d %s with an order that is no boarding's (%02X): left", from + 1, b,
              e.kind() == 6 ? "docked" : "transferred", (unsigned)e.order());
        return;
    }
    if (e.kind() == 7 && g_net->host && g_net->servingIdent[b] == e.obj() && g_net->servingSeat[b] == from) {
        g_net->servingDoneAt[b] = PIC_FullIndex();      // (it has served the guest who called it)
    }
    const int tag = g_net->boardsInNext;
    g_net->boardsInNext = (g_net->boardsInNext + 1) % 16;
    TieNet::BoardIn &d = g_net->boardsIn[tag];
    d.kind = (int)e.kind();
    d.boarder = e.obj();
    d.target = e.target();
    d.order = (int)e.order();
    d.saved = false;
    wclog(1, "TIE: pilot %d's obj %d %s obj %d (order %02X): made here", from + 1, b, d.kind == 6 ? "docked with" : "transferred to", t, d.order);
    tie_queue_call(kFnSetupAiVars, (Bit32u)b, 0, 0, 0, board_setup, NULL, tag);
    if (d.kind == 7) {
        tie_queue_call(kFnBoard, 0, 0, 0, 0, board_step, board_done, tag);
    } else {
        tie_queue_call(kFnBoard, 0, 0, 0, 0, board_step, NULL, tag);
        tie_queue_call(kFnBoard, 0, 0, 0, 0, board_dock, board_done, tag);
    }
}

// The host: a guest called a reload craft (Shift-B on its copy): the guest's machine flies it until it has served,
// unless it serves another already (the host's own call: its pending_radio_command here is the host's craft).
void take_call(const TieEvent &e, int from) {
    if (!g_net->host) {
        return;
    }
    const int o = local(e.obj());
    const double now = PIC_FullIndex();
    const Bit32u craft = craft_of(o);
    if (o < 0 || craft < 0x100000 || from <= 0 || from >= kMaxSeats) {
        wclog(1, "TIE: pilot %d called a reload craft not here", from + 1);
        return;
    }
    const int busy = serving_seat(o, now);
    if ((busy >= 0 && busy != from) || (mine(o) && mem_readw(craft + kCdRadio) == tie_player_object())) {
        wclog(1, "TIE: pilot %d called obj %d: it serves %s already", from + 1, o, busy >= 0 ? "another pilot" : "the host");
        return;
    }
    g_net->servingSeat[o] = from;
    g_net->servingIdent[o] = e.obj();
    g_net->servingSince[o] = now;
    g_net->servingDoneAt[o] = -1;
    g_net->decidedAt = -1e9;        // (the owners decided again at once)
    wclog(1, "TIE: pilot %d called obj %d (flight group %u) to reload: flown by its machine until it has served", from + 1, o, e.fg());
}

void take_event(const TieEvent &e, int from) {
    if (e.kind() == 1) {
        const Bit32u m = tie_linear(kMission);
        g_net->reinforcedKnown = true;
        if (!mem_readb(m + kPenaltyFlag)) {
            mem_writeb(m + kPenaltyFlag, 1);
            notice(pilot_name(from) + " called for reinforcements");
            wclog(1, "TIE: pilot %d called for reinforcements: the mission's flag set here", from);
        }
        return;
    }
    if (e.kind() == 5) {
        take_drop(e, from);
        return;
    }
    if (e.kind() == 6 || e.kind() == 7) {
        take_board(e, from);
        return;
    }
    if (e.kind() == 8) {
        take_call(e, from);
        return;
    }
    const int o = e.kind() >= 2 ? local(e.obj()) : -1;
    if (e.kind() >= 2 && o < 0) {
        wclog(2, "TIE: event %u on pilot %d's machine for a craft not here (flight group %u, type %u)", e.kind(), from, e.fg(), e.type());
        return;
    }
    if (e.kind() == 4) {
        const Bit32u b = tie_linear(tie::kObjects + (Bit32u)o * tie::kObjectSize);
        const Bit32u craft = mem_readd(b + 0x54);
        if (mem_readb(b + 4) != e.type() || mem_readb(b + 0x35) != e.fg() || mem_readw(b + 0x2C) != 0 || craft < 0x100000) {
            wclog(1, "TIE: obj %d left on pilot %d's machine: not the same craft here (type %u, flight group %u)", o, from,
                  mem_readb(b + 4), mem_readb(b + 0x35));
            return;
        }
        if (e.exit() == 5 || e.exit() == 6) {
            // (towed out by its tug: no message, scored as carried, then the hyperspace's or the hangar's count)
            tie_queue_call(kFnExitScoring, (Bit32u)o, e.fg(), kExitCarried, 0, NULL, exit_carried, o | ((int)e.exit() << 8));
            return;
        }
        const int exit = e.exit() == 4 ? 4 : 3;
        tie_queue_call(kFnCraftMessage, (Bit32u)o, craft, exit == 4 ? kMsgHangar : kMsgHyperspaced, 0, NULL, exit_said, o | (exit << 8));
        return;
    }
    if (e.kind() == 3) {
        const Bit32u b = tie_linear(tie::kObjects + (Bit32u)o * tie::kObjectSize);
        if (mem_readb(b + 4) != e.type() || mem_readb(b + 0x35) != e.fg()) {
            wclog(1, "TIE: obj %d dying on pilot %d's machine: not the same craft here (type %u, flight group %u)", o, from,
                  mem_readb(b + 4), mem_readb(b + 0x35));
            return;
        }
        begin_kill(o, e.has_killer() ? local(e.killer()) : -1);
        return;
    }
    if (e.kind() != 2) {
        return;
    }
    const Bit32u b = tie_linear(tie::kObjects + (Bit32u)o * tie::kObjectSize);
    const Bit32u craft = mem_readd(b + 0x54);
    const int fg = mem_readb(b + 0x35);
    if (mem_readb(b + 4) != e.type() || (Bit32u)fg != e.fg() || fg >= 48 || craft < 0x100000) {
        wclog(1, "TIE: obj %d inspected by pilot %d: not the same craft here (type %u, flight group %d)", o, from, mem_readb(b + 4), fg);
        return;
    }
    g_net->inspectWas[o] = 1;       // (ours to apply, not to send back)
    if (mem_readb(craft + kInspected)) {
        return;                     // (inspected here too)
    }
    mem_writeb(craft + kInspected, 1);
    const Bit32u st = tie_linear(kFgStatus + (Bit32u)fg * kFgStatusSize);
    mem_writeb(st + kFgInspectedCount, (Bit8u)(mem_readb(st + kFgInspectedCount) + 1));
    if ((Bit8s)tie_r8(tie::kFlightGroups + (Bit32u)fg * tie::kFlightGroupSize + kFgSpecialCraft) == (Bit8s)mem_readb(craft + kCraftIndexInFg)) {
        mem_writeb(st + kFgInspectedSpecial, 1);
    }
    tie_queue_call(kFnCraftMessage, (Bit32u)o, craft, kMsgInspected, 0, NULL, NULL, o);
    wclog(1, "TIE: obj %d (flight group %d) inspected by pilot %d: counted here", o, fg, from);
}

bool someone_near(int obj, double reach) {
    const double now = PIC_FullIndex();
    for (int k = 0; k < kMaxSeats; k++) {
        if (k != g_net->self && pilot_present(k, now) && is_craft(pilot_object(k)) && distance(obj, pilot_object(k)) < reach) {
            return true;
        }
    }
    return false;
}

// Another machine's shot, made here from its craft by the game's own call.
void shot_made(int tag, Bit32u eax) {
    if ((eax & 0xFFFF) != 0xFFFF) {
        g_net->shotsMade++;
        static unsigned logged = 0;
        if (logged < 12) {
            logged++;
            wclog(2, "TIE: a shot of obj %d made here: bolt %u of type %u", tag, (unsigned)(eax & 0xFFFF), tie_r8(obj_base((int)(eax & 0xFFFF)) + 4));
        }
    }
}
void make_shot(const TieShot &shot, int owner) {
    const int obj = local(shot.obj());
    if (obj < 0 || owner_of(obj) != owner || !is_craft(obj) || tie_r16(obj_base(obj) + 0x2C) != 0) {
        return;
    }
    // (the call's arguments as a game sends them: the hardpoint and the projectile's type, a word each)
    if (shot.hardpoint() > 0xFFFF || shot.type() > 0xFFFF) {
        return;
    }
    if (wclab_on) {
        char buf[120];
        snprintf(buf, sizeof(buf), "{\"t\":\"tieshot-in\",\"obj\":%d,\"hp\":%u,\"owner\":%d}", obj, (unsigned)shot.hardpoint(), owner);
        lab_event(buf);
    }
    tie_queue_call(kFnCreateProjectile, (Bit32u)obj, shot.hardpoint(), shot.type(), 0, NULL, shot_made, obj);
}

// A hit for us to apply: a stand-in bolt with the shooter's figures in a free projectile slot, the bolt's segment in
// the collision test's globals, then the game's own collide_laserhitcraft (damage, shields, components, messages,
// the flash where it struck).
int standin_slot = -1;
// A hit of a seat's dealt with (applied, or left): once none of its hits waits for the game's call, every one taken in
// so far is in our craft's figures, and our frames say so (hit_acks).
void hit_finished(int tag) {
    const int from = g_net->hitsInFrom[tag];
    if (from < 0 || from >= kMaxSeats) {
        return;
    }
    if (g_net->ackPending[from] > 0) {
        g_net->ackPending[from]--;
    }
    if (g_net->ackPending[from] == 0) {
        g_net->ackDone[from] = g_net->ackLatest[from];
    }
}
bool hit_before_inner(int tag);
bool hit_before(int tag) {
    if (hit_before_inner(tag)) {
        return true;
    }
    hit_finished(tag);          // (not made: dealt with all the same)
    return false;
}
bool hit_before_inner(int tag) {
    const TieHit &h = g_net->hitsIn[tag];
    standin_slot = -1;
    if (g_net->ids.ident((int)h.target()) != g_net->hitsInIdent[tag]) {
        return false;       // (another craft in its slot since)
    }
    for (int s = 32; s < 80; s++) {
        if (tie_r8(obj_base(s) + 4) == 0) {
            standin_slot = s;
            break;
        }
    }
    if (standin_slot < 0 || !is_craft((int)h.target()) || !mine((int)h.target())) {
        standin_slot = -1;
        return false;       // (no free projectile slot, or the target gone or no longer ours by now)
    }
    const Bit32u b = obj_base(standin_slot);
    for (int k = 0; k < tie::kObjectSize; k += 4) {
        if (k != 0x54) {
            tie_w32(b + (Bit32u)k, 0);
        }
    }
    tie_w8(b + 2, 1);                               // category: a projectile
    tie_w8(b + 3, (Bit8u)h.bolt_genus());
    tie_w8(b + 4, (Bit8u)h.bolt_type());
    tie_w32(b + 6, (Bit32u)h.x());
    tie_w32(b + 0xA, (Bit32u)h.y());
    tie_w32(b + 0xE, (Bit32u)h.z());
    tie_w32(b + 0x12, (Bit32u)h.ox());
    tie_w32(b + 0x16, (Bit32u)h.oy());
    tie_w32(b + 0x1A, (Bit32u)h.oz());
    tie_w16(b + 0x2A, (Bit16u)h.bolt_radius());
    tie_w16(b + 0x2E, 1);                           // age
    tie_w16(b + 0x30, (Bit16u)h.shooter());
    tie_w8(b + 0x33, tie_r8(obj_base((int)h.shooter()) + 0x33));      // the shooter's side
    tie_w32(b + 0x54, tie_linear(kWarheads + 8 * (Bit32u)(standin_slot - 32)));
    tie_w32(kLaserX, (Bit32u)h.x());
    tie_w32(kLaserY, (Bit32u)h.y());
    tie_w32(kLaserZ, (Bit32u)h.z());
    tie_w32(kLaserXOld, (Bit32u)h.ox());
    tie_w32(kLaserYOld, (Bit32u)h.oy());
    tie_w32(kLaserZOld, (Bit32u)h.oz());
    if (h.has_cx()) {                               // (the flash where the bolt met the craft on the shooter's machine)
        tie_w32(kCollideXOff, (Bit32u)h.cx());
        tie_w32(kCollideYOff, (Bit32u)h.cy());
        tie_w32(kCollideZOff, (Bit32u)h.cz());
    }
    // the call's first argument is the stand-in (it was not known when the call was queued)
    reg_eax = (Bit32u)standin_slot;
    wclog(2, "TIE: applying a hit on obj %u from obj %u: stand-in bolt %d (type %u, radius %u, offset %u)", h.target(), h.shooter(),
          standin_slot, h.bolt_type(), h.bolt_radius(), h.offset());
    return true;
}
void hit_done(int tag, Bit32u eax) {
    const TieHit &h = g_net->hitsIn[tag];
    wclog(2, "TIE: the hit on obj %u applied (returned %08x; the target's hull %u of %u)", h.target(), (unsigned)eax,
          (unsigned)mem_readw(tie_r32(obj_base((int)h.target()) + 0x54) + 0xA2), (unsigned)mem_readw(tie_r32(obj_base((int)h.target()) + 0x54) + 0xA6));
    if (standin_slot >= 0) {
        const Bit32u b = obj_base(standin_slot), t = obj_base((int)h.target());
        if (tie_r8(b + 4) == (Bit8u)h.bolt_type()) {
            tie_w8(b + 4, 0);                       // (not turned into its flash: gone)
        } else {
            const double fx = (double)(Bit32s)tie_r32(b + 6) - (Bit32s)tie_r32(t + 6), fy = (double)(Bit32s)tie_r32(b + 0xA) - (Bit32s)tie_r32(t + 0xA),
                         fz = (double)(Bit32s)tie_r32(b + 0xE) - (Bit32s)tie_r32(t + 0xE);
            wclog(2, "TIE: its flash %.0f from the target's middle (%d %d %d; the shooter's impact %d %d %d)", sqrt(fx * fx + fy * fy + fz * fz),
                  (int)tie_r32(b + 6), (int)tie_r32(b + 0xA), (int)tie_r32(b + 0xE), h.ox() + h.cx(), h.oy() + h.cy(), h.oz() + h.cz());
        }
        g_net->hitsApplied++;
    }
    standin_slot = -1;
    hit_finished(tag);
    const int t = (int)h.target();
    if (t < kCraftSlots && !g_net->killer[t] && h.shooter() < 120 && (tie_r16(obj_base(t) + 0x2C) != 0 || tie_r8(obj_base(t) + 4) >= 127)) {
        g_net->killer[t] = (int)h.shooter() + 1;    // (the hit that began its death: its shooter's machine credits the kill)
        wclog(2, "TIE: obj %d dying of obj %u's hit, applied here", t, h.shooter());
    }
}
void take_hit(const TieHit &hit, int from) {
    // (counted, whether it is ours to apply or not: with none of this seat's hits waiting for the game's call, all of
    // them so far are dealt with)
    if (from >= 0 && from < kMaxSeats) {
        if (hit.serial() > g_net->ackLatest[from]) {
            g_net->ackLatest[from] = hit.serial();
        }
        if (g_net->ackPending[from] == 0) {
            g_net->ackDone[from] = g_net->ackLatest[from];
        }
    }
    // (the bolt's figures as a game sends them: its genus and type bytes, its radius and the hit's offset words)
    if (hit.offset() > 0xFFFF || hit.bolt_type() > 0xFF || hit.bolt_genus() > 0xFF || hit.bolt_radius() > 0xFFFF) {
        return;
    }
    const int target = local(hit.target()), shooter = local(hit.shooter());
    if (target < 0 || shooter < 0 || !is_craft(target) || !mine(target)) {
        wclog(2, "TIE: a hit on obj %d from obj %d not ours to apply (craft %d, ours %d)", target, shooter, (int)is_craft(target),
              is_craft(target) ? (int)mine(target) : -1);
        return;
    }
    const int tag = g_net->hitsInNext;
    g_net->hitsInNext = (g_net->hitsInNext + 1) % 64;
    g_net->hitsInFrom[tag] = from;
    if (from >= 0 && from < kMaxSeats) {
        if (g_net->ackPending[from]++ == 0) {
            g_net->ackPendingAt[from] = PIC_FullIndex();
        }
    }
    g_net->hitsIn[tag] = hit;
    g_net->hitsIn[tag].set_target((Bit32u)target);      // (this machine's slots from here on)
    g_net->hitsIn[tag].set_shooter((Bit32u)shooter);
    g_net->hitsInIdent[tag] = hit.target();
    if (wclab_on) {
        char buf[160];
        snprintf(buf, sizeof(buf), "{\"t\":\"tiehit-in\",\"target\":%d,\"shooter\":%d,\"offset\":%u}", target, shooter, (unsigned)hit.offset());
        lab_event(buf);
    }
    tie_queue_call(kFnLaserHit, 0, (Bit32u)target, hit.offset(), 0, hit_before, hit_done, tag);
}

// A copy whose owner reports it dying is killed here by the game's own damage (a collision's, called until its death
// is under way), so its explosion and the mission's count of it are this game's too.  The game lets a craft die only
// with its flight flag (CraftData +0x60) clear: a copy whose AI was held here can still have its hyperspace arrival's
// (6, cleared by its own AI when the arrival ends), so a flag other than a death's (3, 4) is cleared first.
bool kill_before(int tag) {
    if (g_net->ids.ident(tag) != g_net->killIdent[tag]) {
        return false;       // (another craft in its slot since: left be)
    }
    const Bit32u craft = tie_r32(obj_base(tag) + 0x54);
    if (craft >= 0x100000) {
        const Bit8u flag = mem_readb(craft + 0x60);
        if (flag != 0 && flag != 3 && flag != 4) {
            mem_writeb(craft + 0x60, 0);
        }
    }
    return true;
}
void kill_done(int tag, Bit32u eax) {
    (void)eax;
    const int obj = tag;
    if (g_net->ids.ident(obj) != g_net->killIdent[obj]) {
        return;
    }
    if (!is_craft(obj) || tie_r16(obj_base(obj) + 0x2C) != 0 || g_net->killing[obj] >= kKillCalls) {
        if (g_net->killing[obj] > 0) {
            g_net->kills++;
            wclog(2, "TIE: obj %d (type %u) killed here after %d calls: %s", obj, tie_r8(obj_base(obj) + 4), g_net->killing[obj],
                  !is_craft(obj) ? "gone" : tie_r16(obj_base(obj) + 0x2C) != 0 ? "dying" : "NOT dying");
        }
        g_net->killing[obj] = 0;
        return;
    }
    g_net->killing[obj]++;
    tie_queue_call(kFnDamage, (Bit32u)obj, 0xFFFF, 0xFFFF, 0, kill_before, kill_done, obj);
}
// The kill credited to our pilot when its shot began the death on the owner's machine (the open item of step 6: "a
// kill the shooter's machine did not apply is not scored there"): the game's own collide_updatekills(shooter, victim,
// 1), as its damage does for a kill of its own (the craft's kills, the player's kills by species, the congratulations,
// a friendly kill's message), before the copy is killed.
bool credit_before(int tag) {
    return g_net->ids.ident(tag) == g_net->killIdent[tag];
}
void credit_done(int tag, Bit32u eax) {
    (void)eax;
    g_net->credited++;
    wclog(1, "TIE: obj %d's kill credited to us (our shot began its death on its owner's machine)", tag);
}
void begin_kill(int obj, int killer) {
    if (mine(obj) || g_net->killing[obj] != 0 || !is_craft(obj) || tie_r16(obj_base(obj) + 0x2C) != 0) {
        return;
    }
    g_net->killing[obj] = 1;
    g_net->killIdent[obj] = g_net->ids.ident(obj);     // (the calls go to this craft alone: checked as each is made)
    if (killer >= 0 && killer == tie_player_object()) {
        tie_queue_call(kFnUpdateKills, (Bit32u)killer, (Bit32u)obj, 1, 0, credit_before, credit_done, obj);
    }
    tie_queue_call(kFnDamage, (Bit32u)obj, 0xFFFF, 0xFFFF, 0, kill_before, kill_done, obj);
}

void send_owners() {
    NetworkMessage msg;
    TieOwners *t = msg.mutable_tie_owners();
    for (int o = 0; o < kCraftSlots; o++) {
        if (!is_craft(o) || !g_net->ids.ident(o)) {
            continue;
        }
        t->add_owner((Bit32u)g_net->owner[o]);
        t->add_craft(g_net->ids.ident(o));      // (each craft by its identity: wcnet_tie_ident.h)
    }
    t->set_mission(tie_mission_name());
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
}

// A guest: the host's table, by the craft's identities.  A craft that becomes ours is released to our AI; one that
// leaves us is a puppet from the next report on (its AI held from the next frame).  A craft here that the host's table
// has gone without for a while (arrived only here, or gone there unseen here) is ours to fly: held for an owner who
// never reports it, it would fly on straight forever.
bool pilot_flies(int obj);
void take_owners(const TieOwners &t) {
    if (!tie_in_flight() || (t.has_mission() && t.mission() != tie_mission_name()) || t.craft_size() != t.owner_size()) {
        return;
    }
    if (t.craft_size() > 8 * kCraftSlots) {
        return;     // (the host names a craft a slot at most: a longer table is no game's)
    }
    const int own = tie_player_object();
    const double now = PIC_FullIndex();
    bool named[kCraftSlots] = { false };
    for (int i = 0; i < t.craft_size(); i++) {
        const int o = local(t.craft(i));
        if (o < 0) {
            continue;
        }
        named[o] = true;
        const int who = (int)t.owner(i);
        if (o == own || who == g_net->owner[o]) {
            continue;
        }
        if (who == g_net->self) {
            release_ai(o);
        }
        g_net->owner[o] = who;
    }
    for (int o = 0; o < kCraftSlots; o++) {
        if (named[o] || o == own || !g_net->ids.ident(o) || !is_craft(o) || g_net->owner[o] == g_net->self || pilot_flies(o) ||
            now - g_net->ids.arrivedAt(o) < kUnknownToHostMs) {
            continue;
        }
        g_net->owner[o] = g_net->self;
        release_ai(o);
        wclog(1, "TIE: obj %d (flight group %d) not in the host's game: flown here", o, g_net->ids.fg(o));
    }
}

// Is a craft in a pilot's view?  Within kViewCone of the nose: the pilot's craft's move vector (+0x3A, Q15) is its
// heading, a TIE craft does not slide.  `cone` the cosine to beat.
bool in_view(int pilotObj, int obj, double cone) {
    const Bit32u pb = obj_base(pilotObj), ob = obj_base(obj);
    const double fx = (Bit16s)tie_r16(pb + 0x3A), fy = (Bit16s)tie_r16(pb + 0x3C), fz = (Bit16s)tie_r16(pb + 0x3E);
    const double dx = (double)(Bit32s)tie_r32(ob + 6) - (double)(Bit32s)tie_r32(pb + 6);
    const double dy = (double)(Bit32s)tie_r32(ob + 0xA) - (double)(Bit32s)tie_r32(pb + 0xA);
    const double dz = (double)(Bit32s)tie_r32(ob + 0xE) - (double)(Bit32s)tie_r32(pb + 0xE);
    const double fl = sqrt(fx * fx + fy * fy + fz * fz), dl = sqrt(dx * dx + dy * dy + dz * dz);
    if (fl < 1 || dl < 1) {
        return dl < 1;
    }
    return (fx * dx + fy * dy + fz * dz) / (fl * dl) >= cone;
}

// The host's rule (the user, 2026-11-06): "host should own most craft except the ones both within range and on the
// guests viewport or specifically targeted by guest and not targeted by the host".  A guest gets a craft that is
// within the lasers' reach of it and in its view, or that it has targeted (within 4 km); a craft the host has targeted
// stays the host's.  To leave a guest a craft must be clearly out (1.25 times the reach, 60 degrees off the nose, or
// no longer its target), and a craft changes owner at most once a second.  Two guests wanting one craft: its target's
// first, then the nearer.
enum { kViewCone45 = 7071, kViewCone60 = 5000 };   // (cosines times 10,000)
bool guest_wants(int k, int o, bool keep) {
    const int po = pilot_object(k);
    const double d = distance(o, po);
    if (g_net->pilotTarget[k] == o && d < kTargetReach * (keep ? 1.25 : 1.0)) {
        return true;
    }
    return d < kReach * (keep ? 1.25 : 1.0) && in_view(po, o, (keep ? kViewCone60 : kViewCone45) / 10000.0);
}
void decide_owners(double now) {
    if (!g_net->host || now - g_net->decidedAt < kDecideEveryMs) {
        return;
    }
    g_net->decidedAt = now;
    int guests[kMaxSeats], n = 0;
    for (int k = 0; k < kMaxSeats; k++) {
        if (k != g_net->self && pilot_present(k, now) && is_craft(pilot_object(k))) {
            guests[n++] = k;
        }
    }
    const int hostObj = tie_player_object();
    const int hostTarget = tie_r16(tie::kPstate + 0x12);
    // (the craft a craft we fly is boarding: ours too, while it boards)
    bool boarded[kCraftSlots] = { false };
    for (int o = 0; o < kCraftSlots; o++) {
        const Bit32u craft = craft_of(o);
        if (is_craft(o) && g_net->owner[o] == g_net->self && craft >= 0x100000 && mem_readb(craft + kCdMode) == kModeBoard &&
            mem_readw(craft + kCdTarget) < kCraftSlots) {
            boarded[mem_readw(craft + kCdTarget)] = true;
        }
    }
    bool changed = false;
    for (int o = 0; o < kCraftSlots; o++) {
        bool someonesOwn = o == hostObj;
        for (int i = 0; i < n; i++) {
            someonesOwn = someonesOwn || pilot_object(guests[i]) == o;
        }
        if (someonesOwn || !is_craft(o) || tie_r16(obj_base(o) + 0x2C) != 0 || tie_r8(obj_base(o) + 4) >= 127) {
            // (a dying craft stays its owner's: its death is sent once)
            continue;
        }
        const int cur = g_net->owner[o];
        // a reload craft serving the guest who called it; else a craft that docks, drops off or is docked: ours at once
        const int serving = serving_seat(o, now);
        const bool hostOnly = serving < 0 && (docking_craft(o) || boarded[o]);
        int want = serving >= 0 ? serving : 0;
        if (serving < 0 && !hostOnly && o != hostTarget) {
            int bestScore = -1;
            double bestDist = 1e30;
            for (int i = 0; i < n; i++) {
                const int k = guests[i];
                if (!guest_wants(k, o, k == cur)) {
                    continue;
                }
                const int score = (g_net->pilotTarget[k] == o ? 2 : 0) + (k == cur ? 1 : 0);
                const double d = distance(o, pilot_object(k));
                if (score > bestScore || (score == bestScore && d < bestDist)) {
                    bestScore = score;
                    bestDist = d;
                    want = k;
                }
            }
        }
        bool curPresent = cur == 0;
        for (int i = 0; i < n; i++) {
            curPresent = curPresent || guests[i] == cur;
        }
        if (want != cur && (now - g_net->ownerAt[o] >= kOwnerHoldMs || !curPresent || serving >= 0 || hostOnly)) {
            g_net->owner[o] = want;
            g_net->ownerAt[o] = now;
            g_net->ownerChanges++;
            changed = true;
            if (want == g_net->self) {
                release_ai(o);
            }
            wclog(2, "TIE: obj %d to pilot %d (was pilot %d)", o, want + 1, cur + 1);
        }
    }
    if (changed || now - g_net->ownersSentAt >= kOwnersEveryMs) {
        g_net->ownersSentAt = now;
        send_owners();
    }
}

void fill_craft(TieCraft *c, int obj) {
    const Bit32u o = tie::kObjects + obj * tie::kObjectSize;
    c->set_obj(wire(obj));
    c->set_owner((Bit32u)g_net->self);
    c->set_type(tie_r8(o + 4));
    c->set_x((Bit32s)tie_r32(o + 6));
    c->set_y((Bit32s)tie_r32(o + 0xA));
    c->set_z((Bit32s)tie_r32(o + 0xE));
    c->set_heading(tie_r16(o + 0x1E));
    c->set_pitch(tie_r16(o + 0x20));
    c->set_roll(tie_r16(o + 0x22));
    c->set_speed((Bit16s)tie_r16(o + 0x26));
    c->set_mx((Bit16s)tie_r16(o + 0x3A));
    c->set_my((Bit16s)tie_r16(o + 0x3C));
    c->set_mz((Bit16s)tie_r16(o + 0x3E));
    char axes[18];
    for (int k = 0; k < 18; k++) {
        axes[k] = (char)tie_r8(o + 0x42 + k);
    }
    c->set_axes(std::string(axes, sizeof(axes)));
    if (tie_r16(o + 0x2C) != 0 || tie_r8(o + 4) >= 127) {
        c->set_dying(true);     // (its death timer running, or already its explosion)
        if (obj < kCraftSlots && g_net->killer[obj]) {
            c->set_killer(wire(g_net->killer[obj] - 1));
        }
    } else if (obj < kCraftSlots) {
        g_net->killer[obj] = 0;
    }
    const Bit32u craft = obj < kCraftSlots ? tie_r32(o + 0x54) : 0;
    if (craft >= 0x100000) {
        c->set_hull(mem_readw(craft + 0xA2));
        c->set_shield_front((Bit16s)mem_readw(craft + 0xCA));
        c->set_shield_rear((Bit16s)mem_readw(craft + 0xCC));
        c->set_systems(mem_readw(craft + 0xAE));
        if (mem_readb(craft + kCdBoardCount)) {
            c->set_boarded(mem_readb(craft + kCdBoardCount));    // (its owner's AI counts the boardings)
        }
        // Its warheads (CraftData +0x142: 16 weapon slots of 6 bytes, +0 the type, +2 the count, none for a laser): the
        // count of every slot in use, for a craft seen with any (from then on: an emptied launcher's 0 too)
        const Bit32u id = g_net->ids.ident(obj);
        bool any = false;
        for (int k = 0; k < 16 && !any; k++) {
            any = mem_readb(craft + 0x142 + 6 * (Bit32u)k) != 0 && mem_readb(craft + 0x142 + 6 * (Bit32u)k + 2) != 0;
        }
        if (any && id) {
            g_net->ammoIdent[obj] = id;
        }
        if (id && g_net->ammoIdent[obj] == id && !old_figures()) {
            for (int k = 0; k < 16; k++) {
                if (mem_readb(craft + 0x142 + 6 * (Bit32u)k) != 0) {
                    c->add_warheads(mem_readb(craft + 0x142 + 6 * (Bit32u)k + 2));
                }
            }
        }
    }
}

// WCNET_TIE_OLD_FIGURES=1: a copy's damage figures and warheads kept as before 2026-11-19 (the rigs' comparison): its
// owner's figures left out for 0.6 s after a hit of ours, no warheads in the reports.
bool old_figures() {
    static int on = -1;
    if (on < 0) {
        const char *env = getenv("WCNET_TIE_OLD_FIGURES");
        on = env && env[0] == '1' ? 1 : 0;
    }
    return on != 0;
}

// A hit of ours shown on another machine's craft, summed into our copy: the game's own sums (the struck side's shield
// first, then the hull), never its death or its systems here.
void apply_shown(int target, long dmg, int side, bool ion) {
    const Bit32u craft = tie_r32(obj_base(target) + 0x54);
    if (craft < 0x100000 || side < 0 || side > 1) {
        return;
    }
    const Bit32u shieldAt = craft + 0xCA + 2 * (Bit32u)side;
    const long shield = (Bit16s)mem_readw(shieldAt);
    if (shield > dmg) {
        mem_writew(shieldAt, (Bit16u)(Bit16s)(shield - dmg));
    } else {
        const long over = dmg - shield;
        mem_writew(shieldAt, 0);
        if (over > 0 && !ion) {                                     // (an ion bolt's overflow goes to systems: the owner's)
            const long hullMax = mem_readw(craft + 0xA6);
            long hull = (long)mem_readw(craft + 0xA2) + over;
            if (hullMax > 0 && hull >= hullMax) {
                hull = hullMax - 1;                                 // (its death is its owner's to say)
            }
            mem_writew(craft + 0xA2, (Bit16u)hull);
        }
    }
}
// A craft's figures just written from its owner's report: our hits on it the owner has not dealt with yet (its frames'
// hit_acks say how far it has; 2 s at most) summed over them again.  Until 2026-11-19 the owner's figures were left
// out for 0.6 s after any hit of ours instead: under fire from here (a hit every half second) the copy ran on this
// machine's sums alone for as long as the fire lasted, without the owner's recharging shields or anybody else's hits,
// and a machine that took the craft over went on from them (found in the demo's session, the same code: docs/tiedemo.md
// section 5, the sync test).
void reshow(int obj, int owner) {
    const Bit32u id = obj < kCraftSlots ? g_net->ids.ident(obj) : 0;
    if (!id || owner < 0 || owner >= kMaxSeats) {
        return;
    }
    const double now = PIC_FullIndex();
    const double keep = g_net->ackKnown[owner] && !old_figures() ? kShownMaxMs : kShownOldPeerMs;
    std::vector<Shown> &sh = g_net->shown;
    for (size_t i = 0; i < sh.size();) {
        if (sh[i].ident != id) {
            i++;
        } else if (old_figures()) {
            if (now - sh[i].at > keep) {
                sh.erase(sh.begin() + (long)i);
            } else {
                i++;
            }
        } else if ((sh[i].serial && sh[i].serial <= g_net->ackSeen[owner]) || now - sh[i].at > keep) {
            sh.erase(sh.begin() + (long)i);
        } else {
            apply_shown(obj, sh[i].dmg, sh[i].side, sh[i].ion);
            i++;
        }
    }
}

// A puppet into the game, just before the game moves its objects
// (move_moveobjects): whatever this machine's AI and dynamics did to it this
// frame is overwritten, and the game's own integration then carries it one
// frame along the owner's move vector at the owner's speed.  The place is
// written only from a report not yet written: between reports the game's own
// motion is the dead reckoning (a report every frame near, fewer far).
void write_puppet(Puppet &p) {
    const TieCraft &c = p.state;
    const int obj = (int)c.obj();
    const Bit32u o = tie::kObjects + obj * tie::kObjectSize;
    if (tie_r8(o + 4) == 0 || c.type() == 0 || tie_r8(o + 4) != c.type() || tie_r16(o + 0x2C) != 0) {
        return;             // (not there on this machine, gone on its owner's, another ship in the slot here, or its death under
                            // way here: nothing to move)
    }
    const Bit32u craft = obj < kCraftSlots ? tie_r32(o + 0x54) : 0;
    if (p.fresh) {
        // Where its owner has it less where it is here: written at once when small (a near craft, reported every frame),
        // else blended in, never faster than kCorrectSpeed, and for a craft our AI flies over kFarBlendS at least.
        const double ex = (double)c.x() - (double)(Bit32s)tie_r32(o + 6), ey = (double)c.y() - (double)(Bit32s)tie_r32(o + 0xA),
                     ez = (double)c.z() - (double)(Bit32s)tie_r32(o + 0xE);
        const double err = sqrt(ex * ex + ey * ey + ez * ez);
        double seconds = err / kCorrectSpeed;
        if (p.localAi) {
            // (over the time to its next report, as the last one came: 10 s and more for the far ones reported in turn,
            // a second for those within 10 km of a pilot, reported every few frames)
            const double interval = p.prevAt > 0 ? (p.at - p.prevAt) / 1000.0 : kFarBlendS;
            seconds = fmin(kFarBlendMaxS, fmax(kFarBlendMinS, interval));
            g_net->farReports++;
            g_net->farErrSum += err;
            g_net->farErrMax = fmax(g_net->farErrMax, err);
        } else if (err <= kExactError) {
            seconds = 0;
        }
        if (seconds <= 0) {
            tie_w32(o + 6, (Bit32u)c.x());
            tie_w32(o + 0xA, (Bit32u)c.y());
            tie_w32(o + 0xE, (Bit32u)c.z());
            p.blendTicks = 0;
        } else {
            p.ex = ex;
            p.ey = ey;
            p.ez = ez;
            p.blendTicks = seconds * kTicksPerSecond;
            if (!p.localAi) {
                g_net->nearBlends++;
            }
        }
        // its damage, its owner's, and over it our own hits its owner has not dealt with yet
        bool held = false;      // (the rigs' old way: nothing of its owner's while a hit of ours is under 0.6 s old)
        for (size_t i = 0; old_figures() && i < g_net->shown.size() && !held; i++) {
            held = g_net->shown[i].ident == g_net->ids.ident((int)c.obj()) && PIC_FullIndex() - g_net->shown[i].at <= kShownOldPeerMs;
        }
        if (craft >= 0x100000 && c.has_hull() && !held) {
            mem_writew(craft + 0xA2, (Bit16u)c.hull());
            mem_writew(craft + 0xCA, (Bit16u)(Bit16s)c.shield_front());
            mem_writew(craft + 0xCC, (Bit16u)(Bit16s)c.shield_rear());
            mem_writew(craft + 0xAE, (Bit16u)c.systems());
            reshow((int)c.obj(), p.owner);
        }
        // (its warheads, its owner's count: a shot made here from a report takes none off the copy's)
        for (int k = 0, i = 0; craft >= 0x100000 && k < 16 && i < c.warheads_size(); k++) {
            if (mem_readb(craft + 0x142 + 6 * (Bit32u)k) != 0) {
                mem_writeb(craft + 0x142 + 6 * (Bit32u)k + 2, (Bit8u)c.warheads(i++));
            }
        }
        if (craft >= 0x100000 && c.has_boarded()) {
            mem_writeb(craft + kCdBoardCount, (Bit8u)c.boarded());
        }
        p.fresh = false;
    }
    if (p.blendTicks > 0) {
        const double ticks = fmax(1.0, (double)tie_r16(tie::kFrameticks));
        const double f = fmin(1.0, ticks / p.blendTicks);
        tie_w32(o + 6, (Bit32u)(Bit32s)lround((double)(Bit32s)tie_r32(o + 6) + p.ex * f));
        tie_w32(o + 0xA, (Bit32u)(Bit32s)lround((double)(Bit32s)tie_r32(o + 0xA) + p.ey * f));
        tie_w32(o + 0xE, (Bit32u)(Bit32s)lround((double)(Bit32s)tie_r32(o + 0xE) + p.ez * f));
        p.ex *= 1 - f;
        p.ey *= 1 - f;
        p.ez *= 1 - f;
        p.blendTicks -= ticks;
    }
    if (p.localAi) {
        return;             // (our AI flies it: its attitude, speed and course are its own here)
    }
    tie_w16(o + 0x1E, (Bit16u)c.heading());
    tie_w16(o + 0x20, (Bit16u)c.pitch());
    tie_w16(o + 0x22, (Bit16u)c.roll());
    tie_w16(o + 0x26, (Bit16u)(Bit16s)c.speed());
    tie_w16(o + 0x3A, (Bit16u)(Bit16s)c.mx());
    tie_w16(o + 0x3C, (Bit16u)(Bit16s)c.my());
    tie_w16(o + 0x3E, (Bit16u)(Bit16s)c.mz());
    const std::string &axes = c.axes();
    for (size_t k = 0; k < axes.size() && k < 18; k++) {
        tie_w8(o + 0x42 + (Bit32u)k, (Bit8u)axes[k]);
    }
}

// A pilot's own craft (a human flies it: never this machine's AI, however far).
bool pilot_flies(int obj) {
    const double now = PIC_FullIndex();
    for (int k = 0; k < kMaxSeats; k++) {
        if (k != g_net->self && pilot_present(k, now) && g_net->pilotObj[k] == obj) {
            return true;
        }
    }
    return false;
}

// WCNET_TIE_FAR_AI=0: every craft another machine flies held here, as before (the rigs' comparison).
bool far_ai() {
    static int on = -1;
    if (on < 0) {
        const char *env = getenv("WCNET_TIE_FAR_AI");
        on = env && env[0] == '0' ? 0 : 1;
    }
    return on != 0;
}

// A hit of a bolt of ours on another machine's craft, shown here at once (the user: the laser's owner applies its
// damage, for precise aiming): the game's own sums (collide_damagecraft: the bolt's radius as the damage, a quarter on a
// freighter, a sixteenth on a starship or platform; the struck side's shield first, then the hull), but never its death
// or its systems here: its owner applies the hit for good (sent with our frame) and its reports bring its damage.
void show_hit(int target, int bolt, int side, Bit32u serial) {
    const Bit32u craft = tie_r32(obj_base(target) + 0x54);
    if (craft < 0x100000 || side < 0 || side > 1) {
        return;
    }
    long dmg = tie_r16(obj_base(bolt) + 0x2A);
    const int genus = tie_r8(obj_base(target) + 3), boltType = tie_r8(obj_base(bolt) + 4);
    if (genus == 4 || genus == 5) dmg >>= 4;
    if (genus == 3) dmg >>= 2;
    if (genus == 14) dmg = 0;
    if (dmg >= 0x7FFF) dmg = 32766;
    Shown h;
    h.serial = serial;
    h.ident = target < kCraftSlots ? g_net->ids.ident(target) : 0;
    h.dmg = dmg;
    h.side = side;
    h.ion = boltType == 141 || boltType == 142;
    h.at = PIC_FullIndex();
    apply_shown(target, h.dmg, h.side, h.ion);
    if (h.ident && g_net->shown.size() < 256) {
        g_net->shown.push_back(h);      // (kept over its owner's figures until they have it: reshow)
    }
    g_net->hitsShown++;
}

// This machine's AI kept off a puppet: the planner runs a craft only when
// its countdown (CraftData +0x2A, ai_update_rate_copy) has run out, so it is
// kept full.  The craft's own record is where its object points (+0x54, a
// linear address).
void hold_ai(int obj) {
    const Bit32u o = tie::kObjects + obj * tie::kObjectSize;
    const Bit32u craft = tie_r32(o + 0x54);
    if (obj < 32 && craft >= 0x100000) {
        mem_writew(craft + 0x2A, 0x7FFF);
    }
}

double wall_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)(tv.tv_sec % 100000) * 1000.0 + tv.tv_usec / 1000.0;
}

// The player flight group's craft as the game made them: the objects of
// that group in slot order are its craft 1, 2, ... (the mission's own
// setup makes them so on every machine).
void map_group() {
    if (g_net->playerFg == kPlayerFgNone || !g_net->fgObjects.empty()) {
        return;
    }
    for (int i = 0; i < 32; i++) {
        const Bit32u o = tie::kObjects + i * tie::kObjectSize;
        if (tie_r8(o + 4) != 0 && tie_r8(o + 0x35) == (Bit8u)g_net->playerFg) {
            g_net->fgObjects.push_back(i);
        }
    }
    if (g_net->fgObjects.empty()) {
        return;
    }
    std::string line;
    for (size_t k = 0; k < g_net->fgObjects.size(); k++) {
        char one[32];
        snprintf(one, sizeof(one), " #%d:obj%d", (int)k + 1, g_net->fgObjects[k]);
        line += one;
    }
    wclog(1, "TIE: the player flight group %d has %u craft (the host's #%d, ours obj %d):%s", g_net->playerFg,
          (unsigned)g_net->fgObjects.size(), g_net->hostCraft, tie_player_object(), line.c_str());
}

// A line now and then (WCNET_TIE_REPORT_MS, a second by default) of our craft and of the others' as this game has
// them, stamped with the wall clock, so two machines' lines line up by it.  Taken at the top of a flight frame: what
// the last frame drew (between a frame's dynamics and its move a puppet's attitude is this machine's own).
void report_frame(double now) {
    static double reportAt = 0;
    static int reportMs = -1;
    if (reportMs < 0) {
        const char *env = getenv("WCNET_TIE_REPORT_MS");
        reportMs = env && atoi(env) > 0 ? atoi(env) : 1000;
    }
    if (now - reportAt >= reportMs) {
        reportAt = now;
        std::string line;
        const int own = tie_player_object();
        // our target's damage as this machine has it (the shown hits and the owner's figures)
        const int tgt = tie_r16(tie::kPstate + 0x12);
        if (tgt < kCraftSlots && is_craft(tgt) && tie_r32(obj_base(tgt) + 0x54) >= 0x100000) {
            const Bit32u cr = tie_r32(obj_base(tgt) + 0x54);
            char one[120];
            snprintf(one, sizeof(one), " target obj %d (%s): hull %u of %u, shields %d %d;", tgt, mine(tgt) ? "ours" : "another's",
                     mem_readw(cr + 0xA2), mem_readw(cr + 0xA6), (Bit16s)mem_readw(cr + 0xCA), (Bit16s)mem_readw(cr + 0xCC));
            line += one;
        }
        for (int o = 0; o < 120; o++) {
            const Puppet &p = g_net->puppets[o];
            if (!p.used && o != own) {
                continue;
            }
            const Bit32u ob = tie::kObjects + o * tie::kObjectSize;
            char one[200];
            if (o == own) {
                snprintf(one, sizeof(one), " own obj %d: %d %d %d hpr %u %u %u speed %d;", o, (int)tie_r32(ob + 6), (int)tie_r32(ob + 0xA),
                         (int)tie_r32(ob + 0xE), tie_r16(ob + 0x1E), tie_r16(ob + 0x20), tie_r16(ob + 0x22), (Bit16s)tie_r16(ob + 0x26));
            } else if (o < kCraftSlots && g_net->owner[o] == g_net->self && !p.used) {
                continue;
            } else {
                snprintf(one, sizeof(one), " obj %d of pilot %d: here %d %d %d hpr %u %u %u speed %d type %u, reported %d %d %d %.0f ms ago;", o,
                         p.owner + 1, (int)tie_r32(ob + 6), (int)tie_r32(ob + 0xA), (int)tie_r32(ob + 0xE), tie_r16(ob + 0x1E), tie_r16(ob + 0x20),
                         tie_r16(ob + 0x22), (Bit16s)tie_r16(ob + 0x26), tie_r8(ob + 4), p.state.x(), p.state.y(), p.state.z(), now - p.at);
            }
            line += one;
        }
        // the craft this machine flies for the others, as its game has them (scripts/tfnet-join.py's truth for them)
        int owned[kMaxSeats] = { 0 };
        for (int o = 0; o < kCraftSlots; o++) {
            if (!is_craft(o)) {
                continue;
            }
            if (g_net->owner[o] >= 0 && g_net->owner[o] < kMaxSeats) {
                owned[g_net->owner[o]]++;
            }
            if (o == own || g_net->owner[o] != g_net->self) {
                continue;
            }
            const Bit32u ob = obj_base(o);
            char one[160];
            snprintf(one, sizeof(one), " mine obj %d: %d %d %d hpr %u %u %u speed %d type %u;", o, (int)tie_r32(ob + 6), (int)tie_r32(ob + 0xA),
                     (int)tie_r32(ob + 0xE), tie_r16(ob + 0x1E), tie_r16(ob + 0x20), tie_r16(ob + 0x22), (Bit16s)tie_r16(ob + 0x26), tie_r8(ob + 4));
            line += one;
        }
        std::string owners;
        for (int k = 0; k < g_net->seats && k < kMaxSeats; k++) {
            owners += (k ? "/" : "") + std::to_string(owned[k]);
        }
        char sums[480];
        snprintf(sums, sizeof(sums), " owners %s; sent %u craft (%u near, %u mid, %u far) in %u bytes, %u owner changes; guns: %u shots"
                 " sent, %u made, %u hits sent, %u applied, %u damage skipped, %u kills, %u credited; dockings %u/%u sent, %u made, %u not here;",
                 owners.c_str(),
                 g_net->sentCraft, g_net->sentNear, g_net->sentMid, g_net->sentFar, g_net->sentBytes, g_net->ownerChanges, g_net->shotsSent,
                 g_net->shotsMade, g_net->hitsSent, g_net->hitsApplied, g_net->damageSkipped, g_net->kills, g_net->credited,
                 g_net->docksSent, g_net->transfersSent, g_net->boardsMade, g_net->boardsLeft);
        g_net->sentCraft = g_net->sentNear = g_net->sentMid = g_net->sentFar = g_net->sentBytes = g_net->ownerChanges = 0;
        g_net->shotsSent = g_net->shotsMade = g_net->hitsSent = g_net->hitsApplied = g_net->damageSkipped = g_net->kills = g_net->credited = 0;
        char far[300];
        snprintf(far, sizeof(far), " far: %u flown by our AI (%u began, %u ended), %u of their shots here, %u reports pulled in (error mean %.0f, worst "
                 "%.0f), %u near ones blended; %u hits of ours shown here, %u others' shots passed through ours;", g_net->localAiNow,
                 g_net->localAiStarts, g_net->localAiEnds, g_net->localShots, g_net->farReports,
                 g_net->farReports ? g_net->farErrSum / g_net->farReports : 0.0, g_net->farErrMax, g_net->nearBlends, g_net->hitsShown,
                 g_net->phantoms);
        g_net->localAiStarts = g_net->localAiEnds = g_net->localShots = g_net->farReports = g_net->nearBlends = g_net->hitsShown = 0;
        g_net->phantoms = 0;
        g_net->farErrSum = g_net->farErrMax = 0;
        wclog(2, "TIE: wall %.0f frame %llu as pilot %d, %u peers;%s%s%s", wall_ms(), (unsigned long long)g_net->frame, g_net->self + 1,
              (unsigned)g_net->peers.size(), sums, far, line.c_str());
    }
}

}  // namespace

// A guest's launch click held (tie_session_click), given to the game once the host flies, as the notice said ("you
// take off together once the host is flying"; until 2026-11-07 it was dropped and the guest had to click again): the
// pointer put back where it was and the button pressed, let go 150 ms later; forgotten if the guest left that screen.
void launch_when_host_flies(double now) {
    if (g_net->heldReleaseAt >= 0 && now >= g_net->heldReleaseAt) {
        g_net->heldReleaseAt = -1;
        Mouse_ButtonReleased(0);
    }
    if (g_net->heldScene < 0 || g_net->host) {
        return;
    }
    if (tie_in_flight() || tie_scene() != g_net->heldScene) {
        g_net->heldScene = -1;
        return;
    }
    if (!g_net->pilots[0].flying) {
        return;
    }
    wclog(1, "TIE: the host flies: our held launch click (scene %d at %d,%d) given to the game", g_net->heldScene, g_net->heldX, g_net->heldY);
    tie_set_cursor(g_net->heldX, g_net->heldY);
    Mouse_ButtonPressed(0);
    g_net->heldReleaseAt = now + 150;
    g_net->heldScene = -1;
}

int tie_session_partner(int *target) {
    *target = 0xFFFF;
    if (!g_net || !tie_in_flight()) {
        return -1;
    }
    const int own = tie_player_object();
    const double now = PIC_FullIndex();
    int best = -1;
    double bestD = 1e30;
    for (int k = 0; k < kMaxSeats; k++) {
        if (k == g_net->self || !pilot_present(k, now)) continue;
        const int o = g_net->pilotObj[k];
        if (o < 0 || o >= kCraftSlots || !is_craft(o)) continue;
        const double d = own >= 0 ? distance(own, o) : 0;
        if (d < bestD) {
            bestD = d;
            best = o;
            *target = g_net->pilotTarget[k];
        }
    }
    return best;
}

void tie_session_tick() {
    const double now = PIC_FullIndex();
    if (g_noticeAt >= 0 && now - g_noticeAt > kNoticeMs && !tie_in_flight()) {
        g_noticeAt = -1;
        incoming_text = "";     // (a call to action standing is said again by call_to_action)
    }
    if (!tie_found()) {
        if (g_net) {
            tie_session_shutdown();
        }
        return;
    }
    if (!g_net) {
        if (!configured() || now < g_nextTryMs) {
            return;
        }
        g_nextTryMs = now + kRetryMs;
        start();
        return;
    }
    static double polledAt = -1e9;
    if (now - polledAt < kPollMs && now >= polledAt) {
        return;
    }
    polledAt = now;
    if (g_net->host && g_net->listener) {
        for (int n = 0; n < 4; n++) {
            Stream *s = g_net->listener->accept(false);
            if (!s) {
                break;
            }
            Peer *p = new Peer();
            p->conn.adopt(s);
            g_net->peers.push_back(p);
            wclog(1, "TIE: a guest at %s", s->describe().c_str());
        }
    }
    poll_peers();
    presence_tick(now);
    call_to_action(now);
    launch_when_host_flies(now);
    // the flight's end seen here too (the frame hook stops coming)
    const bool flying = tie_in_flight();
    if (g_net->wasFlying && !flying) {
        tie_session_flight_ended();
    }
    g_net->wasFlying = flying;
}

namespace {

// The room's end of a flight: a pilot down (its craft dying: killed, or ejected) or the host's flight over ends every
// pilot's, after a moment, as the game's own quit does: the debriefing, the mission failed (unless its goals were met),
// and from there the Combat Chamber to fly it again together.  Our own death too: no killed, captured or rescued here.
// Only with another pilot in the room.
bool others_flying() {
    const double now = PIC_FullIndex();
    for (int k = 0; k < kMaxSeats; k++) {
        if (k != g_net->self && pilot_present(k, now)) {
            return true;
        }
    }
    return false;
}
void room_end(int seat, const char *what) {
    if (!tie_in_flight() || g_net->endAt > 0 || !others_flying()) {
        return;
    }
    g_net->endAt = PIC_FullIndex() + kRoomEndMs;
    const std::string who = seat == g_net->self ? std::string("You") : pilot_name(seat);
    wclog(1, "TIE: %s%s: the flight ends for everybody", who.c_str(), seat == g_net->self && !strcmp(what, " is down") ? " are down" : what);
    notice(who + (seat == g_net->self && !strcmp(what, " is down") ? " are down" : what) + ": the flight ends for everybody, mission failed");
}
void room_end_frame() {
    const int own = tie_player_object();
    const Bit32u m = tie_linear(kMission);
    // (our own death: killed, captured or rescued becomes the mission's end at once, for the debriefing; our craft by
    // then perhaps its explosion already)
    const bool down = mem_readb(m + kMissionStatus) < 3 || (own >= 0 && own < kCraftSlots && is_craft(own) && tie_r16(obj_base(own) + 0x2C) != 0);
    if (down && others_flying()) {
        if (mem_readb(m + kMissionStatus) < 3) {
            wclog(1, "TIE: our status %u (0 killed, 1 captured, 2 rescued) made 3, the mission's end, for the room", mem_readb(m + kMissionStatus));
            mem_writeb(m + kMissionStatus, 3);
        }
        room_end(g_net->self, " is down");
    }
    if (g_net->endAt > 0 && PIC_FullIndex() >= g_net->endAt) {
        g_net->endAt = 0;
        mem_writeb(m + kMissionStatus, 3);
        mem_writeb(m + kMissionEnd, 1);
        wclog(1, "TIE: the flight ended for the room (the mission's end flag set, its status 3)");
    }
}

}  // namespace

void tie_session_start_group() {
    if (!g_net || g_net->self < 0 || !tie_in_flight() || tie_in_call()) {
        return;
    }
    const Bit32u ret = mem_readd(SegPhys(ss) + reg_esp);
    if (ret < tie_linear(kDropOffFrom) || ret >= tie_linear(kDropOffTo)) {
        return;             // (a group's own arrival, the mission's triggers: every machine's)
    }
    scan_idents();
    const int dropper = tie_r16(kAi), fg = tie_r16(kFgCnt), number = (int)(reg_eax & 0xFFFF), anchor = tie_r8(kLeaderFlag);
    if (dropper >= kCraftSlots || fg >= 48) {
        return;
    }
    if (!mine(dropper)) {
        // (a carrier another machine flies, flown here by our AI far off: its own machine's word makes the craft here)
        tie_skip_call(1);
        wclog(2, "TIE: obj %d's drop-off of craft %d of flight group %d left to its owner's machine", dropper, number, fg);
        return;
    }
    const Bit32u by = g_net->ids.ident(dropper);
    if (!by) {
        return;             // (no identity: a hyperspace arrival's scene; the game's own, here alone)
    }
    const Bit32u id = TieIdents::drop(by, fg, number);
    TieNet::PendingDrop pd = { fg, id };
    g_net->pendingDrops.push_back(pd);
    TieEvent e;
    e.set_kind(5);
    e.set_obj(by);
    e.set_fg((Bit32u)fg);
    e.set_craft((Bit32u)number);
    e.set_anchor(anchor < kCraftSlots ? wire(anchor) : TieIdents::kNone);
    e.set_ident(id);
    g_net->eventsOut.push_back(e);
    g_net->dropsSent++;
    wclog(1, "TIE: obj %d (ours) drops off craft %d of flight group %d, placed by obj %d: sent", dropper, number, fg, anchor);
}

// paiman_boardmaneuver's entry (the AI's context: ai's first word the boarder, craftptr its record): a craft of ours
// aligning at its dock point is looked at again at the next frame (docked: sent then), its transfer is sent now (it is
// made in this call); a copy another machine flies is kept from both here (its owner's word makes them).
void tie_session_board() {
    if (!g_net || g_net->self < 0 || !tie_in_flight() || tie_in_call()) {
        return;
    }
    const int b = tie_r16(kAi);
    const Bit32u craft = tie_r32(kCraftPtr);
    if (b >= kCraftSlots || craft < 0x100000 || craft != craft_of(b) || b == tie_player_object()) {
        return;
    }
    const int step = mem_readb(craft + kCdModeSub);
    const bool transfer = step == 2 && mem_readd(craft + kCdTimer) == 0;
    if (step != 1 && !transfer) {
        return;             // (on its way, its delay running, backing off: its own business here)
    }
    scan_idents();
    if (!mine(b)) {
        tie_skip_call(0);   // (not docked yet: its owner's dock and transfer come over)
        return;
    }
    const Bit32u by = g_net->ids.ident(b);
    if (!by) {
        return;             // (no identity: the game's own, here alone)
    }
    if (transfer) {
        send_board(7, b);
    } else {
        g_net->dockWatch[b] = by;
    }
}

// Test aid (!tieammo=<n>): our own craft's warhead slots (those holding any) set to n each, as if fired (a called
// reload craft's rearming then measured).  Returns the slots set.
int tie_session_set_ammo(int n) {
    const int own = tie_player_object();
    const Bit32u craft = own >= 0 && own < kCraftSlots ? tie_r32(tie::kObjects + (Bit32u)own * tie::kObjectSize + 0x54) : 0;
    int set = 0;
    for (int k = 0; craft >= 0x100000 && k < 16; k++) {
        const Bit32u slot = craft + 0x142 + 6 * (Bit32u)k;
        if (mem_readb(slot + 2)) {
            mem_writeb(slot + 2, (Bit8u)n);
            set++;
        }
    }
    return set;
}

std::string tie_session_craft_list() {
    std::string out;
    const double kUnitsPerKm = 40960.0;
    for (int o = 0; o < kCraftSlots; o++) {
        const Bit32u b = obj_base(o);
        const Bit8u type = tie_r8(b + 4);
        if (!type) {
            continue;
        }
        const Bit32u id = g_net ? g_net->ids.ident(o) : 0;
        char one[224], name[16] = "-";
        if (id) {
            if (TieIdents::dropped(id)) {
                snprintf(name, sizeof(name), "drop%05X", (unsigned)(id & 0xFFFFFF));
            } else {
                snprintf(name, sizeof(name), "%d.%d", (int)((id >> 8) & 0xFF), TieIdents::arrival(id));
            }
        }
        // (a boarding: its step and target; docked or towed, captured; boarded; and its owner, the host's word)
        char dock[128] = "";
        const Bit32u craft = tie_r32(b + 0x54);
        if (craft >= 0x100000 && type < 127) {
            int n = 0;
            if (mem_readb(craft + kCdMode) == kModeBoard) {
                n += snprintf(dock + n, sizeof(dock) - (size_t)n, " board%d>%d", mem_readb(craft + kCdModeSub), (int)mem_readw(craft + kCdTarget));
            }
            if (mem_readb(craft + kCdDockFlags)) {
                n += snprintf(dock + n, sizeof(dock) - (size_t)n, " dock%02X", mem_readb(craft + kCdDockFlags));
            }
            if (mem_readw(craft + 0x3E) != 0xFFFF) {
                n += snprintf(dock + n, sizeof(dock) - (size_t)n, " tows%d", (int)mem_readw(craft + 0x3E));
            }
            if (mem_readb(craft + kCdBoardCount)) {
                n += snprintf(dock + n, sizeof(dock) - (size_t)n, " boarded%d", mem_readb(craft + kCdBoardCount));
            }
            {
                // (its hull's damage of its most, its shields, its warheads left: CraftData +0x142's 16 slots of 6
                // bytes, +2 the count; our own craft's always, another's when it has any)
                int ammo = 0;
                for (int k = 0; k < 16; k++) {
                    ammo += mem_readb(craft + 0x142 + 6 * (Bit32u)k + 2);
                }
                n += snprintf(dock + n, sizeof(dock) - (size_t)n, " hull%u/%u sh%d", (unsigned)mem_readw(craft + 0xA2), (unsigned)mem_readw(craft + 0xA6),
                              (int)(Bit16s)mem_readw(craft + 0xCA) + (int)(Bit16s)mem_readw(craft + 0xCC));
                if (ammo || o == tie_player_object()) {
                    n += snprintf(dock + n, sizeof(dock) - (size_t)n, " ammo%d", ammo);
                }
            }
            if (g_net) {
                snprintf(dock + n, sizeof(dock) - (size_t)n, " p%d", g_net->owner[o] + 1);
            }
        }
        snprintf(one, sizeof(one), " [%d id%s fg%u t%u (%.2f %.2f %.2f)%s%s]", o, name, tie_r8(b + 0x35), type, (Bit32s)tie_r32(b + 6) / kUnitsPerKm, (Bit32s)tie_r32(b + 0xA) / kUnitsPerKm,
                 (Bit32s)tie_r32(b + 0xE) / kUnitsPerKm, tie_r16(b + 0x2C) != 0 || type >= 127 || tie_r8(b + 2) != 0 ? " dying" : "", dock);
        out += one;
    }
    // the static objects (mines, probes, satellites: _staticobjects at 0xEA6D4, 64 of 18 bytes; +3 the species, 0 free;
    // +4.. the place / 256; +0x0D the flight group): what a minelayer's drop-off makes
    std::string statics;
    for (int i = 0; i < 64; i++) {
        const Bit32u b = 0xEA6D4 + (Bit32u)i * 18;
        if (!tie_r8(b + 3)) {
            continue;
        }
        char one[96];
        snprintf(one, sizeof(one), " [S%d fg%u sp%u (%.2f %.2f %.2f)]", i, tie_r8(b + 0x0D), tie_r8(b + 3), (Bit16s)tie_r16(b + 4) * 256 / kUnitsPerKm,
                 (Bit16s)tie_r16(b + 6) * 256 / kUnitsPerKm, (Bit16s)tie_r16(b + 8) * 256 / kUnitsPerKm);
        statics += one;
    }
    // the flight groups' counts the goals read, where any is not 0 (FGStatus +8: hyperspaced, hangar, captured,
    // inspected, boarded, docked)
    std::string counts;
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    for (int i = 0; i < numFg && i < 48; i++) {
        const Bit32u st = kFgStatus + (Bit32u)i * kFgStatusSize + 8;
        const int h = tie_r8(st + 3), g = tie_r8(st + 4), c = tie_r8(st + 7), in = tie_r8(st + 9), bo = tie_r8(st + 11), d = tie_r8(st + 13);
        if (h || g || c || in || bo || d) {
            char one[64];
            snprintf(one, sizeof(one), " fg%d:h%d/g%d/c%d/i%d/b%d/d%d", i, h, g, c, in, bo, d);
            counts += one;
        }
    }
    return out + (statics.empty() ? "" : " statics:" + statics) + (counts.empty() ? "" : " counts:" + counts);
}

void tie_session_frame() {
    if (!g_net || g_net->self < 0 || !tie_in_flight()) {
        return;
    }
    scan_idents();      // (before the messages: the craft that arrived since named)
    poll_peers();       // (what came in since the last frame: written before this frame's move)
    room_end_frame();
    map_group();
    report_frame(PIC_FullIndex());
    const int own = tie_player_object();
    if (own < 0 || own >= 120) {
        return;
    }
    const double now = PIC_FullIndex();
    decide_owners(now);
    g_net->owner[own] = g_net->self;
    NetworkMessage msg;
    TieFrame *f = msg.mutable_tie_frame();
    f->set_player((Bit32u)g_net->self);
    f->set_frame(++g_net->frame);
    f->set_ticks(tie_r16(tie::kFrameticks));
    f->set_flying(true);
    f->set_mission(tie_mission_name());
    f->set_own(wire(own));
    f->set_target(wire(tie_r16(tie::kPstate + 0x12)));
    {
        // how far we have dealt with each seat's hits (to the last seat with any; one count at least: we send them)
        int last = 0;
        for (int k = 0; k < kMaxSeats; k++) {
            // (hits queued for the game's call that never came back, the calls given up: counted dealt with)
            if (g_net->ackPending[k] > 0 && now - g_net->ackPendingAt[k] > kAckStuckMs) {
                g_net->ackPending[k] = 0;
                g_net->ackDone[k] = g_net->ackLatest[k];
            }
            if (g_net->ackDone[k]) {
                last = k;
            }
        }
        for (int k = 0; k <= last; k++) {
            f->add_hit_acks(g_net->ackDone[k]);
        }
        // (our shown hits on craft gone since: forgotten)
        std::vector<Shown> &sh = g_net->shown;
        sh.erase(std::remove_if(sh.begin(), sh.end(), [now](const Shown &h) { return now - h.at > 2 * kShownMaxMs; }), sh.end());
    }
    fill_craft(f->add_craft(), own);
    g_net->sentCraft++;
    // The craft we fly for the others, each as often as its distance from the nearest other pilot asks: near every
    // frame, within 10 km every kMidEvery frames, the far ones one at a time every kFarEvery frames in turn.
    int others[kMaxSeats], n = 0;
    for (int k = 0; k < kMaxSeats; k++) {
        if (k != g_net->self && pilot_present(k, now) && is_craft(pilot_object(k))) {
            others[n++] = k;
        }
    }
    bool far = false;
    char sentAs[kCraftSlots + 1];       // (the walkthrough recorder's: each slot's report this frame, N/M/F, P our pilot)
    memset(sentAs, '.', kCraftSlots);
    sentAs[kCraftSlots] = 0;
    sentAs[own < kCraftSlots ? own : 0] = own < kCraftSlots ? 'P' : sentAs[0];
    if (n > 0) {
        int farPick = -1;
        if (g_net->frame % kFarEvery == 0) {
            // the next far craft of ours after the last one sent
            for (int step = 1; step <= kCraftSlots && farPick < 0; step++) {
                const int o = (g_net->farCursor + step) % kCraftSlots;
                if (o == own || g_net->owner[o] != g_net->self || !is_craft(o)) {
                    continue;
                }
                double d = 1e30;
                for (int i = 0; i < n; i++) {
                    d = fmin(d, distance(o, pilot_object(others[i])));
                }
                if (d >= kMidReach) {
                    farPick = o;
                }
            }
            if (farPick >= 0) {
                g_net->farCursor = farPick;
            }
        }
        for (int o = 0; o < kCraftSlots; o++) {
            if (o == own || g_net->owner[o] != g_net->self || !is_craft(o)) {
                continue;
            }
            double d = 1e30;
            for (int i = 0; i < n; i++) {
                d = fmin(d, distance(o, pilot_object(others[i])));
            }
            if (d < kReach) {
                g_net->sentNear++;
                sentAs[o] = 'N';
            } else if (d < kMidReach && (g_net->frame + o) % kMidEvery == 0) {
                g_net->sentMid++;
                sentAs[o] = 'M';
            } else if (o == farPick) {
                g_net->sentFar++;
                sentAs[o] = 'F';
                far = true;
            } else {
                continue;
            }
            fill_craft(f->add_craft(), o);
            g_net->sentCraft++;
        }
    }
    for (size_t i = 0; i < g_net->shotsOut.size(); i++) {
        *f->add_shots() = g_net->shotsOut[i];
    }
    for (size_t i = 0; i < g_net->hitsOut.size(); i++) {
        *f->add_hits() = g_net->hitsOut[i];
    }
    watch_events();
    for (size_t i = 0; i < g_net->eventsOut.size(); i++) {
        *f->add_events() = g_net->eventsOut[i];
    }
    g_net->shotsSent += (unsigned)g_net->shotsOut.size();
    g_net->hitsSent += (unsigned)g_net->hitsOut.size();
    const bool hits = !g_net->hitsOut.empty() || !g_net->eventsOut.empty();
    g_net->shotsOut.clear();
    g_net->hitsOut.clear();
    g_net->eventsOut.clear();
    // (a reliable copy once a second, whenever a far craft is in it, its next report many seconds away, and whenever a
    // hit is: a hit lost would be damage never done)
    const bool reliable = far || hits || now - g_net->lastReliableAt >= kReliableEveryMs;
    if (reliable) {
        g_net->lastReliableAt = now;
    }
    const unsigned bytes = (unsigned)msg.ByteSizeLong();
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        if (!p->hello || !p->conn.is_open()) {
            continue;
        }
        g_net->sentBytes += bytes;
        if (reliable) {
            p->conn.send(msg);
        } else {
            p->conn.send_best_effort(msg);
        }
    }
    // This machine's AI kept off every craft another flies near our pilot (before the planner runs this frame); a far
    // one is our AI's to fly (its place pulled to its owner's), hysteresis between kLocalAiIn and kLocalAiOut.
    g_net->localAiNow = 0;
    for (int o = 0; o < kCraftSlots; o++) {
        Puppet &p = g_net->puppets[o];
        if (o == own || mine(o) || !is_craft(o)) {
            p.localAi = false;
            continue;
        }
        if (pilot_flies(o)) {
            p.localAi = false;      // (another pilot's own craft: its reports alone move it)
            hold_ai(o);
            continue;
        }
        const bool was = p.localAi;
        const double d = distance(o, own);
        p.localAi = far_ai() && (was ? d >= kLocalAiIn : d >= kLocalAiOut);
        if (p.localAi) {
            g_net->localAiNow++;
            if (!was) {
                const Bit32u craft = tie_r32(obj_base(o) + 0x54);
                if (craft >= 0x100000) {
                    mem_writew(craft + 0x2A, 0);      // (it plans at once)
                }
                g_net->localAiStarts++;
            }
        } else {
            if (was) {
                g_net->localAiEnds++;
            }
            hold_ai(o);
        }
    }
    if (wclab_on) {
        // (the walkthrough recorder: who flies each slot, what was reported of it, which our AI flies; '-' no craft)
        char owners[kCraftSlots + 1], ai[kCraftSlots + 1];
        for (int o = 0; o < kCraftSlots; o++) {
            const bool craft = is_craft(o);
            owners[o] = craft ? (char)('0' + (g_net->owner[o] >= 0 && g_net->owner[o] < 10 ? g_net->owner[o] : 9)) : '-';
            ai[o] = craft && o != own && !mine(o) && g_net->puppets[o].localAi ? 'A' : '.';
        }
        owners[kCraftSlots] = ai[kCraftSlots] = 0;
        char buf[240];
        snprintf(buf, sizeof(buf), "{\"t\":\"tienet\",\"self\":%d,\"frame\":%u,\"own\":\"%s\",\"sent\":\"%s\",\"ai\":\"%s\",\"bytes\":%u}",
                 g_net->self, (unsigned)g_net->frame, owners, sentAs, ai, bytes);
        lab_event(buf);
    }
}

void tie_session_before_move() {
    if (!g_net || g_net->self < 0 || !tie_in_flight()) {
        return;
    }
    const int own = tie_player_object();
    for (int o = 0; o < 120; o++) {
        Puppet &p = g_net->puppets[o];
        if (p.used && p.owner != g_net->self && o != own && (o >= kCraftSlots || owner_of(o) == p.owner)) {
            write_puppet(p);
        }
    }
}

// laser_createprojectile(eax shooter, edx hardpoint, ebx type).  A shot of a craft we fly, near another pilot, goes
// with our next frame; a craft another machine flies does not shoot here (its owner's shots are made from reports).
void tie_session_shot() {
    if (!g_net || g_net->self < 0 || !tie_in_flight() || tie_in_call()) {
        return;
    }
    const int shooter = (int)(reg_eax & 0xFFFF);
    if (shooter >= kCraftSlots) {
        return;
    }
    if (!mine(shooter)) {
        if (g_net->puppets[shooter].localAi) {
            g_net->localShots++;    // (a far craft our AI flies: its shot made here for show; it damages nothing here)
            return;
        }
        tie_skip_call(0xFFFF);      // (no slot: its callers expect that)
        return;
    }
    static unsigned logged = 0;
    if (logged < 12 && shooter == tie_player_object()) {
        logged++;
        wclog(2, "TIE: our shot from obj %d: hardpoint %u, projectile type %u", shooter, (unsigned)(reg_edx & 0xFFFF), (unsigned)(reg_ebx & 0xFFFF));
    }
    scan_idents();
    if (g_net->shotsOut.size() < 32 && wire(shooter) != TieIdents::kNone && someone_near(shooter, kShotReach)) {
        if (wclab_on) {
            char buf[120];
            snprintf(buf, sizeof(buf), "{\"t\":\"tieshot-out\",\"obj\":%d,\"hp\":%u}", shooter, (unsigned)(reg_edx & 0xFFFF));
            lab_event(buf);
        }
        TieShot shot;
        shot.set_obj(wire(shooter));
        shot.set_hardpoint(reg_edx & 0xFFFF);
        shot.set_type(reg_ebx & 0xFFFF);
        g_net->shotsOut.push_back(shot);
    }
}

// collide_laserhitcraft(eax bolt, edx target, ebx offset).  A hit by a bolt of a craft we fly on a craft another machine
// flies is that machine's to apply: sent with our next frame (the flash still shows here; the damage is skipped at
// collide_damagecraft).  A bolt of another machine's craft on a craft we fly passes (its machine says if it hit).
void tie_session_laser_hit() {
    if (!g_net || g_net->self < 0 || !tie_in_flight() || tie_in_call()) {
        return;
    }
    const int bolt = (int)(reg_eax & 0xFFFF), target = (int)(reg_edx & 0xFFFF);
    if (bolt < 32 || bolt >= 120 || !is_craft(target)) {
        return;
    }
    const Bit32u b = obj_base(bolt);
    const int shooter = tie_r16(b + 0x30);
    if (!mine(shooter) && mine(target)) {
        // (a shot made here from another machine's report, on a craft we fly: whether it hit is its shooter's machine's
        // to say, and its word (take_hit) brings the hit and its flash.  Here it passes: no flash on our craft for a hit
        // that never was, the user: "blast animations on my ship ... they didn't originate from anywhere")
        g_net->phantoms++;
        tie_skip_call(0);
        return;
    }
    if (!mine(shooter) || mine(target) || g_net->hitsOut.size() >= 32) {
        return;
    }
    scan_idents();
    if (wire(target) == TieIdents::kNone || wire(shooter) == TieIdents::kNone) {
        return;     // (a craft not named yet, or the shot a mine's: its hit is nobody's to send)
    }
    TieHit h;
    h.set_target(wire(target));
    h.set_offset(reg_ebx & 0xFFFF);
    h.set_bolt_type(tie_r8(b + 4));
    h.set_bolt_genus(tie_r8(b + 3));
    h.set_bolt_radius(tie_r16(b + 0x2A));
    h.set_shooter(wire(shooter));
    h.set_x((Bit32s)tie_r32(kLaserX));
    h.set_y((Bit32s)tie_r32(kLaserY));
    h.set_z((Bit32s)tie_r32(kLaserZ));
    h.set_ox((Bit32s)tie_r32(kLaserXOld));
    h.set_oy((Bit32s)tie_r32(kLaserYOld));
    h.set_oz((Bit32s)tie_r32(kLaserZOld));
    h.set_cx((Bit32s)tie_r32(kCollideXOff));
    h.set_cy((Bit32s)tie_r32(kCollideYOff));
    h.set_cz((Bit32s)tie_r32(kCollideZOff));
    h.set_serial(++g_net->hitSerial);
    g_net->lastHitBolt = bolt;      // (its damage call comes next: shown on our copy under this serial)
    g_net->lastHitTarget = target;
    g_net->hitsOut.push_back(h);
    if (wclab_on) {
        char buf[160];
        snprintf(buf, sizeof(buf), "{\"t\":\"tiehit-out\",\"target\":%d,\"shooter\":%d,\"offset\":%u}", target, shooter, (unsigned)(reg_ebx & 0xFFFF));
        lab_event(buf);
    }
}

// collide_damagecraft(eax target, edx component, ebx attacker, ecx side).  This game damages only the craft it flies,
// and from a bolt only one whose shooter it flies (a shot made from another machine's report hits nothing here: its
// shooter's machine decides).  Our own calls (a hit taken in, a kill) go through.
void tie_session_damage() {
    if (g_net && tie_in_flight() && (int)(reg_eax & 0xFFFF) == tie_player_object() && tie_controls_godly()) {
        g_net->damageSkipped++;
        tie_skip_call(0);   // (the rigs' !tiegod=1: our craft takes no damage, ours or another machine's hit)
        return;
    }
    if (!g_net || g_net->self < 0 || !tie_in_flight() || tie_in_call()) {
        return;
    }
    const int target = (int)(reg_eax & 0xFFFF), attacker = (int)(reg_ebx & 0xFFFF);
    bool skip = target < kCraftSlots && !mine(target);
    if (skip && attacker >= 32 && attacker < 120 && mine(tie_r16(obj_base(attacker) + 0x30)) && attacker == g_net->lastHitBolt &&
        target == g_net->lastHitTarget) {
        // (a hit just sent to the craft's owner: shown here meanwhile; one not sent is not shown either.  A starship's
        // or platform's part has its own sums, starship_damagecomponent's: left to its owner)
        const int genus = tie_r8(obj_base(target) + 3);
        if ((reg_edx & 0xFFFF) == 0xFFFF || (genus != 4 && genus != 5)) {
            show_hit(target, attacker, (int)(reg_ecx & 0xFFFF), g_net->hitSerial);
        }
        g_net->lastHitBolt = g_net->lastHitTarget = -1;
    }
    if (!skip && attacker >= 32 && attacker < 120) {
        skip = !mine(tie_r16(obj_base(attacker) + 0x30));
    }
    if (skip) {
        g_net->damageSkipped++;
        tie_skip_call(0);
    }
}

// Step 13: a guest's launch of a room's mission (a Combat Chamber mission, or the room's last one again: Fly Mission
// Again) waits for the host, held where the program asks for the mission's file (the call made again until it may go
// on): into the briefing until the host is at its briefing or flying, into the flight until the host flies.  The host
// decides the mission; the guest then flies it (tie_session_mission_path).  Not when no host is known, nor for a tour
// battle the guest launches (its own), nor after Esc (flown alone).
bool tie_session_mission_wait() {
    if (!g_net || g_net->host || g_net->self < 0) {
        return false;
    }
    const Pilot &h = g_net->pilots[0];
    const std::string ours = tie_mission_name();
    const bool room = !ours.empty() && (ours[0] == 'h' || ours[0] == 'H' || ours == g_net->roomMission);
    if (g_net->waitCancelled || !h.known || !room) {
        g_net->waiting = false;
        return false;
    }
    // (only a flight's start waits: the Combat Chamber asks for the file as its screen opens, the briefing as it loads,
    // and the guest may look at them; its launch buttons wait at the click, tie_session_click)
    const int scene = tie_scene();
    const bool intoFlight = (scene >= 2 && scene <= 4) || (scene >= 190 && scene <= 192);
    if (h.flying || !intoFlight) {
        if (g_net->waiting) {
            g_net->waiting = false;
            wclog(1, "TIE: the host is in: our launch goes on");
        }
        return false;
    }
    const double now = PIC_FullIndex();
    if (!g_net->waiting) {
        g_net->waiting = true;
        g_net->waitSaidAt = -1e9;
        wclog(1, "TIE: our launch waits for the host (our scene %d, the host's %d, flying %d)", scene, h.scene, (int)h.flying);
    }
    if (now - g_net->waitSaidAt >= 3000) {
        g_net->waitSaidAt = now;
        show("Waiting for " + pilot_name(0) + " to launch (Esc: fly alone)");
    }
    return true;
}

// Step 13: a guest's click on a launch while the host is not flying is not given to the game (the user: "it might be
// simpler if the host did it and guest had to wait or didn't have the option like retro vega until the host is in"):
// the briefing's and the debriefing officer's bar, its launch button (map.c's map_rect: 225..257 x 172..194: Enter
// Mission, Fly Mission Again); the briefing room's door to the mission (brief.c: 190..248 x 118..138); the debriefing
// room's Fly Again (debrief.c: 0..70, the room's left).  Its release goes with it.
bool tie_session_click(int button, bool pressed) {
    static bool taken[3];
    if (button < 0 || button > 2) {
        return false;
    }
    if (!pressed) {
        const bool was = taken[button];
        taken[button] = false;
        return was;
    }
    if (!g_net || g_net->host || g_net->self < 0) {
        return false;
    }
    const Pilot &h = g_net->pilots[0];
    int x = 0, y = 0;
    if (!h.known || h.flying || !tie_cursor(&x, &y)) {
        return false;
    }
    const int scene = tie_scene();
    const bool bar = scene == 133 || (scene >= 181 && scene <= 183) || scene == 191 || scene == 192;
    const bool launch = (bar && x >= 225 && x <= 257 && y >= 172 && y <= 194) || (scene == 180 && x >= 190 && x <= 248 && y >= 118 && y <= 138) ||
                        (scene == 190 && x <= 70);
    if (!launch) {
        return false;
    }
    taken[button] = true;
    if (button == 0) {
        g_net->heldScene = scene;       // (given to the game when the host flies: launch_when_host_flies)
        g_net->heldX = x;
        g_net->heldY = y;
    }
    wclog(1, "TIE: our launch click (scene %d at %d,%d) waits: the host is not flying", scene, x, y);
    show("Waiting for " + pilot_name(0) + " to launch");
    return true;
}

bool tie_session_key(int kbdKey, bool pressed) {
    if (!g_net || !g_net->waiting || kbdKey != KBD_esc) {
        return false;
    }
    if (pressed) {
        g_net->waiting = false;
        g_net->waitCancelled = true;
        wclog(1, "TIE: Esc while waiting: our launch goes on alone");
        notice("Flying alone: your own mission");
    }
    return true;
}

void tie_session_set_mission(const char *name) {
    std::string m;
    for (const char *c = name ? name : ""; *c; c++) {
        m += (char)tolower((unsigned char)*c);
    }
    g_pickRead = true;
    if (!m.empty() && !mission_file_name(m)) {
        wclog(0, "TIE: '%s' is no mission file's name: none picked", m.c_str());
        m.clear();
    }
    if (m != g_pick) {
        wclog(1, "TIE: the room's mission: %s", m.empty() ? "none (the Combat Chamber's own)" : m.c_str());
    }
    g_pick = m;
}

// The game about to name the file of the mission it launches (the briefing's map loads it, then the flight), from the
// front end's mission_name.  A launch from the Combat Chamber flies, for a guest, the host's mission when the host is
// at its briefing or flying; otherwise the room's pick, if any.  A battle launched from the tour is the pilot's tour's:
// never changed.  Only the 14 bytes of mission_name are written; the game makes the file's name from them next.
// (step 14, below) the Combat Chamber's T/F missions and the challenge each is flown from
const char *const kChallenge[4][2] = { { "hf1w", "hg1w" }, { "hf2w", "hi2w" }, { "hf3m", "hg3m" }, { "hf4m", "hg4m" } };
std::string challenge_source(const std::string &m);   // (step 14, below)

void tie_session_mission_path() {
    if (!g_net || (!g_net->host && g_net->self < 0)) {
        return;
    }
    const std::string ours = tie_mission_name();
    const bool combat = ours.size() >= 2 && (ours[0] == 'h' || ours[0] == 'H');
    const std::string &pick = picked_mission();
    std::string want;
    bool hostsOwn = false;
    const Pilot *h = g_net->host ? NULL : &g_net->pilots[0];
    if (h) {
        const bool briefing = (h->scene >= 133 && h->scene <= 137) || (h->scene >= 179 && h->scene <= 183);
        if (h->known && (h->flying || briefing) && combat && mission_file_name(h->mission)) {
            want = h->mission;
            hostsOwn = true;
        }
    }
    if (want.empty() && combat && !pick.empty()) {
        want = pick;
    }
    std::string flies = want.empty() ? ours : want;
    // (step 14: in a room the Combat Chamber's T/F row is the Z-95 challenge, flown from its source: in the chamber the
    // row decides; a guest flying the host's mission takes the host's word; the same launch's later calls keep it)
    const int scene = tie_scene();
    if (hostsOwn) {
        g_net->challenge = h->challenge;
        g_net->challengeFile = h->challenge ? flies : std::string();
    } else {
        // (a T/F mission's file, the room's pick or ours, is the challenge at any of a launch's calls; with none such,
        // in the chamber its own selection says: the pilot record's craft row, +0x66, 0 the T/F's, and the row's
        // mission, +0x67 on, the file's name perhaps already ours from the chamber's first call)
        std::string source = challenge_source(flies);
        const bool chamber = scene == 130 || scene == 131;
        if (source.empty() && chamber && want.empty()) {
            const int row = tie_r8(kPilotRecord + 0x66), course = tie_r8(kPilotRecord + 0x67);
            if (row == 0 && course < 4) {
                source = kChallenge[course][1];
            }
            wclog(2, "TIE: the Combat Chamber's row %d, mission %d", row, course);
        }
        if (!source.empty()) {
            want = flies = source;
            if (!g_net->challenge || g_net->challengeFile != source) {
                notice("The Z-95 challenge: " + mission_words(source) + " flown in Z-95 Headhunters against the Empire's craft");
            }
            g_net->challenge = true;
            g_net->challengeFile = source;
        } else if (chamber || flies != g_net->challengeFile) {
            g_net->challenge = false;
            g_net->challengeFile.clear();
        }
    }
    wclog(2, "TIE: the mission's file: ours %s, flown %s (scene %d)%s", ours.c_str(), flies.c_str(), scene, g_net->challenge ? ", the Z-95 challenge" : "");
    if (h && h->known && h->flying && !h->mission.empty() && flies != h->mission) {
        notice("You launch " + mission_words(flies) + "; " + pilot_name(0) + " flies " + mission_words(h->mission) + ": not together");
    }
    if (!want.empty()) {
        g_net->roomMission = want;
    }
    if (want.empty() || want == ours) {
        return;
    }
    for (size_t i = 0; i < 14; i++) {
        tie_w8(tie::kMissionName + (Bit32u)i, i < want.size() ? (Bit8u)want[i] : 0);
    }
    if (hostsOwn) {
        notice("Flying " + pilot_name(0) + "'s mission, " + mission_words(want) + (g_net->challenge ? ", the Z-95 challenge" : "") +
               " (you had picked " + mission_words(ours) + ")");
    } else if (!g_net->challenge) {
        notice("Flying the room's mission, " + mission_words(want) + " (the Combat Chamber had " + mission_words(ours) + ")");
    }
}

// Step 9, the user's pairings: a mission flown alone (one craft in the player's flight group) gives the other pilots a
// craft that fits: by the mission's craft type, the guests' (0: the same craft, the seats' craft of the player's group).
// The user, 2026-11-06: "T/A -> T/A x 2 / T/D -> T/D + T/A / T/I -> T/F + T/F unless there's a timing aspect where T/F is
// too slow... / Gunboat -> Gunboat + Standard Imperial Shuttle / T/F -> T/F + T/F / Missile boat -> missile boat +
// gunboat (or missile boat + standard imperial shuttle depending on difficulty) / T/B -> T/B + T/F", then for the missile
// boat "we need to do missile boat + shuttle because otherwise the gunboat could do some ion cannon shenanigans"; a third pilot
// flies the same as the second ("The third should be same as the guest in all cases").
// The user, 2026-11-07: "When we aren't adding ships the types should remain as is": the mission's own craft keep their type
// (the T/I stays a T/I, its partner a T/F beside it); a group with craft for every pilot flies as it is.
// ... except where the user chose another craft for the pilots: the player's group retyped, a craft of it for each pilot
// (the mission's own type checked, so the Z-95 challenge, which flies HG3M's and HG4M's files in Z-95s, is left alone).
// The user, 2026-11-07:
//   two T/Fs for a T/I: "for the harkov minefield it would be best to replace the 1 T/I with 2 T/F more fitting in some
//   ways can you examine other solo t/i missions and see if they are beatable with 2 t/f": B5M1 (Harkov's minefield:
//   its goals inspections and the frigate's arrival, the mines a danger, not a goal) and HI1W (customs inspections:
//   nothing leaves, no mines, its B-wings late and a bonus); not HI3M (every one of ten mines to destroy, which a T/F,
//   half a T/I's hull and guns, would face with half the margin: as T/I + T/F the T/I can do it);
//   two Imperial shuttles for a gunboat: "go through solo gunboat missions where there's just one and see if any are
//   beatable (including bonus and secondary objectives) with a pair of imperial shuttles (i.e. they don't require
//   disabling something or potentially faster gunboats)": B10M2 (the Red Claw defended: nothing to disable or capture,
//   its attackers come to the pilots); not B10M1 (the transport Ibutho to capture, the Choora to disable: ion cannons),
//   HG1W (the transport Weet to capture), HG3M (B-wings' 10,000 shields, which a shuttle could not pin down in 400 s,
//   and A-wings at 270: the gunboat's ions are its answer) (docs, step 9's gunboat missions);
//   2026-11-08, the Combat Chamber's gunboat row half in shuttles: "Can we replace a half of the gunboat combat chamber
//   mission with shuttle... so we can try it right away--pick ones that have no objectives involving disabling craft":
//   HG3M (alone; its fighters to destroy) and HG4M (two gunboats; the Rugle transports escorted, half the Rebels
//   destroyed, the corvette Dodger and the shuttle Leap a bonus), both pilots in shuttles; not HG1W (the transport Weet
//   to capture) nor HG2W (the Filcher and the Riirdo to disable).
// WCNET_TIE_SOLO_AS=<mission>:<type>,... (or "none") replaces the table (the rigs' comparisons).
struct SoloAs {
    const char *mission;
    int from, to;
};
const SoloAs kSoloAs[] = {
    { "b5m1iw", 6, 5 }, { "hi1w", 6, 5 }, { "b10m2gw", 16, 17 }, { "hg3m", 16, 17 }, { "hg4m", 16, 17 },
};

int solo_flown_as(const std::string &mission, int type) {
    std::string m;
    for (size_t i = 0; i < mission.size(); i++) m += (char)tolower((unsigned char)mission[i]);
    const char *env = getenv("WCNET_TIE_SOLO_AS");
    if (env) {
        const std::string list = std::string(",") + env;
        const size_t at = list.find("," + m + ":");
        return at == std::string::npos ? 0 : atoi(list.c_str() + at + 2 + m.size());
    }
    for (size_t k = 0; k < sizeof(kSoloAs) / sizeof(kSoloAs[0]); k++) {
        if (m == kSoloAs[k].mission && type == kSoloAs[k].from) return kSoloAs[k].to;
    }
    return 0;
}

int paired_type(int type) {
    switch (type) {
    case 6: return 5;       // T/I + T/F (the mission's T/I as it is)
    case 7: return 5;       // T/B + T/F: one flies the torpedo work, the other point defense
    case 9: return 8;       // T/D + T/A
    case 12: return 17;     // missile boat + the standard Imperial shuttle (the user: "otherwise the gunboat could do some ion
                            // cannon shenanigans and the designers probably didn't think of that")
    case 16: return 17;     // gunboat + the standard Imperial shuttle (the gunboat's cockpit, made over: wcnet_tie_cockpit.cpp)
    default: return 0;      // T/F, T/A: the same craft
    }
}

// At fediskio_loadspecies's entry (the mission read, its craft not yet loaded), on every machine alike: a mission
// flown alone gets its pairing.  A pair of two crafts: the player's group copied as a second one at the end, in the
// guests' craft, one for each seat after the host's, starting and flying 0.4 km to the side; a guest flies its own
// craft of it.
// Step 14, the Z-95 challenge (the user, 2026-11-07: "replace all tie fighter missions in the combat trainer with the
// gunboat missions that don't need ion cannons or the tie interceptor missions if they do, and the ship you fly is the
// z95 headhunter but do a substitution of imperial equivalents of each rebel craft etc... These are meant to be
// challenge missions since the z-95 is hopelessly underpowered but there will be two of them").  In a room the
// Combat Chamber's T/F row flies these: the gunboat's missions where no goal needs its ion cannons (a primary goal
// to disable, capture or board), else the T/I's (HG2W's primary goals are to disable two craft: HI2W).
std::string challenge_source(const std::string &m) {
    std::string l;
    for (size_t i = 0; i < m.size(); i++) l += (char)tolower((unsigned char)m[i]);
    for (int k = 0; k < 4; k++) {
        if (l == kChallenge[k][0]) return kChallenge[k][1];
    }
    return std::string();
}

// The other side's craft for each craft of the mission (the mission files' types): the Rebels' as the Empire's and
// the Empire's as the Rebels', fighter for fighter by role, capital ship for capital ship; 0: the same (pirates',
// containers, transports, platforms, mines).  The player's group flies Z-95s.
int mirror_type(int t) {
    switch (t) {
    case 1: return 6;       // X-wing: T/I
    case 2: return 7;       // Y-wing: T/B
    case 3: return 6;       // A-wing: T/I
    case 4: return 16;      // B-wing: gunboat
    case 13: return 6;      // T-wing: T/I
    case 14: return 5;      // Z-95: T/F
    case 15: return 5;      // R-41: T/F
    case 5: return 14;      // T/F: Z-95
    case 6: return 3;       // T/I: A-wing
    case 7: return 2;       // T/B: Y-wing
    case 8: return 1;       // T/A: X-wing
    case 9: return 4;       // T/D: B-wing
    case 12: return 4;      // missile boat: B-wing
    case 16: return 4;      // gunboat: B-wing
    case 40: case 41: return 45;    // Corellian corvette, modified: Carrack cruiser
    case 42: case 43: return 46;    // Nebulon-B frigates: strike cruiser
    case 49: return 53;     // Calamari cruiser: Imperial Star Destroyer
    case 50: return 52;     // light Calamari cruiser: Victory Star Destroyer
    case 45: return 40;     // Carrack cruiser: Corellian corvette
    case 46: return 42;     // strike cruiser: Nebulon-B frigate
    case 52: return 50;     // Victory Star Destroyer: light Calamari cruiser
    case 51: case 53: return 49;    // Interdictor, Imperial Star Destroyer: Calamari cruiser
    default: return 0;
    }
}

// The challenge's lines (the user, 2026-11-07: "just replace them with those other side lines.... where it talks about
// the weak z-95 or others where they talk about rebel scum. lots of lines can sub in... find extant lines"): each
// radio message of the four missions that speaks for the Empire's side is replaced by a line of another mission, from
// the player's own files, that fits the mirrored sides: the player's side speaks of Imperial craft as the enemy (the
// battles against Zaarin's and Harkov's traitors, the Rebels' own lines in B10M1 and B12M6), the enemy of the Z-95s.
// A foe's line in the missions' own enemy lines' color (its first character '1': green), a friend's without one (the
// command's red), as each mission's own lines are.  Only
// where the lines come from is here; their words are read from the mission files at the launch.
struct ChallengeLine {
    const char *mission;    // the challenge's source mission
    int index;              // its radio message
    const char *from;       // the mission whose line it gets (MISSION\<from>.TIE)
    int fromIndex;
    bool foe;
};
const ChallengeLine kChallengeLines[] = {
    // HG1W, Mu 1: the transport that bolts and the fighters with it arrive
    { "hg1w", 13, "b10m1gw", 2, false },    // (for the rebel scum bolting: the Rebels' own Imperial scum)
    { "hg1w", 14, "ha2w", 7, true },        // (for the ion cannons, a Z-95 has none: the enemy's answer, the taunt of those
                                            // who fly Z-95s; its 16 all used, the user: "Ya swap a line for it")
    // HI2W, Gamma 2
    { "hi2w", 0, "b1m2fm", 1, false },      // (for engaging Rebel fighters: Beta and Gamma engaging the enemy)
    { "hi2w", 1, "b13m5aw", 3, false },     // (for T/I Gamma and the escaping transport: no traitor escapes)
    { "hi2w", 2, "ha2w", 7, true },         // (for T/I Eta's no prisoners, 10 s in: the enemy's first word of the Z-95s, the
                                            // taunt; its 16 all used)
    { "hi2w", 3, "b2m5fw", 4, false },      // (for the Rebels taking the bait: hostile ships in the system)
    { "hi2w", 4, "b11m6mw", 1, false },     // (for the X-wings, T/Is now: more enemy forces)
    { "hi2w", 5, "b9m1dw", 1, false },      // (for the Y-wings' torpedoes, T/Bs now: the TIE Bombers first)
    { "hi2w", 15, "b4m1fm", 4, true },      // (for the A-wings, T/Is now: the enemy launching Interceptors)
    // HG3M, Tau
    { "hg3m", 0, "ha2w", 7, true },         // (for surrender or die: the enemy on those who fly Z-95s)
    { "hg3m", 1, "hm4m", 6, true },         // (for one of our Y-wings: the enemy on you and your wingman)
    // HG4M, Tau
    { "hg4m", 0, "b12m3gm", 0, false },     // (for the Imperial Gunboats thanked: Mu leading Tau in)
    { "hg4m", 2, "b12m6mm", 5, false },     // (for Rebel war craft in the area: the Rebels' own alert of an Imperial)
};

// A mission file's radio message (its 64 bytes of text), from the player's files; empty if not read.
std::string mission_line(const std::string &file, int index) {
    std::string dos = "MISSION\\";
    for (size_t i = 0; i < file.size(); i++) dos += (char)toupper((unsigned char)file[i]);
    std::vector<Bit8u> d;
    if (!tie_game_file(dos + ".TIE", d) || d.size() < 2 + 456) {
        return std::string();
    }
    const size_t base = (Bit16s)(d[0] | d[1] << 8) <= 0 ? 2 : 0;      // (the version word, -1, first)
    const int numFg = (Bit16s)(d[base] | d[base + 1] << 8), numMsg = (Bit16s)(d[base + 2] | d[base + 3] << 8);
    if (numFg < 0 || index < 0 || index >= numMsg) {
        return std::string();
    }
    const size_t at = base + 456 + (size_t)numFg * 292 + (size_t)index * 90;
    std::string t;
    for (size_t k = 0; k < 64 && at + k < d.size() && d[at + k]; k++) t += (char)d[at + k];
    return t;
}

// A line as the challenge says it: its own speaker's color off, the foe's on (the missions' enemy lines' '1').
std::string challenge_text(const ChallengeLine &c) {
    std::string t = mission_line(c.from, c.fromIndex);
    while (!t.empty() && t[0] >= '1' && t[0] <= '3') t.erase(0, 1);
    while (!t.empty() && t[t.size() - 1] == ' ') t.erase(t.size() - 1);
    if (!t.empty() && c.foe) {
        t = "1" + t;
    }
    if (t.size() > 63) {
        t.resize(63);
    }
    return t;
}

// Each line the table has for the mission, written over its own; `from` (where each of its 16 is from, its own to
// begin with) is told.
void challenge_lines(const std::string &m, std::vector<TieVoiceLine> &from) {
    const int numMsg = (Bit16s)tie_r16(tie::kMissionHeader + 2);
    int put = 0, missing = 0;
    for (size_t i = 0; i < sizeof(kChallengeLines) / sizeof(kChallengeLines[0]); i++) {
        const ChallengeLine &c = kChallengeLines[i];
        if (m != c.mission || c.index >= numMsg || c.index >= 16) {
            continue;
        }
        const std::string t = challenge_text(c);
        if (t.empty()) {
            missing++;
            continue;
        }
        const Bit32u at = kRadioMsg + (Bit32u)c.index * 90;
        for (Bit32u k = 0; k < 64; k++) {
            tie_w8(at + k, k < t.size() ? (Bit8u)t[k] : 0);
        }
        from[c.index].mission = c.from;
        from[c.index].index = c.fromIndex;
        wclog(2, "TIE: the Z-95 challenge's line %d of %s: %s's %d, \"%s\"", c.index, m.c_str(), c.from, c.fromIndex,
              t.c_str() + (t[0] >= '1' && t[0] <= '3' ? 1 : 0));
        put++;
    }
    if (put || missing) {
        wclog(1, "TIE: the Z-95 challenge's lines: %d of %s's replaced by other missions'%s", put, m.c_str(), missing ? " (some not read)" : "");
    }
}

// The line the challenge's Imperials say of the Z-95s (the user: "ideally we use the line 'They're flying z-95
// headhunters they're brave' or something from one of the other missions"; 2026-11-07, its voice: "Especially the z95
// line"): HA2W's taunt of those who fly Z-95s, its words and its voice (no line of the game's says they are brave), a
// radio message of the mission's own, 25 s in, where the mission has a free one (16 at most) and does not say it
// already (HG3M's first does); in a mission with none free, nothing (the user, 2026-11-09: "I don't like the arbitrary
// message about z-95 being brave. Only want in game audio for that kind of thing. That area should be reserved for
// messaging": the emulator's line over the picture had said it).  Again when the mission is read again (HG4M's after
// its jump in: the bank, loaded before it, has its voice in that slot still).
const ChallengeLine kBrave = { "", 0, "ha2w", 7, true };
void challenge_line(const std::string &m, std::vector<TieVoiceLine> &from, bool again) {
    const int n = (Bit16s)tie_r16(tie::kMissionHeader + 2);
    for (size_t i = 0; i < sizeof(kChallengeLines) / sizeof(kChallengeLines[0]); i++) {
        const ChallengeLine &c = kChallengeLines[i];
        if (m == c.mission && !strcmp(c.from, kBrave.from) && c.fromIndex == kBrave.fromIndex) {
            return;
        }
    }
    const std::string t = n >= 0 && n < 16 ? challenge_text(kBrave) : std::string();
    if (t.empty()) {
        if (!again) {
            wclog(1, "TIE: the Z-95 challenge's taunt left out of %s: its 16 radio messages are all used", m.c_str());
        }
        return;
    }
    const Bit32u at = kRadioMsg + (Bit32u)n * 90;
    for (Bit32u k = 0; k < 90; k++) {
        tie_w8(at + k, k < t.size() ? (Bit8u)t[k] : 0);
    }
    // (both triggers "always" (condition 0), and: at the first poll; its delay five polls, 1,180 ticks each: 25 s, past
    // the opening's own lines and new craft alerts, which a line fired with them is lost under: HG3M's at 10 s was)
    tie_w8(at + 88, 5);
    tie_w16(tie::kMissionHeader + 2, (Bit16u)(n + 1));
    from[n].mission = kBrave.from;
    from[n].index = kBrave.fromIndex;
}

// The challenge's voices: each line that has text in the voice of the mission it is from, the bank made from the CD's
// (wcnet_tie_voice.cpp); the game's own test of a slot (its first byte), all 16.
void challenge_voices(const std::string &m, const std::vector<TieVoiceLine> &from) {
    std::vector<TieVoiceLine> lines;
    for (int i = 0; i < 16; i++) {
        if (tie_r8(kRadioMsg + (Bit32u)i * 90)) {
            lines.push_back(from[i]);
        }
    }
    tie_voice_make(m, lines);
}

// The flight's radio voices: the game's bank is the Combat Chamber's row and its mission, from the pilot record at each
// launch (the voices of the messages in order).  In a room a picked mission flies its own (a chamber mission's file
// "h<letter><n>": the letter's index in "FIBAGDM", n - 1); the challenge its own bank, made of the CD's
// (challenge_voices): G and Z (4, 'Z' - '1'), VOICE\GMZ\GMZ.LFD, the name wcnet_tie_voice.cpp answers for; not made
// (no CD), none (7, past the letters, names no bank); a battle's are the tour's, as they are.
void room_voices() {
    std::string m = tie_mission_name();
    for (size_t i = 0; i < m.size(); i++) m[i] = (char)tolower((unsigned char)m[i]);
    if (g_net->challenge) {
        const bool made = tie_voice_made();
        tie_w8(kVoiceA, made ? 4 : 7);
        tie_w8(kVoiceB, (Bit8u)('Z' - '1'));
        wclog(2, "TIE: the Z-95 challenge flies %s", made ? "in its own voices (GMZ)" : "without the radio's voices");
        return;
    }
    static const char kLetters[] = "fibagdm";
    const char *l = m.size() >= 4 && m[0] == 'h' ? strchr(kLetters, m[1]) : NULL;
    if (l && *l && m[2] >= '1' && m[2] <= '9' && !isdigit((unsigned char)m[3])) {
        tie_w8(kVoiceA, (Bit8u)(l - kLetters));
        tie_w8(kVoiceB, (Bit8u)(m[2] - '1'));
    }
}

// The challenge into the mission just read: each flight group's craft mirrored, the player's Z-95s (its spec the
// player's: the Z-95's cockpit comes of it, wcnet_tie_cockpit.cpp), each new craft marked to be loaded.
void make_challenge(bool again) {
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader), pfg = tie_r8(tie::kPstate + 0x0A);
    int changed = 0;
    for (int i = 0; i < numFg && i < 48; i++) {
        const Bit32u fg = tie::kFlightGroups + (Bit32u)i * tie::kFlightGroupSize;
        const int t = tie_r8(fg + 0x32), to = i == pfg ? kZ95 : mirror_type(t);
        if (!to || to == t) {
            continue;
        }
        tie_w8(fg + 0x32, (Bit8u)to);
        const int species = tie_r8(kSpeciesConvertImage + (Bit32u)to);
        const Bit32u sp = kSpeciesTableImage + (Bit32u)species * 0x16;
        tie_w8(sp + 1, tie_r8(sp + 1) | 0x10);
        if (i == pfg) {
            tie_w8(tie::kPstate + 0x0E, tie_r8(sp + 0x13));
        }
        changed++;
    }
    std::string m;
    for (size_t i = 0; i < g_net->challengeFile.size(); i++) m += (char)tolower((unsigned char)g_net->challengeFile[i]);
    std::vector<TieVoiceLine> from(16);
    for (int i = 0; i < 16; i++) {
        from[i].mission = m;
        from[i].index = i;
    }
    challenge_lines(m, from);       // (again too: a mission read again has its own lines again)
    challenge_line(m, from, again);
    challenge_voices(m, from);
    wclog(1, "TIE: the Z-95 challenge%s: %d of %d flight groups' craft mirrored, ours Z-95s", again ? " (again: the mission read again)" : "",
          changed, numFg);
}

// (Made again at create_createmission when it is gone: a mission that begins with a hyperspace jump is read from its
// file a second time after the jump, its craft not loaded again.)
void make_pairing(bool again) {
    const Bit32u pstate = tie::kPstate;
    const int pfg = tie_r8(pstate + 0x0A), numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    if (pfg >= numFg || pfg >= 48) {
        return;
    }
    const Bit32u fg = tie::kFlightGroups + (Bit32u)pfg * tie::kFlightGroupSize;
    const int type = tie_r8(fg + 0x32), count = tie_r8(fg + 0x33);
    const int as = solo_flown_as(tie_mission_name(), type);
    if (as) {
        tie_fly_group_as(pfg, as);  // (the seats then give each pilot a craft of the group)
        g_net->pairedType = as;
        if (!again) {
            notice(as == 5 ? "Flown by two: T/Fs for the mission's T/I" : as == 17 ? "Flown by two: Imperial shuttles for the mission's gunboat"
                           : "Flown by two: the pair's own craft for the mission's");
        }
        wclog(1, "TIE: flown by two%s: the mission's craft type %d as %d, one for each pilot", again ? " (again: the mission read again)" : "", type, as);
        return;
    }
    if (count != 1) {
        return;             // (wingmen of its own: each pilot takes one, the seats' way)
    }
    const int second = paired_type(type);
    if (!second || numFg >= 48) {
        return;
    }
    g_net->pairedType = second;
    const Bit32u to = tie::kFlightGroups + (Bit32u)numFg * tie::kFlightGroupSize;
    for (Bit32u k = 0; k < tie::kFlightGroupSize; k++) {
        tie_w8(to + k, tie_r8(fg + k));
    }
    tie_w8(to + 0x32, (Bit8u)second);
    tie_w8(to + 0x33, (Bit8u)(g_net->seats - 1));
    tie_w8(to + 0x40, 0);                           // (no waves)
    tie_w8(to + 0x42, 0);
    for (int w = 0; w < 12; w++) {                  // (the start points and the route, 0.4 km to the side: 160 a km)
        if (tie_r16(to + 0x102 + 2 * w)) {
            tie_w16(to + 0xA8 + 2 * w, (Bit16u)((Bit16s)tie_r16(to + 0xA8 + 2 * w) + kPairOffset));
        }
    }
    tie_w16(tie::kMissionHeader, (Bit16u)(numFg + 1));
    tie_w16(kFgStatus + (Bit32u)numFg * kFgStatusSize + 6, 0x8000);    // (create_loadmission's own: its place by waypoint)
    g_net->pairedFg = numFg;
    g_net->hostFg = pfg;
    if (!g_net->host) {
        tie_w8(fg + 0x42, 0);
        tie_w8(to + 0x42, (Bit8u)g_net->self);      // (the self'th guest flies its self'th craft)
        tie_w8(pstate + 0x0A, (Bit8u)numFg);        // (the player's group now: its spec becomes the player's below)
    }
    tie_fly_group_as(numFg, second);                // (its craft marked to be loaded)
    wclog(1, "TIE: flown by two%s: the mission's craft type %d, the guests' %d in flight group %d (%d craft)%s", again ? " (again: the mission read again)" : "",
          type, second, numFg, g_net->seats - 1, g_net->host ? "" : ", ours");
    if (!again) {
        notice(g_net->host ? "Flown by two: the guests fly beside you in the craft that pairs with yours"
                           : "Flown by two: you fly beside the host in the craft that pairs with the mission's");
    }
}

void tie_session_before_species() {
    if (!g_net || (!g_net->host && g_net->self < 0) || g_net->seats < 2) {
        return;
    }
    g_net->pairedFg = -1;
    g_net->pairedType = 0;
    if (g_net->challenge) {
        make_challenge(false);      // (before the pairing: the Z-95s pair with themselves)
    }
    room_voices();                  // (before create_createmission loads them)
    make_pairing(false);
}

// The pairing chosen at the species' loading, there still (or made again).
void keep_pairing() {
    if (!g_net->pairedType) {
        return;
    }
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    if (g_net->pairedFg >= 0) {
        const Bit32u to = tie::kFlightGroups + (Bit32u)g_net->pairedFg * tie::kFlightGroupSize;
        if (numFg == g_net->pairedFg + 1 && tie_r8(to + 0x32) == g_net->pairedType) {
            return;
        }
    } else {
        const int pfg = tie_r8(tie::kPstate + 0x0A);
        if (pfg < numFg && tie_r8(tie::kFlightGroups + (Bit32u)pfg * tie::kFlightGroupSize + 0x32) == g_net->pairedType) {
            return;     // (the T/I's group still T/Fs)
        }
    }
    make_pairing(true);
}

void tie_session_mission_create() {
    if (!g_net) {
        return;
    }
    g_net->fgObjects.clear();
    g_net->playerFg = kPlayerFgNone;
    g_net->clear_flight();
    g_net->endAt = 0;
    g_net->waiting = false;
    g_net->waitCancelled = false;       // (Esc flew this one alone; the next launch waits again)
    if (g_net->challenge && tie_r8(tie::kFlightGroups + (Bit32u)tie_r8(tie::kPstate + 0x0A) * tie::kFlightGroupSize + 0x32) != kZ95) {
        make_challenge(true);           // (the mission read again after a jump: its craft as they were)
    }
    keep_pairing();
    if (g_net->pairedFg >= 0) {
        // (a pairing: the guests have their own flight group, made at the species' loading; the host's stays as it is)
        g_net->playerFg = g_net->host ? tie_r8(tie::kPstate + 0x0A) : g_net->pairedFg;
        g_net->hostCraft = 1;
        wclog(1, "TIE: mission set up, paired: the host's flight group %d, the guests' %d (ours %d)", g_net->hostFg, g_net->pairedFg,
              tie_r8(tie::kPstate + 0x0A));
        return;
    }
    const int numFg = (Bit16s)tie_r16(tie::kMissionHeader);
    for (int i = 0; i < numFg && i < 48; i++) {
        const Bit32u fg = tie::kFlightGroups + i * tie::kFlightGroupSize;
        const int playerCraft = tie_r8(fg + 0x42);
        if (playerCraft == 0) {
            continue;
        }
        g_net->playerFg = i;
        g_net->hostCraft = playerCraft;
        int count = tie_r8(fg + 0x33);
        if (count < g_net->seats) {
            tie_w8(fg + 0x33, (Bit8u)g_net->seats);
        }
        if (!g_net->host && g_net->self > 0) {
            // ours is the self'th craft that is not the host's
            int mine = 0, seen = 0;
            for (int k = 1; k <= (count < g_net->seats ? g_net->seats : count); k++) {
                if (k == playerCraft) {
                    continue;
                }
                if (++seen == g_net->self) {
                    mine = k;
                    break;
                }
            }
            if (mine) {
                tie_w8(fg + 0x42, (Bit8u)mine);
            }
            wclog(1, "TIE: mission set up: the player flight group is %d of %d, %d craft (%d before), the host flies #%d, we fly #%d", i, numFg,
                  tie_r8(fg + 0x33), count, playerCraft, mine);
        } else {
            wclog(1, "TIE: mission set up: the player flight group is %d of %d, %d craft (%d before), we fly #%d as the host", i, numFg,
                  tie_r8(fg + 0x33), count, playerCraft);
        }
        break;
    }
}

void tie_session_flight_ended() {
    if (!g_net) {
        return;
    }
    wclog(1, "TIE: the flight is over here");
    NetworkMessage msg;
    TieFrame *f = msg.mutable_tie_frame();
    f->set_player((Bit32u)g_net->self);
    f->set_frame(++g_net->frame);
    f->set_flying(false);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
    g_net->fgObjects.clear();
    g_net->playerFg = kPlayerFgNone;
    g_net->clear_flight();
}

void tie_session_shutdown() {
    if (!g_net) {
        return;
    }
    wclog(1, "TIE: session closed");
    delete g_net;
    g_net = NULL;
#ifdef C_LOBBYLINK
    if (g_lobby) {
        LobbyHub *l = g_lobby;
        g_lobby = NULL;
        delete l;
    }
#endif
}

bool tie_session_active() { return g_net != NULL && (g_net->host || g_net->self >= 0); }

// (the user, 2026-11-09: "hitting shift or 0 doesn't let me chat--of course if I type h for hello then it hyperspaces and
// ends the mission": the prompt was the Wing Commander session's alone)
void tie_session_chat(const std::string &text) {
    if (!g_net || text.empty()) {
        return;
    }
    NetworkMessage msg;
    Chat *chat = msg.mutable_chat();
    chat->set_ship_id(0);
    chat->set_message(text);
    chat->set_callsign(g_net->callsign);
    int told = 0;
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *to = g_net->peers[i];
        if (to->hello && to->conn.is_open() && to->conn.send(msg)) {
            told++;
        }
    }
    wclog(1, "TIE: comms: a line to %d pilot%s", told, told == 1 ? "" : "s");
    show(g_net->callsign + ": " + text);
}

bool tie_is_puppet(int obj) {
    return g_net != NULL && obj >= 0 && obj < 120 && g_net->puppets[obj].used && g_net->puppets[obj].owner != g_net->self;
}

}  // namespace wc

/*
 *  Privateer's session (wcnet_priv.h, docs/privateer.md section 6, step 3: presence).
 *
 *  Privateer is flown together loosely (the user, 2026-11-07: "players need to be able to go wherever"): every
 *  machine runs its own game, its own career and its own saved games, and the room only says where everybody is.
 *  The host is player 0 (the room's, or the TCP listener); a guest opens a stream to it and says hello, the host
 *  answers with the guest's seat and the room's seats (up to 8).  Each pilot sends where it is (PrivPresence: flying
 *  or not, its system's name, its place) when it engages the autopilot (A), jumps, launches or lands, and every 15 s
 *  otherwise (the user: "whenever a player hits a or otherwise every 15 seconds players will broadcast their system
 *  and coordinates"); the host relays a guest's to the other guests.  The overlay says who is where: a pilot in the
 *  same system with its distance in the game's metres (as the destination display gives a range: the world's units
 *  over 256), the others by their system.  What comes next (step 4 on): the pilots near each other in each other's
 *  space, the nav points' owners, shots, cargo, the Steltek drone.
 *
 *  An open room (the user, 2026-11-27: "people to be able to join a room code after it launches and leave ... up to
 *  32 ... come and go at will ... it shouldn't affect scalability as long as we don't have universal sync points";
 *  docs/privateer.md section 37) is a mesh instead: every lobby room but a crew's.  Each pilot's seat is its room seat,
 *  every pilot links with every other (lobbylink's own links: each pair of browsers has one already), nobody relays,
 *  and a pilot's ship and the ships it runs go only to the pilots in its system.  What the host decided (a nav point's
 *  owner, the friendly fire rule) the lowest seat present decides, so the room lives on whoever leaves; a pilot alone
 *  in it flies as the game does alone.  A crew's room and TCP stay as they were: the host, the guests through it.
 */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include "wcnet_priv.h"
#include "wcnet_priv_ships.h"
#include "wcnet_transport.h"
#include "wcnet_lobby.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "net_config.h"
#include "pic.h"

extern std::string incoming_text;   // the line the emulator draws over the picture (sdlmain.cpp)

namespace wc {

void release_obj(Bit16u obj);       // (below: a puppet given back)
void take_extras(const PrivExtras &e, int from);    // (below: another's wing's extras for our game to make)
void extras_make_frame(double now);

// Far off, each object at its own spot (by its address: 4 km apart): objects piled at one point cost the game's
// collision handling some 8 KB at once (measured: 16 puppets parked together as their owner died)
void park_pos(Bit16u obj, Bit32s out[3]) {
    out[0] = 0x30000000 + (Bit32s)(obj >> 1) * 0x100000 / 64;
    out[1] = 0x30000000 + (Bit32s)((obj >> 1) % 64) * 0x100000;
    out[2] = 0x30000000;
}

namespace {

enum {
    kMaxSeats = 32,                 // (an open room's, the room's seats; the masks of seats below are 32 bits)
    kLinkEveryMs = 250,             // (an open room: the links to the others looked at this often)
    kRetryMs = 10000,
    kHelloWaitMs = 20000,
    kPollMs = 20,                   // the sockets looked at this often (emulated ms)
    kPresenceEveryMs = 15000,       // the user's 15 seconds
    kNoticeMs = 10000,              // a notice stays this long
    kSameSystemEveryMs = 60000,     // the line of who shares our system: when they change, else this often while somebody does
    // (an open room, the user 2026-11-27: "The 15s where I am has to also change if a player moves a bunch eg for
    // pressing a"; a laptop put to sleep and woken "must be robust")
    kMovedMetres = 5000,            // our presence goes out at once when we are this far from where the last one said
    kMovedEveryMs = 1000,           // (but not more often than this)
    kQuietMs = 8000,                // the decider (it says who runs the nav points every kOwnersEveryMs) silent this long: passed over
    kSilentMs = 25000,              // a pilot heard nothing from this long (a presence comes every 15 s) runs no nav point
    kAwayMs = 5000,                 // the wall clock's jump between two of our ticks that says we were away (asleep, frozen)
};
// (WHY_MOVED is ours alone: it goes out as WHY_PERIOD -- nothing to tell the others' comm lines)
enum Why { WHY_PERIOD = 0, WHY_AUTOPILOT = 1, WHY_JUMP = 2, WHY_LAUNCH = 3, WHY_LAND = 4, WHY_HELLO = 5, WHY_NAV = 6, WHY_MOVED = 7 };
// Step 5: a nav point's owner (the user's rule): of the pilots present at it, one with a mission objective there, the
// host first (the lowest seat), each in turn once everybody has left and come back, until all have had it.  Step 6:
// the owner's encounter ships are the others' puppets (PrivScene, kSceneEveryMs), hits on a ship cross to its owner.
enum { kOwnersEveryMs = 3000, kDecideEveryMs = 500, kSceneEveryMs = 100, kNpcCap = 16, kNpcStaleMs = 3000, kFireMs = 60,
       kShotEveryMs = 120, kCastSlots = 7, kCastAt = 0x0074 };
const double kUnitsPerMetre = 256.0;    // (the destination display's range: the distance in world units, >> 8)
const double kNearMetres = 20000.0;     // a pilot this near is "near" (a nav point's sphere: 12,000 to 17,000)
// Step 4: the others in our space (puppets).  A pilot sends its ship's state while somebody shares its system within
// kStateMetres (at most kStatesPerSecond); a pilot within kPuppetMetres is a ship in our game, gone again past
// kPuppetGoneMetres (parked far off, kept for its return), or when its reports stop for kStateStaleMs.
const double kStateMetres = 60000.0;
const double kPuppetMetres = 30000.0;
const double kPuppetGoneMetres = 40000.0;
enum { kStatesPerSecond = 15, kStateStaleMs = 5000, kExtrapolateMs = 1000 };
// (the AI and side a pilot's ship is made with here, its face on the comm screen: the pilot's own choice, a merchant's
// by default; its AI is held)
const char kPuppetCast[] = "MER_DP";
// The game's near heap (wcnet_priv.cpp, priv_near_heap): some 17 KB free as a flight begins at Achilles, 15 KB once it
// settles, nothing growing it, and the program ends when a request finds no block (its error 1303).  A puppet (its AI
// held) costs some 400-550 bytes; an AI-flown ship 850 and more as it fights.  Measured, a room of 8 in a dogfight
// with 4 pirates added (docs section 15): the guests' heaps never below 10,800 with 7 pilots and 7 encounter ships of
// others'; the owner of the nav point -- the real encounter's AI at work, with 7 pilots' puppets -- down to 3,402,
// where the game alone in the same fight went to 6,920; 1,000-1,600 requests a second, the largest 142 bytes in a
// fight (1,593 once).  So the memory governor (govern_memory, every frame): a puppet is made only while the last 5
// seconds' low stays kCreateFloor above its cost, and below kReleaseFloor one puppet a second is given back -- moved
// far off and killed, the game's own death path freeing it (its destructor called by us crashed the game) -- parked
// ones first, then the encounter ships, then the pilots, the farthest first: our footprint goes to nothing before
// the game's own needs do.
enum { kPodShown = 6 };
const char kDroneType[] = "DRONTYPE";   // the Steltek drone (appearance DRONE, cast SDRONE)
const double kDroneMetres = 30000.0;    // "that region": the pilots within this of the drone, and two drones within it are one
enum { kArriveSettleMs = 1500 };        // a nav point's wing waits this long after our arrival when others are in the system                 // pods of others' shown at once (the rest wait their turn)
enum { kShipNearBytes = 600, kPodNearBytes = 200, kCreateFloor = 8000, kReleaseFloor = 6000, kReleaseEveryMs = 1000,
       kUrgentFloor = 4500, kUrgentEveryMs = 250, kCreateEveryMs = 2000, kCreateAfterReleaseMs = 10000, kLowWindows = 5,
       kWingFloor = 9000 };            // (a wing of the game's own is some 3-4 ships: 3-4 KB as they fight)
enum { kSayThinkFrames = 60 };
enum { kGunsEveryMs = 5000 };           // (our guns told again this often while a pilot is near: section 38)          // 3 s of the page's 20 a second
// Copied gunfire (PrivShot): the user, 2026-11-20, "I am worried we will overload the free slots with gun slots";
// "the bolts should only be duplicated when both players are in the same arena of sorts ... maybe we could only
// replicate bolts when they are headed roughly towards a target controlled by another player.  That way if an ai ship
// is firing away from the guest craft at another craft on its box those bolts could be ignored"; then "a simpler rule
// could be that the weapons are only manifested on the guest's computer if the one firing the laser had a ship that is
// on the guest's computer targeted").  So a shot is copied here only from a ship within kShotArenaMetres of ours: a
// pilot's always, an AI ship's when its target is a ship shown here (shot_worth_copying) -- its target not known, when
// its nose is within kShotConeDeg of a pilot's ship within kShotReachMetres; none while the game's memory is low (the
// last 2 s under kShotFloor, the governor's create floor and more: a copy is the first thing to go), and none while
// kCopyBoltCap of the copies' bolts are alive in our scene (82-116 bytes a bolt: 2.8 KB at most).
const double kShotArenaMetres = 3000.0, kShotReachMetres = 3500.0, kShotConeDeg = 20.0;
enum { kShotFloor = 9000, kCopyBoltCap = 24 };
// The far arena (the user, 2026-12-18: "I think we need fire to be drawn up to at least 8km as long as there are
// plentiful slots"): a shooter out to kShotFarArenaMetres of ours is copied too while the room is plentiful -- the
// heap's low of the last 2 s kShotFarFloor or more, under kShotFarBolts of the copies' bolts alive, the kept pointers
// under kShotFarKeptRoom and the calls' queue under kShotFarCallsRoom; past any of those, the 3 km arena as before.
// (A Talon at the Drayman 4 km off fired at it unseen: its hits came, its shots not.)
const double kShotFarArenaMetres = 8000.0;
enum { kMissileShooterAt = 0x4C, kShipAlive = 0x20 };   // (a missile's shooter, wcnet_priv.cpp's hit_source; its alive byte, a bolt's)
enum { kShotFarFloor = 12000, kShotFarBolts = 18, kShotFarKeptRoom = 110, kShotFarCallsRoom = 4 };
// And two more of the game's limits a copy must leave room in: every bolt keeps its shooter in the game's list of kept
// pointers (seg083:0073: 200 at most, the 201st is the game's error 6281 and its end) -- no copy from kShotKeptRoom
// on; and our calls of the game's functions wait in a queue of 16, where a hit to apply or a ship to make would be
// dropped behind a burst of copies -- no copy while kShotCallsRoom wait.
enum { kShotKeptRoom = 140, kShotCallsRoom = 8 };
const char kPodCast[] = "CARGO";        // (a pod's name at +0xE, where a ship has its cast's)

struct Peer {
    Connection conn;
    int player;                 // the seat it flies (the host's guests: 1..; a guest's one peer: the host, 0)
    std::string callsign;
    bool hello;
    bool helloSent;             // (an open room) ours said on this link
    double heardAt;             // (an open room) its last message of any kind, its hello's, its last table of the owners
    double helloAt;
    double ownersAt;
    bool quiet;                 // (an open room) the decider by seat, but silent kQuietMs: passed over until it speaks again
    Peer() : player(-1), hello(false), helloSent(false), heardAt(-1e9), helloAt(-1e9), ownersAt(-1e9), quiet(false) {}
};

// Where each pilot of the room is, by seat (its last PrivPresence).
struct Pilot {
    bool known;
    std::string callsign;
    bool flying;
    std::string system;
    double x, y, z;
    double at;
    int nav;                    // the nav sphere it is in (-1 none)
    unsigned missions;          // the nav spheres it has a mission at (a bit each)
    std::string cast;           // the cast its ship is made with here, its face on our comm screen (its hello)
    int faceId;                 // the head wanted: 0x21 and over the cast's other head (a woman), else its first (a man)
    std::vector<std::string> guns;  // its guns as its game has them (PrivGuns), and a count of their changes
    unsigned gunsSerial;
    bool ownExtras;             // its game makes its own share of the co-op extras (its presence says; an older page's not)
    Pilot() : gunsSerial(0), ownExtras(false), known(false), flying(false), x(0), y(0), z(0), at(-1e9), nav(-1), missions(0), cast("MER_DP"), faceId(-1) {}
};

// A nav point and who runs it (the host decides; everybody keeps the host's word).
struct NavOwner {
    std::string system;
    int nav;
    int owner;                  // a seat, -1 nobody (vacant)
    unsigned done;              // the seats that have owned it this round
    bool occupied;              // somebody there (the host's view)
};

// An encounter ship of another machine's as its reports say (PrivNpc), and the puppet it is in our game.
struct NpcPuppet {
    bool used;
    int seat;
    Bit32u id;
    std::string type, appearance, cast;
    double at;
    double x, y, z, vx, vy, vz;
    Bit32s m[9];
    bool alive;
    Bit32s armor[4];
    Bit32s shield[4];
    bool shields;               // its report had them (an older build's did not)
    bool gone;                  // (not alive) gone from its owner's game without dying: given back quietly
    int anger;                  // its pilot's anger at us as last read (-1: not yet), and when we last told its owner
    double provokedAt;
    Bit16u obj, otype;          // the ship in our game (0: none)
    bool pending, parked, killed;
    double fireUntil;           // its guns' fire bit held until then
    bool pod;                   // a cargo pod (section 13): no AI, no armour, never killed; its cargo records and units
    std::vector<std::string> cargo;
    int units;
    NpcPuppet() : used(false), seat(-1), id(0), at(-1e9), x(0), y(0), z(0), vx(0), vy(0), vz(0), alive(true), obj(0), otype(0),
                  pending(false), parked(false), killed(false), fireUntil(-1e9), pod(false), units(0), shields(false), gone(false), anger(-1), provokedAt(-1e9) {
        for (int i = 0; i < 9; i++) m[i] = i % 4 == 0 ? 256 : 0;
        for (int i = 0; i < 4; i++) armor[i] = shield[i] = 0;
    }
};

// Our own encounter ships' last places (their velocities for the reports), by near pointer.
struct NpcTrack {
    Bit16u obj;
    double x, y, z, at;
    double vx, vy, vz;
    double shotAt;
};

// A pilot's ship as its reports say (PrivState), and the puppet it is in our game.
struct Puppet {
    bool reported;
    double at;                  // the last report's time (emulated ms)
    std::string system, appearance;
    double x, y, z, vx, vy, vz;
    Bit32s m[9];
    Bit16u obj, type;           // the ship in our game (0: none)
    bool pending;               // a spawn queued
    bool parked;                // out of reach: put far off, kept
    double deadUntil;           // its death told: reports still in flight are not to make it again
    Bit32s armor[4], shield[4]; // its damage model's, as its reports say (a target display shows them)
    bool damage;                // its reports had them (an older build's did not)
    int targetSeat;             // the pilot its targeting system is on, as its reports say (-1 none)
    bool burner;                // its afterburner lit, as its reports say (section 39)
    std::string made;           // the appearance the ship here was made as (another ship flown now: made again)
    unsigned gunsApplied;       // its pilot's guns given to the ship here: which change, and to which ship
    Bit16u gunsObj;
    bool release;               // its pilot left the room: the ship here given back at the next frame
    Puppet() : reported(false), at(-1e9), x(0), y(0), z(0), vx(0), vy(0), vz(0), obj(0), type(0), pending(false), parked(false), deadUntil(-1e9),
               damage(false), targetSeat(-1), burner(false), gunsApplied(0), gunsObj(0), release(false) {
        for (int i = 0; i < 9; i++) m[i] = i % 4 == 0 ? 256 : 0;
        for (int i = 0; i < 4; i++) armor[i] = shield[i] = 0;
    }
};

struct PrivNet {
    bool host;                  // the hub of a star (a crew's room, TCP): the others' messages relayed through us
    bool mesh;                  // an open room: linked to every pilot, nobody relaying (the header)
    int ffSeat;                 // (an open room) the seat whose friendly fire rule is the room's: the lowest heard
    double linkedAt;            // (an open room) the links last looked at
    double startedAt;           // (an open room) when we came in, and when the owners were last heard from another: a
    double ownersHeardAt;       // newcomer of the lowest seat decides once it has heard the decider before it, or after a wait
    double listenSince;         // (an open room) since when we listen for the decider's table before deciding ourselves:
                                // our start, our first link after being alone, our return from being away (asleep)
    int deciderSeat;            // (an open room) the decider as we have it, and since when (its kQuietMs counted from then)
    double deciderSince;
    double sentX, sentY, sentZ; // where our last presence said we were (flying)
    bool sentFlying;
    int self;                   // our seat (a guest: -1 until the host's hello)
    int seats;
    std::string callsign;
    Listener *listener;
    std::vector<Peer *> peers;
    Pilot pilots[kMaxSeats];
    Puppet puppets[kMaxSeats];
    NpcPuppet npcs[kNpcCap];
    std::vector<NavOwner> owners;
    std::vector<NpcTrack> tracks;
    double ownersAt, decidedAt, sceneAt;
    // (what the frame applies: the far heap's EMS window is the game's own at the frame's top, not at a tick)
    std::vector<std::pair<int, std::string> > chats;    // seat, line
    struct ShotCopy { int seat; Bit32u id; int groups; int targetSeat; Bit32u targetId; };
    std::vector<ShotCopy> shots;                        // others' shots to copy at the frame (PrivShot)
    std::vector<Bit32u> podsTaken;                      // pods of ours another pilot's tractor beam took (put away, not reported)
    std::vector<std::pair<Bit16u, Bit16u> > dying;      // (ship, type) puppets given back, until the game has freed them
    std::vector<std::pair<Bit16u, Bit16u> > quiet;      // (ship, type) of those, the ones given back quietly (release_obj):
                                                        // their deaths without the explosion's sound
    double navSince;                                    // when we came to our nav point
    int wingWaitNav;                                    // (a guest waiting for the host's word on a nav point's wing: which, since)
    double wingWaitSince;
    std::string extrasSystem;                           // the co-op extras made at this nav point in this flight
    int extrasNav;
    Bit16u extrasFlight;
    int extrasMade;
    // (the owner's) the shares of the wing about to spawn: (seat, count), sent once its first ship is made
    std::vector<std::pair<int, int> > sharesPending;
    std::string sharesSystem;
    int sharesNav;
    // (a helper's) the ships another's wing gives our game to make, one at a time as memory allows
    struct ExtraToMake { std::string type, appearance, cast; int from, nav, k; double at; };
    std::vector<ExtraToMake> extrasToMake;
    bool extraSpawning;
    double extraSpawnAt;
    int extrasOwn;                                      // made this flight (a count, for the log)
    // our ships sent in the scene lately (id, its names, its last place, when): one gone from our scene is told dead for
    // 2 s -- a ship's death took it out of the scene before a report said so, and the others kept its puppet alive
    struct SentShip { Bit32u id; std::string type, appearance, cast; Bit32s x, y, z; double at; bool died; };
    std::vector<SentShip> sentShips;
    std::vector<std::pair<Bit32u, double> > podsGone;   // (seat << 16 | id, when) pods of others' our tractor took: their owner's
                                                        // next reports, already on their way, are not to make them again
    Bit64u sceneFrame;
    int nav;                    // the nav sphere we are in (-1 none)
    double sentAt;              // our last presence
    double stateAt;             // our last state
    Bit64u frame;
    Bit16u flightShip;          // the player's ship pointer the puppets were made under (a new flight: they are gone)
    double lastX, lastY, lastZ, lastAt;     // our place at the last frame (for our velocity)
    double vx, vy, vz;
    double ownShotAt;           // our own ship's last shot sent
    std::string gunsSent;       // our guns as last told (PrivGuns), and when
    double gunsAt;
    int friendlyFire;           // the room's rule (the host's): 0 between two pilots targeting each other, 1 always, 2 never
    int waves;                  // the room's waves (the host's, an open room's lowest seat's): kWavesMedium, kWavesEasy, kWavesHard
    bool crew;                  // a crew's room (the host's choice, WCPRIVCREW=1): the host flies, the guests man its turrets
    unsigned crewShipSent;      // (the pilot's) the launch whose ship the gunners were last told
    double turretAt;            // (a gunner's) our turret last told
    std::vector<std::pair<Bit32u, int> > crewComms;     // (the pilot's) id, message: the crew's comm messages to hand to our ships
    std::vector<std::pair<Bit32u, std::string> > crewLines;   // (a crew member's) id, line: the pilot's comm's lines to show
    std::string commSaid;       // (the pilot's) the comm's line last told to the crew
    unsigned copiesFired, copiesSkipped;
    PrivNet() : gunsAt(-1e9), crew(false), crewShipSent(0), turretAt(-1e9), ownShotAt(-1e9), friendlyFire(0), waves(0), copiesFired(0), copiesSkipped(0), navSince(-1e9), wingWaitNav(-1), wingWaitSince(-1e9), extrasNav(-1), extrasFlight(0), extrasMade(0), sharesNav(-1), extraSpawning(false), extraSpawnAt(-1e9), extrasOwn(0), host(false), mesh(false), ffSeat(kMaxSeats), linkedAt(-1e9), startedAt(-1e9), ownersHeardAt(-1e9), listenSince(-1e9), deciderSeat(-1), deciderSince(-1e9), sentX(0), sentY(0), sentZ(0), sentFlying(false), self(-1), seats(2), listener(NULL), ownersAt(-1e9), decidedAt(-1e9), sceneAt(-1e9), sceneFrame(0), nav(-1),
                sentAt(-1e9), stateAt(-1e9), frame(0), flightShip(0), lastX(0), lastY(0), lastZ(0), lastAt(-1e9), vx(0), vy(0), vz(0) {}
    ~PrivNet() {
        for (size_t i = 0; i < peers.size(); i++) {
            delete peers[i];
        }
        delete listener;
    }
};

PrivNet *g_net;
void forget_puppets(const char *why);
void take_scene(const PrivScene &sc, int seat);
void take_hit(const PrivHit &h);
void take_shot(int seat, const PrivShot &sh);
void take_missile(int seat, const PrivMissile &pm);
void take_reflect(int seat, int count);
void missiles_frame(double now);
void missiles_forget();
void take_chat(const Chat &c, int seat);
void frame_chats_and_shots();
double g_nextTryMs;
double g_noticeAt = -1;
double g_sameSystemAt = -1e9;
int g_pendingWhy = -1;          // an occasion to send at the next tick (the A key comes from the keyboard's thread of events)
bool g_wasFlying;
std::string g_system;           // our system, as last seen in flight (a base's is the system it is in)
// Out of flight since (ms), until it is told as a landing; -1 none.  A jump takes the player's ship away for a moment
// too (the scene made anew: ds:66B4 0), which is no landing: told as one, the crew of a pilot jumping landed where they
// were and the pilot's way since its launch was lost (the user, 2026-11-30: "the hero ... flew to the jump point and
// hit j.... the jump animation played ... The two other ships were forcibly landed").  So a landing is told once the
// ship has been gone kFlightGapMs, and the ship back within it is the flight going on (a jump when the system is another).
double g_outOfFlightAt = -1;
enum { kFlightGapMs = 4000 };
// In flight as the room is told it: the game's, or a jump's gap in it.
bool flying_for_room() { return priv_in_flight() || g_outOfFlightAt >= 0; }

// The emulator's line over the picture: only what cannot go anywhere else (the room's open, a hello, the host gone);
// where the others are stays in the log (the user, 2026-11-08: "we shouldn't do that overlay thing with guest
// close--it kinda breaks immersion. Players can communicate themselves using the 0 key").
void notice(const std::string &text) {
    incoming_text = text;
    g_noticeAt = PIC_FullIndex();
    wclog(1, "Privateer: %s", text.c_str());
}
void tell(const std::string &text) {
    wclog(1, "Privateer: %s", text.c_str());
}

// The room's friendly fire, the host's choice (the page's Friendly fire, WCPRIVFF=targeted|always|never; the user,
// 2026-11-20: "I wonder if friendly fire off unless the guest and host had targeted each other would be more friendly
// and easier to collaborate during a fight (could be an option similar to no damage from friend collisions)"); a
// guest takes the host's from its hello
int ff_from_env() {
    const char *env = getenv("WCPRIVFF");
    if (env && strcmp(env, "always") == 0) return 1;
    if (env && strcmp(env, "never") == 0) return 2;
    return 0;
}
// The room's waves, the host's choice (the page's Waves menu, WCPRIVWAVES=easy|medium|hard).  The user, 2026-12-06:
// "an option for privateer on the webpage that is easy mode whereupon the wave count is *not* incremented by the player
// count and the mission wave numbers are used as the source of truth"; then "can this be the default (medium) then we
// have hard the way it was before where all ships spawn with the mission ship's owner ... and easy as it was with no
// extra ships ... that way 3 options"; "maybe hard should double the number of ships in a wave instead of just adding
// one".  Medium: the co-op extras (+1 for 2-3 pilots ...), each other pilot's share made by its own game (section 44);
// easy: none; hard: a hostile wing doubled (at least the co-op extras), all of it in the nav point owner's game.
enum { kWavesMedium = 0, kWavesEasy = 1, kWavesHard = 2 };
int waves_from_env() {
    const char *env = getenv("WCPRIVWAVES");
    if (env && strcmp(env, "easy") == 0) return kWavesEasy;
    if (env && strcmp(env, "hard") == 0) return kWavesHard;
    return kWavesMedium;
}
}
// The room's waves are hard (alone: the page's choice, if any).
bool priv_session_waves_hard() { return (g_net ? g_net->waves : waves_from_env()) == kWavesHard; }
namespace {
const char *waves_name(int waves) {
    return waves == kWavesEasy ? "easy (every wing as the mission makes it)"
         : waves == kWavesHard ? "hard (every hostile wing doubled, all of it the nav point owner's)"
                               : "medium (more enemies for more pilots, each one's made by its own game)";
}

const char *ff_name(int rule) {
    return rule == 1 ? "always" : rule == 2 ? "never" : "only between two pilots targeting each other";
}

// A crew's room (the user, 2026-11-24: "launch privateer in a different mode where player two (for Orion) or three (for
// galaxy) flies in the turret of the associated ship"; "a game mode set in the lobby"): the host's choice.
bool crew_from_env() {
    const char *env = getenv("WCPRIVCREW");
    return env && env[0] == '1';
}
enum { kCrewSeats = 6 };            // the pilot, a gunner a turret (the Galaxy's two), the rest passengers (the user, 2026-11-26: 6)

// "<cast>:<id>" from WCPRIVFACE (the page's Face choice), MER_DP:-1 without.
std::string own_face() {
    const char *env = getenv("WCPRIVFACE");
    std::string f = env && env[0] ? env : "MER_DP:-1";
    if (f.find(':') == std::string::npos) f += ":-1";
    return f;
}
void parse_face(const std::string &f, std::string &cast, int &id) {
    const size_t c = f.find(':');
    cast = f.substr(0, c);
    id = c == std::string::npos ? -1 : atoi(f.c_str() + c + 1);
    if (cast != "MER_DP" && cast != "MIL_AA" && cast != "CON_SA" && cast != "BOU_AA") cast = "MER_DP";   // (the page's four)
}

std::string own_callsign() {
    const char *env = getenv("WCCALLSIGN");
    return env && env[0] ? env : "Pilot";
}

bool configured() {
    const char *off = getenv("WCNET");
    if (off && off[0] == '0') {
        return false;
    }
    if (getenv("WCSOLO") && getenv("WCSOLO")[0] == '1') {
        return false;               // (a room of one: the game as it is)
    }
    return getenv("WCROOM") || getenv("WCHOST") || getenv("WCPORT");
}

std::string metres(double m) {
    char buf[32];
    const long v = (long)(m + 0.5);
    if (v >= 1000000) {
        snprintf(buf, sizeof(buf), "%ld,%03ld,%03ld m", v / 1000000, (v / 1000) % 1000, v % 1000);
    } else if (v >= 1000) {
        snprintf(buf, sizeof(buf), "%ld,%03ld m", v / 1000, v % 1000);
    } else {
        snprintf(buf, sizeof(buf), "%ld m", v);
    }
    return buf;
}

bool start() {
    net_config.reset_from_env();
    PrivNet *n = new PrivNet();
    n->friendlyFire = ff_from_env();     // (a guest's is the host's, from its hello)
    n->waves = waves_from_env();        // (likewise)
    n->callsign = own_callsign();
    n->crew = crew_from_env();          // (a guest's is the host's, from its hello)
    n->seats = net_config.lobby_players > 0 ? net_config.lobby_players : 2;
    if (n->seats > kMaxSeats) {
        n->seats = kMaxSeats;
    }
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
            n->seats = std::min((int)kMaxSeats, g_lobby->max_players());
        }
        where = "room " + g_lobby->code();
        // every room but a crew's is an open one (the header): our seat the room's, everybody linked to everybody
        n->mesh = !n->crew && g_lobby->self_id() >= 0 && g_lobby->self_id() < kMaxSeats;
        if (n->mesh) {
            client = false;
        }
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
    if (client) {
        Stream *s = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) {
            s = g_lobby->open_peer(0, kHelloWaitMs);
        } else
#endif
        {
            s = tcp_connect(net_config.host, net_config.portstr);
        }
        if (!s) {
            wclog(0, "Privateer: could not reach the host at %s", where.c_str());
            delete n;
            return false;
        }
        Peer *p = new Peer();
        p->conn.adopt(s);
        p->player = 0;
        n->peers.push_back(p);
        n->host = false;
        NetworkMessage msg;
        msg.mutable_priv_hello()->set_callsign(n->callsign);
        msg.mutable_priv_hello()->set_face(own_face());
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
            wclog(0, "Privateer: could not listen on %s", where.c_str());
            delete n;
            return false;
        }
        n->listener = l;
#ifdef C_LOBBYLINK
        if (n->mesh) {
            n->self = g_lobby->self_id();
            n->ffSeat = n->self;            // (ours, until a lower seat's is heard)
            n->startedAt = PIC_FullIndex();
            n->listenSince = n->startedAt;
            n->pilots[n->self].callsign = n->callsign;
            priv_crew_role(0, n->self);
        } else
#endif
        {
            n->host = true;
            n->self = 0;
            n->pilots[0].callsign = n->callsign;
            if (n->crew && n->seats > kCrewSeats) n->seats = kCrewSeats;
            priv_crew_role(n->crew ? 1 : 0, 0);
        }
    }
    g_net = n;
    wclog(1, "Privateer: %s at %s, %d seats, callsign %s", n->mesh ? "OPEN ROOM" : n->host ? "HOST" : "GUEST", where.c_str(), n->seats, n->callsign.c_str());
    if (n->host || n->mesh) wclog(1, "Privateer: friendly fire in this room: %s%s", ff_name(n->friendlyFire), n->mesh ? " (ours until a lower seat's is heard)" : "");
    if (n->host || n->mesh) wclog(1, "Privateer: waves in this room: %s%s", waves_name(n->waves), n->mesh ? " (ours until a lower seat's is heard)" : "");
    // (the room's greeting is the log's alone: over the game it annoyed the players -- the user, 2026-11-30: "the helpful
    // "Fly anywhere" message annoys players")
    if (n->mesh) {
        char line[96];
        snprintf(line, sizeof(line), "In %s as pilot %d of %d: fly where you like", where.c_str(), n->self + 1, n->seats);
        tell(line);
    } else if (n->host) {
        tell(n->crew ? "Room open: you fly, the others man your ship's turrets" : "Room open: everybody flies their own Privateer");
    }
    return true;
}

double distance_to(const Pilot &p);

// Where a message goes and whose it is.  We know each link's seat in an open room (the room's) and as a star's hub (given
// at the hello): a message for one seat goes to that seat's link alone, and a message's seat is its link's.  A star's
// guest has one link, its hub's, which relays: everything goes there, and a message says whose it is.
bool direct() { return g_net->host || g_net->mesh; }
bool to_seat(const Peer *p, int seat) { return !direct() || p->player == seat; }
int seat_of(const Peer *p, bool has, Bit32u player) { return direct() ? p->player : has ? (int)player : 0; }

// Who decides the nav points' owners (section 9): a star's hub; in an open room the lowest seat present, ourselves
// included -- the room goes on deciding whoever leaves.  A newcomer of a lower seat than the decider's takes over once
// it has heard the decider's word (its table of who had each point this round), or after kOwnersEveryMs and a second
// without any (nobody deciding: a room of one, or the decider gone with us).  So does a pilot back from being away (its
// computer asleep, docs section 40): what it holds is older than the table the others went on with.  A decider whose
// table has not come for kQuietMs (asleep: its link not yet given up, which takes some 30 s) is passed over until it
// speaks again, and the next seat decides from the table it already holds.
int decider_seat() {
    if (!g_net->mesh) return 0;
    int low = g_net->self;
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        const Peer *p = g_net->peers[i];
        if (p->hello && !p->quiet && p->conn.is_open() && p->player >= 0 && p->player < low) low = p->player;
    }
    return low;
}
bool listening() {
    return g_net->mesh && g_net->ownersHeardAt < g_net->listenSince && PIC_FullIndex() - g_net->listenSince <= kOwnersEveryMs + 1000;
}
bool deciding() {
    if (!g_net->mesh) return g_net->host;
    return decider_seat() == g_net->self && !listening();
}

// (an open room) the link of the pilot of a seat that has said hello, or NULL
Peer *peer_of(int seat) {
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        if (p->player == seat && p->hello && p->conn.is_open()) return p;
    }
    return NULL;
}

// A pilot that can run a nav point: ourselves, or one heard from lately (a presence comes every 15 s whatever it does)
// and not a decider passed over.  A star's: everybody it knows.  A pilot asleep is thus nobody's owner after kSilentMs,
// before its link is given up: the nav points it ran go to the pilots there.
bool responsive(int seat) {
    if (!g_net->mesh || seat == g_net->self) return true;
    const Peer *p = peer_of(seat);
    return p && !p->quiet && PIC_FullIndex() - p->heardAt < kSilentMs;
}

// (an open room) the pilots our ship and the ships we run are sent to: in our system and near, by their presence or
// by their latest reports (fresher); the others hear only where we are (the presence, every 15 s)
bool wants_our_space(int seat) {
    if (!g_net->mesh) return true;
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) return false;
    const double d = distance_to(g_net->pilots[seat]);
    if (d >= 0 && d < kStateMetres) return true;
    const Puppet &p = g_net->puppets[seat];
    if (!p.reported || PIC_FullIndex() - p.at > 2000 || p.system != g_system || g_system.empty() || !priv_in_flight()) return false;
    Bit32s pos[3];
    priv_player_pos(pos);
    const double dx = p.x - pos[0], dy = p.y - pos[1], dz = p.z - pos[2];
    return sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMetre < kStateMetres;
}

// (an open room) our hello on a link, said once: our callsign, face and friendly fire rule; `player` the seat of the
// one it goes to (an older page's guest takes its seat from it), `mesh` that it is an open room's
void send_hello(Peer *p) {
    if (p->helloSent) return;
    p->helloSent = true;
    NetworkMessage msg;
    PrivHello *h = msg.mutable_priv_hello();
    h->set_callsign(g_net->callsign);
    h->set_face(own_face());
    h->set_player((Bit32u)p->player);
    h->set_seats((Bit32u)g_net->seats);
    h->set_friendly_fire((Bit32u)g_net->friendlyFire);
    h->set_waves((Bit32u)g_net->waves);
    h->set_crew(0);
    h->set_mesh(true);
    p->conn.send(msg);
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

// Ours, as the game has it now.
PrivPresence own_presence(int why) {
    PrivPresence pr;
    pr.set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    pr.set_callsign(g_net->callsign);
    const bool flying = flying_for_room();
    pr.set_flying(flying);
    pr.set_system(g_system);
    if (priv_in_flight()) {
        Bit32s pos[3];
        priv_player_pos(pos);
        pr.set_x(pos[0]);
        pr.set_y(pos[1]);
        pr.set_z(pos[2]);
    }
    pr.set_why((Bit32u)(why == WHY_MOVED ? WHY_PERIOD : why));
    pr.set_nav(flying ? g_net->nav : -1);
    const unsigned navs = priv_mission_navs();
    for (int n = 0; n < 32; n++) {
        if (navs & (1u << n)) pr.add_missions((Bit32u)n);
    }
    pr.set_face(own_face());
    pr.set_own_extras(true);
    if (g_net->crew) {
        pr.set_system_id((Bit32u)priv_crew_system_id());
        if (priv_crew_pilot()) {
            int base = -1, baseSystem = -1;
            std::vector<int> path;
            priv_crew_own_way(&base, &baseSystem, &path);
            if (base >= 0) {
                pr.set_base((Bit32u)base);
                pr.set_base_system((Bit32u)baseSystem);
            }
            for (size_t i = 0; i < path.size(); i++) pr.add_path((Bit32u)path[i]);
        }
    }
    return pr;
}

// A seat's bit in a mask of seats (none for what is no seat: ours before the host gave it, an owner the wire named)
unsigned seat_bit(int seat) { return seat >= 0 && seat < 32 ? 1u << seat : 0; }

// A system's name as a game sends it: the game's own, its printable characters, 31 at most (priv_system_name)
enum { kSystemNameMost = 31, kShipNameMost = 8 };

// Who is at (system, nav) by the presences we hold (ourselves too), as a bitmask of seats; in our own system a pilot
// whose latest reported place (its state, 15 a second when near) is inside the sphere counts too: fresher than its
// presence, which goes out as it arrives (pilots arriving together)
unsigned present_at(const std::string &system, int nav) {
    unsigned mask = 0;
    PrivSphere sp[16];
    const int ns = system == g_system ? priv_spheres(sp, 16) : 0;
    const PrivSphere *sphere = NULL;
    for (int i = 0; i < ns; i++) {
        if (sp[i].id == nav) sphere = &sp[i];
    }
    const double now = PIC_FullIndex();
    for (int s = 0; s < kMaxSeats; s++) {
        if (s == g_net->self) {
            if (priv_in_flight() && g_system == system && g_net->nav == nav) mask |= 1u << s;
        } else if (g_net->pilots[s].known && g_net->pilots[s].flying && g_net->pilots[s].system == system && g_net->pilots[s].nav == nav &&
                   responsive(s)) {
            mask |= 1u << s;
        } else if (sphere && g_net->puppets[s].reported && now - g_net->puppets[s].at < 2000 && g_net->puppets[s].system == system) {
            const Puppet &p = g_net->puppets[s];
            const double dx = p.x - sphere->x, dy = p.y - sphere->y, dz = p.z - sphere->z;
            const double r = (double)sphere->radius * kUnitsPerMetre;
            if (dx * dx + dy * dy + dz * dz <= r * r) mask |= 1u << s;
        }
    }
    return mask;
}

NavOwner *owner_entry(const std::string &system, int nav, bool make) {
    for (size_t i = 0; i < g_net->owners.size(); i++) {
        if (g_net->owners[i].system == system && g_net->owners[i].nav == nav) return &g_net->owners[i];
    }
    if (!make || g_net->owners.size() >= 256) {
        return NULL;
    }
    NavOwner o = { system, nav, -1, 0, false };
    g_net->owners.push_back(o);
    return &g_net->owners.back();
}

int owner_of(const std::string &system, int nav) {
    NavOwner *o = owner_entry(system, nav, false);
    return o ? o->owner : -1;
}

// The owner by the user's rule, the same on every machine: of those present, the ones with a mission objective there
// (else all present); of them the lowest seat that has not owned it this round; everybody done: a new round.
unsigned mission_holders(unsigned present, int nav) {
    unsigned mission = 0;
    for (int s = 0; s < kMaxSeats; s++) {
        const unsigned m = s == g_net->self ? priv_mission_navs() : g_net->pilots[s].missions;
        if ((present & (1u << s)) && nav >= 0 && nav < 32 && (m & (1u << nav))) mission |= 1u << s;
    }
    return mission;
}

// The pilots flying in the system with a mission objective at the nav, present or not
unsigned mission_holders_flying(const std::string &system, int nav) {
    unsigned holders = 0;
    for (int s = 0; s < kMaxSeats && nav >= 0 && nav < 32; s++) {
        const bool me = s == g_net->self;
        const bool flying = me ? priv_in_flight() : g_net->pilots[s].known && g_net->pilots[s].flying && responsive(s);
        const std::string &sys = me ? g_system : g_net->pilots[s].system;
        const unsigned m = me ? priv_mission_navs() : g_net->pilots[s].missions;
        if (flying && sys == system && (m & (1u << nav))) holders |= 1u << s;
    }
    return holders;
}

enum { kOwnerReserved = -2 };

// kOwnerReserved: nobody present has a mission there but a pilot flying in the system has -- the nav point waits for
// it (its game is the one that makes the mission's ships there: an escort's ship to meet, a target; a wing refused is
// lost, so a helper there first must not take the nav's spawn)
int choose_owner(unsigned present, int nav, unsigned &done, unsigned *missionOut, const std::string &system) {
    if (g_net->crew) {
        // (a crew's room: one ship, one game that runs the world -- the pilot's)
        if (missionOut) *missionOut = 0;
        return (present & 1u) ? 0 : -1;
    }
    const unsigned mission = mission_holders(present, nav);
    if (missionOut) *missionOut = mission;
    if (!mission && mission_holders_flying(system, nav)) {
        return kOwnerReserved;
    }
    unsigned cands = mission ? mission : present;
    if (!(cands & ~done)) {
        done = 0;
    }
    cands &= ~done;
    for (int s = 0; s < kMaxSeats; s++) {
        if (cands & (1u << s)) return s;
    }
    return -1;
}

// The host's decision for every nav point somebody is at (the user's rule).
void decide_owners(double now, bool &changed) {
    for (int s = 0; s < kMaxSeats; s++) {
        const bool me = s == g_net->self;
        const bool flying = me ? priv_in_flight() : g_net->pilots[s].known && g_net->pilots[s].flying;
        const int nav = me ? g_net->nav : g_net->pilots[s].nav;
        const std::string &system = me ? g_system : g_net->pilots[s].system;
        if (!flying || nav < 0 || system.empty()) continue;
        owner_entry(system, nav, true);
    }
    for (size_t i = 0; i < g_net->owners.size(); i++) {
        NavOwner &o = g_net->owners[i];
        const unsigned present = present_at(o.system, o.nav);
        if (!present) {
            if (o.owner >= 0 || o.occupied) {
                o.owner = -1;           // (vacant: the next comers choose again)
                o.occupied = false;
                changed = true;
            }
            continue;
        }
        o.occupied = true;
        if (o.owner >= 0 && (present & seat_bit(o.owner))) {
            continue;                   // (the owner is still there: it stays)
        }
        unsigned mission = 0;
        const int pick = choose_owner(present, o.nav, o.done, &mission, o.system);
        if (pick == kOwnerReserved && o.owner >= 0) {
            o.owner = -1;               // (its owner gone, a mission holder's to come)
            changed = true;
            continue;
        }
        if (pick >= 0 && pick != o.owner) {
            o.owner = pick;
            o.done |= 1u << pick;
            changed = true;
            wclog(1, "Privateer: %s nav %d: pilot %d owns it (present %02x, with a mission %02x, had it %02x)", o.system.c_str(), o.nav,
                  pick + 1, present, mission, o.done);
        }
    }
    (void)now;
}

void send_owners(Peer *only = NULL) {
    NetworkMessage msg;
    PrivOwners *po = msg.mutable_priv_owners();
    for (size_t i = 0; i < g_net->owners.size(); i++) {
        if (g_net->owners[i].owner < 0 && !g_net->owners[i].occupied && !g_net->owners[i].done) continue;
        PrivOwner *o = po->add_owners();
        o->set_system(g_net->owners[i].system);
        o->set_nav(g_net->owners[i].nav);
        o->set_owner((Bit32u)(g_net->owners[i].owner < 0 ? 0xFF : g_net->owners[i].owner));
        o->set_done(g_net->owners[i].done);
    }
    // (ours is the room's table: we decide, or did until a moment ago -- a newcomer of a lower seat just took over)
    if (g_net->mesh && (deciding() || PIC_FullIndex() - g_net->ownersAt < kOwnersEveryMs + 1000)) po->set_decider(true);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open() && (!only || g_net->peers[i] == only)) {
            g_net->peers[i]->conn.send(msg);
        }
    }
    if (!only) g_net->ownersAt = PIC_FullIndex();
}

void take_owners(const PrivOwners &po) {
    for (size_t i = 0; i < g_net->owners.size(); i++) {
        g_net->owners[i].owner = -1;
    }
    // (the sender's table is 256 entries at most, as ours; a system's name is the game's, kSystemNameMost at most: a
    // longer one is no system's, and is not kept; an owner is a seat, or none)
    for (int i = 0; i < po.owners_size() && i < 256; i++) {
        const PrivOwner &o = po.owners(i);
        if (o.system().size() > kSystemNameMost) continue;
        NavOwner *e = owner_entry(o.system(), (int)o.nav(), true);
        if (e) {
            const int was = e->owner;
            e->owner = o.owner() < (Bit32u)kMaxSeats ? (int)o.owner() : -1;
            e->occupied = e->owner >= 0;
            e->done = o.done();
            if (e->owner != was && (e->owner == g_net->self || was == g_net->self)) {
                wclog(1, "Privateer: %s nav %d: %s", o.system().c_str(), (int)o.nav(), e->owner == g_net->self ? "ours to run" : "another's to run");
            }
        }
    }
}

void send_presence(int why) {
    if (!g_net || g_net->self < 0) {
        return;
    }
    NetworkMessage msg;
    *msg.mutable_priv_presence() = own_presence(why);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
    g_net->sentAt = PIC_FullIndex();
    g_net->sentFlying = msg.priv_presence().flying();
    g_net->sentX = (double)msg.priv_presence().x();
    g_net->sentY = (double)msg.priv_presence().y();
    g_net->sentZ = (double)msg.priv_presence().z();
    if (why != WHY_PERIOD) {
        static const char *const kWhy[] = { "the period", "the autopilot", "a jump", "a launch", "a landing", "a hello", "a nav point", "a move" };
        wclog(2, "Privateer: our presence sent (%s): %s, %s", kWhy[why], msg.priv_presence().flying() ? "flying" : "not flying",
              g_system.c_str());
    }
}

// Our distance to a pilot in the same system, in the game's metres (-1: not both flying there).
double distance_to(const Pilot &p) {
    if (!p.flying || !priv_in_flight() || p.system != g_system || g_system.empty()) {
        return -1;
    }
    Bit32s pos[3];
    priv_player_pos(pos);
    const double dx = p.x - pos[0], dy = p.y - pos[1], dz = p.z - pos[2];
    return sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMetre;
}

// The line of who shares our system (nearest first), or "".
std::string same_system_line() {
    std::vector<std::pair<double, int> > near;
    for (int s = 0; s < kMaxSeats; s++) {
        if (s == g_net->self || !g_net->pilots[s].known) {
            continue;
        }
        const double d = distance_to(g_net->pilots[s]);
        if (d >= 0) {
            near.push_back(std::make_pair(d, s));
        }
    }
    if (near.empty()) {
        return "";
    }
    std::sort(near.begin(), near.end());
    std::string line = "In " + g_system + " with you:";
    for (size_t i = 0; i < near.size(); i++) {
        line += (i ? ", " : " ") + g_net->pilots[near[i].second].callsign + " " + metres(near[i].first);
    }
    return line;
}

void take_presence(const PrivPresence &pr, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) {
        return;
    }
    Pilot &p = g_net->pilots[seat];
    const bool wasKnown = p.known, wasFlying = p.flying;
    const std::string wasSystem = p.system;
    p.known = true;
    if (pr.has_callsign() && !pr.callsign().empty()) {
        p.callsign = wc_shown_text(pr.callsign(), kWcCallsignMost);
    }
    p.flying = pr.flying();
    p.system = wc_shown_text(pr.system(), kSystemNameMost);
    p.x = pr.x();
    p.y = pr.y();
    p.z = pr.z();
    p.at = PIC_FullIndex();
    p.nav = pr.has_nav() ? (int)pr.nav() : -1;
    p.ownExtras = pr.own_extras();
    if (pr.has_face() && !pr.face().empty()) {
        parse_face(pr.face(), p.cast, p.faceId);
    }
    p.missions = 0;
    for (int i = 0; i < pr.missions_size(); i++) {
        if (pr.missions(i) < 32) p.missions |= 1u << pr.missions(i);
    }
    if (g_net->crew && seat == 0) {
        // (the pilot's way: 48 systems at most as its game keeps it -- a longer one is left at 256; its base and that
        // base's system are a byte each of the game's, written as one)
        std::vector<int> path;
        for (int i = 0; i < pr.path_size() && i < 256; i++) path.push_back((int)pr.path(i));
        const int base = pr.has_base() && pr.base() <= 0xFF ? (int)pr.base() : -1;
        const int baseSystem = pr.has_base_system() && pr.base_system() <= 0xFF ? (int)pr.base_system() : -1;
        priv_crew_pilot_presence(p.flying, p.system, (int)pr.system_id(), base, baseSystem, path);
    }
    const int why = (int)pr.why();
    wclog(2, "Privateer: %s (pilot %d) %s in %s at %d, %d, %d (why %d)", p.callsign.c_str(), seat + 1, p.flying ? "flying" : "landed",
          p.system.c_str(), (int)pr.x(), (int)pr.y(), (int)pr.z(), why);
    // What the others are told: a change, an autopilot, or a pilot in our system (its distance).
    const double d = distance_to(p);
    std::string what;
    if (!p.flying) {
        if (!wasKnown || wasFlying || why == WHY_LAND) {
            what = p.system.empty() ? "is at a base" : "landed in " + p.system;
        }
    } else if (d >= 0) {
        if (!wasKnown || !wasFlying || wasSystem != p.system || why != WHY_PERIOD) {
            char nav[24] = "";
            if (p.nav >= 0) snprintf(nav, sizeof(nav), " at Nav %d", p.nav);
            what = std::string(why == WHY_AUTOPILOT ? "on autopilot " : why == WHY_JUMP ? "jumped in " : why == WHY_LAUNCH ? "launched " : "")
                   + "in " + p.system + nav + ", " + metres(d) + " from you" + (d < kNearMetres ? " (near)" : "");
        }
    } else if (!wasKnown || !wasFlying || wasSystem != p.system || why == WHY_JUMP || why == WHY_LAUNCH) {
        what = (why == WHY_JUMP ? "jumped to " : why == WHY_LAUNCH ? "launched in " : "in ") + p.system;
    }
    if (!what.empty()) {
        tell(p.callsign + " " + what);
    }
}

double now_ms() { return PIC_FullIndex(); }

void take_state(const PrivState &st, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) {
        return;
    }
    if (g_net->crew) {
        // a crew's room: nobody's ship is another's puppet -- the gunners are aboard the pilot's, whose state is where
        // their own copies of it are put (wcnet_priv_crew.cpp)
        if (seat == 0 && priv_crew_gunner()) {
            const double pos[3] = { (double)st.x(), (double)st.y(), (double)st.z() }, vel[3] = { (double)st.vx(), (double)st.vy(), (double)st.vz() };
            Bit32s m[9] = { 256, 0, 0, 0, 256, 0, 0, 0, 256 }, a[4] = { 0, 0, 0, 0 }, sh[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < 9 && i < st.m_size(); i++) m[i] = st.m(i);
            const bool damage = st.armor_size() == 4 && st.shield_size() == 4;
            for (int i = 0; damage && i < 4; i++) { a[i] = st.armor(i); sh[i] = st.shield(i); }
            if (st.has_ms()) priv_crew_pilot_clock(st.ms());
            priv_crew_pilot_state(wc_shown_text(st.system(), kSystemNameMost), pos, vel, m, a, sh, damage, st.destroyed(), st.has_energy() ? st.energy() : -1);
        }
        return;
    }
    Puppet &p = g_net->puppets[seat];
    p.reported = true;
    p.at = PIC_FullIndex();
    // (the names are the game's: a system's kSystemNameMost at most, an appearance's kShipNameMost -- one more kept of a
    // longer one, which the game's call is then not made for)
    p.system = wc_shown_text(st.system(), kSystemNameMost);
    p.appearance = wc_shown_text(st.appearance(), kShipNameMost + 1);
    if (const PrivAddedShip *added = st.has_added_ship() ? priv_added_ship_by_id((int)st.added_ship()) : 0) p.appearance = added->appearance;
    p.x = st.x();
    p.y = st.y();
    p.z = st.z();
    p.vx = st.vx();
    p.vy = st.vy();
    p.vz = st.vz();
    for (int i = 0; i < 9 && i < st.m_size(); i++) {
        p.m[i] = st.m(i);
    }
    p.targetSeat = st.has_target_seat() ? (int)st.target_seat() : -1;
    p.burner = st.afterburner();
    p.damage = st.armor_size() == 4 && st.shield_size() == 4;
    for (int i = 0; p.damage && i < 4; i++) {
        p.armor[i] = st.armor(i);
        p.shield[i] = st.shield(i);
    }
    if (now_ms() < p.deadUntil) {
        p.reported = false;         // (reports sent before its death, still arriving)
        return;
    }
    if (st.destroyed()) {
        // its ship destroyed in its own game: ours dies here too (an explosion; no cargo: its real pods are its game's)
        p.deadUntil = now_ms() + 5000;
        p.reported = false;
        p.pending = false;
        if (p.obj && p.parked && priv_ship_alive(p.obj, p.type)) {
            release_obj(p.obj);         // (far off where we kept it: quietly)
        } else if (p.obj && priv_ship_alive(p.obj, p.type)) {
            if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(p.obj, p.type));
            priv_hold_ai(priv_ship_controller(p.obj), false);
            priv_ship_kill(p.obj);
            wclog(1, "Privateer: pilot %d's ship destroyed, as its game says", seat + 1);
        }
        p.obj = 0;
    }
}

void take_pod_taken(const PrivPodTaken &t);

// A pilot's guns (PrivGuns: section 38), kept for its copy here (given them at the frame)
void take_guns(int seat, const PrivGuns &pg) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self || g_net->crew) return;
    std::vector<std::string> guns;
    for (int i = 0; i < pg.gun_size() && guns.size() < 16; i++) {
        if (pg.gun(i).size() == kGunBytes) guns.push_back(pg.gun(i));
    }
    Pilot &p = g_net->pilots[seat];
    if (guns != p.guns) {
        p.guns = guns;
        p.gunsSerial++;
        std::string names;
        for (size_t i = 0; i < guns.size(); i++) {
            names += (i ? ", " : "") + std::string(guns[i].c_str() + 8, strnlen(guns[i].c_str() + 8, 8));
            if (guns[i][0x22]) names += " (turret)";
            if (!guns[i][0x35]) names += " (off)";
        }
        wclog(1, "Privateer: pilot %d's guns: %s", seat + 1, names.empty() ? "none" : names.c_str());
    }
}

// (an open room) a hub's answer from seat 0 -- a crew's room, or a host on an older page that relays: we are its guest
// from now on, as before open rooms (our other links let go)
void become_hubs_guest(Peer *hub) {
    for (size_t i = 0; i < g_net->peers.size();) {
        if (g_net->peers[i] == hub) { i++; continue; }
        delete g_net->peers[i];
        g_net->peers.erase(g_net->peers.begin() + i);
    }
    delete g_net->listener;
    g_net->listener = NULL;
    g_net->mesh = false;
    g_net->host = false;
    for (int s = 0; s < kMaxSeats; s++) g_net->pilots[s] = Pilot();
    wclog(1, "Privateer: pilot 1 runs this room as its hub (a crew's room, or an older page): its guest from now on");
}

// (an open room) a pilot's hello: who it is; its friendly fire rule the room's when it is the lowest seat heard
void take_mesh_hello(Peer *p, const PrivHello &h) {
    if (p->hello) {
        return;
    }
    // (alone until now -- come in, back from being away, or our links all made again: the room's table, if the room
    // has one, is with the others; listened for before we decide)
    bool alone = true;
    for (size_t i = 0; i < g_net->peers.size() && alone; i++) {
        alone = !(g_net->peers[i] != p && g_net->peers[i]->hello && g_net->peers[i]->conn.is_open());
    }
    if (alone) g_net->listenSince = PIC_FullIndex();
    p->hello = true;
    p->helloAt = PIC_FullIndex();
    p->callsign = wc_shown_text(h.callsign(), kWcCallsignMost);     // (another player's bytes, of any length)
    const int seat = p->player;
    Pilot &q = g_net->pilots[seat];
    q.callsign = p->callsign;
    parse_face(h.face(), q.cast, q.faceId);
    if (h.has_friendly_fire() && h.friendly_fire() <= 2 && seat < g_net->ffSeat) {
        g_net->ffSeat = seat;
        if (g_net->friendlyFire != (int)h.friendly_fire()) {
            g_net->friendlyFire = (int)h.friendly_fire();
            wclog(1, "Privateer: friendly fire in this room (pilot %d's rule, the lowest seat's): %s", seat + 1, ff_name(g_net->friendlyFire));
        }
        const int w = h.waves() <= (Bit32u)kWavesHard ? (int)h.waves() : kWavesMedium;     // (an older page's hello has none: medium)
        if (g_net->waves != w) {
            g_net->waves = w;
            wclog(1, "Privateer: waves in this room (pilot %d's rule, the lowest seat's): %s", seat + 1, waves_name(g_net->waves));
        }
    }
    send_hello(p);
    // where we are, to the newcomer (everybody else has it)
    NetworkMessage out;
    *out.mutable_priv_presence() = own_presence(WHY_HELLO);
    p->conn.send(out);
    // and the nav points' owners as we know them: a newcomer of a lower seat decides from then on, with the round's
    // table as it was (said even empty by the decider: the newcomer need not wait for it)
    if (!g_net->owners.empty() || deciding() || PIC_FullIndex() - g_net->ownersAt < kOwnersEveryMs + 1000) send_owners(p);
    tell(p->callsign + " is in the room as pilot " + std::to_string(seat + 1) + (h.mesh() ? "" : " (an older page: it hears only pilot 1)"));
}

void handle(Peer *p, NetworkMessage &msg) {
    p->heardAt = PIC_FullIndex();
    if (msg.has_priv_hello() && g_net->mesh) {
        const PrivHello &h = msg.priv_hello();
        if (h.mesh() || !h.has_player() || p->player != 0) {
            take_mesh_hello(p, h);
            return;
        }
        become_hubs_guest(p);       // (and on, as its guest, below)
    }
    if (msg.has_priv_hello()) {
        const PrivHello &h = msg.priv_hello();
        // (another player's bytes, of any length: kept, shown and logged as a callsign's printable characters)
        const std::string callsign = wc_shown_text(h.callsign(), kWcCallsignMost);
        if (g_net->host) {
            if (p->hello) {
                return;
            }
            const int player = free_player();
            if (player < 0) {
                wclog(1, "Privateer: %s came in with no seat left: turned away", callsign.c_str());
                p->conn.close();
                return;
            }
            p->player = player;
            p->callsign = callsign;
            p->hello = true;
            g_net->pilots[player].callsign = callsign;
            parse_face(h.face(), g_net->pilots[player].cast, g_net->pilots[player].faceId);
            NetworkMessage reply;
            reply.mutable_priv_hello()->set_callsign(g_net->callsign);
            reply.mutable_priv_hello()->set_player((Bit32u)player);
            reply.mutable_priv_hello()->set_seats((Bit32u)g_net->seats);
            reply.mutable_priv_hello()->set_face(own_face());
            reply.mutable_priv_hello()->set_friendly_fire((Bit32u)g_net->friendlyFire);
            reply.mutable_priv_hello()->set_waves((Bit32u)g_net->waves);
            reply.mutable_priv_hello()->set_crew(g_net->crew ? 1 : 0);
            p->conn.send(reply);
            if (g_net->crew) {
                // (the pilot's ship as last launched, should the newcomer launch into a flight under way)
                std::string file;
                int hull = 0;
                const unsigned serial = priv_crew_own_ship(&file, &hull);
                if (serial) {
                    NetworkMessage ship;
                    PrivCrewShip *cs = ship.mutable_priv_crew_ship();
                    cs->set_player(0);
                    cs->set_hull((Bit32u)hull);
                    cs->set_file(file);
                    cs->set_serial(serial);
                    p->conn.send(ship);
                }
            }
            // (everybody known so far, to the newcomer: their presences as the host has them)
            for (int s = 0; s < kMaxSeats; s++) {
                const Pilot &q = g_net->pilots[s];
                if (s == 0 || s == player || !q.known) {
                    continue;
                }
                NetworkMessage out;
                PrivPresence *pr = out.mutable_priv_presence();
                pr->set_player((Bit32u)s);
                pr->set_callsign(q.callsign);
                pr->set_flying(q.flying);
                pr->set_system(q.system);
                pr->set_x((Bit32s)q.x);
                pr->set_y((Bit32s)q.y);
                pr->set_z((Bit32s)q.z);
                pr->set_why(WHY_HELLO);
                pr->set_face(q.cast + ":" + std::to_string(q.faceId));
                p->conn.send(out);
            }
            g_pendingWhy = WHY_HELLO;      // (ours to everybody, the newcomer with them)
            char line[160];
            if (g_net->crew) snprintf(line, sizeof(line), "%s joined: %s", p->callsign.c_str(), player <= 2 ? (player == 1 ? "the gunner of turret 1" : "the gunner of turret 2") : "a passenger");
            else snprintf(line, sizeof(line), "%s joined as pilot %d of %d", p->callsign.c_str(), player + 1, g_net->seats);
            notice(line);
        } else {
            p->callsign = callsign;
            p->hello = true;
            g_net->self = h.has_player() ? (int)h.player() : 1;
            g_net->pilots[0].callsign = callsign;
            parse_face(h.face(), g_net->pilots[0].cast, g_net->pilots[0].faceId);
            if (h.has_seats() && h.seats() >= 2) {
                g_net->seats = (int)h.seats();
            }
            if (h.has_friendly_fire() && h.friendly_fire() <= 2) {
                g_net->friendlyFire = (int)h.friendly_fire();
                wclog(1, "Privateer: friendly fire in this room (the host's rule): %s", ff_name(g_net->friendlyFire));
            }
            g_net->waves = h.waves() <= (Bit32u)kWavesHard ? (int)h.waves() : kWavesMedium;
            wclog(1, "Privateer: waves in this room (the host's rule): %s", waves_name(g_net->waves));
            g_net->crew = h.crew() == 1;
            priv_crew_role(g_net->crew ? 2 : 0, g_net->self);
            g_pendingWhy = WHY_HELLO;
            char line[160];
            if (g_net->crew) snprintf(line, sizeof(line), "Aboard %s's ship as its crew: launch after your pilot does", p->callsign.c_str());
            else snprintf(line, sizeof(line), "In %s's room as pilot %d of %d", p->callsign.c_str(), g_net->self + 1, g_net->seats);
            notice(line);
        }
    } else if (msg.has_priv_presence()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_presence().has_player(), msg.priv_presence().player());
        take_presence(msg.priv_presence(), seat);
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_presence() = msg.priv_presence();
            out.mutable_priv_presence()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send(out);
                }
            }
        }
    } else if (msg.has_priv_state()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_state().has_player(), msg.priv_state().player());
        take_state(msg.priv_state(), seat);
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_state() = msg.priv_state();
            out.mutable_priv_state()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    if (msg.priv_state().destroyed()) to->conn.send(out); else to->conn.send_best_effort(out);
                }
            }
        }
    } else if (msg.has_priv_owners()) {
        // (a star's guest: the hub's word.  An open room: the decider's, or a lower seat's (one passed over, speaking
        // again: it decides again); while we listen (come in, back from being away) the table of the one deciding --
        // the others' copies may be older than it)
        if (p->hello && g_net->mesh) {
            p->ownersAt = PIC_FullIndex();
            if (p->quiet) {
                p->quiet = false;
                wclog(1, "Privateer: pilot %d says who runs the nav points again", p->player + 1);
            }
            if (!deciding() && (listening() ? msg.priv_owners().decider() : p->player <= decider_seat())) {
                take_owners(msg.priv_owners());
                g_net->ownersHeardAt = PIC_FullIndex();
            }
        } else if (p->hello && !g_net->host && !deciding()) {
            take_owners(msg.priv_owners());
            g_net->ownersHeardAt = PIC_FullIndex();
        }
    } else if (msg.has_priv_scene()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_scene().has_player(), msg.priv_scene().player());
        take_scene(msg.priv_scene(), seat);
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_scene() = msg.priv_scene();
            out.mutable_priv_scene()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send_best_effort(out);
                }
            }
        }
    } else if (msg.has_priv_hit()) {
        if (!p->hello) {
            return;
        }
        const PrivHit &h = msg.priv_hit();
        if ((int)h.owner() == g_net->self) {
            take_hit(h);
        } else if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_hit() = h;
            out.mutable_priv_hit()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open() && to->player == (int)h.owner()) {
                    to->conn.send(out);
                }
            }
        }
    } else if (msg.has_priv_extras()) {
        if (!p->hello) {
            return;
        }
        const PrivExtras &e = msg.priv_extras();
        if ((int)e.to() == g_net->self) {
            take_extras(e, seat_of(p, e.has_player(), e.player()));
        } else if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_extras() = e;
            out.mutable_priv_extras()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open() && to->player == (int)e.to()) {
                    to->conn.send(out);
                }
            }
        }
    } else if (msg.has_priv_pod_taken()) {
        if (!p->hello) {
            return;
        }
        PrivPodTaken t = msg.priv_pod_taken();
        if (g_net->mesh) {
            t.set_player((Bit32u)p->player);
        } else if (g_net->host) {
            t.set_player((Bit32u)p->player);
            if ((int)t.owner() != g_net->self) {
                NetworkMessage out;
                *out.mutable_priv_pod_taken() = t;
                for (size_t i = 0; i < g_net->peers.size(); i++) {
                    Peer *q = g_net->peers[i];
                    if (q->hello && q->conn.is_open() && q->player == (int)t.owner()) q->conn.send(out);
                }
                return;
            }
        }
        take_pod_taken(t);
    } else if (msg.has_priv_shot()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_shot().has_player(), msg.priv_shot().player());
        take_shot(seat, msg.priv_shot());
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_shot() = msg.priv_shot();
            out.mutable_priv_shot()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send_best_effort(out);
                }
            }
        }
    } else if (msg.has_priv_reflect()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_reflect().has_player(), msg.priv_reflect().player());
        take_reflect(seat, (int)msg.priv_reflect().count());
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_reflect() = msg.priv_reflect();
            out.mutable_priv_reflect()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send_best_effort(out);
                }
            }
        }
    } else if (msg.has_priv_missile()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_missile().has_player(), msg.priv_missile().player());
        take_missile(seat, msg.priv_missile());
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_missile() = msg.priv_missile();
            out.mutable_priv_missile()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    // (its end as surely as the link allows: a copy left flying would burst on nothing)
                    if (msg.priv_missile().alive()) to->conn.send_best_effort(out); else to->conn.send(out);
                }
            }
        }
    } else if (msg.has_priv_guns()) {
        if (!p->hello) {
            return;
        }
        const int seat = seat_of(p, msg.priv_guns().has_player(), msg.priv_guns().player());
        take_guns(seat, msg.priv_guns());
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_priv_guns() = msg.priv_guns();
            out.mutable_priv_guns()->set_player((Bit32u)p->player);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) to->conn.send(out);
            }
        }
    } else if (msg.has_priv_crew_ship()) {
        if (p->hello && !g_net->host && g_net->crew) {
            const PrivCrewShip &cs = msg.priv_crew_ship();
            priv_crew_take_ship(cs.file(), (int)cs.hull(), cs.serial());
        }
    } else if (msg.has_priv_crew_comm()) {
        if (p->hello && g_net->host && g_net->crew && p->player >= 1 && g_net->crewComms.size() < 8) {
            g_net->crewComms.push_back(std::make_pair(msg.priv_crew_comm().id(), (int)msg.priv_crew_comm().msg()));
        }
    } else if (msg.has_priv_crew_line()) {
        if (p->hello && !g_net->host && g_net->crew && g_net->crewLines.size() < 8) {
            // (the comm's line: printable as the pilot's game reads it, 120 characters there; kept a chat line's length at most)
            g_net->crewLines.push_back(std::make_pair(msg.priv_crew_line().id(), wc_shown_text(msg.priv_crew_line().text(), kWcChatMost)));
        }
    } else if (msg.has_priv_crew_key()) {
        if (p->hello && g_net->host && g_net->crew && p->player >= 1) priv_crew_take_key(p->player, (int)msg.priv_crew_key().key());
    } else if (msg.has_priv_turret()) {
        if (p->hello && g_net->host && g_net->crew && p->player >= 1) {
            const PrivTurret &t = msg.priv_turret();
            Bit32s m[9] = { 256, 0, 0, 0, 256, 0, 0, 0, 256 };
            for (int i = 0; i < 9 && i < t.m_size(); i++) m[i] = t.m(i);
            // (the turret it mans: the ship's first that is there for seat 1, the next for seat 2)
            for (int i = 0; i < t.volleys_size() && i < 32; i++) {     // (a gunner's game sends its last 4 at most)
                // (before the count: the volley that count shows is here when it is fired)
                const PrivVolley &pv = t.volleys(i);
                PrivVolleyData v;
                v.seq = pv.seq();
                v.stateMs = pv.state_ms();
                v.heldMs = pv.held_ms();
                v.n = std::min(4, pv.bolts_size() / 6);
                for (int b = 0; b < v.n; b++) for (int k = 0; k < 6; k++) v.bolt[b][k] = pv.bolts(6 * b + k);
                v.at = 0;
                priv_crew_take_volley((int)t.turret(), v);
            }
            priv_crew_take_turret((int)t.turret(), t.yaw(), t.pitch(), m, t.fire(), t.shots(), t.tractor(), t.tractor_id());
        }
    } else if (msg.has_chat()) {
        if (!p->hello) {
            return;
        }
        // (the line as the others get it too: printable, a callsign's and a chat line's length)
        msg.mutable_chat()->set_callsign(wc_shown_text(msg.chat().callsign(), kWcCallsignMost));
        msg.mutable_chat()->set_message(wc_shown_text(msg.chat().message(), kWcChatMost));
        take_chat(msg.chat(), direct() ? p->player : -1);
        if (g_net->host) {
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to != p && to->hello && to->conn.is_open()) {
                    to->conn.send(msg);
                }
            }
        }
    }
}

// (an open room) a link to every pilot in the room whose channel is up and who has none from us yet (each pair of the
// room's browsers is linked by lobbylink itself; a pilot that says something first is taken by the listener instead)
void link_mesh() {
#ifdef C_LOBBYLINK
    if (!g_lobby) return;
    for (int s = 0; s < g_net->seats && s < kMaxSeats; s++) {
        if (s == g_net->self) continue;
        bool have = false;
        for (size_t i = 0; i < g_net->peers.size() && !have; i++) {
            have = g_net->peers[i]->player == s && g_net->peers[i]->conn.is_open();
        }
        if (have || !g_lobby->peer_up(s)) continue;
        Stream *st = g_lobby->open_peer(s, 0);
        if (!st) continue;
        Peer *p = new Peer();
        p->player = s;
        p->conn.adopt(st);
        g_net->peers.push_back(p);
        wclog(1, "Privateer: linked with pilot %d", s + 1);
        send_hello(p);
    }
#endif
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
    for (size_t i = 0; i < g_net->peers.size();) {
        Peer *p = g_net->peers[i];
        if (p->conn.is_open()) {
            i++;
            continue;
        }
        if (p->hello) {
            // (an open room: whoever leaves, the room goes on -- said in the log alone, people come and go)
            if (g_net->mesh) tell(p->callsign + " (pilot " + std::to_string(p->player + 1) + ") left the room");
            else notice(p->callsign + (g_net->host ? " left the room" : " (the host) is gone: the room is closed"));
            if (p->player >= 0 && p->player < kMaxSeats) {
                g_net->pilots[p->player] = Pilot();
                Puppet &pp = g_net->puppets[p->player];
                pp.reported = false;    // (its ship parked at the next frame, kept)
                if (g_net->mesh) pp.release = true;     // (an open room: given back; its seat may be another's next)
                for (int k = 0; k < kNpcCap; k++) {
                    if (g_net->npcs[k].used && g_net->npcs[k].seat == p->player) g_net->npcs[k].at = -1e9;
                }
            }
        }
        delete p;
        g_net->peers.erase(g_net->peers.begin() + i);
    }
}

void shutdown() {
    if (!g_net) {
        return;
    }
    wclog(1, "Privateer: session closed");
    priv_crew_role(0, 0);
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

}  // namespace

void priv_session_event(int why) {
    if (g_pendingWhy < 0 || why == WHY_JUMP || why == WHY_LAND || why == WHY_LAUNCH) {
        g_pendingWhy = why;
    }
}

void priv_session_tick() {
    const double now = PIC_FullIndex();
    if (g_noticeAt >= 0 && now - g_noticeAt > kNoticeMs) {
        g_noticeAt = -1;
        incoming_text = "";
    }
    if (!priv_found()) {
        shutdown();
        return;
    }
    // Our own occasions, seen here whatever the network does: a launch, a landing, a jump (the system's name changed).
    const bool flying = priv_in_flight();
    if (flying) {
        const std::string sys = priv_system_name();
        if (!sys.empty() && sys != g_system) {
            const bool jumped = !g_system.empty() && (g_wasFlying || g_outOfFlightAt >= 0);
            g_system = sys;
            if (jumped) {
                // a new system, a new scene: the old one's ships (ours among them) are the game's to free; what we
                // had queued for them is dropped
                if (g_net) {
                    forget_puppets("a jump");
                }
                priv_session_event(WHY_JUMP);
            }
        }
    }
    {
        // (the player's ship object, its weapons and damage model as the frames go: what a jump makes anew -- logged)
        static Bit16u shipWas;
        static Bit32u weaponsWas, modelWas;
        const Bit16u ship = flying ? priv_player_ship() : 0;
        const Bit32u weapons = ship ? ((Bit32u)priv_r16((Bit16u)(ship + 0x50)) << 16 | priv_r16((Bit16u)(ship + 0x4E))) : 0;
        const Bit32u model = ship ? ((Bit32u)priv_r16((Bit16u)(ship + 0x58)) << 16 | priv_r16((Bit16u)(ship + 0x56))) : 0;
        if (ship && shipWas && (ship != shipWas || weapons != weaponsWas || model != modelWas)) {
            wclog(1, "Privateer: our ship's object made anew in flight: ds:%04X -> ds:%04X, its weapons %04X:%04X -> %04X:%04X, its model %04X:%04X -> %04X:%04X",
                  shipWas, ship, weaponsWas >> 16, weaponsWas & 0xFFFF, weapons >> 16, weapons & 0xFFFF, modelWas >> 16, modelWas & 0xFFFF, model >> 16, model & 0xFFFF);
        }
        shipWas = ship;
        weaponsWas = weapons;
        modelWas = model;
    }
    if (flying != g_wasFlying) {
        wclog(2, "Privateer: in flight %s at %.2f s (ship ds:%04X, record ds:%04X; base %u of system %u)", flying ? "from" : "no longer", now / 1000.0,
              priv_player_ship(), priv_r16(0x66B2), priv_r8(0x6556), priv_r8(0x6557));
        if (flying && g_outOfFlightAt >= 0) {
            g_outOfFlightAt = -1;           // (back within a jump's gap: the flight goes on -- a jump, told above)
        } else if (flying) {
            priv_session_event(WHY_LAUNCH);
        } else {
            g_outOfFlightAt = now;          // (told as a landing once it lasts)
        }
        g_wasFlying = flying;
        if (!flying && g_net) {
            forget_puppets("out of flight");
            g_net->flightShip = 0;
        }
    }
    if (!flying && g_outOfFlightAt >= 0 && (now - g_outOfFlightAt >= kFlightGapMs || now < g_outOfFlightAt)) {
        g_outOfFlightAt = -1;
        priv_session_event(WHY_LAND);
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
    if (g_net->mesh) {
        // (an open room) back from being away: the wall clock jumped between two of our polls -- the computer asleep, the
        // page frozen -- while the game's own clock stood still.  The others went on without us (the next seat decided):
        // their table is listened for before we decide again, and where we are goes out at once.
        static double wallWas = 0;
        const double wall = (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (wallWas > 0 && wall - wallWas > kAwayMs) {
            g_net->listenSince = now;
            priv_session_event(WHY_HELLO);
            wclog(1, "Privateer: back after %.0f s away: the room's table of the nav points listened for before we decide", (wall - wallWas) / 1000.0);
        }
        wallWas = wall;
#ifdef C_LOBBYLINK
        // the page joined the room again (web/wc.js resumeRoom: after a sleep, a lost connection) and our seat was
        // another's by then (a full room's newcomer took it): every link made anew, from our new seat
        const int seat = g_lobby ? g_lobby->self_id() : g_net->self;
        if (seat != g_net->self && seat >= 0 && seat < kMaxSeats) {
            wclog(1, "Privateer: the room joined again as pilot %d (we were pilot %d): every link made anew", seat + 1, g_net->self + 1);
            for (size_t i = 0; i < g_net->peers.size(); i++) g_net->peers[i]->conn.close();
            g_net->self = seat;
            g_net->pilots[seat] = Pilot();
            g_net->pilots[seat].callsign = g_net->callsign;
            g_net->ffSeat = seat;
            g_net->listenSince = now;
            g_net->deciderSeat = -1;
            priv_crew_role(0, seat);
            char line[96];
            snprintf(line, sizeof(line), "Back in %s as pilot %d of %d", g_lobby->code().c_str(), seat + 1, g_net->seats);
            notice(line);
            priv_session_event(WHY_HELLO);
        }
#endif
    }
    if ((g_net->host || g_net->mesh) && g_net->listener) {
        for (int n = 0; n < 4; n++) {
            Stream *s = g_net->listener->accept(false);
            if (!s) {
                break;
            }
            Peer *p = new Peer();
            if (g_net->mesh) p->player = s->room_seat();
            p->conn.adopt(s);
            g_net->peers.push_back(p);
            wclog(1, "Privateer: a %s at %s", g_net->mesh ? "pilot" : "guest", s->describe().c_str());
            if (g_net->mesh) {
                if (p->player < 0 || p->player >= kMaxSeats || p->player == g_net->self) p->conn.close();
                else send_hello(p);
            }
        }
    }
    if (g_net->mesh && now - g_net->linkedAt >= kLinkEveryMs) {
        g_net->linkedAt = now;
        link_mesh();
    }
    poll_peers();
    if (!g_net->host && !g_net->mesh && g_net->peers.empty()) {
        shutdown();     // (the host gone: tried again later, as at the start)
        return;
    }
    // our nav sphere, an occasion when it changes
    if (priv_in_flight()) {
        Bit32s pos[3];
        priv_player_pos(pos);
        const int nav = priv_nav_at(pos);
        if (nav != g_net->nav) {
            wclog(1, "Privateer: %s nav %d (was %d)", nav >= 0 ? "at" : "left", nav >= 0 ? nav : g_net->nav, g_net->nav);
            g_net->nav = nav;
            g_net->navSince = now;
            priv_session_event(WHY_NAV);
        }
    } else if (g_net->nav >= 0) {
        g_net->nav = -1;
    }
    // our missions' nav points, told when they change (read at the frame in flight: a mission taken at a base shows
    // after the launch; the others reserve those nav points for us)
    static unsigned toldMissions;
    if (priv_mission_navs() != toldMissions) {
        toldMissions = priv_mission_navs();
        priv_session_event(WHY_NAV);
    }
    if (g_net->mesh) {
        // the decider as we have it: one whose table has not come for kQuietMs since it became so (or since its last) is
        // passed over until it speaks again (asleep, its link not yet given up); the next seat's turn then begins
        const int d = decider_seat();
        if (d != g_net->deciderSeat) {
            g_net->deciderSeat = d;
            g_net->deciderSince = now;
        }
        Peer *dp = d != g_net->self ? peer_of(d) : NULL;
        if (dp && now - std::max(dp->ownersAt, std::max(dp->helloAt, g_net->deciderSince)) > kQuietMs) {
            dp->quiet = true;
            wclog(1, "Privateer: pilot %d has not said who runs the nav points for %d s: passed over until it does", d + 1, (int)(kQuietMs / 1000));
        }
    }
    if (g_net->mesh) {
        static int saidDecider = -2;
        const int d = deciding() ? g_net->self : decider_seat() == g_net->self ? -2 : decider_seat();     // (-2: ours soon)
        if (d != saidDecider && (d != -2 || saidDecider == g_net->self)) {
            saidDecider = d;
            if (d == -2) wclog(1, "Privateer: we are the lowest seat here: the room's table of the nav points listened for before we decide");
            else if (d == g_net->self) wclog(1, "Privateer: we decide the nav points' owners now (the lowest seat here%s)",
                                         g_net->ownersHeardAt >= g_net->listenSince ? ", the room's table heard" : "");
            else wclog(1, "Privateer: pilot %d decides the nav points' owners", d + 1);
        }
    }
    if (deciding() && now - g_net->decidedAt >= kDecideEveryMs) {
        g_net->decidedAt = now;
        bool changed = false;
        decide_owners(now, changed);
        if (changed || now - g_net->ownersAt >= kOwnersEveryMs) {
            send_owners();
        }
    }
    if (g_net->crew && g_net->host) {
        std::string file;
        int hull = 0;
        const unsigned serial = priv_crew_own_ship(&file, &hull);
        if (serial && serial != g_net->crewShipSent) {
            g_net->crewShipSent = serial;
            NetworkMessage ship;
            PrivCrewShip *cs = ship.mutable_priv_crew_ship();
            cs->set_player(0);
            cs->set_hull((Bit32u)hull);
            cs->set_file(file);
            cs->set_serial(serial);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send(ship);
            }
            wclog(1, "Privateer: crew: our ship told to the gunners (launch %u, hull %d, %u bytes)", serial, hull, (unsigned)file.size());
        }
    }
    if (g_pendingWhy >= 0) {
        const int why = g_pendingWhy;
        g_pendingWhy = -1;
        send_presence(why);
        if (why == WHY_JUMP || why == WHY_LAUNCH) {
            g_sameSystemAt = -1e9;          // (who is here, at once)
        }
    } else if (now - g_net->sentAt >= kPresenceEveryMs) {
        send_presence(WHY_PERIOD);
    } else if (g_net->mesh && flying && g_net->sentFlying && now - g_net->sentAt >= kMovedEveryMs) {
        // far from where our last presence said (the autopilot's drop, an afterburner's run): said again now, so that the
        // pilots where we are now hear it at once (the ships near us are shown to the pilots near us)
        Bit32s pos[3];
        priv_player_pos(pos);
        const double dx = pos[0] - g_net->sentX, dy = pos[1] - g_net->sentY, dz = pos[2] - g_net->sentZ;
        if (sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMetre > kMovedMetres) send_presence(WHY_MOVED);
    }
    // who shares our system: said when that changes (a pilot in or out), else once a minute while somebody does
    static std::string lastWho;
    std::string who;
    for (int s = 0; s < kMaxSeats; s++) {
        if (s != g_net->self && g_net->pilots[s].known && distance_to(g_net->pilots[s]) >= 0) {
            who += (char)('0' + s);
        }
    }
    if ((who != lastWho || now - g_sameSystemAt >= kSameSystemEveryMs) && priv_in_flight()) {
        g_sameSystemAt = now;
        lastWho = who;
        const std::string line = same_system_line();
        if (!line.empty()) {
            tell(line);
        }
    }
}

namespace {

// The NPC type the game makes a player's ship as, by the player's appearance.
const char *type_of(const std::string &appearance) {
    for (int id = 1; const PrivAddedShip *s = priv_added_ship_by_id(id); id++) if (appearance == s->appearance) return s->type;
    if (appearance == "TUG") return "ORIOTYPE";
    if (appearance == "FIGHTER") return "CENTTYPE";
    if (appearance == "MERCHANT") return "GLXYTYPE";
    return "TARSTYPE";
}

// The governor's view of the near heap: the lowest free of each second, the last kLowWindows of them
struct HeapWindows {
    double start;
    int low;                    // this second's
    int past[kLowWindows];      // the seconds before (1 << 30: none)
    double releasedAt, createdAt;
    int released;               // puppets given back in this flight
    int lowSinceRelease;        // the lowest since the last give-back (what the next one is decided on)
    HeapWindows() : start(-1e9), low(1 << 30), releasedAt(-1e9), createdAt(-1e9), released(0), lowSinceRelease(1 << 30) {
        for (int i = 0; i < kLowWindows; i++) past[i] = 1 << 30;
    }
} g_heap;

void heap_windows_frame(double now) {
    const int low = priv_near_heap_low_take();
    if (low >= 0 && low < g_heap.low) g_heap.low = low;
    if (low >= 0 && low < g_heap.lowSinceRelease) g_heap.lowSinceRelease = low;
    if (now - g_heap.start >= 1000 || now < g_heap.start) {
        for (int i = kLowWindows - 1; i > 0; i--) g_heap.past[i] = g_heap.past[i - 1];
        g_heap.past[0] = g_heap.low;
        g_heap.low = 1 << 30;
        g_heap.start = now;
    }
}

int heap_low_recent(int seconds) {
    int low = g_heap.low;
    for (int i = 0; i < seconds && i < kLowWindows; i++) {
        if (g_heap.past[i] < low) low = g_heap.past[i];
    }
    return low;
}

// Room in the game's near heap for one more ship of ours: the last seconds' low kCreateFloor above its cost, and now's
// too (logged when there is none, every 10 s)
bool room_for_a_ship(const char *whose, int bytes = kShipNearBytes) {
    // one at a time: a spawn queued and not yet made has not shown in the heap yet
    const double now = PIC_FullIndex();
    if (now - g_heap.createdAt < kCreateEveryMs || now - g_heap.releasedAt < kCreateAfterReleaseMs) {
        return false;
    }
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].pending) return false;
    }
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].pending) return false;
    }
    int total, largest, blocks;
    const bool known = priv_near_heap_read(total, largest, blocks);
    const int recent = heap_low_recent(kLowWindows);
    if (known && total - bytes >= kCreateFloor && (recent >= (1 << 30) || recent - bytes >= kCreateFloor)) {
        g_heap.createdAt = now;
        return true;
    }
    static double saidAt = -1e9;
    if (PIC_FullIndex() - saidAt > 10000) {
        saidAt = PIC_FullIndex();
        wclog(1, "Privateer: no room in the game's memory for %s (near heap free %d, the last %d s' low %d, wanted %d over its %d bytes): not shown",
              whose, known ? total : -1, (int)kLowWindows, recent < (1 << 30) ? recent : -1, (int)kCreateFloor, bytes);
    }
    return false;
}

std::vector<std::vector<Bit8u> > cargo_records(const NpcPuppet &p) {
    std::vector<std::vector<Bit8u> > out;
    for (size_t r = 0; r < p.cargo.size(); r++) out.push_back(std::vector<Bit8u>(p.cargo[r].begin(), p.cargo[r].end()));
    return out;
}

void puppet_made(int seat, Bit16u obj) {
    if (!g_net || seat < 0 || seat >= kMaxSeats) {
        return;
    }
    Puppet &p = g_net->puppets[seat];
    p.pending = false;
    if (!obj) {
        wclog(1, "Privateer: pilot %d's ship could not be made", seat + 1);
        return;
    }
    p.type = priv_ship_type(obj);
    p.made = p.appearance.empty() ? "CLUNKER" : p.appearance;
    p.parked = false;
    if (!priv_hold_ai(priv_ship_controller(obj), true)) {
        // (its AI cannot be held: it would fly as it likes; taken away again)
        if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(obj, p.type));
        release_obj(obj);
        wclog(1, "Privateer: pilot %d's ship could not be held: not shown", seat + 1);
        return;
    }
    p.obj = obj;
    const std::string who = g_net->pilots[seat].callsign.empty() ? "a pilot" : g_net->pilots[seat].callsign;
    std::string kind = p.appearance == "TUG" ? "Orion" : p.appearance == "FIGHTER" ? "Centurion" : p.appearance == "MERCHANT" ? "Galaxy" : "Tarsus";
    for (int id = 1; const PrivAddedShip *s = priv_added_ship_by_id(id); id++) if (p.appearance == s->appearance) kind = s->name;
    tell(who + "'s " + kind
         + " is in your space");
    wclog(2, "Privateer: pilot %d's ship is ds:%04X (type ds:%04X, controller ds:%04X held)", seat + 1, obj, p.type, priv_ship_controller(obj));
}

// Provoked ships to turn on a pilot (turns_frame, below): this frame's, and the ones done this flight
struct TurnAsked { Bit16u ship; int seat; };
std::vector<TurnAsked> g_turnsAsked;                    // this frame's to do
std::vector<std::pair<Bit16u, int> > g_turnsDone;       // (ship, seat) turned this flight: once
// Ships of ours held on a pilot (see turns_frame)
struct Hold {
    Bit16u ship, modelOff, modelSeg;    // (the ship as it was when held: an object may be another ship's later)
    int seat;                           // (-1: our own player took it back; kept for the switch's time alone)
    double since;                       // (emulated ms)
    int anger;                          // its pilot's anger at our own player, as last read
};
std::vector<Hold> g_holds;

void forget_puppets(const char *why) {
    priv_calls_flush(why);
    missiles_forget();
    priv_wings_flight_changed();
    g_net->sharesPending.clear();
    g_net->extrasToMake.clear();
    g_net->extraSpawning = false;
    bool any = false;
    for (int s = 0; s < kMaxSeats; s++) {
        Puppet &p = g_net->puppets[s];
        any = any || p.obj;
        p.obj = 0;
        p.type = 0;
        p.pending = false;
        p.parked = false;
    }
    for (int k = 0; k < kNpcCap; k++) {
        any = any || g_net->npcs[k].obj;
        g_net->npcs[k] = NpcPuppet();
    }
    g_net->tracks.clear();
    g_net->podsTaken.clear();
    g_net->podsGone.clear();
    g_net->dying.clear();
    g_net->quiet.clear();
    g_turnsAsked.clear();
    g_turnsDone.clear();
    g_holds.clear();
    priv_hold_ai_none();
    if (any) {
        wclog(2, "Privateer: the puppets forgotten (%s)", why);
    }
}

// The seat of the pilot our targeting system is on by our choice (-1: none, not a pilot's ship, or not chosen).  The
// game targets the nearest ship by itself (measured: two pilots launched together each had the other targeted at once,
// nobody pressing T), so only a target the pilot took with the T key counts: the one the targeting system holds within
// a second of a T press, for as long as it stays on it.
int target_seat() {
    static Bit16u chosen, flight;
    if (priv_player_ship() != flight) {
        flight = priv_player_ship();
        chosen = 0;             // (a new flight: nothing chosen yet)
    }
    const Bit16u t = priv_player_target();
    if (PIC_FullIndex() - priv_controls_target_key_at() < 1000.0) chosen = t;
    if (t != chosen) return -1;
    for (int s = 0; t && s < kMaxSeats; s++) {
        if (s != g_net->self && g_net->puppets[s].obj == t) return s;
    }
    return -1;
}

void send_state(double now) {
    Bit32s pos[3], m[9];
    priv_player_pos(pos);
    priv_player_matrix(m);
    NetworkMessage msg;
    PrivState *st = msg.mutable_priv_state();
    st->set_player((Bit32u)g_net->self);
    st->set_frame(++g_net->frame);
    st->set_system(g_system);
    st->set_x(pos[0]);
    st->set_y(pos[1]);
    st->set_z(pos[2]);
    for (int i = 0; i < 9; i++) {
        st->add_m(m[i]);
    }
    if (const PrivAddedShip *added = priv_added_ship()) {
        st->set_appearance(priv_hull_appearance(added->hull));
        st->set_added_ship((Bit32u)added->id);
    } else {
        st->set_appearance(priv_player_appearance());
    }
    st->set_afterburner(priv_ship_afterburner(priv_player_ship()));
    if (g_net->crew && priv_crew_pilot()) {
        const Bit32s e = priv_ship_energy(NULL);
        if (e >= 0) st->set_energy(e);      // (the crew's copies of the ship draw on our pool)
        st->set_ms((Bit32u)PIC_FullIndex());  // (echoed in a gunner's volleys: the link's time)
    }
    st->set_vx((Bit32s)g_net->vx);
    st->set_vy((Bit32s)g_net->vy);
    st->set_vz((Bit32s)g_net->vz);
    {
        const int ts = target_seat();
        static int told = -2;
        if (ts != told) {
            told = ts;
            wclog(2, "Privateer: our targeting system is on %s", ts >= 0 ? ("pilot " + std::to_string(ts + 1) + "'s ship").c_str() : "no pilot's ship");
        }
        st->set_target_seat(ts);
    }
    Bit32s a[4], sh[4];
    priv_ship_armor(priv_player_ship(), a);
    priv_ship_shields(priv_player_ship(), sh);
    for (int k = 0; k < 4; k++) {
        st->add_armor(a[k]);
        st->add_shield(sh[k]);
    }
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open() && wants_our_space(g_net->peers[i]->player)) {
            g_net->peers[i]->conn.send_best_effort(msg);
        }
    }
    g_net->stateAt = now;
}

// The cast names our puppets keep a pointer to (an encounter ship's "PIR_DA"...): seven of 8 bytes in the program's
// usage line at DGROUP:0074, which no flight reads (its signature was checked at the load).
Bit16u cast_slot(const std::string &cast) {
    static std::string names[kCastSlots];
    for (int i = 0; i < kCastSlots; i++) {
        if (names[i] == cast) return (Bit16u)(kCastAt + 8 * i);
    }
    for (int i = 0; i < kCastSlots; i++) {
        if (names[i].empty()) {
            names[i] = cast;
            for (int k = 0; k < 8; k++) {
                priv_w8((Bit16u)(kCastAt + 8 * i + k), (Bit8u)(k < (int)cast.size() ? cast[k] : 0));
            }
            return (Bit16u)(kCastAt + 8 * i);
        }
    }
    return (Bit16u)kCastAt;      // (all seven taken: the first's)
}

NpcTrack *track_of(Bit16u obj, bool make) {
    for (size_t i = 0; i < g_net->tracks.size(); i++) {
        if (g_net->tracks[i].obj == obj) return &g_net->tracks[i];
    }
    if (!make || g_net->tracks.size() >= 48) return NULL;
    NpcTrack t = { obj, 0, 0, 0, -1e9, 0, 0, 0, -1e9 };
    g_net->tracks.push_back(t);
    return &g_net->tracks.back();
}

// A pilot's ship shown here (not one of the encounter ships, the pods)
bool is_pilot_obj(Bit16u obj) {
    for (int s = 0; obj && s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj == obj) return true;
    }
    return false;
}

bool is_puppet_obj(Bit16u obj) {
    for (size_t i = 0; i < g_net->dying.size(); i++) {
        if (g_net->dying[i].first == obj) return true;
    }
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj == obj) return true;
    }
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].obj == obj) return true;
    }
    return false;
}

// The bolt collector (the user, 2026-11-21: "Could we have a garbage collector that cleared active gunshots randomly
// if the limit exceeded 190? ... if we're already at 190 problems abound ... to give some head room in case ships
// spawn"; "I wonder if we could favor other-machine bolts to remove and then seconadrily non-player bolts ... but in
// the end the limit must be respected no matter whose bolt").  The game's list of kept pointers holds 200 and its
// 201st entry is the game's error 6281 and its end; every bolt keeps its shooter there, every AI its target, the comm
// its speaker.  Each frame, from kBoltGcAt entries on (170), bolts are retired (priv_bolts_retire: the game takes them out
// itself) -- enough to come down kBoltGcSlack under the mark, a bolt an entry: the copies of other machines' shots
// first (they are for show), then our game's other ships' bolts, our own ship's last, at random within each.  And the
// same when the game's near heap is nearly out (kBoltGcHeap free: a bolt is 82-116 bytes, and no room for one is the
// game's error 1303): a fight of many guns reaches that before the list fills.  WCPRIVBOLTGC=<n> sets the mark (a
// test's: a low one works the collector hard in an ordinary fight; "off": none), WCPRIVCOPYSTRESS=1 lifts the copies'
// own caps (a test's: the limits reached).
// (170 and 4,000, not the 190 first asked: these are read once a frame, and one frame of many guns adds entries and
// takes memory before the next look -- measured, 13 entries a frame in an ordinary 8-pilot fight; in the rapid-fire
// stress the list went from 176 to its 201st inside a frame, and with 2,500 the heap came down to 58 bytes)
// (and for the heap enough bolts to come back to kBoltGcHeapTo, by the free bytes or by the largest free block,
// whichever is worse: a 22-minute soak of the rapid-fire stress with only 8 bolts over the shortfall a frame ended one
// machine with error 1303 -- 800 bytes free, the largest block 134)
enum { kBoltGcAt = 170, kBoltGcSlack = 10, kBoltGcHeap = 4000, kBoltGcHeapTo = 6500, kBoltGcBlock = 1500, kBoltBytes = 90 };
struct BoltGc { int at; bool stress, off; int high, runs, retired, by[3], heapRuns; double toldAt; bool read; } g_boltGc =
    { kBoltGcAt, false, false, 0, 0, 0, { 0, 0, 0 }, 0, -1e9, false };
int bolt_rank(Bit16u shooter) {
    if (shooter && is_puppet_obj(shooter)) return 0;        // another machine's ship's (a copy)
    return shooter && shooter == priv_player_ship() ? 2 : 1;
}
void bolts_gc(double now) {
    BoltGc &g = g_boltGc;
    if (!g.read) {
        g.read = true;
        const char *env = getenv("WCPRIVBOLTGC");
        if (env && atoi(env) >= 20 && atoi(env) <= 199) g.at = atoi(env);
        g.off = env && strcmp(env, "off") == 0;             // (a test's: what the game does without)
        g.stress = getenv("WCPRIVCOPYSTRESS") && atoi(getenv("WCPRIVCOPYSTRESS")) != 0;
        if (g.at != kBoltGcAt || g.stress || g.off) {
            wclog(1, "Privateer: bolt collector %s%d kept pointers%s (a test's setting)", g.off ? "OFF; else from " : "from ", g.at,
                  g.stress ? ", the copies' caps lifted" : "");
        }
    }
    const int kept = priv_kept_pointers();
    if (kept > g.high) g.high = kept;
    if (g.off) return;
    int freeNow = -1, largest = -1, blocks = 0;
    if (!priv_near_heap_read(freeNow, largest, blocks)) freeNow = largest = -1;
    int n = kept >= g.at ? kept - (g.at - kBoltGcSlack) : 0;
    const bool forHeap = freeNow > 0 && (freeNow < kBoltGcHeap || largest < kBoltGcBlock);
    if (forHeap && (kBoltGcHeapTo - freeNow) / kBoltBytes + 8 > n) n = (kBoltGcHeapTo - freeNow) / kBoltBytes + 8;
    if (n <= 0) return;
    int by[3] = { 0, 0, 0 };
    const int did = priv_bolts_retire(n, bolt_rank, by);
    g.runs++;
    if (forHeap) g.heapRuns++;
    g.retired += did;
    for (int r = 0; r < 3; r++) g.by[r] += by[r];
    if (now - g.toldAt > 2000) {
        g.toldAt = now;
        wclog(1, "Privateer: bolt collector: %d of the game's 200 kept pointers (from %d on), near heap free %d, largest block %d (under %d): %d bolts retired (%d copies, "
              "%d our game's ships', %d our own); so far %d runs (%d for the heap), %d bolts (%d, %d, %d), the most kept %d", kept, g.at, freeNow, largest,
              (int)kBoltGcHeap, did, by[0], by[1], by[2], g.runs, g.heapRuns, g.retired, g.by[0], g.by[1], g.by[2], g.high);
    }
}

// Another pilot flying in our system within d metres of us.
bool somebody_within(double d) {
    for (int s = 0; s < kMaxSeats; s++) {
        if (s == g_net->self) continue;
        const double x = distance_to(g_net->pilots[s]);
        if (x >= 0 && x < d) return true;
    }
    return false;
}

// Our encounter ships to the others (the owner of the nav we are in): every ship of the scene that is not ours and
// not a puppet, within reach of us.
bool pod_taken(Bit32u id) {
    return std::find(g_net->podsTaken.begin(), g_net->podsTaken.end(), id) != g_net->podsTaken.end();
}

// Our game's own ships near us (a nav point's encounter where we own it; what came with us anywhere) and our cargo pods (expelled,
// or a ship's death's: section 13)
void send_scene(double now) {
    Bit16u ships[48], pods[16];
    const int n = priv_scene_ships(ships, 48);
    const int np = priv_scene_pods(pods, 16);
    const Bit16u own = priv_player_ship();
    Bit32s pos[3];
    priv_player_pos(pos);
    NetworkMessage msg;
    PrivScene *sc = msg.mutable_priv_scene();
    sc->set_player((Bit32u)g_net->self);
    sc->set_frame(++g_net->sceneFrame);
    sc->set_system(g_system);
    int sent = 0;
    for (int i = 0; i < np; i++) {
        const Bit16u o = pods[i];
        if (is_puppet_obj(o) || pod_taken(o)) continue;
        Bit32s p[3];
        priv_ship_pos(o, p);
        const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1])
                              + (double)(p[2] - pos[2]) * (p[2] - pos[2])) / kUnitsPerMetre;
        if (d > kStateMetres) continue;
        std::vector<std::vector<Bit8u> > records;
        int units = 0;
        if (!priv_pod_cargo(o, records, units)) continue;
        NpcTrack *t = track_of(o, true);
        if (t) {
            if (now > t->at && now - t->at < 1000) {
                const double dt = (now - t->at) / 1000.0;
                t->vx = (p[0] - t->x) / dt;
                t->vy = (p[1] - t->y) / dt;
                t->vz = (p[2] - t->z) / dt;
            }
            t->x = p[0]; t->y = p[1]; t->z = p[2]; t->at = now;
        }
        PrivNpc *c = sc->add_npc();
        c->set_id(o);
        c->set_type(priv_ship_type_name(o));
        c->set_appearance(priv_ship_appearance_name(o));
        c->set_cast(kPodCast);
        c->set_x(p[0]); c->set_y(p[1]); c->set_z(p[2]);
        if (t) { c->set_vx((Bit32s)t->vx); c->set_vy((Bit32s)t->vy); c->set_vz((Bit32s)t->vz); }
        c->set_alive(true);
        c->set_pod(true);
        for (size_t r = 0; r < records.size(); r++) c->add_cargo(std::string(records[r].begin(), records[r].end()));
        c->set_units((Bit32u)units);
        sent++;
    }
    // (a Steltek drone of ours is among the ships: shared by whichever machine runs it, the user: "if a steltek drone is
    // following a player it should spawn but not more than 1.  And it should target the lowest player number in that
    // region")
    if (!sent && !n) {
        return;             // (nothing of ours to tell)
    }
    for (int i = 0; i < n; i++) {
        const Bit16u o = ships[i];
        if (o == own || is_puppet_obj(o)) continue;
        Bit32s p[3], m[9], a[4];
        priv_ship_pos(o, p);
        const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1])
                              + (double)(p[2] - pos[2]) * (p[2] - pos[2])) / kUnitsPerMetre;
        if (d > kStateMetres) continue;
        priv_ship_matrix(o, m);
        priv_ship_armor(o, a);
        Bit32s sh[4];
        priv_ship_shields(o, sh);
        NpcTrack *t = track_of(o, true);
        if (t) {
            if (now > t->at && now - t->at < 1000) {
                const double dt = (now - t->at) / 1000.0;
                t->vx = (p[0] - t->x) / dt;
                t->vy = (p[1] - t->y) / dt;
                t->vz = (p[2] - t->z) / dt;
            }
            t->x = p[0]; t->y = p[1]; t->z = p[2]; t->at = now;
        }
        PrivNpc *c = sc->add_npc();
        c->set_id(o);
        c->set_type(priv_ship_type_name(o));
        c->set_appearance(priv_ship_appearance_name(o));
        c->set_cast(priv_ship_cast_name(o));
        c->set_x(p[0]); c->set_y(p[1]); c->set_z(p[2]);
        for (int k = 0; k < 9; k++) c->add_m(m[k]);
        if (t) { c->set_vx((Bit32s)t->vx); c->set_vy((Bit32s)t->vy); c->set_vz((Bit32s)t->vz); }
        c->set_alive(priv_ship_is_alive(o));
        for (int k = 0; k < 4; k++) c->add_armor(a[k]);
        for (int k = 0; k < 4; k++) c->add_shield(sh[k]);
        bool had = false;
        for (size_t j = 0; j < g_net->sentShips.size() && !had; j++) {
            PrivNet::SentShip &e = g_net->sentShips[j];
            if (e.id == o) {
                if (e.type != c->type()) e.died = false;        // (the same address, another ship: the old one was freed)
                e.type = c->type(); e.appearance = c->appearance(); e.cast = c->cast(); e.x = p[0]; e.y = p[1]; e.z = p[2]; e.at = now;
                if (!c->alive()) e.died = true;
                had = true;
            }
        }
        if (!had && g_net->sentShips.size() < 48) {
            PrivNet::SentShip e = { o, c->type(), c->appearance(), c->cast(), p[0], p[1], p[2], now, false };
            g_net->sentShips.push_back(e);
        }
    }
    // the ships sent lately and gone from our scene now, told for 2 s: dead when the game's dead-ship handler had them
    // (a ship can leave the scene at its first dead frame, replaced by its explosion: seg053:0AC1), else gone -- left
    // behind by an autopilot or a jump, the scene made anew -- which the others give back quietly (they exploded every
    // such ship as dead: the user's "random explosions" as another pilot left)
    for (size_t j = 0; j < g_net->sentShips.size(); ) {
        PrivNet::SentShip &e = g_net->sentShips[j];
        if (e.at >= now) { j++; continue; }             // (sent just now: still here)
        if (now - e.at > 2000) { g_net->sentShips.erase(g_net->sentShips.begin() + j); continue; }
        PrivNpc *c = sc->add_npc();
        c->set_id(e.id);
        c->set_type(e.type);
        c->set_appearance(e.appearance);
        c->set_cast(e.cast);
        c->set_x(e.x); c->set_y(e.y); c->set_z(e.z);
        c->set_alive(false);
        if (!e.died) c->set_gone(true);
        j++;
    }
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open() && wants_our_space(g_net->peers[i]->player)) {
            g_net->peers[i]->conn.send_best_effort(msg);
        }
    }
    g_net->sceneAt = now;
}

NpcPuppet *npc_of(int seat, Bit32u id, bool make) {
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].seat == seat && g_net->npcs[k].id == id) return &g_net->npcs[k];
    }
    if (!make) return NULL;
    for (int k = 0; k < kNpcCap; k++) {
        if (!g_net->npcs[k].used) {
            g_net->npcs[k] = NpcPuppet();
            g_net->npcs[k].used = true;
            g_net->npcs[k].seat = seat;
            g_net->npcs[k].id = id;
            return &g_net->npcs[k];
        }
    }
    return NULL;        // (a list has a cap: 12 encounter ships of others' at once; the game's near heap is some 30 KB)
}

// One drone a place: a drone of a lower seat's machine reported near our own (one our game made itself) makes ours its
// puppet -- our drone kept (the game's own object: its mission sees it live and die), its AI held, flown by the reports
void drone_adopt(int seat, const PrivNpc &c) {
    NpcPuppet *had = npc_of(seat, c.id(), false);
    if (had && had->obj) {
        return;
    }
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    for (int i = 0; i < n; i++) {
        const Bit16u d = ships[i];
        if (is_puppet_obj(d) || !priv_ship_is_alive(d) || priv_ship_type_name(d) != kDroneType) continue;
        Bit32s p[3];
        priv_ship_pos(d, p);
        const double dx = (double)p[0] - c.x(), dy = (double)p[1] - c.y(), dz = (double)p[2] - c.z();
        if (dx * dx + dy * dy + dz * dz > kDroneMetres * kDroneMetres * kUnitsPerMetre * kUnitsPerMetre) continue;
        NpcPuppet *np = npc_of(seat, c.id(), true);
        if (!np) return;
        np->obj = d;
        np->otype = priv_ship_type(d);
        np->type = c.type();
        np->appearance = c.appearance();
        np->cast = c.cast();
        np->parked = false;
        np->pending = false;
        priv_hold_ai(priv_ship_controller(d), true);
        wclog(1, "Privateer: our Steltek drone ds:%04X is now pilot %d's (one a place): its puppet here", d, seat + 1);
        return;
    }
}

// Our real drones (not puppets) given the lowest-numbered pilot within kDroneMetres as their target, each second
void drones_frame(double now) {
    static double at = -1e9;
    if (now - at < 1000) return;
    at = now;
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    for (int i = 0; i < n; i++) {
        const Bit16u d = ships[i];
        if (is_puppet_obj(d) || !priv_ship_is_alive(d) || priv_ship_type_name(d) != kDroneType) continue;
        Bit32s dp[3];
        priv_ship_pos(d, dp);
        Bit16u target = 0;
        int seat = -1;
        for (int s = 0; s < kMaxSeats && !target; s++) {
            const Bit16u ship = priv_session_pilot_ship(s);
            if (!ship || !priv_ship_is_alive(ship)) continue;
            Bit32s p[3];
            priv_ship_pos(ship, p);
            const double dx = (double)p[0] - dp[0], dy = (double)p[1] - dp[1], dz = (double)p[2] - dp[2];
            if (dx * dx + dy * dy + dz * dz <= kDroneMetres * kDroneMetres * kUnitsPerMetre * kUnitsPerMetre) { target = ship; seat = s; }
        }
        // (it was re-aimed at that pilot by writing its AI's target in the far heap: taken back, 2026-11-21, the user:
        // "This seems like a dangerous approach" -- the writes broke the heap: docs section 18; it chooses for itself)
        if (target) {
            static Bit16u saidFor;
            if (saidFor != target) {
                saidFor = target;
                wclog(1, "Privateer: the Steltek drone ds:%04X near pilot %d (the lowest here); its target is its own choice", d, seat + 1);
            }
        }
    }
}

void take_scene(const PrivScene &sc, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) {
        return;
    }
    const double now = PIC_FullIndex();
    // (a game's scene is 16 pods, 48 ships and 48 lately gone at most: 112; what a scene holds past 512 is left)
    for (int i = 0; i < sc.npc_size() && i < 512; i++) {
        const PrivNpc &c = sc.npc(i);
        // (its names are the game's, kShipNameMost characters at most: one with a longer name is no ship of a game's)
        if (c.type().size() > kShipNameMost || c.appearance().size() > kShipNameMost || c.cast().size() > kShipNameMost) continue;
        if (c.type() == kDroneType && seat < g_net->self) {
            drone_adopt(seat, c);
        }
        if (c.pod()) {
            bool gone = false;
            for (size_t g = 0; g < g_net->podsGone.size() && !gone; g++) {
                gone = g_net->podsGone[g].first == (((Bit32u)seat << 16) | c.id()) && now - g_net->podsGone[g].second < 5000;
            }
            if (gone) continue;
        }
        NpcPuppet *p = npc_of(seat, c.id(), c.alive() || c.pod());      // (a death told of a ship we never had: nothing made)
        if (!p) continue;
        p->at = now;
        p->type = c.type();
        p->appearance = c.appearance();
        p->cast = c.cast();
        p->x = c.x(); p->y = c.y(); p->z = c.z();
        p->vx = c.vx(); p->vy = c.vy(); p->vz = c.vz();
        for (int k = 0; k < 9 && k < c.m_size(); k++) p->m[k] = c.m(k);
        p->alive = c.alive();
        p->gone = !c.alive() && c.gone();
        for (int k = 0; k < 4 && k < c.armor_size(); k++) p->armor[k] = c.armor(k);
        p->shields = c.shield_size() == 4;
        for (int k = 0; p->shields && k < 4; k++) p->shield[k] = c.shield(k);
        p->pod = c.pod();
        if (p->pod) {
            p->cargo.clear();
            // (a pod holds eight records of the game's at most, each a far block the game allocates for it)
            for (int k = 0; k < c.cargo_size() && p->cargo.size() < 8; k++) p->cargo.push_back(c.cargo(k));
            p->units = (int)c.units();
        }
    }
}

void npc_made(int tag, Bit16u obj) {
    if (!g_net || tag < 0 || tag >= kNpcCap) return;
    NpcPuppet &p = g_net->npcs[tag];
    p.pending = false;
    if (!obj) {
        wclog(1, "Privateer: an encounter ship of pilot %d's (%s) could not be made", p.seat + 1, p.type.c_str());
        p.used = false;
        return;
    }
    // (a pod by its owner's word that our game made a ship of, its type a ship's, or a ship that is a pod here: it is
    // not what it is kept as -- a ship so made flew on with its AI free, the next report made another: given back)
    if (p.pod != priv_pod_is(obj)) {
        if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(obj, priv_ship_type(obj)));
        release_obj(obj);
        p.obj = 0;
        p.used = false;
        wclog(1, "Privateer: pilot %d's %s made here is %s: not shown", p.seat + 1, p.type.c_str(), p.pod ? "no cargo pod" : "a cargo pod, not a ship");
        return;
    }
    p.obj = obj;
    p.otype = priv_ship_type(obj);
    p.parked = false;
    if (p.pod) {
        priv_pod_fill(obj, cargo_records(p), p.units);
    } else if (!priv_hold_ai(priv_ship_controller(obj), true)) {
        if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(obj, p.otype));
        release_obj(obj);
        p.obj = 0;
        p.used = false;
        wclog(1, "Privateer: pilot %d's %s could not be held: not shown", p.seat + 1, p.type.c_str());
        return;
    }
    wclog(2, "Privateer: pilot %d's %s (%s, %s) is ds:%04X here", p.seat + 1, p.type.c_str(), p.appearance.c_str(), p.cast.c_str(), obj);
}

// A pod of another's gone from our scene while it was here and fresh: our tractor beam took it (or the game let it
// go); its owner is told, to put its own away (section 13)
void send_pod_taken(int owner, Bit32u id) {
    NetworkMessage msg;
    PrivPodTaken *t = msg.mutable_priv_pod_taken();
    t->set_player((Bit32u)g_net->self);
    t->set_owner((Bit32u)owner);
    t->set_id(id);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        if (p->hello && p->conn.is_open() && to_seat(p, owner)) {
            p->conn.send(msg);
        }
    }
    wclog(1, "Privateer: pilot %d's cargo pod (%u) taken here: told", owner + 1, id);
}

void take_pod_taken(const PrivPodTaken &t) {
    if (g_net->crew && priv_crew_gunner() && t.owner() == 0 && (int)t.owner() != g_net->self) {
        // the pilot's pod gone from its game: our copy of it put away now (not when its reports run stale)
        NpcPuppet *p = npc_of(0, t.id(), false);
        if (p) {
            p->at = -1e9;
            if (p->obj && !p->parked) {
                Bit32s away[3];
                park_pos(p->obj, away);
                priv_pod_set(p->obj, away);
                p->parked = true;
            }
        }
        if (t.units()) {
            priv_session_notice("Cargo aboard: " + std::to_string(t.units()) + " units into the hold (" + std::to_string(t.hold()) + " of " +
                                std::to_string(t.room()) + ")");
        }
        wclog(1, "Privateer: crew: the pilot's cargo pod (%u) is gone from its game: %u units aboard (the hold %u of %u)%s", t.id(), t.units(),
              t.hold(), t.room(), p ? "; our copy put away" : "");
        return;
    }
    if ((int)t.owner() != g_net->self) {
        return;
    }
    const Bit16u obj = (Bit16u)t.id();
    if (!priv_pod_is(obj) || !priv_scene_has(obj) || is_puppet_obj(obj)) {
        return;
    }
    // (never deleted: put far off, where the game lets it expire; not reported any more)
    Bit32s away[3];
    park_pos(obj, away);
    priv_pod_set(obj, away);
    if (!pod_taken(obj) && g_net->podsTaken.size() < 64) g_net->podsTaken.push_back(obj);
    wclog(1, "Privateer: our cargo pod ds:%04X taken by pilot %d: put away", obj, (int)t.player() + 1);
}

// A ship of our game provoked by another pilot (its hit or taunt of it there: PrivHit.provoke) turned on that pilot's
// ship.  Two ways, by the ship:
//
// A ship hostile to our own player (its brain's attitude 0 or 1: a mission's enemies, pirates, Retros) is HELD on the
// pilot -- the user, 2026-12-20: "when player one is being attacked as the mission owner and player 2 is there and
// starts shooting at the enemy craft they ignore player two and keep firing at player one.  Ideally they would react
// and permanently change targets.  At least for 60 seconds to the other player ... Without endangering the game to
// crash".  Such a brain picks our player whenever it chooses (seg014:0661: its attitude 0, the player, no scan), so a
// target set once was gone at its next choice.  A hold is a line of ours alone (the ship, the pilot's seat): the
// game's own choice (seg014:05B4, its "a hostile ship bears on me" case) is given the pilot's ship here in a register
// (wcnet_priv.cpp, kBrainThreat) and stores it by its own setter, at every choice while the hold stands -- nothing of
// the game's memory is written, no routine of the game's is called by us.  It stands while the ship lives; it is
// answered only while the pilot's ship is shown here, alive and within kHoldMetres (else the game's own rules, until
// the pilot is back).  The latest to provoke it has it: another pilot's provocation passes the hold on, and our own
// player's hit or taunt of it takes it back (the user, mid-work: "Host should be able to reprovoke of course") -- the
// line then stands for our own player (seat -1: the game's own rules) -- each only once the line is kSwitchSeconds
// old, so that two pilots firing on one ship do not swing it at every shot.
//
// Any other ship (a merchant, the militia, an escort: a stray shot must not set a mission's friend on a helper for
// good) is turned once, as before, by the game's setter of kept pointers at the frame (wcnet_priv.cpp,
// priv_ai_set_target) -- the user, 2026-11-21: "set the target, but somehow safely and only when a guest specifically
// does something to a target and the target is in good health".  Once a ship and pilot a flight; every armour
// quadrant whole; the brain chooses again as it thinks, by the game's rules.
//
// Both: our ship an AI ship whose brain we can vouch for, alive, in the scene; the pilot's ship shown, alive, within
// kTurnMetres; the game's list of kept pointers under kKeptPointersRoom of its 200.
const double kTurnMetres = 5000.0, kHoldMetres = 12000.0, kSwitchSeconds = 10.0;
enum { kKeptPointersRoom = 180, kHoldCap = 32 };

static Hold *hold_of(Bit16u ship) {
    for (size_t i = 0; i < g_holds.size(); i++) {
        if (g_holds[i].ship == ship) return &g_holds[i];
    }
    return NULL;
}

static void hold_drop(Bit16u ship, const char *why) {
    for (size_t i = 0; i < g_holds.size(); i++) {
        if (g_holds[i].ship != ship) continue;
        if (g_holds[i].seat >= 0) wclog(1, "Privateer: our ship ds:%04X no longer held on pilot %d's ship (%s)", ship, g_holds[i].seat + 1, why);
        g_holds.erase(g_holds.begin() + i);
        return;
    }
}

// The holds kept true, once a frame: a ship gone, or another in its place, is forgotten; our own player's hit or
// taunt of a held ship (its pilot's anger at the player rises, the game's own count) takes it back once the hold is
// kSwitchSeconds old
static void holds_frame(double now) {
    for (size_t i = 0; i < g_holds.size();) {
        Hold &h = g_holds[i];
        const char *no = NULL;
        if (!priv_ship_is_alive(h.ship) || !priv_scene_has(h.ship) || is_puppet_obj(h.ship)) no = "it is gone";
        else if (priv_r16((Bit16u)(h.ship + 0x56)) != h.modelOff || priv_r16((Bit16u)(h.ship + 0x58)) != h.modelSeg) no = "another ship is in its place";
        else {
            const int a = priv_ship_pilot_anger(h.ship);
            const bool rose = a >= 0 && h.anger >= 0 && ((a & 0xFF) > (h.anger & 0xFF) || (a & 0x100) > (h.anger & 0x100));
            h.anger = a;
            if (rose && h.seat >= 0 && now - h.since >= kSwitchSeconds * 1000.0) {
                wclog(1, "Privateer: our ship ds:%04X taken back from pilot %d's ship: our own player provoked it", h.ship, h.seat + 1);
                h.seat = -1;
                h.since = now;
            } else if (h.seat < 0 && now - h.since >= kSwitchSeconds * 1000.0) {
                no = "ours again";
            }
        }
        if (no) hold_drop(h.ship, no);      // (erases this one)
        else i++;
    }
}

void turns_frame() {
    const double now = PIC_FullIndex();
    holds_frame(now);
    for (size_t i = 0; i < g_turnsAsked.size(); i++) {
        const Bit16u ship = g_turnsAsked[i].ship;
        const int seat = g_turnsAsked[i].seat;
        if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) continue;
        const char *no = NULL;
        const Puppet &pp = g_net->puppets[seat];
        if (is_puppet_obj(ship) || !priv_ship_is_alive(ship) || !priv_scene_has(ship)) no = "it is gone";
        if (!no && (!pp.obj || pp.parked || !priv_ship_is_alive(pp.obj))) no = "the pilot's ship is not shown here";
        if (!no) {
            Bit32s sp[3], tp[3];
            priv_ship_pos(ship, sp);
            priv_ship_pos(pp.obj, tp);
            const double dx = ((double)tp[0] - sp[0]) / kUnitsPerMetre, dy = ((double)tp[1] - sp[1]) / kUnitsPerMetre, dz = ((double)tp[2] - sp[2]) / kUnitsPerMetre;
            if (dx * dx + dy * dy + dz * dz > kTurnMetres * kTurnMetres) no = "the pilot's ship is too far";
        }
        if (!no && priv_kept_pointers() >= kKeptPointersRoom) no = "the game's kept pointers are nearly full";
        const int attitude = no ? -1 : priv_ai_attitude(ship);
        if (!no && attitude < 0) no = "no AI brain to vouch for";
        const Bit16u was = no ? 0 : priv_ai_target(ship);
        if (!no && (attitude == 0 || attitude == 1)) {
            // hostile to our own player: held
            Hold *h = hold_of(ship);
            if (h && h->seat == seat) continue;                                 // (held on that pilot already)
            if (h && now - h->since < kSwitchSeconds * 1000.0) continue;        // (another's, or taken back: not old enough to pass on)
            if (!h && g_holds.size() >= kHoldCap) continue;
            Hold n;
            n.ship = ship;
            n.modelOff = priv_r16((Bit16u)(ship + 0x56));
            n.modelSeg = priv_r16((Bit16u)(ship + 0x58));
            n.seat = seat;
            n.since = now;
            n.anger = priv_ship_pilot_anger(ship);
            if (h) *h = n;
            else g_holds.push_back(n);
            wclog(1, "Privateer: our %s (ds:%04X) held on pilot %d's ship (ds:%04X; it was after %s ds:%04X), provoked there", priv_ship_cast_name(ship).c_str(),
                  ship, seat + 1, pp.obj, was ? priv_ship_cast_name(was).c_str() : "nobody", was);
            continue;
        }
        // any other ship: turned once, by the game's setter
        bool done = false;
        for (size_t j = 0; j < g_turnsDone.size() && !done; j++) done = g_turnsDone[j].first == ship && g_turnsDone[j].second == seat;
        if (done) continue;
        if (!no) {
            Bit32s a[4] = { 0, 0, 0, 0 };
            priv_ship_armor(ship, a);
            if (a[0] <= 0 || a[1] <= 0 || a[2] <= 0 || a[3] <= 0) no = "its armour is broken";
        }
        if (!no && was == pp.obj) no = "it is after that ship already";
        if (!no && !priv_ai_set_target(ship, pp.obj)) no = "no AI brain to vouch for";
        if (g_turnsDone.size() < 64) g_turnsDone.push_back(std::make_pair(ship, seat));
        if (no) {
            wclog(2, "Privateer: our %s (ds:%04X), provoked by pilot %d, not turned: %s", priv_ship_cast_name(ship).c_str(), ship, seat + 1, no);
        } else {
            wclog(1, "Privateer: our %s (ds:%04X) turns on pilot %d's ship (ds:%04X; it was after %s ds:%04X), provoked there", priv_ship_cast_name(ship).c_str(),
                  ship, seat + 1, pp.obj, was ? priv_ship_cast_name(was).c_str() : "nobody", was);
        }
    }
    g_turnsAsked.clear();
}

// Our pilot angered another machine's encounter ship here -- our fire or our comm's taunt: the game raised its pilot's
// anger at us, as at any ship -- told to its owner (the user, 2026-11-20: "the enemy wouldn't really react to fire or
// comms from the guest"; 2026-11-21: "I think we should still send it over the wire as proto"; "maybe rate limit it.
// Perhaps only the first hit?").  Once in kProvokeEveryMs a ship (it was once a ship: a later one lets the owner's game
// pass a held ship from one pilot to another, turns_frame, above; the owner's game acts on the first alone otherwise).
const double kProvokeEveryMs = 5000.0;
void send_provoke(NpcPuppet &p, double now) {
    if (now - p.provokedAt < kProvokeEveryMs) return;
    p.provokedAt = now;
    NetworkMessage msg;
    PrivHit *h = msg.mutable_priv_hit();
    h->set_player((Bit32u)g_net->self);
    h->set_owner((Bit32u)p.seat);
    h->set_id(p.id);
    h->set_loc(0);
    h->set_damage(0);
    h->set_by_pilot(true);
    h->set_provoke(true);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *q = g_net->peers[i];
        if (q->hello && q->conn.is_open() && to_seat(q, p.seat)) {
            q->conn.send(msg);
        }
    }
    wclog(2, "Privateer: we angered pilot %d's %s (ds:%04X, its pilot's anger %d): its owner told", p.seat + 1, p.type.c_str(), p.obj, p.anger);
}

void take_hit(const PrivHit &h) {
    Bit16u obj = 0;
    if (h.id() == 0) {
        obj = priv_player_ship();
    } else {
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        for (int i = 0; i < n && !obj; i++) {
            if (ships[i] == (Bit16u)h.id() && !is_puppet_obj(ships[i])) obj = ships[i];
        }
    }
    if (!obj) {
        return;
    }
    if (h.provoke()) {
        wclog(2, "Privateer: pilot %d angered our %s (ds:%04X) in its game (its fire or its comm)", (int)h.player() + 1, priv_ship_cast_name(obj).c_str(), obj);
        if (h.id() && g_turnsAsked.size() < 16) {
            const TurnAsked t = { obj, (int)h.player() };
            g_turnsAsked.push_back(t);          // (at the frame)
        }
    }
    if (h.damage() <= 0) {
        return;
    }
    wclog(2, "Privateer: a hit from pilot %d on %s (ds:%04X): quadrant %d, %d", (int)h.player() + 1, h.id() ? "an encounter ship of ours" : "our ship",
          obj, (int)h.loc(), (int)h.damage());
    priv_hit_apply(obj, (int)h.loc(), (int)h.damage());
}

// A line of the room's chat: said by the sender's ship in our game when it is here (its name on the comm screen,
// the game's own merchant face), else on the emulator's line.
void take_chat(const Chat &c, int seat) {
    std::string who = c.callsign();
    for (int s = 0; s < kMaxSeats && seat < 0; s++) {
        if (g_net->pilots[s].known && g_net->pilots[s].callsign == who) seat = s;
    }
    if (who.empty() && seat >= 0) {
        who = g_net->pilots[seat].callsign;
    }
    wclog(1, "Privateer: %s: %s", who.c_str(), c.message().c_str());
    if (seat >= 0 && seat < kMaxSeats && g_net->puppets[seat].obj && !g_net->puppets[seat].parked && g_net->chats.size() < 8) {
        g_net->chats.push_back(std::make_pair(seat, c.message()));     // (said at the frame)
        return;
    }
    notice(who + ": " + c.message());
}

// A shot of another machine's ship worth copying here: the shooter within the arena of our ship; then a pilot's own
// shot always (the user: "I suppose we should also fire for the actual player cannons"; "players don't always target
// who they mean"), an AI ship's when its target is a ship shown here (the user: "a simpler rule could be that the
// weapons are only manifested on the guest's computer if the one firing the laser had a ship that is on the guest's
// computer targeted.  I suspect the AI always does that") -- our ship, or one we show -- and, its target not known
// (caught between maneuvers), when its nose (its matrix's second row) is within kShotConeDeg of a pilot's ship.
bool target_shown_here(int seat, Bit32u id) {
    if (seat < 0 || seat >= kMaxSeats) return false;
    if (seat == g_net->self) {
        return id == 0 || (priv_scene_has((Bit16u)id) && priv_ship_is_alive((Bit16u)id));    // (ours, or a ship of our game)
    }
    if (id == 0) return g_net->puppets[seat].obj && !g_net->puppets[seat].parked;
    const NpcPuppet *n = npc_of(seat, id, false);
    return n && n->obj && !n->parked;
}

bool shot_worth_copying(Bit16u shooter, bool pilot, int targetSeat, Bit32u targetId, double arena) {
    Bit32s sp[3], own[3], m[9];
    priv_ship_pos(shooter, sp);
    priv_player_pos(own);
    const double u = kUnitsPerMetre;
    const double dx = (own[0] - (double)sp[0]) / u, dy = (own[1] - (double)sp[1]) / u, dz = (own[2] - (double)sp[2]) / u;
    const double dOwn = sqrt(dx * dx + dy * dy + dz * dz);
    if (dOwn > arena) return false;
    if (pilot) return true;
    if (targetSeat >= 0) return target_shown_here(targetSeat, targetId);
    priv_ship_matrix(shooter, m);
    const double fx = m[3], fy = m[4], fz = m[5], fl = sqrt(fx * fx + fy * fy + fz * fz);
    if (fl < 1) return false;
    const double cone = cos(kShotConeDeg * 3.14159265358979 / 180.0);
    auto aimed_at = [&](const Bit32s tp[3]) {
        const double ax = (tp[0] - (double)sp[0]) / u, ay = (tp[1] - (double)sp[1]) / u, az = (tp[2] - (double)sp[2]) / u;
        const double d = sqrt(ax * ax + ay * ay + az * az);
        if (d < 1 || d > kShotReachMetres) return d < 1;
        return (fx * ax + fy * ay + fz * az) / (fl * d) >= cone;
    };
    if (aimed_at(own)) return true;
    for (int s = 0; s < kMaxSeats; s++) {
        const Puppet &q = g_net->puppets[s];
        if (s == g_net->self || !q.obj || q.parked || q.obj == shooter) continue;
        Bit32s tp[3];
        priv_ship_pos(q.obj, tp);
        if (aimed_at(tp)) return true;
    }
    return false;
}

void frame_chats_and_shots() {
    for (size_t i = 0; i < g_net->chats.size(); i++) {
        const int seat = g_net->chats[i].first;
        Puppet &p = g_net->puppets[seat];
        const std::string &who = g_net->pilots[seat].callsign;
        if (p.obj && !p.parked && priv_ship_say(p.obj, who.c_str(), g_net->chats[i].second.c_str(), g_net->pilots[seat].faceId)) {
            // (the line is played -- its text on the comm line -- only as the pilot's own AI thinks: let it, a while;
            // without this the sets are written and nothing shows)
            priv_let_think(priv_ship_controller(p.obj), kSayThinkFrames);
        } else {
            notice(who + ": " + g_net->chats[i].second);
        }
    }
    g_net->chats.clear();
    const double now = PIC_FullIndex();
    if (!g_net->shots.empty()) {
        // the memory first: the copies' bolts alive in our scene, and the game's recent low
        Bit16u shooters[96];
        const int nb = priv_scene_bolt_shooters(shooters, 96);
        int copies = 0;
        for (int i = 0; i < nb; i++) {
            if (shooters[i] && is_puppet_obj(shooters[i])) copies++;
        }
        const int keptHigh = g_boltGc.high;
        const bool roomy = g_boltGc.stress || (heap_low_recent(2) >= kShotFloor && copies < kCopyBoltCap && priv_kept_pointers() < kShotKeptRoom);
        const bool plenty = roomy && heap_low_recent(2) >= kShotFarFloor && copies < kShotFarBolts && priv_kept_pointers() < kShotFarKeptRoom;
        static double toldAt = -1e9;
        if (now - toldAt > 5000) {
            toldAt = now;
            std::string who;
            for (int i = 0; i < nb && i < 12; i++) {
                char b[24];
                snprintf(b, sizeof b, " %04X%s", shooters[i], is_puppet_obj(shooters[i]) ? "(copy)" : "");
                who += b;
            }
            wclog(2, "Privateer: copied shots: %u fired, %u left out (out of the arena, aimed at no pilot, or memory); the copies' bolts alive "
                  "%d of %d at most (bolts in the scene %d, by:%s), the heap's low %d (none under %d), kept pointers %d (the most %d; none from %d); the arena %s",
                  g_net->copiesFired, g_net->copiesSkipped, copies, (int)kCopyBoltCap, nb, who.c_str(), heap_low_recent(2), (int)kShotFloor,
                  priv_kept_pointers(), keptHigh, (int)kShotKeptRoom, plenty ? "8 km (room plentiful)" : "3 km");
        }
        for (size_t i = 0; i < g_net->shots.size(); i++) {
            const PrivNet::ShotCopy &sc = g_net->shots[i];
            const int seat = sc.seat;
            const Bit32u id = sc.id;
            Bit16u obj = 0;
            NpcPuppet *np = NULL;
            if (id == 0) {
                if (seat >= 0 && seat < kMaxSeats && !g_net->puppets[seat].parked) obj = g_net->puppets[seat].obj;
            } else {
                np = npc_of(seat, id, false);
                if (np && !np->parked && !np->pod) obj = np->obj;
            }
            if (!obj) continue;
            const double arena = plenty && priv_calls_queued() < kShotFarCallsRoom ? kShotFarArenaMetres : kShotArenaMetres;
            if (!roomy || (priv_calls_queued() >= kShotCallsRoom && !g_boltGc.stress) || !shot_worth_copying(obj, id == 0, sc.targetSeat, sc.targetId, arena)) {
                g_net->copiesSkipped++;
                continue;
            }
            // (a pilot's ship given its pilot's guns: those switched on are in group 0, section 38)
            const bool fitted = id == 0 && g_net->puppets[seat].gunsObj == obj && g_net->puppets[seat].gunsApplied;
            if (priv_ship_fire_guns(obj, fitted ? 0x08 : sc.groups)) g_net->copiesFired++;
        }
    }
    g_net->shots.clear();
}

void take_shot(int seat, const PrivShot &sh) {
    static unsigned shots;
    if (g_net->shots.size() >= 32) return;          // (a list has a cap)
    const Bit32u id = sh.id();
    if (g_net->crew) {
        // a crew's room has no puppets: the pilot's own guns (seat 0) are fired by a gunner's copy of the pilot's ship,
        // as the pilot's game fires a gunner's turret -- harmless copies, the pilot's game decides their hits
        if (id == 0 && seat == 0 && priv_crew_gunner() && priv_fire_station(0, NULL) && ++shots % 20 == 1) {
            wclog(2, "Privateer: crew: the pilot's guns fired here (%u times so far)", shots);
        }
        return;
    }
    const PrivNet::ShotCopy c = { seat, id, (int)sh.groups(), sh.has_target_seat() ? (int)sh.target_seat() : -1, sh.target_id() };
    if (id == 0) {
        // the pilot's own ship's guns (its puppet here)
        if (seat >= 0 && seat < kMaxSeats && g_net->puppets[seat].obj && !g_net->puppets[seat].parked) {
            g_net->shots.push_back(c);
            if (++shots % 20 == 1) {
                wclog(2, "Privateer: pilot %d's own ship fires here (%u shots of others' so far; copied %u, left out %u)", seat + 1, shots,
                      g_net->copiesFired, g_net->copiesSkipped);
            }
        }
        return;
    }
    NpcPuppet *p = npc_of(seat, id, false);
    if (p && p->obj && !p->parked) {
        g_net->shots.push_back(c);              // (fired at the frame, if worth a copy)
        if (++shots % 20 == 1) {
            wclog(2, "Privateer: pilot %d's %s (ds:%04X) fires here (%u shots of others' so far; copied %u, left out %u)", seat + 1, p->type.c_str(),
                  p->obj, shots, g_net->copiesFired, g_net->copiesSkipped);
        }
    }
}

void frame_npcs(double now, const Bit32s pos[3]) {
    int podsShown = 0;
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].pod && g_net->npcs[k].obj && !g_net->npcs[k].parked) podsShown++;
    }
    // two passes: the encounter ships first, then the pods (the ships' claim on the game's memory comes first)
    for (int pass = 0; pass < 2; pass++)
    for (int k = 0; k < kNpcCap; k++) {
        NpcPuppet &p = g_net->npcs[k];
        if (!p.used || (p.pod ? 1 : 0) != pass) continue;
        if (p.obj && p.pod && !(priv_pod_is(p.obj) && priv_scene_has(p.obj))) {
            // a pod gone from our scene: taken by our tractor beam (or let go by the game) while it was here
            if (!p.parked && now - p.at < kNpcStaleMs && !g_net->crew) {
                // (a crew's gunner never takes the pilot's pods: its beam is the pilot's game's, the cargo the pilot's
                // hold's; a copy gone here -- a bump of our copy of the ship -- is made again from the next report)
                send_pod_taken(p.seat, p.id);
                if (g_net->podsGone.size() < 32) g_net->podsGone.push_back(std::make_pair(((Bit32u)p.seat << 16) | p.id, now));
            }
            p.obj = 0;
            p.used = false;
            continue;
        }
        if (p.obj && !p.pod && !priv_ship_alive(p.obj, p.otype)) {
            p.obj = 0;          // (gone from our game: exploded, or the game took it)
            if (p.killed) p.used = false;
        }
        if (p.obj && p.fireUntil > -1e8 && now >= p.fireUntil) {
            priv_ship_fire(p.obj, false);
            p.fireUntil = -1e9;
        }
        const double age = now - p.at;
        const bool fresh = age < kNpcStaleMs && priv_in_flight();
        if (!p.alive && p.obj && !p.killed && !p.pod) {
            if (p.gone || p.parked) {
                // gone from its owner's game without dying (left behind by an autopilot or a jump), or dead far off where
                // we kept it parked: given back quietly (no explosion where nobody sees one, no sound from nowhere)
                wclog(2, "Privateer: pilot %d's %s (ds:%04X) %s: given back quietly", p.seat + 1, p.type.c_str(), p.obj,
                      p.gone ? "gone from its owner's game" : "dead while parked");
                release_obj(p.obj);
            } else {
                priv_ship_kill(p.obj);
                priv_hold_ai(priv_ship_controller(p.obj), false);
                wclog(2, "Privateer: pilot %d's %s (ds:%04X) destroyed, as its owner says", p.seat + 1, p.type.c_str(), p.obj);
            }
            p.killed = true;
            continue;
        }
        if (p.killed) {
            if (!p.obj) p.used = false;
            continue;
        }
        double ex = 0, ey = 0, ez = 0, d = -1;
        if (fresh) {
            const double t = (age < kExtrapolateMs ? age : kExtrapolateMs) / 1000.0;
            ex = p.x + p.vx * t;
            ey = p.y + p.vy * t;
            ez = p.z + p.vz * t;
            d = sqrt((ex - pos[0]) * (ex - pos[0]) + (ey - pos[1]) * (ey - pos[1]) + (ez - pos[2]) * (ez - pos[2])) / kUnitsPerMetre;
        }
        const bool near = fresh && d < (p.obj && !p.parked ? kPuppetGoneMetres : kPuppetMetres);
        Bit32s at[3] = { (Bit32s)ex, (Bit32s)ey, (Bit32s)ez };
        if (near && !p.obj && !p.pending && p.pod && podsShown >= kPodShown) {
            // (a pod beyond the ones shown: its turn comes when one of them goes)
        } else if (near && !p.obj && !p.pending) {
            // a parked ship of the same kind is taken over, else a new one made
            for (int j = 0; j < kNpcCap && !p.obj; j++) {
                NpcPuppet &q = g_net->npcs[j];
                if (j != k && q.used && q.obj && q.parked && q.pod == p.pod && q.type == p.type && q.appearance == p.appearance && q.cast == p.cast && !q.killed) {
                    p.obj = q.obj;
                    p.otype = q.otype;
                    p.anger = -1;
                    q.obj = 0;
                    q.used = false;
                    if (p.pod) priv_pod_fill(p.obj, cargo_records(p), p.units);
                }
            }
            if (!p.obj && room_for_a_ship(p.pod ? "a cargo pod of another's" : "an encounter ship of another's", p.pod ? kPodNearBytes : kShipNearBytes)) {
                p.pending = priv_spawn_ship(p.type.c_str(), p.appearance.c_str(), p.cast.c_str(), at, p.m, npc_made, k);
            }
        }
        if (near && p.obj && p.pod) {
            priv_pod_set(p.obj, at);
            p.parked = false;
        } else if (near && p.obj) {
            priv_ship_set(p.obj, at, p.m);
            {
                // our pilot's fire or taunt angers the ship here as the game would any ship (read only): its owner is told
                const int a = priv_ship_pilot_anger(p.obj);
                if (a >= 0 && p.anger >= 0 && a != p.anger && ((a & 0xFF) > (p.anger & 0xFF) || (a & 0x100) > (p.anger & 0x100))) {
                    p.anger = a;
                    send_provoke(p, now);
                }
                p.anger = a;
            }
            priv_ship_set_armor(p.obj, p.armor);
            if (p.shields) priv_ship_set_shields(p.obj, p.shield);   // (else the puppet's own, full and never hit here)
            p.parked = false;
        } else if (p.obj && !p.parked) {
            Bit32s away[3];
            park_pos(p.obj, away);
            if (p.pod) priv_pod_set(p.obj, away); else priv_ship_set(p.obj, away, NULL);
            p.parked = true;
            wclog(2, "Privateer: pilot %d's %s (ds:%04X) parked (%s)", p.seat + 1, p.type.c_str(), p.obj, fresh ? "out of reach" : "no reports");
        }
        if (!p.pod && p.obj && p.parked && age > 20000 && !p.pending) {
            // no word of it for 20 s: given back (the game's own death, no cargo) -- a puppet kept parked stayed alive in
            // our game, a hostile one too, after its ship was long gone in its owner's (a mission's "calm returns"
            // waits on every hostile ship: measured, Helen's defence never done with another pilot's dead Retro kept)
            wclog(2, "Privateer: pilot %d's %s (ds:%04X): no word of it for 20 s, given back", p.seat + 1, p.type.c_str(), p.obj);
            release_obj(p.obj);
            p.obj = 0;
            p.used = false;
            continue;
        }
        if (!fresh && !p.obj) {
            p.used = false;
        }
    }
}

}  // namespace

// The game's own wing first: it spawns as it would (the game asks once: refused, it would be lost), and when our
// puppets squeeze the heap (the last 2 s' low under kWingFloor) some of ours are given back at once to make room
// (one each kWingFloor - low / 700 bytes, at the next frames)
void make_room_for_wing(int sphereId) {
    int pilots, npcs, pods;
    priv_session_counts(pilots, npcs, pods);
    const int low = heap_low_recent(2);
    if (pilots + npcs == 0 || low >= (1 << 30) || low >= kWingFloor) {
        return;
    }
    const int n = (kWingFloor - low) / 700 + 1;
    for (int i = 0; i < n; i++) priv_session_force_release();
    wclog(1, "Privateer: nav %d's wing comes while the game's memory is low (%d at the lowest): %d of ours given back", sphereId, low, n);
}

bool somebody_else_in_system() {
    for (int s = 0; s < kMaxSeats; s++) {
        if (s != g_net->self && g_net->pilots[s].known && g_net->pilots[s].flying && g_net->pilots[s].system == g_system) return true;
    }
    return false;
}

// Pilots flying with us: fresh reports (under 2 s) in our system within kWithUsMetres of our ship, about to enter the
// sphere we enter -- counted present at the wing's call, so that a formation crossing a sphere's edge together chooses
// the same owner on every machine (without, each game crossing first saw itself alone there and spawned the wing: two
// encounters, measured with four pilots arriving together)
const double kWithUsMetres = 5000;
unsigned pilots_with_us() {
    unsigned mask = 0;
    if (!priv_in_flight()) return 0;
    Bit32s pos[3];
    priv_player_pos(pos);
    const double now = PIC_FullIndex();
    for (int s = 0; s < kMaxSeats; s++) {
        const Puppet &p = g_net->puppets[s];
        if (s == g_net->self || !p.reported || now - p.at > 2000 || p.system != g_system) continue;
        const double dx = p.x - pos[0], dy = p.y - pos[1], dz = p.z - pos[2];
        if (sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMetre < kWithUsMetres) mask |= 1u << s;
    }
    return mask;
}

bool priv_session_allow_wing(int sphereId) {
    if (priv_crew_no_wings()) {
        return false;       // (a crew's gunner: the pilot's game makes the nav point's ships, ours shows them)
    }
    if (!g_net || g_net->self < 0 || g_system.empty()) {
        return true;
    }
    const double now = PIC_FullIndex();
    if (g_net->nav != sphereId) {
        // (the game spawns this sphere's wing as we enter it: before our tick has seen us there)
        g_net->nav = sphereId;
        g_net->navSince = now;
        priv_session_event(WHY_NAV);
    }
    // The game asks once, as we enter the sphere (a refusal loses the wing for this visit: measured), so the owner is
    // chosen now: the host's word when there is one, else by the same rule every machine follows, with what we know of
    // who is here (their presences, and their latest places: pilots arriving together)
    int owner = owner_of(g_system, sphereId);
    if (owner >= 0 && !responsive(owner)) {
        // (an open room: the table's owner is asleep or gone -- nothing heard for kSilentMs, or a decider passed over --
        // and the table not yet changed: the wing is not refused for a game that will not make it)
        wclog(1, "Privateer: %s nav %d: its owner by the table, pilot %d, is silent: chosen again by the rule", g_system.c_str(), sphereId, owner + 1);
        owner = -1;
    }
    if (owner < 0) {
        NavOwner *o = owner_entry(g_system, sphereId, true);
        unsigned done = o ? o->done : 0;
        const unsigned present = present_at(g_system, sphereId) | seat_bit(g_net->self) | pilots_with_us();
        owner = choose_owner(present, sphereId, done, NULL, g_system);
        if (owner == kOwnerReserved) {
            wclog(1, "Privateer: %s nav %d is a mission's of a pilot not here yet: its wings are left to that pilot's game (present %02x, "
                     "holders %02x)", g_system.c_str(), sphereId, present, mission_holders_flying(g_system, sphereId));
            return false;
        }
        if (o && owner >= 0) {
            o->owner = owner;
            o->occupied = true;
            o->done = done | seat_bit(owner);
            wclog(1, "Privateer: %s nav %d: pilot %d owns it by the rule, no word yet (present %02x)", g_system.c_str(), sphereId, owner + 1,
                  present);
            if (deciding()) send_owners();
        }
    }
    (void)now;
    if (owner == g_net->self) {
        make_room_for_wing(sphereId);   // (never refused: the game's own encounter first; ours give way)
        return true;
    }
    if (sphereId >= 0 && sphereId < 32 && (priv_mission_navs() & (1u << sphereId))) {
        // one of our missions' nav points that another owns (it came first, our mission not known to it yet): its
        // wings ours too -- a mission's ships are made by its holder's game alone (refused, they are lost), and every
        // game's own ships are shown to the others (a nav's own encounter may then stand twice: the lesser harm)
        wclog(1, "Privateer: %s nav %d is our mission's, owned by pilot %d: its wings made here too", g_system.c_str(), sphereId, owner + 1);
        make_room_for_wing(sphereId);
        return true;
    }
    if (owner >= 0) {
        static double saidAt = -1e9;
        if (PIC_FullIndex() - saidAt > 5000) {
            saidAt = PIC_FullIndex();
            wclog(2, "Privateer: nav %d's wings are pilot %d's to spawn, not ours", sphereId, owner + 1);
        }
        return false;
    }
    return true;        // (no owner could be chosen: as alone)
}

void priv_session_crew_key(int key) {
    if (!g_net || g_net->self < 1 || !g_net->crew) return;
    NetworkMessage msg;
    msg.mutable_priv_crew_key()->set_player((Bit32u)g_net->self);
    msg.mutable_priv_crew_key()->set_key((Bit32u)key);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send(msg);
    }
}

void priv_session_notice(const std::string &text) {
    notice(text);
}

bool priv_session_chat(const std::string &text) {
    if (!g_net || g_net->self < 0) {
        return false;
    }
    NetworkMessage msg;
    msg.mutable_chat()->set_callsign(g_net->callsign);
    msg.mutable_chat()->set_message(text);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
    wclog(1, "Privateer: said \"%s\"", text.c_str());
    return true;
}

bool priv_session_silent_death(Bit16u ship) {
    if (!g_net || g_net->self < 0 || !ship) return false;
    for (size_t i = 0; i < g_net->quiet.size(); i++) {
        if (g_net->quiet[i].first == ship) return true;
    }
    return false;
}

// One of our ships died (the game's dead-ship handler had it): reported dead, not gone, when it leaves the scene
// The pilot's ship here a held ship of ours is to go after now, 0 none (the brain's choice asks, at the tick: near
// memory alone is read)
Bit16u priv_session_held_target(Bit16u ship) {
    if (!g_net || g_net->self < 0 || g_holds.empty() || !ship) return 0;
    const Hold *h = NULL;
    for (size_t i = 0; i < g_holds.size() && !h; i++) {
        if (g_holds[i].ship == ship) h = &g_holds[i];
    }
    if (!h || h->seat < 0 || h->seat >= kMaxSeats) return 0;
    if (priv_r16((Bit16u)(ship + 0x56)) != h->modelOff || priv_r16((Bit16u)(ship + 0x58)) != h->modelSeg) return 0;
    const Puppet &pp = g_net->puppets[h->seat];
    if (!pp.obj || pp.parked || pp.obj == ship || !priv_ship_is_alive(pp.obj) || !priv_ship_is_alive(ship) || !priv_scene_has(pp.obj)) return 0;
    Bit32s sp[3], tp[3];
    priv_ship_pos(ship, sp);
    priv_ship_pos(pp.obj, tp);
    const double dx = ((double)tp[0] - sp[0]) / kUnitsPerMetre, dy = ((double)tp[1] - sp[1]) / kUnitsPerMetre, dz = ((double)tp[2] - sp[2]) / kUnitsPerMetre;
    return dx * dx + dy * dy + dz * dz <= kHoldMetres * kHoldMetres ? pp.obj : 0;
}

void priv_session_ship_died(Bit16u ship) {
    if (!g_net || g_net->self < 0 || !ship) return;
    hold_drop(ship, "it died");
    for (size_t j = 0; j < g_net->sentShips.size(); j++) {
        if (g_net->sentShips[j].id == ship) g_net->sentShips[j].died = true;
    }
}

Bit32u priv_session_pilot_pod_id(Bit16u obj) {
    if (!g_net || !g_net->crew || !obj) return 0;
    for (int k = 0; k < kNpcCap; k++) {
        const NpcPuppet &p = g_net->npcs[k];
        if (p.used && p.pod && p.seat == 0 && p.obj == obj && !p.parked) return p.id;
    }
    return 0;
}

void priv_session_crew_pod_gone(Bit16u pod, int units, int hold, int room) {
    if (!g_net || !g_net->crew || g_net->self != 0) return;
    NetworkMessage msg;
    PrivPodTaken *t = msg.mutable_priv_pod_taken();
    t->set_player(0);
    t->set_owner(0);
    t->set_id(pod);
    t->set_units((Bit32u)(units > 0 ? units : 0));
    t->set_hold((Bit32u)(hold > 0 ? hold : 0));
    t->set_room((Bit32u)(room > 0 ? room : 0));
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send(msg);
    }
}

bool priv_session_is_puppet(Bit16u a, Bit16u b) {
    return g_net && g_net->self >= 0 && ((a && is_puppet_obj(a)) || (b && is_puppet_obj(b)));
}

namespace {
// A hit on another machine's ship sent to its owner (the host relays), whose game applies it (take_hit)
void send_hit(Bit16u target, int loc, int damage, bool byPilot) {
    int owner = -1;
    Bit32u id = 0;
    for (int s = 0; s < kMaxSeats && owner < 0; s++) {
        if (g_net->puppets[s].obj == target && target) {
            if (g_net->puppets[s].parked) return;      // (far off: no hit there is real)
            owner = s;
        }
    }
    for (int k = 0; k < kNpcCap && owner < 0; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].obj == target && target) {
            if (g_net->npcs[k].parked) return;
            owner = g_net->npcs[k].seat;
            id = g_net->npcs[k].id;
        }
    }
    if (owner < 0) {
        return;
    }
    NetworkMessage msg;
    PrivHit *h = msg.mutable_priv_hit();
    h->set_player((Bit32u)g_net->self);
    h->set_owner((Bit32u)owner);
    h->set_id(id);
    h->set_loc(loc);
    h->set_damage(damage);
    h->set_by_pilot(byPilot);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        if (p->hello && p->conn.is_open() && to_seat(p, owner)) {
            p->conn.send(msg);
        }
    }
    wclog(2, "Privateer: %s hit on pilot %d's %s (ds:%04X): quadrant %d, %d, sent", byPilot ? "our" : "our game's", owner + 1, id ? "encounter ship" : "ship",
          target, loc, damage);
}
}  // namespace

// The shooter's game decides a hit (section 10): what it hits there is the hit, sent to the ship's owner when the ship is
// another machine's (its puppet here takes nothing: the owner's game applies it and reports how the ship stands).  A
// copy's shot -- another machine's ship firing here (PrivShot) so that we see it -- is harmless here whatever it hits:
// its owner's game had the real one and decided (the user, 2026-11-20: the guest's shots hit the host's pirate twice,
// once forwarded and once as the guest's puppet's copies in the host's game, and copies of the pirate's shots hit the
// guest while the host's game sent its hits on the guest too; "sometimes I got a very good attack on the enemy as the
// guest but the full whallop went to my ally": the guest's copies hit the host's own ship in the host's game).
int priv_session_hit(Bit16u target, Bit16u source, bool bump, int loc, int damage) {
    if (!g_net || g_net->self < 0 || damage <= 0) {
        return damage;
    }
    const bool targetPuppet = is_puppet_obj(target), sourcePuppet = source && is_puppet_obj(source);
    if (bump) {
        // A ram: decided by the game whose pilot's ship it is (its own ship's place is the true one there, another's
        // is a report a moment old).  Our ship and another machine's encounter ship: ours takes its share here, the
        // other's share goes to its owner (the user, 2026-11-20: "if the guest crashed into the ship it would take
        // damage but the guest didn't seem to take damage or maybe took little"); the same two in the owner's game
        // (its ship and our puppet) nothing.  Two pilots' ships: nothing anywhere ("I thought the option was that
        // friend collisions were ignored"; everybody launches from the same pad).  Our game's ships and another's
        // encounter ships: nothing (no pilot of either game is in it).
        if (!targetPuppet && !sourcePuppet) {
            return damage;
        }
        if (priv_crew_gunner()) {
            return 0;       // (a gunner's copy of the ship rams nothing: the pilot's game, whose ship it is, decides)
        }
        const Bit16u own = priv_player_ship();
        if (is_pilot_obj(target) || is_pilot_obj(source)) {
            return 0;
        }
        if (target == own) {
            return damage;
        }
        if (source == own && targetPuppet) {
            send_hit(target, loc, damage, true);
        }
        return 0;
    }
    if (sourcePuppet) {
        static unsigned copies;
        if (++copies % 50 == 1) {
            wclog(2, "Privateer: a copy's shot hit ds:%04X (%s): harmless here, its owner's game decided (%u so far)", target,
                  priv_ship_cast_name(target).c_str(), copies);
        }
        return 0;
    }
    if (!targetPuppet) {
        return damage;
    }
    const bool ours = source && source == priv_player_ship();
    if (ours && is_pilot_obj(target)) {
        // a pilot's ship hit by ours: friendly fire, by the room's rule (the host's)
        int seat = -1;
        for (int s = 0; s < kMaxSeats; s++) {
            if (g_net->puppets[s].obj == target) seat = s;
        }
        const bool mutual = seat >= 0 && target_seat() == seat && g_net->puppets[seat].targetSeat == g_net->self;
        const bool hurts = g_net->friendlyFire == 1 || (g_net->friendlyFire == 0 && mutual);
        if (!hurts) {
            static double toldAt = -1e9;
            const double now = PIC_FullIndex();
            if (now - toldAt > 5000) {
                toldAt = now;
                wclog(1, "Privateer: our shot on pilot %d's ship does nothing (friendly fire %s%s)", seat + 1, ff_name(g_net->friendlyFire),
                      g_net->friendlyFire == 0 ? ": not targeting each other" : "");
            }
            return 0;
        }
    }
    send_hit(target, loc, damage, ours);
    return 0;
}

// The Bolt Reflector in the others' games (the user, 2026-12-20: "can you make other player see the turned bolts as if
// they were fired, right?").  The owner's game turns a bolt round and tells how many (PrivReflect, best effort, at
// most one message in kReflectTellMs); a receiver owes its copy of that pilot's ship as many turned bolts, for
// kReflectOwedMs and kReflectOwedCap at most, and pays one with each bolt that strikes the copy here: that bolt, where
// the game would end it, flies back the way it came as the copy's shot -- a picture (a copy's bolt: harmless), what
// the turned bolt hits being the owner's game's to decide.  Nothing is made: a bolt the game was about to end is kept.
enum { kReflectTellMs = 100, kReflectOwedMs = 1500, kReflectOwedCap = 8 };
namespace {
struct ReflectOwed { int n; double at; } g_reflectOwed[kMaxSeats];
int g_reflectUntold = 0;
double g_reflectToldAt = -1e9;
}
namespace {
void take_reflect(int seat, int count) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self || count <= 0 || g_net->crew) return;
    ReflectOwed &o = g_reflectOwed[seat];
    const double now = PIC_FullIndex();
    if (now - o.at > kReflectOwedMs) o.n = 0;
    o.n = std::min((int)kReflectOwedCap, o.n + count);
    o.at = now;
}
}
bool priv_session_reflect_take(Bit16u ship) {
    if (!g_net || g_net->self < 0 || g_net->crew || !ship) return false;
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj != ship || s == g_net->self) continue;
        ReflectOwed &o = g_reflectOwed[s];
        if (o.n <= 0 || PIC_FullIndex() - o.at > kReflectOwedMs) { o.n = 0; return false; }
        o.n--;
        static unsigned shown;
        if (++shown <= 5 || shown % 50 == 0) wclog(1, "Privateer: bolt reflector: pilot %d's sent a bolt back: shown here (%u so far)", s + 1, shown);
        return true;
    }
    return false;
}
void priv_session_reflected() {
    if (!g_net || g_net->self < 0 || g_net->crew) return;
    const double now = PIC_FullIndex();
    if (g_reflectUntold < 255) g_reflectUntold++;
    if (now - g_reflectToldAt < kReflectTellMs) return;        // (the rest go with the next)
    NetworkMessage msg;
    PrivReflect *r = msg.mutable_priv_reflect();
    r->set_player((Bit32u)g_net->self);
    r->set_count((Bit32u)g_reflectUntold);
    bool sent = false;
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open() && wants_our_space(g_net->peers[i]->player)) {
            g_net->peers[i]->conn.send_best_effort(msg);
            sent = true;
        }
    }
    (void)sent;
    g_reflectUntold = 0;
    g_reflectToldAt = now;
}

void priv_session_fired(Bit16u ship, int groups, Bit16u target) {
    if (!g_net || g_net->self < 0 || !ship || is_puppet_obj(ship)) {
        return;
    }
    // (only where somebody may see it: the receivers copy a shot within their arena alone)
    if (!somebody_within(kShotFarArenaMetres + kShotReachMetres)) {
        return;
    }
    const double now = PIC_FullIndex();
    const bool own = ship == priv_player_ship();
    if (own) {
        // our own ship's guns (id 0): the others' puppet of it fires too (the user: the guest "didn't see any gun fire
        // at all in the arena from the other ship"; "I suppose we should also fire for the actual player cannons")
        if (now - g_net->ownShotAt < kShotEveryMs) return;
        g_net->ownShotAt = now;
    } else {
        NpcTrack *t = track_of(ship, true);
        if (t && now - t->shotAt < kShotEveryMs) {
            return;
        }
        if (t) t->shotAt = now;
    }
    NetworkMessage msg;
    PrivShot *sh = msg.mutable_priv_shot();
    sh->set_player((Bit32u)g_net->self);
    sh->set_id(own ? 0 : ship);
    sh->set_groups((Bit32u)groups);
    // its target as the receivers know ships: our own ship (our seat, 0), a pilot's ship shown here (its seat, 0), an
    // encounter ship of another's shown here (its owner, its id there), one of ours (our seat, its address)
    int tSeat = -1;
    Bit32u tId = 0;
    if (target) {
        int seat = -1;
        Bit32u id = 0;
        if (target == priv_player_ship()) { tSeat = g_net->self; tId = 0; }
        else if (priv_session_puppet_of(target, &seat, &id)) { tSeat = seat; tId = id; }
        else { tSeat = g_net->self; tId = target; }
    }
    sh->set_target_seat(tSeat);
    sh->set_target_id(tId);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open() && wants_our_space(g_net->peers[i]->player)) {
            g_net->peers[i]->conn.send_best_effort(msg);
        }
    }
}

// One puppet given back: moved far off, its AI let go, killed (the game frees it after its death)
void release_obj(Bit16u obj) {
    bool listed = false;
    for (size_t i = 0; i < g_net->quiet.size() && !listed; i++) listed = g_net->quiet[i].first == obj;
    if (!listed && g_net->quiet.size() < 32) {
        g_net->quiet.push_back(std::make_pair(obj, priv_ship_type(obj)));     // (its death a quiet one: no sound)
    }
    Bit32s away[3];
    park_pos(obj, away);
    if (priv_pod_is(obj)) {
        priv_pod_set(obj, away);
    } else {
        priv_ship_set(obj, away, NULL);
        priv_hold_ai(priv_ship_controller(obj), false);
    }
    priv_ship_kill(obj);
}

int g_forceRelease;                 // (a test aid's: !privrelease gives one back at the next frame)

void govern_memory(double now, const Bit32s pos[3]) {
    heap_windows_frame(now);
    for (size_t i = 0; i < g_net->dying.size(); ) {
        if (priv_ship_alive(g_net->dying[i].first, g_net->dying[i].second)) i++;
        else g_net->dying.erase(g_net->dying.begin() + i);     // (freed by the game)
    }
    for (size_t i = 0; i < g_net->quiet.size(); ) {
        if (priv_ship_alive(g_net->quiet[i].first, g_net->quiet[i].second)) i++;
        else g_net->quiet.erase(g_net->quiet.begin() + i);     // (freed by the game)
    }
    if (g_boltGc.stress && g_forceRelease <= 0) return;     // (the bolt stress: no ship given back, so the fire goes on to the limits)
    int low = g_heap.lowSinceRelease;
    if (g_forceRelease > 0) {
        g_forceRelease--;
        low = 0;
    } else if (low >= (1 << 30) || low >= kReleaseFloor || now - g_heap.releasedAt < (low < kUrgentFloor ? kUrgentEveryMs : kReleaseEveryMs)) {
        return;
    }
    // the one to give back: parked first, then encounter ships and pods, then pilots; of a kind the farthest
    double best = -1;
    int bestSeat = -1, bestNpc = -1;
    for (int k = 0; k < kNpcCap; k++) {
        const NpcPuppet &p = g_net->npcs[k];
        if (!p.used || !p.obj || p.killed || p.pod) continue;     // (a pod is not freed by its death: it waits out its time)
        double d = sqrt((p.x - pos[0]) * (p.x - pos[0]) + (p.y - pos[1]) * (p.y - pos[1]) + (p.z - pos[2]) * (p.z - pos[2]));
        const double score = (p.parked ? 3e12 : 1e12) + d;      // (encounter ships last: an enemy not shown still shoots)
        if (score > best) { best = score; bestNpc = k; bestSeat = -1; }
    }
    for (int s = 0; s < kMaxSeats; s++) {
        const Puppet &p = g_net->puppets[s];
        if (!p.obj) continue;
        double d = sqrt((p.x - pos[0]) * (p.x - pos[0]) + (p.y - pos[1]) * (p.y - pos[1]) + (p.z - pos[2]) * (p.z - pos[2]));
        const double score = (p.parked ? 3e12 : 2e12) + d;
        if (score > best) { best = score; bestSeat = s; bestNpc = -1; }
    }
    if (bestNpc < 0 && bestSeat < 0) {
        return;                 // (nothing of ours left: the game's own needs)
    }
    g_heap.releasedAt = now;
    g_heap.released++;
    g_heap.lowSinceRelease = 1 << 30;
    if (bestNpc >= 0) {
        NpcPuppet &p = g_net->npcs[bestNpc];
        wclog(1, "Privateer: the game's memory low (%d free at the lowest): pilot %d's %s (ds:%04X) given back", low, p.seat + 1,
              p.pod ? "cargo pod" : p.type.c_str(), p.obj);
        release_obj(p.obj);
        p.killed = true;        // (its record goes when the game has freed it; made again when there is room)
    } else {
        Puppet &p = g_net->puppets[bestSeat];
        wclog(1, "Privateer: the game's memory low (%d free at the lowest): pilot %d's ship (ds:%04X) given back", low, bestSeat + 1, p.obj);
        if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(p.obj, p.type));
        release_obj(p.obj);
        p.obj = 0;              // (made again when there is room)
        p.pending = false;
        p.parked = false;
    }
}

// A crew's comms (the user, 2026-11-25: "Comms would also be very useful so that either pilot or secondary can run the
// comms").  The game's comm menu puts its choice in the target ship's comm record and that ship's pilot answers at its
// next think.  A crew member's game shows the pilot's ships as puppets, their pilots held: the choice stays in the
// record -- taken out here and told to the pilot's game, which puts it in the real ship's record: the real pilot
// answers there (and acts on it: a taunt angers, a mission's talk goes on).  Every line said on the pilot's comm,
// whoever asked, is told to the crew, whose copy of that ship says it (priv_ship_say: the face on the comm screen, the
// text on the message bar).
void crew_comms_frame() {
    if (priv_crew_pilot()) {
        for (size_t i = 0; i < g_net->crewComms.size(); i++) {
            const Bit16u obj = (Bit16u)g_net->crewComms[i].first;
            const bool ours = obj && priv_scene_has(obj) && priv_ship_is_alive(obj) && !is_puppet_obj(obj) && obj != priv_player_ship();
            if (ours) priv_ship_comm_put(obj, g_net->crewComms[i].second);
            wclog(1, "Privateer: crew: a crew member's comm message %d for ds:%04X (%s): %s", g_net->crewComms[i].second, obj,
                  ours ? priv_ship_cast_name(obj).c_str() : "?", ours ? "handed to it" : "no such ship of ours now");
        }
        g_net->crewComms.clear();
        Bit16u speaker = 0;
        std::string text;
        if (!priv_comm_line(&speaker, &text)) {
            g_net->commSaid.clear();
        } else if (text != g_net->commSaid) {
            g_net->commSaid = text;
            NetworkMessage msg;
            msg.mutable_priv_crew_line()->set_id(speaker && speaker != priv_player_ship() && priv_scene_has(speaker) ? speaker : 0);
            msg.mutable_priv_crew_line()->set_text(text);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send(msg);
            }
            wclog(2, "Privateer: crew: the comm's line told to the crew: %s", text.c_str());
        }
        return;
    }
    if (!priv_crew_gunner()) return;
    for (int k = 0; k < kNpcCap; k++) {
        NpcPuppet &p = g_net->npcs[k];
        if (!p.used || !p.obj || p.parked || p.pod || p.seat != 0 || !priv_ship_alive(p.obj, p.otype)) continue;
        const int m = priv_ship_comm_take(p.obj);
        if (m < 0) continue;
        static double toldAt = -1e9;
        static int toldMsg = -1;
        static Bit32u toldId;
        const double now = PIC_FullIndex();
        if (!priv_crew_comm_chosen() || (m == toldMsg && p.id == toldId && now - toldAt < 3000)) {
            static unsigned dropped;
            if (dropped++ % 50 == 0) wclog(1, "Privateer: crew: comm message %d in our copy of the pilot's %s not ours (its own AI's, or said already): not told (%u so far)",
                                           m, p.cast.c_str(), dropped);
            continue;
        }
        toldAt = now;
        toldMsg = m;
        toldId = p.id;
        NetworkMessage msg;
        msg.mutable_priv_crew_comm()->set_player((Bit32u)g_net->self);
        msg.mutable_priv_crew_comm()->set_id(p.id);
        msg.mutable_priv_crew_comm()->set_msg((Bit32u)m);
        for (size_t i = 0; i < g_net->peers.size(); i++) {
            if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send(msg);
        }
        wclog(1, "Privateer: crew: our comm message %d for the pilot's %s (its ds:%04X) told to the pilot's game", m, p.cast.c_str(), (unsigned)p.id);
    }
    for (size_t i = 0; i < g_net->crewLines.size(); i++) {
        const std::string &line = g_net->crewLines[i].second;
        const size_t c = line.find(": ");
        const std::string name = c == std::string::npos ? "" : line.substr(0, c), text = c == std::string::npos ? line : line.substr(c + 2);
        bool said = false;
        for (int k = 0; k < kNpcCap && !said; k++) {
            NpcPuppet &p = g_net->npcs[k];
            if (p.used && p.obj && !p.parked && !p.pod && p.seat == 0 && p.id == g_net->crewLines[i].first && priv_ship_alive(p.obj, p.otype)) {
                said = priv_ship_say(p.obj, name.c_str(), text.c_str(), -1);
                if (said) priv_let_think(priv_ship_controller(p.obj), kSayThinkFrames);
            }
        }
        wclog(1, "Privateer: crew: the pilot's comm: %s (%s)", line.c_str(), said ? "said here by our copy of that ship" : "its speaker is no ship shown here");
    }
    g_net->crewLines.clear();
}

namespace {
// Missiles (the user, 2026-12-18: "take on missiles if possible.  It may be ok to draw them as dumbfires since for a lot
// of these scenarios they can simply proceed ahead as long as they explode at the right times").  Another machine's
// missiles were never seen here (a missile is no ship of the scene, and a copy fires guns alone), though their hits
// came: a Talon's missiles at Toth's Drayman, shown blowing up with nothing near it.  Now:
// - our game's missiles (our own ship's, or one of our game's ships', not a copy's) are told (`PrivMissile`) when
//   launched, where they fly ten times a second, and their end -- with the ship hit, as the receivers know ships
//   (priv_session_missile_hit, from the game's hit routine), or none when spent;
// - a receiver's copy of the shooter launches one of the game's own missiles (priv_ship_launch_missile: the copy's
//   chosen launcher and missile, on our copy of the target; none taken from it), which the reports then fly, carried on
//   by its velocity between them; at its end it is put on our copy of the ship it hit, where the game's own collision
//   bursts it (harmless: its shooter is a copy, priv_session_hit), or, spent, taken out as a bolt is (its alive byte).
// Only while there is room, as for copied gunfire: within the arena of our ship (8 km while plentiful, else 3 km),
// the heap's low over kShotFloor, the kept pointers under kShotKeptRoom (a missile keeps its shooter and its target),
// the calls' queue short, and kMissileCopies at once.
enum { kMissileCopies = 6, kMissileOut = 16, kMissileEveryMs = 100, kMissileStaleMs = 3000, kMissileTries = 3, kMissileFindMs = 600,
       kMissileBurstMs = 600 };
struct MissileOut { Bit16u obj, shooter; double sentAt; int hitSeat; Bit32u hitId, tag; };   // (tag: its id as told -- the
                                                                                                // game gives a new missile
                                                                                                // a gone one's address)
Bit32u g_missSeq;
std::vector<MissileOut> g_missOut;
struct MissileCopy {
    int seat;
    Bit32u id, shooterId;
    int targetSeat;
    Bit32u targetId;
    Bit16u obj, from;           // our missile flown for it (0: none yet), and the copy that launched it
    double at, askedAt;         // its last report, our launch's
    int tries;
    Bit32s pos[3], vel[3], m[9];
    bool hasM, gone, burst;
    int hitSeat;
    Bit32u hitId;
    double goneAt;
};
std::vector<MissileCopy> g_missIn;
Bit16u g_missFlight;

void missiles_forget() {
    g_missOut.clear();
    g_missIn.clear();
}

// A ship of ours as the receivers know ships (PrivShot's target): our own (our seat, 0), a copy here (its seat, its id
// there), one of our game's (our seat, its address); false: none
bool ship_as_known(Bit16u obj, int *seat, Bit32u *id) {
    if (!obj) return false;
    if (obj == priv_player_ship()) { *seat = g_net->self; *id = 0; return true; }
    if (priv_session_puppet_of(obj, seat, id)) return true;
    *seat = g_net->self;
    *id = obj;
    return true;
}

// ... and the other way: our object for a ship as the sender knows it (0: not shown here)
Bit16u known_ship(int seat, Bit32u id) {
    if (seat < 0 || seat >= kMaxSeats) return 0;
    if (seat == g_net->self) {
        if (id == 0) return priv_player_ship();
        return priv_scene_has((Bit16u)id) && priv_ship_is_alive((Bit16u)id) && !is_puppet_obj((Bit16u)id) ? (Bit16u)id : 0;
    }
    if (id == 0) return g_net->puppets[seat].obj && !g_net->puppets[seat].parked ? g_net->puppets[seat].obj : 0;
    const NpcPuppet *n = npc_of(seat, id, false);
    return n && n->obj && !n->parked && !n->pod ? n->obj : 0;
}

bool missile_live(Bit16u m) {
    Bit16u ms[32];
    const int n = priv_scene_missiles(ms, 32);
    for (int i = 0; i < n; i++) {
        if (ms[i] == m) return priv_r8((Bit16u)(m + kShipAlive)) != 0;
    }
    return false;
}

void send_missile(const MissileOut &o, bool alive) {
    NetworkMessage msg;
    PrivMissile *pm = msg.mutable_priv_missile();
    pm->set_player((Bit32u)g_net->self);
    pm->set_id(o.tag);
    pm->set_shooter(o.shooter == priv_player_ship() ? 0 : o.shooter);
    pm->set_alive(alive);
    if (alive) {
        const Bit16u target = o.shooter == priv_player_ship() ? priv_player_target() : priv_ai_target(o.shooter);
        int ts = -1;
        Bit32u ti = 0;
        if (!ship_as_known(target, &ts, &ti)) ts = -1;
        pm->set_target_seat(ts);
        pm->set_target_id(ti);
        Bit32s pos[3], vel[3], m[9];
        priv_bolt_motion(o.obj, pos, vel);
        priv_ship_matrix(o.obj, m);
        pm->set_x(pos[0]); pm->set_y(pos[1]); pm->set_z(pos[2]);
        pm->set_vx(vel[0]); pm->set_vy(vel[1]); pm->set_vz(vel[2]);
        for (int k = 0; k < 9; k++) pm->add_m(m[k]);
    } else {
        pm->set_hit_seat(o.hitSeat);
        pm->set_hit_id(o.hitId);
    }
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *q = g_net->peers[i];
        if (q->hello && q->conn.is_open() && wants_our_space(q->player)) {
            if (alive) q->conn.send_best_effort(msg); else q->conn.send(msg);
        }
    }
}

void missiles_send(double now) {
    Bit16u ms[32];
    const int n = priv_scene_missiles(ms, 32);
    // the ends first: gone from the scene, or its alive byte down (the game takes it out next)
    for (size_t i = 0; i < g_missOut.size(); ) {
        const MissileOut &o = g_missOut[i];
        bool here = false;
        for (int k = 0; k < n && !here; k++) here = ms[k] == o.obj && priv_r16((Bit16u)(ms[k] + kMissileShooterAt)) == o.shooter;
        if (here && priv_r8((Bit16u)(o.obj + kShipAlive))) { i++; continue; }
        send_missile(o, false);
        wclog(2, "Privateer: our missile ds:%04X ended%s", o.obj, o.hitSeat >= 0 ? (", on pilot " + std::to_string(o.hitSeat + 1) + "'s " +
              (o.hitId ? "ship " + std::to_string(o.hitId) : std::string("own ship"))).c_str() : ", spent");
        g_missOut.erase(g_missOut.begin() + i);
    }
    const bool near = somebody_within(kShotFarArenaMetres + kShotReachMetres);
    for (int k = 0; k < n; k++) {
        const Bit16u m = ms[k], shooter = priv_r16((Bit16u)(m + kMissileShooterAt));
        if (!priv_r8((Bit16u)(m + kShipAlive)) || !shooter || is_puppet_obj(shooter)) continue;
        bool known = false;
        for (size_t i = 0; i < g_missOut.size() && !known; i++) known = g_missOut[i].obj == m;
        if (known || !near || g_missOut.size() >= kMissileOut) continue;
        const MissileOut o = { m, shooter, now, -1, 0, ((++g_missSeq & 0xFFFF) << 16) | m };
        g_missOut.push_back(o);
        send_missile(o, true);
        wclog(2, "Privateer: our game's missile ds:%04X from %s (ds:%04X) told", m, priv_ship_cast_name(shooter).c_str(), shooter);
    }
    for (size_t i = 0; i < g_missOut.size(); i++) {
        if (now - g_missOut[i].sentAt >= kMissileEveryMs) {
            g_missOut[i].sentAt = now;
            send_missile(g_missOut[i], true);
        }
    }
}

MissileCopy *missile_copy(int seat, Bit32u id, bool make) {
    for (size_t i = 0; i < g_missIn.size(); i++) {
        if (g_missIn[i].seat == seat && g_missIn[i].id == id) return &g_missIn[i];
    }
    if (!make || g_missIn.size() >= 32) return NULL;
    MissileCopy c;
    memset(&c, 0, sizeof c);
    c.seat = seat;
    c.id = id;
    c.targetSeat = c.hitSeat = -1;
    c.askedAt = -1e9;
    g_missIn.push_back(c);
    return &g_missIn.back();
}

// our missile flown for c, put where its reports say (carried on by its velocity, a second at most)
void missile_place(MissileCopy &c, double now) {
    double age = (now - c.at) / 1000.0;
    if (age < 0) age = 0;
    if (age > 1) age = 1;
    Bit32s pos[3];
    for (int k = 0; k < 3; k++) pos[k] = c.pos[k] + (Bit32s)(c.vel[k] * age);
    priv_bolt_set(c.obj, pos, c.vel);
    if (c.hasM) priv_ship_set(c.obj, pos, c.m);
}

void missile_retire(MissileCopy &c) {
    if (c.obj && missile_live(c.obj)) priv_w8((Bit16u)(c.obj + kShipAlive), 0);
    c.obj = 0;
}

void take_missile(int seat, const PrivMissile &pm) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self || g_net->crew) return;
    MissileCopy *c = missile_copy(seat, pm.id(), pm.alive());
    if (!c) return;
    const double now = PIC_FullIndex();
    if (!pm.alive()) {
        if (!c->gone) {
            c->gone = true;
            c->goneAt = now;
            c->hitSeat = pm.has_hit_seat() ? pm.hit_seat() : -1;
            c->hitId = pm.hit_id();
        }
        return;
    }
    if (c->gone) return;
    c->at = now;
    c->shooterId = pm.shooter();
    c->targetSeat = pm.has_target_seat() ? pm.target_seat() : -1;
    c->targetId = pm.target_id();
    c->pos[0] = pm.x(); c->pos[1] = pm.y(); c->pos[2] = pm.z();
    c->vel[0] = pm.vx(); c->vel[1] = pm.vy(); c->vel[2] = pm.vz();
    c->hasM = pm.m_size() == 9;
    for (int k = 0; c->hasM && k < 9; k++) c->m[k] = pm.m(k);
}

}  // namespace

void priv_session_missile_hit(Bit16u missile, Bit16u target) {
    if (!g_net || g_net->self < 0) return;
    for (size_t i = 0; i < g_missOut.size(); i++) {
        if (g_missOut[i].obj == missile && g_missOut[i].hitSeat < 0) {
            int seat = -1;
            Bit32u id = 0;
            if (ship_as_known(target, &seat, &id)) { g_missOut[i].hitSeat = seat; g_missOut[i].hitId = id; }
        }
    }
}

namespace {
void missiles_frame(double now) {
    if (g_net->crew) return;
    const Bit16u flight = priv_player_ship();
    if (flight != g_missFlight) {
        g_missFlight = flight;
        missiles_forget();
    }
    missiles_send(now);
    if (g_missIn.empty()) return;
    Bit16u ms[32];
    const int nm = priv_scene_missiles(ms, 32);
    int flying = 0;
    for (size_t i = 0; i < g_missIn.size(); i++) if (g_missIn[i].obj) flying++;
    Bit32s own[3];
    priv_player_pos(own);
    const bool roomy = heap_low_recent(2) >= kShotFloor && priv_kept_pointers() < kShotKeptRoom && priv_calls_queued() < kShotCallsRoom;
    const bool plenty = roomy && heap_low_recent(2) >= kShotFarFloor && priv_kept_pointers() < kShotFarKeptRoom && priv_calls_queued() < kShotFarCallsRoom;
    static unsigned launched, burst, spent, skipped;
    for (size_t i = 0; i < g_missIn.size(); ) {
        MissileCopy &c = g_missIn[i];
        // ours still flying for it?  (it may have burst on something on its way: harmless, and then it is done here)
        if (c.obj && !missile_live(c.obj)) {
            wclog(2, "Privateer: pilot %d's missile %u (ds:%04X here) burst%s", c.seat + 1, c.id, c.obj,
                  c.gone ? " on the ship it hit, as its owner's" : " here before its owner's ended (harmless)");
            if (c.gone && c.hitSeat >= 0) burst++;
            c.obj = 0;
            c.burst = true;
        }
        if (c.obj && priv_r16((Bit16u)(c.obj + kMissileShooterAt)) != c.from) c.obj = 0;      // (its memory another's now)
        if (!c.obj && !c.burst && !c.gone && now - c.askedAt < kMissileFindMs) {
            // the launch asked for: our new missile, from that copy, not one flown for another
            for (int k = 0; k < nm && !c.obj; k++) {
                if (priv_r16((Bit16u)(ms[k] + kMissileShooterAt)) != c.from || !priv_r8((Bit16u)(ms[k] + kShipAlive))) continue;
                bool taken = false;
                for (size_t j = 0; j < g_missIn.size() && !taken; j++) taken = g_missIn[j].obj == ms[k];
                if (!taken) {
                    c.obj = ms[k];
                    flying++;
                    launched++;
                    wclog(2, "Privateer: pilot %d's missile %u flown here as ds:%04X (from ds:%04X; %u so far, %u burst on their ships, %u spent, %u left out)",
                          c.seat + 1, c.id, c.obj, c.from, launched, burst, spent, skipped);
                }
            }
        }
        if (c.gone) {
            // its end: on our copy of the ship it hit (the game's own collision bursts it there), else taken out
            const Bit16u hit = c.hitSeat >= 0 ? known_ship(c.hitSeat, c.hitId) : 0;
            if (c.obj && hit && now - c.goneAt < kMissileBurstMs) {
                Bit32s hp[3];
                priv_ship_pos(hit, hp);
                const Bit32s zero[3] = { 0, 0, 0 };
                priv_bolt_set(c.obj, hp, zero);
                i++;
                continue;
            }
            if (c.obj) {
                if (hit) burst++; else spent++;
                wclog(2, "Privateer: pilot %d's missile %u (ds:%04X here) ended%s", c.seat + 1, c.id, c.obj,
                      hit ? (now - c.goneAt < kMissileBurstMs ? ": on the ship it hit, not burst there in time: taken out" : "") : ": spent, taken out");
                missile_retire(c);
            } else if (c.burst || c.tries) {
                wclog(2, "Privateer: pilot %d's missile %u ended%s", c.seat + 1, c.id, c.burst ? " (ours for it burst already)" : " (ours for it never seen)");
            }
            g_missIn.erase(g_missIn.begin() + i);
            continue;
        }
        if (now - c.at > kMissileStaleMs) {
            missile_retire(c);
            g_missIn.erase(g_missIn.begin() + i);
            continue;
        }
        if (c.obj) {
            missile_place(c, now);
        } else if (!c.burst && c.tries < kMissileTries && now - c.askedAt >= kMissileFindMs) {
            const Bit16u from = known_ship(c.seat, c.shooterId);
            const double dx = (c.pos[0] - (double)own[0]) / kUnitsPerMetre, dy = (c.pos[1] - (double)own[1]) / kUnitsPerMetre,
                         dz = (c.pos[2] - (double)own[2]) / kUnitsPerMetre;
            const double arena = plenty ? kShotFarArenaMetres : kShotArenaMetres;
            if (from && roomy && flying < kMissileCopies && dx * dx + dy * dy + dz * dz <= arena * arena) {
                const Bit16u target = c.targetSeat >= 0 ? known_ship(c.targetSeat, c.targetId) : 0;
                if (priv_ship_launch_missile(from, target)) {
                    c.from = from;
                    c.askedAt = now;
                    c.tries++;
                }
            } else if (c.tries == 0 && c.askedAt < 0) {
                c.askedAt = now - kMissileFindMs + 500;     // (asked again in half a second)
                skipped++;
            }
        }
        i++;
    }
}
}  // namespace

void priv_session_frame() {
    if (!g_net || g_net->self < 0 || !priv_in_flight()) {
        return;
    }
    const double now = PIC_FullIndex();
    // a new flight (a launch, a jump, a load): the old scene's ships are gone
    const Bit16u ship = priv_player_ship();
    if (ship != g_net->flightShip) {
        forget_puppets("a new flight");
        g_net->flightShip = ship;
        g_net->lastAt = -1e9;
    }
    Bit32s pos[3];
    priv_player_pos(pos);
    if (now > g_net->lastAt && now - g_net->lastAt < 1000) {
        const double dt = (now - g_net->lastAt) / 1000.0;
        g_net->vx = (pos[0] - g_net->lastX) / dt;
        g_net->vy = (pos[1] - g_net->lastY) / dt;
        g_net->vz = (pos[2] - g_net->lastZ) / dt;
    }
    g_net->lastX = pos[0];
    g_net->lastY = pos[1];
    g_net->lastZ = pos[2];
    g_net->lastAt = now;
    // ours, while somebody shares our system near enough
    bool wanted = false;
    for (int s = 0; s < kMaxSeats && !wanted; s++) {
        const double d = s == g_net->self ? -1 : distance_to(g_net->pilots[s]);
        wanted = d >= 0 && d < kStateMetres;
    }
    if (g_net->crew) {
        // a crew's room: the pilot's state every frame while a gunner flies (their copies of the ship are put where it
        // says); a gunner's own is nobody's business, but its turret is the pilot's (15 a second)
        wanted = false;
        if (priv_crew_pilot()) {
            for (int s = 1; s < kMaxSeats && !wanted; s++) wanted = g_net->pilots[s].known && g_net->pilots[s].flying;
            if (wanted) send_state(now);
        } else if (now - g_net->turretAt >= 1000.0 / kStatesPerSecond || priv_crew_volley_new()) {
            // (15 a second, and at once with a volley of ours: the pilot's game shows it where ours is)
            int turret = 0;
            Bit32s yaw = 0, pitch = 0, m[9];
            bool fire = false;
            unsigned shots = 0;
            bool tractor = false;
            Bit32u tractorId = 0;
            if (priv_crew_turret_report(&turret, &yaw, &pitch, m, &fire, &shots, &tractor, &tractorId)) {
                g_net->turretAt = now;
                NetworkMessage msg;
                PrivTurret *t = msg.mutable_priv_turret();
                t->set_player((Bit32u)g_net->self);
                t->set_turret((Bit32u)turret);
                t->set_yaw(yaw);
                t->set_pitch(pitch);
                for (int i = 0; i < 9; i++) t->add_m(m[i]);
                t->set_fire(fire);
                t->set_shots(shots);
                if (tractor) {
                    t->set_tractor(true);
                    t->set_tractor_id(tractorId);
                }
                PrivVolleyData vs[4];
                const int nv = priv_crew_recent_volleys(vs, 4, 250);
                for (int i = 0; i < nv; i++) {
                    PrivVolley *pv = t->add_volleys();
                    pv->set_seq(vs[i].seq);
                    pv->set_state_ms(vs[i].stateMs);
                    pv->set_held_ms(vs[i].heldMs);
                    for (int b = 0; b < vs[i].n; b++) for (int k = 0; k < 6; k++) pv->add_bolts(vs[i].bolt[b][k]);
                }
                for (size_t i = 0; i < g_net->peers.size(); i++) {
                    if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) g_net->peers[i]->conn.send_best_effort(msg);
                }
            }
        }
    } else if (wanted && now - g_net->stateAt >= 1000.0 / kStatesPerSecond) {
        send_state(now);
    }
    if (wanted && !g_net->crew) {
        // our guns, for the others' copy of our ship (section 38): when they change (bought, switched with G) and
        // every few seconds (a pilot come near since)
        std::vector<std::string> guns;
        priv_ship_gun_list(ship, guns);
        // (the time since each gun's shot changes every frame: no change, and nothing the others use)
        for (size_t i = 0; i < guns.size(); i++) for (int k = 0x2F; k < 0x33; k++) guns[i][k] = 0;
        std::string all;
        for (size_t i = 0; i < guns.size(); i++) all += guns[i];
        if (all != g_net->gunsSent || now - g_net->gunsAt >= kGunsEveryMs) {
            g_net->gunsSent = all;
            g_net->gunsAt = now;
            NetworkMessage msg;
            PrivGuns *pg = msg.mutable_priv_guns();
            pg->set_player((Bit32u)g_net->self);
            for (size_t i = 0; i < guns.size(); i++) pg->add_gun(guns[i]);
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *to = g_net->peers[i];
                if (to->hello && to->conn.is_open() && wants_our_space(to->player)) to->conn.send(msg);
            }
        }
    }
    // the encounter ships of a nav point we own, and our cargo pods, to the others near
    if (wanted && now - g_net->sceneAt >= kSceneEveryMs) {
        // every ship of our game's own near us: a nav point's encounter where we own it, and wherever we are what
        // came with us -- an escort's ship, a mission's, pursuers (a game not owning the nav has no others: its wings
        // there were refused; measured, a guest's scene = its puppets)
        send_scene(now);
    }
    govern_memory(now, pos);
    // the encounter ships first (the first claim on the game's memory: co-op, an enemy not shown still shoots), then
    // the other pilots
    frame_npcs(now, pos);
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->crew) {
            continue;       // (a crew's room: nobody's ship is shown beside ours -- they are aboard it)
        }
        Puppet &p = g_net->puppets[s];
        if (s == g_net->self) {
            // (an open room joined again in another seat, docs section 40: the ship of the pilot who had it before us,
            // if we showed it, given back quietly)
            if (p.obj) {
                wclog(1, "Privateer: the ship of our new seat's pilot before us given back");
                if (priv_ship_alive(p.obj, p.type)) {
                    if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(p.obj, p.type));
                    release_obj(p.obj);
                }
                p = Puppet();
            }
            continue;
        }
        if (p.obj && !priv_ship_alive(p.obj, p.type)) {
            wclog(1, "Privateer: pilot %d's ship is gone from our game (destroyed?)", s + 1);
            priv_hold_ai(priv_ship_controller(p.obj), false);
            p.obj = 0;
        }
        if (p.obj && (p.release || (p.reported && !p.appearance.empty() && !p.made.empty() && p.appearance != p.made))) {
            // its pilot left the room (an open room: the seat may be another's next), or flies another ship now (bought
            // at a base): ours given back quietly, made again as it is when it is near
            wclog(1, "Privateer: pilot %d's %s here given back (%s)", s + 1, p.made.c_str(), p.release ? "its pilot left the room" : ("it flies a " + p.appearance + " now").c_str());
            if (g_net->dying.size() < 32) g_net->dying.push_back(std::make_pair(p.obj, p.type));
            release_obj(p.obj);
            p.obj = 0;
            p.pending = false;
            p.parked = false;
        }
        p.release = false;
        const double age = now - p.at;
        const bool fresh = p.reported && age < kStateStaleMs && p.system == g_system && !g_system.empty();
        double ex = 0, ey = 0, ez = 0, d = -1;
        if (fresh) {
            const double t = (age < kExtrapolateMs ? age : kExtrapolateMs) / 1000.0;
            ex = p.x + p.vx * t;
            ey = p.y + p.vy * t;
            ez = p.z + p.vz * t;
            d = sqrt((ex - pos[0]) * (ex - pos[0]) + (ey - pos[1]) * (ey - pos[1]) + (ez - pos[2]) * (ez - pos[2])) / kUnitsPerMetre;
        }
        const bool near = fresh && d < (p.obj && !p.parked ? kPuppetGoneMetres : kPuppetMetres);
        Bit32s at[3] = { (Bit32s)ex, (Bit32s)ey, (Bit32s)ez };
        if (near && !p.obj && !p.pending && room_for_a_ship("a pilot's ship")) {
            p.pending = priv_spawn_ship(type_of(p.appearance), p.appearance.empty() ? "CLUNKER" : p.appearance.c_str(),
                                        g_net->pilots[s].cast.c_str(), at, p.m, puppet_made, s);
        } else if (near && p.obj) {
            const Pilot &q = g_net->pilots[s];
            if (!q.guns.empty() && (p.gunsApplied != q.gunsSerial || p.gunsObj != p.obj)) {
                // its pilot's guns on our copy of its ship (section 38: else the stock type's fire)
                const int k = priv_ship_set_guns(p.obj, q.guns);
                p.gunsApplied = q.gunsSerial;
                p.gunsObj = p.obj;
                wclog(1, "Privateer: pilot %d's ship here given its pilot's guns (%d of its forward guns)", s + 1, k);
            }
            priv_ship_set(p.obj, at, p.m);
            // its afterburner's flames as its pilot's (section 39), out with its reports (a second's silence)
            {
                const bool lit = p.burner && age < 1000;
                if (lit != priv_ship_afterburner(p.obj)) wclog(2, "Privateer: pilot %d's afterburner %s here", s + 1, lit ? "lit" : "out");
                priv_ship_set_afterburner(p.obj, lit);
            }
            if (p.damage) {
                // (its shields and armour as its own game has them: what our target display shows of it)
                priv_ship_set_armor(p.obj, p.armor);
                priv_ship_set_shields(p.obj, p.shield);
            }
            if (priv_thinking(priv_ship_controller(p.obj))) priv_ship_fire(p.obj, false);

            p.parked = false;
        } else if (p.obj && !p.parked) {
            // out of reach: far off, kept for its return
            Bit32s away[3];
            park_pos(p.obj, away);
            priv_ship_set(p.obj, away, NULL);
            p.parked = true;
            wclog(2, "Privateer: pilot %d's ship parked (%s)", s + 1, fresh ? "out of reach" : "no reports");
        }
    }
    if (g_net->crew) crew_comms_frame();
    bolts_gc(now);
    frame_chats_and_shots();
    missiles_frame(now);
    turns_frame();
    extras_make_frame(now);
    drones_frame(now);
}

void priv_session_force_release() { g_forceRelease++; }


// A test aid (!privprovoke): a provocation of the nearest encounter ship of another's shown here sent to its owner, as our
// first hit or taunt of it sends one
void priv_session_test_provoke() {
    if (!g_net || g_net->self < 0) return;
    Bit32s pos[3];
    priv_player_pos(pos);
    NpcPuppet *best = NULL;
    double bd = 1e30;
    for (int k = 0; k < kNpcCap; k++) {
        NpcPuppet &p = g_net->npcs[k];
        if (!p.used || !p.obj || p.parked || p.pod || p.killed) continue;
        const double d = (p.x - pos[0]) * (p.x - pos[0]) + (p.y - pos[1]) * (p.y - pos[1]) + (p.z - pos[2]) * (p.z - pos[2]);
        if (d < bd) { bd = d; best = &p; }
    }
    if (best) {
        best->provokedAt = -1e9;
        send_provoke(*best, PIC_FullIndex());
    }
}

// A puppet of ours parked far off (a pilot's ship or an encounter ship out of reach): not where its ship is
bool priv_session_puppet_parked(Bit16u obj) {
    if (!g_net || !obj) return false;
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj == obj) return g_net->puppets[s].parked;
    }
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].obj == obj) return g_net->npcs[k].parked;
    }
    return false;
}

// Whose a puppet is: the seat, and the ship's id in its owner's game (0: the pilot's own ship); false: not a puppet
bool priv_session_puppet_of(Bit16u obj, int *seat, Bit32u *id) {
    if (!g_net || !obj) return false;
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj == obj) { *seat = s; *id = 0; return true; }
    }
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].obj == obj) { *seat = g_net->npcs[k].seat; *id = g_net->npcs[k].id; return true; }
    }
    return false;
}

// A pilot's latest reported place in our system (false: none fresh, under 5 s)
bool priv_session_pilot_pos(int seat, Bit32s out[3]) {
    if (!g_net || seat < 0 || seat >= kMaxSeats || seat == g_net->self) return false;
    const Puppet &p = g_net->puppets[seat];
    if (!p.reported || PIC_FullIndex() - p.at > 5000 || p.system != g_system) return false;
    out[0] = (Bit32s)p.x; out[1] = (Bit32s)p.y; out[2] = (Bit32s)p.z;
    return true;
}

// A pilot's mission nav points as we know them (seat < 0 or ours: our own)
unsigned priv_session_pilot_missions(int seat) {
    if (!g_net || seat < 0 || seat >= kMaxSeats || seat == g_net->self) return priv_mission_navs();
    return g_net->pilots[seat].missions;
}

// A pilot's ship in our game: ours, or its puppet (0 none here)
Bit16u priv_session_pilot_ship(int seat) {
    if (!g_net || seat < 0 || seat >= kMaxSeats) return 0;
    if (seat == g_net->self) return priv_player_ship();
    const Puppet &p = g_net->puppets[seat];
    return p.obj && !p.parked ? p.obj : 0;
}

// Co-op (the user: "This is mostly coop not PvP and if no one can spawn when players are present then it may be
// boring"): a hostile wing the game spawns where other pilots are present gets more ships of its own, made by the game
// itself (wcnet_priv.cpp, wing_extend: a larger ship array, a higher count, its orders and formation): +1 for 2-3
// pilots, +2 for 4-5, +3 for 6-8, at most that many a nav point a flight, and only while the owner's heap can take
// some 1.2 KB each over the create floor (measured, docs section 15: 8 pilots together and the natural encounter + 3
// is safe, + 5 the edge).
enum { kExtrasMax = 3, kExtraNearBytes = 1200 };
const double kComingMetres = 20000.0;
enum { kBaseSphereMetres = 17000 };     // (a base's nav sphere, as the game's: the nav points' are 12,000)

bool hostile_cast(const std::string &cast) {
    // (a test knob, env only: WCPRIVEXTRASANY=1 takes any wing for a hostile one -- the rigs' launch encounters are a
    // merchant's and the militia's, a hostile wing with several pilots by is luck)
    static const bool any = getenv("WCPRIVEXTRASANY") && getenv("WCPRIVEXTRASANY")[0] == '1';
    if (any) return true;
    return cast.compare(0, 3, "PIR") == 0 || cast.compare(0, 3, "KIL") == 0 || cast.compare(0, 3, "RET") == 0 || cast.compare(0, 3, "BOU") == 0 ||
           cast.compare(0, 3, "COM") == 0;      // (COM_AF, COM_DF, COM_SF: the Retros of the Mission Computer's missions)
}

int extras_for(int pilots) {
    if (g_net && g_net->waves == kWavesEasy) return 0;     // (the room's Easy: the mission's numbers alone)
    return pilots <= 1 ? 0 : (pilots / 2 < kExtrasMax ? pilots / 2 : kExtrasMax);
}

int priv_session_wing_extras(int sphereId, const char *cast, int count, bool *share) {
    if (share) *share = false;
    if (!g_net || g_net->self < 0 || !priv_in_flight() || !hostile_cast(cast)) {
        if (g_net) wclog(2, "Privateer: co-op: a wing of %d %s at nav %d: none added (%s)", count, cast, sphereId, !priv_in_flight() ? "not in flight yet" : g_net->self < 0 ? "no seat" : "not hostile");
        return 0;
    }
    // the pilots here or coming: present, or within 20 km of the sphere's edge by their latest places (a group flying
    // together arrives seconds apart, and the game spawns the encounter as the first one enters)
    unsigned present = present_at(g_system, sphereId) | seat_bit(g_net->self);
    PrivSphere sp[17];
    int ns = priv_spheres(sp, 16);
    const double now = PIC_FullIndex();
    bool known = false;
    for (int i = 0; i < ns; i++) known = known || sp[i].id == sphereId;
    if (!known && priv_player_ship()) {
        // (a launch's encounter: the spheres are read at the flight's first frame, after it -- we launch from inside the
        // base's sphere: our place stands for its centre, a base's radius for its own)
        Bit32s at[3];
        priv_player_pos(at);
        sp[ns].id = sphereId;
        sp[ns].x = at[0];
        sp[ns].y = at[1];
        sp[ns].z = at[2];
        sp[ns].radius = kBaseSphereMetres;
        ns++;
    }
    for (int i = 0; i < ns; i++) {
        if (sp[i].id != sphereId) continue;
        const double reach = ((double)sp[i].radius + kComingMetres) * kUnitsPerMetre;
        for (int s = 0; s < kMaxSeats; s++) {
            const Puppet &p = g_net->puppets[s];
            if (s == g_net->self) continue;
            if (p.reported && now - p.at <= 2000 && p.system == g_system) {
                const double dx = p.x - sp[i].x, dy = p.y - sp[i].y, dz = p.z - sp[i].z;
                if (dx * dx + dy * dy + dz * dz <= reach * reach) present |= 1u << s;
            }
            // (or by its presence, sent every 15 s and on a move: a pilot flying while we were at a base sends us no
            // states -- it waits for us outside as we launch)
            const Pilot &q = g_net->pilots[s];
            if (q.known && q.flying && q.system == g_system && now - q.at <= 20000) {
                const double dx = q.x - sp[i].x, dy = q.y - sp[i].y, dz = q.z - sp[i].z;
                if (dx * dx + dy * dy + dz * dz <= reach * reach) present |= 1u << s;
            }
        }
    }
    int pilots = 0;
    for (int s = 0; s < kMaxSeats; s++) {
        if (present & (1u << s)) pilots++;
    }
    wclog(2, "Privateer: co-op: a wing of %d %s at nav %d: %d pilots here or coming (seats %02X)", count, cast, sphereId, pilots, present);
    if (g_net->extrasSystem != g_system || g_net->extrasNav != sphereId || g_net->extrasFlight != g_net->flightShip) {
        g_net->extrasSystem = g_system;
        g_net->extrasNav = sphereId;
        g_net->extrasFlight = g_net->flightShip;
        g_net->extrasMade = 0;
    }
    // (hard: every hostile wing doubled, at least the co-op extras, each wing its own -- all of it ours, as the extras
    // were before the shares)
    int n = g_net->waves == kWavesHard ? (pilots >= 2 ? std::max(count, extras_for(pilots)) : 0) : extras_for(pilots) - g_net->extrasMade;
    if (n <= 0) {
        return 0;
    }
    // Shared out (the user, 2026-12-06: "assign ownership of those extras to the associated player so they get lag free
    // experiences they can easily taunt for those extra wingmen"; an extra may go after us "if no other option exists in
    // the sphere"): the other pilots here or coming take them in turn, the lowest seat first, each made by that pilot's
    // own game -- after that pilot, as the game's AI goes after its player -- and our wing stays as the game made it.
    // A pilot whose game cannot (an older page's: its presence does not say own_extras) leaves its turn to our wing.
    // A crew's room has one ship: our wing, as before.
    g_net->sharesPending.clear();
    if (!g_net->crew && g_net->waves == kWavesMedium) {
        int others[kMaxSeats], no = 0;
        for (int s = 0; s < kMaxSeats; s++) {
            if ((present & (1u << s)) && s != g_net->self) others[no++] = s;
        }
        int kept = 0;
        for (int i = 0; i < n && no; i++) {
            const int seat = others[i % no];
            const Pilot &q = g_net->pilots[seat];
            if (!q.ownExtras || !q.flying || q.system != g_system) {
                kept++;
                continue;
            }
            size_t j = 0;
            while (j < g_net->sharesPending.size() && g_net->sharesPending[j].first != seat) j++;
            if (j == g_net->sharesPending.size()) g_net->sharesPending.push_back(std::make_pair(seat, 0));
            g_net->sharesPending[j].second++;
        }
        if (!no) kept = n;
        const int shared = n - kept;
        if (shared > 0) {
            g_net->extrasMade += shared;
            g_net->sharesSystem = g_system;
            g_net->sharesNav = sphereId;
            if (share) *share = true;
            std::string who;
            for (size_t j = 0; j < g_net->sharesPending.size(); j++) {
                who += (j ? ", pilot " : "pilot ") + std::to_string(g_net->sharesPending[j].first + 1) + " " +
                       std::to_string(g_net->sharesPending[j].second);
            }
            wclog(1, "Privateer: co-op: %d pilots at nav %d; the wing's (%d %s) %d more made by the others' games (%s), %d by ours", pilots,
                  sphereId, count, cast, shared, who.c_str(), kept);
        }
        n = kept;
        if (n <= 0) return 0;
    }
    const int low = heap_low_recent(2);
    const int afford = low >= (1 << 30) ? n : (low - kCreateFloor) / kExtraNearBytes;
    if (afford < n) {
        wclog(1, "Privateer: co-op: %d pilots at nav %d; the game's memory (%d at the lowest) takes %d more ships of %d", pilots, sphereId, low,
              afford < 0 ? 0 : afford, n);
        n = afford;
    }
    (void)count;
    return n > 0 ? n : 0;
}

// (the owner) the shares sent, once the wing's first ship is made (its names: the ships the others' games make)
void priv_session_wing_shares(int sphereId, Bit16u firstShip) {
    if (!g_net || g_net->sharesPending.empty()) return;
    if (!firstShip || sphereId != g_net->sharesNav || g_net->sharesSystem != g_system) {
        wclog(1, "Privateer: co-op: the wing at nav %d not made: no shares sent", sphereId);
        g_net->sharesPending.clear();
        return;
    }
    const std::string type = priv_ship_type_name(firstShip), app = priv_ship_appearance_name(firstShip), cast = priv_ship_cast_name(firstShip);
    if (type.empty() || type.size() > 8 || app.empty() || app.size() > 8 || cast.empty() || cast.size() > 8 || !hostile_cast(cast)) {
        wclog(1, "Privateer: co-op: the wing at nav %d's first ship unreadable (%s %s %s): no shares sent", sphereId, type.c_str(), app.c_str(),
              cast.c_str());
        g_net->sharesPending.clear();
        return;
    }
    for (size_t j = 0; j < g_net->sharesPending.size(); j++) {
        const int seat = g_net->sharesPending[j].first;
        NetworkMessage msg;
        PrivExtras *e = msg.mutable_priv_extras();
        e->set_player((Bit32u)g_net->self);
        e->set_to((Bit32u)seat);
        e->set_system(g_system);
        e->set_nav(sphereId);
        e->set_type(type);
        e->set_appearance(app);
        e->set_cast(cast);
        e->set_count((Bit32u)g_net->sharesPending[j].second);
        for (size_t i = 0; i < g_net->peers.size(); i++) {
            Peer *q = g_net->peers[i];
            if (q->hello && q->conn.is_open() && to_seat(q, seat)) q->conn.send(msg);
        }
        wclog(1, "Privateer: co-op: pilot %d's game to make %d %s (%s, %s) of our wing at nav %d", seat + 1, g_net->sharesPending[j].second,
              type.c_str(), app.c_str(), cast.c_str(), sphereId);
    }
    g_net->sharesPending.clear();
}

// (a helper) another's wing's extras for our game: made one at a time as our memory allows (extras_make_frame), within
// 20 s, while we fly in that system; a hostile cast's only, kExtrasMax at most a message, 6 waiting at most
enum { kExtrasWaitingMost = 6 };
const double kExtrasMakeWithinMs = 20000.0, kExtrasAheadMetres = 5000.0, kExtrasApartMetres = 400.0;

void take_extras(const PrivExtras &e, int from) {
    const std::string type = e.type(), app = e.appearance(), cast = e.cast(), system = e.system();
    const char *no = NULL;
    if (!priv_in_flight() || !priv_player_ship()) no = "we are not flying";
    else if (g_net->crew) no = "a crew's room";
    else if (system != g_system) no = "we are in another system";
    else if (e.count() < 1 || e.count() > (Bit32u)kExtrasMax) no = "a count out of range";
    else if (type.empty() || type.size() > 8 || app.empty() || app.size() > 8 || cast.empty() || cast.size() > 8 || !hostile_cast(cast)) no = "not a hostile ship's names";
    if (no) {
        wclog(1, "Privateer: co-op: pilot %d's wing's extras for us (%u) not made: %s", from + 1, e.count(), no);
        return;
    }
    for (Bit32u k = 0; k < e.count() && g_net->extrasToMake.size() < kExtrasWaitingMost; k++) {
        PrivNet::ExtraToMake x;
        x.type = type;
        x.appearance = app;
        x.cast = cast;
        x.from = from;
        x.nav = e.nav();
        x.k = (int)k;
        x.at = PIC_FullIndex();
        g_net->extrasToMake.push_back(x);
    }
    wclog(1, "Privateer: co-op: pilot %d's wing at nav %d gives our game %u %s (%s, %s) to make", from + 1, (int)e.nav(), e.count(), type.c_str(),
          app.c_str(), cast.c_str());
}

void extra_made(int tag, Bit16u obj) {
    if (!g_net) return;
    g_net->extraSpawning = false;
    if (!obj) {
        wclog(1, "Privateer: co-op: an added ship (%d) not made by the game", tag);
        return;
    }
    priv_ship_anger(obj);
    g_net->extrasOwn++;
    wclog(1, "Privateer: co-op: our added %s (ds:%04X) made, after us (%d this flight)", priv_ship_cast_name(obj).c_str(), obj, g_net->extrasOwn);
}

// At the frame: the next one made, in front of us kExtrasAheadMetres (each kExtrasApartMetres to one side), facing us
void extras_make_frame(double now) {
    if (g_net->extrasToMake.empty()) return;
    if (g_net->extraSpawning && now - g_net->extraSpawnAt < 5000) return;     // (a spawn queued, not yet made)
    g_net->extraSpawning = false;
    while (!g_net->extrasToMake.empty() && now - g_net->extrasToMake.front().at > kExtrasMakeWithinMs) {
        wclog(1, "Privateer: co-op: an added %s for us not made within %d s: dropped", g_net->extrasToMake.front().cast.c_str(),
              (int)(kExtrasMakeWithinMs / 1000));
        g_net->extrasToMake.erase(g_net->extrasToMake.begin());
    }
    if (g_net->extrasToMake.empty() || !priv_in_flight() || !priv_player_ship()) return;
    if (!room_for_a_ship("a ship added for us", kExtraNearBytes)) return;
    const PrivNet::ExtraToMake x = g_net->extrasToMake.front();
    g_net->extrasToMake.erase(g_net->extrasToMake.begin());
    Bit32s pos[3], m[9], f[9];
    priv_player_pos(pos);
    priv_player_matrix(m);
    const double side = (x.k - 1) * kExtrasApartMetres;
    for (int i = 0; i < 3; i++) {
        // (the matrix's rows: right, forward, up, 256 a unit; the world 256 units a metre: a row times metres)
        pos[i] += (Bit32s)(m[3 + i] * kExtrasAheadMetres + m[i] * side);
        f[i] = -m[i];           // (turned about: facing us)
        f[3 + i] = -m[3 + i];
        f[6 + i] = m[6 + i];
    }
    g_net->extraSpawning = priv_spawn_ship(x.type.c_str(), x.appearance.c_str(), x.cast.c_str(), pos, f, extra_made, x.k);
    g_net->extraSpawnAt = now;
    if (!g_net->extraSpawning) wclog(1, "Privateer: co-op: an added %s for us not made: the spawn refused", x.cast.c_str());
}

void priv_session_wing_extended(int sphereId, int extras) {
    if (!g_net) return;
    g_net->extrasMade += extras;
    (void)sphereId;
}

void priv_session_our_death() {
    if (!g_net || g_net->self < 0) {
        return;
    }
    NetworkMessage msg;
    PrivState *st = msg.mutable_priv_state();
    st->set_player((Bit32u)g_net->self);
    st->set_frame(++g_net->frame);
    st->set_system(g_system);
    st->set_x((Bit32s)g_net->lastX);
    st->set_y((Bit32s)g_net->lastY);
    st->set_z((Bit32s)g_net->lastZ);
    st->set_destroyed(true);
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        if (g_net->peers[i]->hello && g_net->peers[i]->conn.is_open()) {
            g_net->peers[i]->conn.send(msg);
        }
    }
    wclog(1, "Privateer: our ship's destruction told to the room");
}

void priv_session_counts(int &pilots, int &npcs, int &pods) {
    pilots = npcs = pods = 0;
    if (!g_net) {
        return;
    }
    for (int s = 0; s < kMaxSeats; s++) {
        if (g_net->puppets[s].obj) pilots++;
    }
    for (int k = 0; k < kNpcCap; k++) {
        if (g_net->npcs[k].used && g_net->npcs[k].obj) {
            if (g_net->npcs[k].pod) pods++; else npcs++;
        }
    }
}

bool priv_session_active() {
    return g_net != NULL && (g_net->host || g_net->self >= 0);
}

}  // namespace wc

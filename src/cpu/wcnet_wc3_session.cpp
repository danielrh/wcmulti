/*
 *  Wing Commander III's session (wcnet_wc3.h, docs/wc3.md).
 *
 *  The host is seat 0 (the room's, or the TCP listener); a guest opens a stream to it and says hello, the host answers
 *  with the guest's seat.  Each pilot sends its state (Wc3State) ten times a second: the room its gameflow stands in,
 *  whether it is idle there, the act and scene.
 *
 *  Following the host: the gameflow's hotspots that start a mission (Flight Control's "Attend BRIEFING", the wingman
 *  chosen after it, Flight Control's "Go to FLIGHT DECK") are the host's to click.  When the host runs one, its room,
 *  gump and code index go to the guests (Wc3Follow), in order; a guest whose gameflow is idle in that room runs the
 *  same code (the briefing plays, the same wingman is chosen, the launch), one brought to Flight Control first when it
 *  stands elsewhere.  A guest's own clicks on those hotspots are swallowed while the host is there (alone it plays as
 *  the game always did).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <deque>
#include <algorithm>
#include "wcnet_wc3.h"
#include "wcnet_transport.h"
#include "wcnet_lobby.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "net_config.h"
#include "pic.h"
#include "keyboard.h"
#include "mouse.h"

extern std::string incoming_text;   // the line the emulator draws over the picture (sdlmain.cpp)

namespace wc {

namespace {

enum {
    kMaxSeats = 4,
    kHelloWaitMs = 20000,
    kPollMs = 10,
    kStateEveryMs = 100,
    kStaleMs = 1500,
    kMaxFollows = 16,               // (a list has a cap: follows not yet taken)
    kRoomMoveEveryMs = 4000,        // a guest brought to Flight Control: the poke again no sooner than this
};

struct Peer {
    Connection conn;
    int player;
    std::string callsign;
    bool hello;
    Peer() : player(-1), hello(false) {}
};

struct Remote {
    bool known;
    std::string callsign;
    double at;
    int room, act, scene;
    bool idle, inFlight, following;
    Bit32u flagsHash;
    double unlikeSince, savedAt;    // (the host's) its flags other than ours since; our last save sent for it
    Remote() : known(false), at(-1e9), room(-1), act(-1), scene(-1), idle(false), inFlight(false), following(false),
               flagsHash(0), unlikeSince(-1), savedAt(-1e9) {}
};

struct Net {
    bool host;
    int self, seats;
    std::string callsign;
    Listener *listener;
    std::vector<Peer *> peers;
    Remote remotes[kMaxSeats];
    Net() : host(false), self(-1), seats(2), listener(NULL) {}
    ~Net() {
        for (size_t i = 0; i < peers.size(); i++) delete peers[i];
        delete listener;
    }
};

struct Follow { Bit32u serial; int room, gump; Bit32u index; Bit32u flags; bool hasFlags; };

Net *g_net = NULL;
double g_nextTryMs = 0, g_pollAt = 0, g_stateAt = -1e9, g_noticeAt = -1;
bool g_tried = false;
Bit32u g_followSerial = 0;          // (the host's) follows sent
std::deque<Follow> g_follows;       // (a guest's) the host's follows not yet taken, in order
Bit32u g_followTaken = 0;           // (a guest's) the last serial taken
// (WC4) the scenes' choices: the host's sent in order; a guest takes them in order, the next one waited for
Bit32u g_choiceSerial = 0;          // (the host's) choices sent
Bit32u g_choiceTaken = 0;           // (a guest's) the last one taken
std::map<Bit32u, int> g_choices;    // (a guest's) the host's not taken yet, by serial
double g_choiceWaitSince = 0;       // (a guest's) waiting for the host's next since then (emulated ms), 0 not
bool g_followRunning = false;       // (a guest's) a follow's code queued or under way
double g_roomMoveAt = -1e9;
// the campaign: (the host's) a save under way, its serial; (a guest's) the host's save to load
bool g_saveRunning = false;
Bit32u g_saveSerial = 0;
bool g_savePending = false;
Wc3Save g_saveIn;
// flight
Bit32u g_lastFrameSent = 0xFFFFFFFFu;
unsigned g_worldsSent = 0, g_worldsTaken = 0;
int g_autoKey = 0;                  // (a guest's) the A key for the host's autopilot: 1 to press, 2 up next
int g_autoWanted = 0, g_autoDone = 0;   // (a guest's) the host's autopilots this flight, ours made after them
int g_hostAutopilots = 0;           // (the host's) its autopilots this flight
double g_autoTryAt = -1e9;
double g_autoKeyAt = 0;
int g_lastStatus = 0;               // (our flight's status last seen)
bool g_endSent = false;
// a death: ours told once a flight; then (anybody's) the game's Replay chosen, R held every 2 s from 6 s on, until the
// mission starts again
bool g_deathSent = false;
double g_deadSince = -1, g_replayAt = -1e9;
int g_replayKey = 0;
// (a game whose Replay comes after the flight: WC4) a death of ours: the Replay clicked until a flight begins again
bool g_replayWanted = false;
double g_replayWantedAt = 0, g_replayClickAt = -1e9;
int g_replayClick = 0;              // 0 idle, 1 the pointer there, 2 the button down
bool g_wasFlying = false;
bool g_remoteLaunched = false;      // (the other pilot's ship has left the bay this flight)
int g_launchKey = 0;                // (a guest's launch: 1 the A key down, 2 up; 0 not yet)
double g_launchKeyAt = 0;

void notice(const std::string &text) {
    incoming_text = text;
    g_noticeAt = PIC_FullIndex();
    wclog(1, "WC3: %s", text.c_str());
}

bool configured() {
    const char *off = getenv("WCNET");
    if (off && off[0] == '0') return false;
    if (getenv("WCSOLO") && getenv("WCSOLO")[0] == '1') return false;
    return getenv("WCROOM") || getenv("WCHOST") || getenv("WCPORT");
}

std::string own_callsign() {
    const char *env = getenv("WCCALLSIGN");
    return env && env[0] ? env : "Pilot";
}

bool start() {
    net_config.reset_from_env();
    Net *n = new Net();
    n->callsign = own_callsign();
    n->seats = net_config.lobby_players > 0 ? std::min((int)kMaxSeats, net_config.lobby_players) : 2;
    std::string where;
    bool client;
    if (net_config.use_lobby()) {
#ifdef C_LOBBYLINK
        if (!g_lobby) g_lobby = LobbyHub::join(net_config);
        if (!g_lobby) {
            delete n;
            return false;
        }
        client = !g_lobby->is_host();
        if (g_lobby->max_players() > 0) n->seats = std::min((int)kMaxSeats, g_lobby->max_players());
        where = "room " + g_lobby->code();
#else
        delete n;
        return false;
#endif
    } else {
#ifdef __EMSCRIPTEN__
        wclog(0, "WC3: the browser build has no TCP transport: set WCROOM (a room code) to play");
        delete n;
        return false;
#endif
        client = net_config.host && net_config.host[0];
        where = client ? std::string(net_config.host) + ":" + net_config.portstr : std::string("port ") + net_config.portstr;
    }
    if (client) {
        Stream *s = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) s = g_lobby->open_peer(0, kHelloWaitMs);
        else
#endif
            s = tcp_connect(net_config.host, net_config.portstr);
        if (!s) {
            wclog(0, "WC3: could not reach the host at %s", where.c_str());
            delete n;
            return false;
        }
        Peer *p = new Peer();
        p->conn.adopt(s);
        p->player = 0;
        n->peers.push_back(p);
        NetworkMessage msg;
        msg.mutable_wc3_hello()->set_callsign(n->callsign);
        p->conn.send(msg);
    } else {
        Listener *l = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) l = g_lobby->make_listener();
        else
#endif
            l = tcp_listen(net_config.portstr);
        if (!l) {
            wclog(0, "WC3: could not listen on %s", where.c_str());
            delete n;
            return false;
        }
        n->listener = l;
        n->host = true;
        n->self = 0;
    }
    g_net = n;
    wclog(1, "WC3: %s at %s, %d seats, callsign %s", n->host ? "HOST" : "GUEST", where.c_str(), n->seats, n->callsign.c_str());
    return true;
}

int free_player() {
    for (int p = 1; p < g_net->seats; p++) {
        bool taken = false;
        for (size_t i = 0; i < g_net->peers.size() && !taken; i++) taken = g_net->peers[i]->player == p;
        if (!taken) return p;
    }
    return -1;
}

template <class Send> void relay(Peer *from, Send send) {
    if (!g_net->host) return;
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *to = g_net->peers[i];
        if (to != from && to->hello && to->conn.is_open()) send(to);
    }
}

void send_all(NetworkMessage &msg, bool bestEffort) {
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *to = g_net->peers[i];
        if (!to->hello || !to->conn.is_open()) continue;
        if (bestEffort) to->conn.send_best_effort(msg); else to->conn.send(msg);
    }
}

void take_state(const Wc3State &st, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) return;
    Remote &r = g_net->remotes[seat];
    const int wasRoom = r.known ? r.room : -2;
    r.known = true;
    r.at = PIC_FullIndex();
    r.room = st.room();
    r.idle = st.idle();
    r.act = st.act();
    r.scene = st.scene();
    r.inFlight = st.in_flight();
    r.following = st.following();
    r.flagsHash = st.flags_hash();
    if (!g_net->host && st.has_callsign()) r.callsign = wc_shown_text(st.callsign(), kWcCallsignMost);
    if (r.room != wasRoom) wclog(1, "WC3: %s in room %d (act %d scene %d%s)", r.callsign.c_str(), r.room, r.act, r.scene,
                                 r.inFlight ? ", flying" : "");
}

// The game's names (a ship's, a gun's, a missile's, a ship's type) are 8 bytes at most (wcnet_wc3.cpp's name_at); a ship
// is told by its name, '#' and its ordinal as a number.  A longer one is no game's: it is neither kept nor passed on.
// The lists a game sends: a guest's 16 ships and 16 missiles, the host's 96 ships, 32 missiles and 256 owners; past
// kListMost of any, the rest is left.
enum { kNameMost = 8, kIdMost = kNameMost + 12, kListMost = 512 };

void take_obj(const Wc3Obj &o) {
    if (o.pos_size() != 3 || o.mat_size() != 9 || o.name().size() > kNameMost) return;
    Wc3Ship sh;
    for (int k = 0; k < 3; k++) sh.pos[k] = o.pos(k);
    for (int k = 0; k < 9; k++) sh.mat[k] = o.mat(k);
    sh.speed = o.speed();
    sh.launched = true;
    wc3_remote_ship(o.name(), (int)o.ordinal(), sh, o.has_t() ? o.t() : PIC_FullIndex());
}

void add_missile_state(Wc3MslState *out, const Wc3MissileState &st) {
    out->set_seat((Bit32u)st.seat);
    out->set_serial(st.serial);
    for (int k = 0; k < 3; k++) out->add_pos(st.pos[k]);
    for (int k = 0; k < 9; k++) out->add_mat(st.mat[k]);
}
template <class List> void take_missile_states(const List &list) {
    for (int i = 0; i < list.size() && i < kListMost; i++) {
        const Wc3MslState &m = list.Get(i);
        if (m.pos_size() != 3 || m.mat_size() != 9) continue;
        Wc3MissileState st;
        st.seat = (int)m.seat();
        st.serial = m.serial();
        for (int k = 0; k < 3; k++) st.pos[k] = m.pos(k);
        for (int k = 0; k < 9; k++) st.mat[k] = m.mat(k);
        wc3_missile_state(st);
    }
}

void handle(Peer *p, NetworkMessage &msg) {
    if (msg.has_wc3_hello()) {
        const Wc3Hello &h = msg.wc3_hello();
        // (another player's bytes, of any length: kept, shown and logged as a callsign's printable characters)
        const std::string callsign = wc_shown_text(h.callsign(), kWcCallsignMost);
        if (g_net->host) {
            if (p->hello) return;
            const int player = free_player();
            if (player < 0) {
                wclog(1, "WC3: %s came in with no seat left: turned away", callsign.c_str());
                p->conn.close();
                return;
            }
            p->player = player;
            p->callsign = callsign;
            p->hello = true;
            g_net->remotes[player] = Remote();
            g_net->remotes[player].callsign = callsign;
            NetworkMessage reply;
            reply.mutable_wc3_hello()->set_callsign(g_net->callsign);
            reply.mutable_wc3_hello()->set_player((Bit32u)player);
            reply.mutable_wc3_hello()->set_seats((Bit32u)g_net->seats);
            reply.mutable_wc3_hello()->set_choice_serial(g_choiceSerial);
            p->conn.send(reply);
            char line[160];
            snprintf(line, sizeof(line), "%s joined as pilot %d of %d", p->callsign.c_str(), player + 1, g_net->seats);
            notice(line);
        } else {
            // (the host's word for our seat: one of the seats kept here, as an index must be)
            if (h.has_player() && (h.player() < 1 || h.player() >= (Bit32u)kMaxSeats)) {
                wclog(1, "WC3: the host gave us seat %u, past the %d we keep: left", (unsigned)h.player(), (int)kMaxSeats);
                p->conn.close();
                return;
            }
            p->callsign = callsign;
            p->hello = true;
            g_net->self = h.has_player() ? (int)h.player() : 1;
            if (h.has_seats() && h.seats() >= 2) g_net->seats = (int)std::min((Bit32u)kMaxSeats, h.seats());
            g_net->remotes[0].callsign = callsign;
            if (h.choice_serial() > g_choiceTaken) g_choiceTaken = h.choice_serial();  // (the host's choices before us: not ours to wait for)
            char line[200];
            snprintf(line, sizeof(line), "In %s's room as pilot %d of %d: %s leads you into the briefing and the launch",
                     p->callsign.c_str(), g_net->self + 1, g_net->seats, p->callsign.c_str());
            notice(line);
        }
    } else if (msg.has_wc3_state()) {
        if (!p->hello) return;
        const int seat = g_net->host ? p->player : (msg.wc3_state().has_player() ? (int)msg.wc3_state().player() : 0);
        if (g_net->host && seat >= 0 && seat < kMaxSeats) g_net->remotes[seat].callsign = p->callsign;
        take_state(msg.wc3_state(), seat);
        NetworkMessage out;
        *out.mutable_wc3_state() = msg.wc3_state();
        out.mutable_wc3_state()->set_player((Bit32u)seat);
        if (g_net->host) out.mutable_wc3_state()->set_callsign(p->callsign);
        relay(p, [&](Peer *to) { to->conn.send_best_effort(out); });
    } else if (msg.has_wc3_pilot()) {
        if (!p->hello) return;
        const Wc3Pilot &pl = msg.wc3_pilot();
        const int seat = g_net->host ? p->player : (int)pl.player();
        // (each other pilot: its ship here, the wingman's or one made for it)
        if (pl.pos_size() == 3 && pl.mat_size() == 9 && seat >= 0 && seat < kMaxSeats && seat != g_net->self) {
            Wc3Ship s;
            for (int i = 0; i < 3; i++) s.pos[i] = pl.pos(i);
            for (int i = 0; i < 9; i++) s.mat[i] = pl.mat(i);
            s.speed = pl.speed();
            s.launched = pl.launched();
            wc3_set_pilot(seat, s, pl.ship_type(), pl.has_t() ? pl.t() : PIC_FullIndex());
            if (wc3_flying()) {
                take_missile_states(pl.msl());
                if (g_net->host && pl.want().size() <= kIdMost) wc3_set_claim(seat, pl.want());
                for (int i = 0; i < pl.obj_size() && i < kListMost; i++) take_obj(pl.obj(i));
            }
            if (pl.dead()) wc3_pilot_dead(seat);
            // (a dead host's reports are its last flight's: its autopilots and its launch not followed into the replay)
            if (!g_net->host && seat == 0 && pl.has_autopilots() && !pl.dead()) g_autoWanted = (int)pl.autopilots();
            if (seat == 0 && s.launched && !pl.dead() && !g_remoteLaunched) {
                g_remoteLaunched = true;
                wclog(1, "WC3: %s launched", seat >= 0 && seat < kMaxSeats ? g_net->remotes[seat].callsign.c_str() : "a pilot");
            }
        }
        NetworkMessage out;
        *out.mutable_wc3_pilot() = pl;
        out.mutable_wc3_pilot()->set_player((Bit32u)seat);
        relay(p, [&](Peer *to) { to->conn.send_best_effort(out); });
    } else if (msg.has_wc3_shot()) {
        if (!p->hello) return;
        const Wc3Shot &sh = msg.wc3_shot();
        if (sh.gun().size() > kNameMost || sh.shooter().size() > kNameMost) return;     // (no game's names)
        const int seat = g_net->host ? p->player : (int)sh.player();
        if (sh.at_size() == 3 && seat >= 0 && seat < kMaxSeats && seat != g_net->self && wc3_flying()) {
            const Bit32s at[3] = { sh.at(0), sh.at(1), sh.at(2) };
            if (sh.has_shooter() && !sh.shooter().empty()) {
                char n[16];
                snprintf(n, sizeof(n), "#%u", (unsigned)sh.ordinal());
                wc3_remote_shot(sh.shooter() + n, sh.gun(), at, NULL);
            } else {
                Wc3Ship pose;
                const bool hasPose = sh.pos_size() == 3 && sh.mat_size() == 9;
                if (hasPose) {
                    for (int i = 0; i < 3; i++) pose.pos[i] = sh.pos(i);
                    for (int i = 0; i < 9; i++) pose.mat[i] = sh.mat(i);
                    pose.speed = 0;
                    pose.launched = true;
                    Wc3Ship now;        // (the speed as the pilot's last report has it)
                    if (wc3_pilot_ship(seat, &now)) pose.speed = now.speed;
                }
                char who[8];
                snprintf(who, sizeof(who), "@%d", seat);
                wc3_remote_shot(who, sh.gun(), at, hasPose ? &pose : NULL);
            }
        }
        NetworkMessage out;
        *out.mutable_wc3_shot() = sh;
        out.mutable_wc3_shot()->set_player((Bit32u)seat);
        relay(p, [&](Peer *to) { to->conn.send(out); });
    } else if (msg.has_wc3_missile()) {
        if (!p->hello) return;
        const Wc3Missile &mi = msg.wc3_missile();
        if (mi.type().size() > kNameMost || mi.shooter().size() > kNameMost || mi.target().size() > kIdMost) return;   // (no game's names)
        const int seat = g_net->host ? p->player : (int)mi.player();
        if (seat >= 0 && seat < kMaxSeats && seat != g_net->self && wc3_flying()) {
            if (mi.has_shooter() && !mi.shooter().empty()) {
                char n[16];
                snprintf(n, sizeof(n), "#%u", (unsigned)mi.ordinal());
                wc3_remote_missile(mi.shooter() + n, mi.type(), mi.has_kind() ? (int)mi.kind() : -1, mi.hardpoint(), mi.target(), NULL,
                                   seat, mi.serial(), mi.authority());
            } else {
                Wc3Ship pose;
                const bool hasPose = mi.pos_size() == 3 && mi.mat_size() == 9;
                if (hasPose) {
                    for (int i = 0; i < 3; i++) pose.pos[i] = mi.pos(i);
                    for (int i = 0; i < 9; i++) pose.mat[i] = mi.mat(i);
                    pose.speed = 0;
                    pose.launched = true;
                    Wc3Ship now;
                    if (wc3_pilot_ship(seat, &now)) pose.speed = now.speed;
                }
                char who[8];
                snprintf(who, sizeof(who), "@%d", seat);
                wc3_remote_missile(who, mi.type(), mi.has_kind() ? (int)mi.kind() : -1, mi.hardpoint(), mi.target(), hasPose ? &pose : NULL,
                                   seat, mi.serial(), mi.authority());
            }
        }
        NetworkMessage out;
        *out.mutable_wc3_missile() = mi;
        out.mutable_wc3_missile()->set_player((Bit32u)seat);
        relay(p, [&](Peer *to) { to->conn.send(out); });
    } else if (msg.has_wc3_missile_gone()) {
        if (!p->hello) return;
        const Wc3MissileGone &g = msg.wc3_missile_gone();
        if (wc3_flying()) wc3_missile_gone((int)g.seat(), g.serial());
        relay(p, [&](Peer *to) { to->conn.send(msg); });
    } else if (msg.has_wc3_world()) {
        if (!p->hello || g_net->host) return;   // (the host's to send)
        const Wc3World &w = msg.wc3_world();
        if (!wc3_flying()) return;
        std::vector<std::pair<std::string, int> > owners;
        for (int i = 0; i < w.own_size() && i < 256; i++) {
            if (w.own(i).name().size() > kNameMost) continue;
            char n[16];
            snprintf(n, sizeof(n), "#%u", (unsigned)w.own(i).ordinal());
            owners.push_back(std::make_pair(w.own(i).name() + n, (int)w.own(i).seat()));
        }
        wc3_set_owners(owners);
        for (int i = 0; i < w.obj_size() && i < kListMost; i++) take_obj(w.obj(i));
        take_missile_states(w.msl());
        g_worldsTaken++;
    } else if (msg.has_wc3_dead()) {
        // (an AI ship's death, told by its owner: the host's to the guests, a guest's to the host and on)
        if (!p->hello || msg.wc3_dead().name().size() > kNameMost) return;
        if (wc3_flying()) wc3_remote_dead(msg.wc3_dead().name(), (int)msg.wc3_dead().ordinal());
        relay(p, [&](Peer *to) { to->conn.send(msg); });
    } else if (msg.has_wc3_event()) {
        if (!p->hello) return;
        const Wc3Event &e = msg.wc3_event();
        if (e.kind() == 3) {
            // a pilot's ship blown up: its copy here too, and ours (the user's rule: everybody replays the mission)
            const int seat = g_net->host ? p->player : (int)e.player();
            if (wc3_flying() && seat >= 0 && seat < kMaxSeats && seat != g_net->self) {
                wc3_pilot_dead(seat);
                if (!wc3_local_dead() && wc3_death_replays()) {
                    wc3_kill_self();
                    notice(g_net->remotes[seat].callsign + " was shot down: everybody replays the mission");
                }
            }
            NetworkMessage out;
            *out.mutable_wc3_event() = e;
            out.mutable_wc3_event()->set_player((Bit32u)seat);
            relay(p, [&](Peer *to) { to->conn.send(out); });
            return;
        }
        if (g_net->host) return;                // (the host's own to send)
        if (e.kind() == 1) {
            g_autoTryAt = -1e9;                 // (ours made once launched: Wc3Pilot.autopilots counts them)
            notice(g_net->remotes[0].callsign + " engaged the autopilot");
        } else if (e.kind() == 2 && wc3_flying() && wc3_flight_status() == 1 && !wc3_local_dead()) {
            wc3_land();
            notice(g_net->remotes[0].callsign + (e.status() == 2 ? " landed: landing with the host" : "'s flight is over: landing"));
        }
    } else if (msg.has_chat()) {
        if (!p->hello) return;
        // (the line as the others get it too: printable, a callsign's and a chat line's length)
        msg.mutable_chat()->set_callsign(wc_shown_text(msg.chat().callsign(), kWcCallsignMost));
        msg.mutable_chat()->set_message(wc_shown_text(msg.chat().message(), kWcChatMost));
        notice(msg.chat().callsign() + ": " + msg.chat().message());
        relay(p, [&](Peer *to) { to->conn.send(msg); });
    } else if (msg.has_wc3_save()) {
        if (!p->hello || g_net->host) return;
        // (written to our drive as the game's saved game and its index, then loaded: the host's are the two files as it
        // read them, 1 MiB each at most -- wcnet_wc3.cpp's read_drive_file -- and a saved game is never empty)
        if (msg.wc3_save().save().empty() || msg.wc3_save().save().size() > (1u << 20) || msg.wc3_save().index().size() > (1u << 20)) {
            wclog(1, "WC3: the host's campaign came as no saved game of the game's (%u + %u bytes): left",
                  (unsigned)msg.wc3_save().save().size(), (unsigned)msg.wc3_save().index().size());
            return;
        }
        g_saveIn = msg.wc3_save();
        g_savePending = true;
        wclog(1, "WC3: the host's campaign came (save %u: %u + %u bytes)", (unsigned)g_saveIn.serial(),
              (unsigned)g_saveIn.save().size(), (unsigned)g_saveIn.index().size());
    } else if (msg.has_wc3_follow()) {
        if (!p->hello || g_net->host) return;   // (the host's to send)
        const Wc3Follow &f = msg.wc3_follow();
        if (f.serial() <= g_followTaken) return;
        for (size_t i = 0; i < g_follows.size(); i++) {
            if (g_follows[i].serial == f.serial()) return;
        }
        if (g_follows.size() >= kMaxFollows) {
            wclog(1, "WC3: follows waiting past %d: the oldest dropped", (int)kMaxFollows);
            g_follows.pop_front();
        }
        Follow fl = { f.serial(), f.room(), f.gump(), f.index(), f.flags_hash(), f.has_flags_hash() };
        g_follows.push_back(fl);
        wclog(1, "WC3: the host ran gump %d's code (index %u) in room %d: to follow (serial %u)", fl.gump,
              (unsigned)fl.index, fl.room, (unsigned)fl.serial);
    } else if (msg.has_wc3_choice()) {
        if (!p->hello || g_net->host) return;   // (the host's to send)
        const Wc3Choice &c = msg.wc3_choice();
        if (c.serial() <= g_choiceTaken) return;
        if (g_choices.size() >= 64) g_choices.erase(g_choices.begin());     // (a list has a cap)
        g_choices[c.serial()] = (int)c.value();
        wclog(1, "WC3: the host's choice %u: %d", (unsigned)c.serial(), (int)c.value());
    }
}

void poll_peers() {
    if (g_net->host && g_net->listener) {
        for (int n = 0; n < 4; n++) {
            Stream *s = g_net->listener->accept(false);
            if (!s) break;
            Peer *p = new Peer();
            p->conn.adopt(s);
            g_net->peers.push_back(p);
            wclog(1, "WC3: a guest at %s", s->describe().c_str());
        }
    }
    for (size_t i = 0; i < g_net->peers.size(); i++) {
        Peer *p = g_net->peers[i];
        NetworkMessage msg;
        for (int n = 0; n < 64; n++) {
            RecvStatus st = p->conn.poll(CAT_GAME, msg);
            if (!st.ok()) {
                if (st.failed()) p->conn.close();
                break;
            }
            handle(p, msg);
        }
        for (int n = 0; n < 64 && p->conn.is_open(); n++) {
            RecvStatus st = p->conn.poll_best_effort(msg);
            if (!st.ok()) break;
            handle(p, msg);
        }
        for (int n = 0; n < 16 && p->conn.is_open(); n++) {
            RecvStatus st = p->conn.poll(CAT_CHAT, msg);        // (the 0 key's lines go on a channel of their own)
            if (!st.ok()) break;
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
            notice(p->callsign + (g_net->host ? " left the room" : " (the host) is gone: the room is closed"));
            if (p->player >= 0 && p->player < kMaxSeats) g_net->remotes[p->player] = Remote();
        }
        delete p;
        g_net->peers.erase(g_net->peers.begin() + i);
    }
}

// the pilots with us in the room (said hello)
int others() {
    if (!g_net) return 0;
    int n = 0;
    for (size_t i = 0; i < g_net->peers.size(); i++) n += g_net->peers[i]->hello && g_net->peers[i]->conn.is_open();
    return n;
}

void send_state(double now) {
    NetworkMessage msg;
    Wc3State *st = msg.mutable_wc3_state();
    st->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    st->set_room(wc3_room());
    st->set_idle(wc3_room_idle());
    st->set_act((Bit32s)wc3_gameflow_act());
    st->set_scene((Bit32s)wc3_gameflow_scene());
    st->set_in_flight(wc3_in_flight());
    st->set_flags_hash(wc3_flags_hash());
    st->set_following(!g_follows.empty() || g_followRunning || g_saveRunning || g_savePending);
    send_all(msg, true);
    g_stateAt = now;
}

void campaign_saved(bool ok, const std::string &save, const std::string &index) {
    g_saveRunning = false;
    if (!ok || !g_net || !g_net->host) return;
    NetworkMessage msg;
    Wc3Save *sv = msg.mutable_wc3_save();
    sv->set_serial(++g_saveSerial);
    sv->set_follow_serial(g_followSerial);
    sv->set_choice_serial(g_choiceSerial);
    sv->set_save(save);
    sv->set_index(index);
    send_all(msg, false);
    wclog(1, "WC3: our campaign sent (save %u)", (unsigned)g_saveSerial);
}

// (the host's) a guest idle in a room with other story flags than ours, for 3 s, and nothing of ours left for it to
// follow: our game saved and sent (at most every 20 s for it)
void campaign_think(double now) {
    if (!g_net->host || g_saveRunning || !wc3_room_idle() || wc3_in_call()) return;
    const Bit32u mine = wc3_flags_hash();
    for (int seat = 1; seat < kMaxSeats; seat++) {
        Remote &r = g_net->remotes[seat];
        const bool unlike = r.known && now - r.at < kStaleMs && r.idle && !r.following && !r.inFlight && r.flagsHash != mine;
        if (!unlike) { r.unlikeSince = -1; continue; }
        if (r.unlikeSince < 0) r.unlikeSince = now;
        if (now - r.unlikeSince < 3000 || now - r.savedAt < 20000) continue;
        r.savedAt = now;
        g_saveRunning = true;
        wclog(1, "WC3: %s's story is not ours (flags %08x, ours %08x): our campaign saved for it", r.callsign.c_str(),
              (unsigned)r.flagsHash, (unsigned)mine);
        wc3_save_campaign(campaign_saved);
        return;
    }
}

void follow_done(int serial, Bit32u) {
    g_followRunning = false;
    wclog(1, "WC3: followed the host (serial %d)", serial);
}

bool follow_before(int serial) {
    for (size_t i = 0; i < g_follows.size(); i++) {
        if (g_follows[i].serial != (Bit32u)serial) continue;
        wc3_set_gump_register(g_follows[i].gump);
        g_followTaken = g_follows[i].serial;
        g_follows.erase(g_follows.begin() + (long)i);
        return true;
    }
    g_followRunning = false;
    return false;
}

// (a guest's) the host's next follow taken when our gameflow is idle where it can be
void follow_think(double now) {
    if (g_net->host || g_followRunning) return;
    if (g_savePending && wc3_room_idle() && !wc3_in_call()) {
        // the host's campaign first: its game as the host's was when saved, its follows up to then taken with it
        g_savePending = false;
        while (!g_follows.empty() && g_follows.front().serial <= g_saveIn.follow_serial()) g_follows.pop_front();
        if (g_saveIn.follow_serial() > g_followTaken) g_followTaken = g_saveIn.follow_serial();
        if (g_saveIn.choice_serial() > g_choiceTaken) {     // (the host's choices up to its save are in it)
            g_choiceTaken = g_saveIn.choice_serial();
            while (!g_choices.empty() && g_choices.begin()->first <= g_choiceTaken) g_choices.erase(g_choices.begin());
        }
        if (wc3_load_campaign(g_saveIn.save(), g_saveIn.index())) notice("Taking " + g_net->remotes[0].callsign + "'s campaign");
        return;
    }
    if (g_follows.empty()) return;
    if (!wc3_room_idle()) return;
    const Follow &f = g_follows.front();
    const int room = wc3_room();
    if (room == f.room && f.hasFlags && f.flags != wc3_flags_hash()) {
        // (we are at another point of the story than the host was: its campaign taken instead, the host sends it.
        // Compared only in the follow's room: the host's flags were read there, after the room's own entry code, which
        // sets some (the briefing's end to the wingman room: a second between, the flags not yet the host's))
        wclog(1, "WC3: the host's follow %u is for another point of the story (flags %08x, ours %08x): dropped, the "
                 "host's campaign wanted", (unsigned)f.serial, (unsigned)f.flags, (unsigned)wc3_flags_hash());
        g_follows.clear();
        return;
    }
    if (room == f.room) {
        g_followRunning = true;
        wc3_run_gump_code(f.index, follow_before, follow_done, (int)f.serial);
        wclog(1, "WC3: following the host: gump %d's code (index %u) in room %d", f.gump, (unsigned)f.index, f.room);
        if (f.room == kWc3RoomFlightControl && f.gump == kWc3GumpBriefing) notice("Following " + g_net->remotes[0].callsign + " into the briefing");
        if (f.room == kWc3RoomFlightControl && f.gump == kWc3GumpFlightDeck) notice("Following " + g_net->remotes[0].callsign + " to the flight deck");
    } else if (f.room == kWc3RoomFlightControl && now - g_roomMoveAt >= kRoomMoveEveryMs) {
        g_roomMoveAt = now;
        wc3_go_flight_control();
        notice(g_net->remotes[0].callsign + " is going to the briefing: to Flight Control");
    }
}

void send_pilot(const Wc3Ship &s, Bit32u frame) {
    NetworkMessage msg;
    Wc3Pilot *pl = msg.mutable_wc3_pilot();
    pl->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    pl->set_frame(frame);
    for (int i = 0; i < 3; i++) pl->add_pos(s.pos[i]);
    for (int i = 0; i < 9; i++) pl->add_mat(s.mat[i]);
    pl->set_speed(s.speed);
    pl->set_launched(s.launched);
    pl->set_dead(wc3_local_dead());
    pl->set_status(wc3_flight_status());
    pl->set_ship_type(wc3_local_type());
    pl->set_t(PIC_FullIndex());
    if (!g_net->host) {
        pl->set_want(wc3_target_id());
        std::vector<Wc3AiShip> owned;       // (the AI ships we own: ours to report)
        wc3_ai_ships(owned, 16);
        for (size_t i = 0; i < owned.size(); i++) {
            Wc3Obj *o = pl->add_obj();
            o->set_name(owned[i].name);
            o->set_ordinal((Bit32u)owned[i].ordinal);
            for (int k = 0; k < 3; k++) o->add_pos(owned[i].s.pos[k]);
            for (int k = 0; k < 9; k++) o->add_mat(owned[i].s.mat[k]);
            o->set_speed(owned[i].s.speed);
            o->set_t(PIC_FullIndex());
        }
        std::vector<Wc3MissileState> msls;
        wc3_missile_states(msls, 16);
        for (size_t i = 0; i < msls.size(); i++) add_missile_state(pl->add_msl(), msls[i]);
    }
    if (g_net->host) pl->set_autopilots((Bit32u)g_hostAutopilots);
    send_all(msg, true);
}

// (the host's) the AI's ships, every other frame
void send_world(Bit32u frame) {
    std::vector<Wc3AiShip> ships;
    wc3_ai_ships(ships, 96);
    NetworkMessage msg;
    Wc3World *w = msg.mutable_wc3_world();
    w->set_frame(frame);
    for (size_t i = 0; i < ships.size(); i++) {
        Wc3Obj *o = w->add_obj();
        o->set_name(ships[i].name);
        o->set_ordinal((Bit32u)ships[i].ordinal);
        for (int k = 0; k < 3; k++) o->add_pos(ships[i].s.pos[k]);
        for (int k = 0; k < 9; k++) o->add_mat(ships[i].s.mat[k]);
        o->set_speed(ships[i].s.speed);
        o->set_t(PIC_FullIndex());
    }
    std::vector<Wc3MissileState> msls;
    wc3_missile_states(msls, 32);
    for (size_t i = 0; i < msls.size(); i++) add_missile_state(w->add_msl(), msls[i]);
    std::vector<std::pair<std::string, int> > owners;
    wc3_get_owners(owners);
    for (size_t i = 0; i < owners.size(); i++) {
        const size_t hash = owners[i].first.rfind('#');
        if (hash == std::string::npos) continue;
        Wc3Own *own = w->add_own();
        own->set_name(owners[i].first.substr(0, hash));
        own->set_ordinal((Bit32u)atoi(owners[i].first.c_str() + hash + 1));
        own->set_seat((Bit32u)owners[i].second);
    }
    send_all(msg, true);
    g_worldsSent++;
}

// (WC4) after a death, out of the flight: the game's Replay clicked every 2 s from 6 s on until a flight begins (the
// pointer put there, the left button pressed and let go); two minutes at most
void replay_tick(double now) {
    double fx, fy;
    if (!g_replayWanted || !wc3_replay_click(&fx, &fy)) return;
    if (wc3_flying()) return;       // (the dying flight's last moments; a new flight's start ends the wait: flight_tick)
    if (!others() || now - g_replayWantedAt > 120000) {
        if (g_replayClick == 2) Mouse_ButtonReleased(0);
        wclog(1, "WC3: no replay made (%s)", others() ? "two minutes" : "alone now");
        g_replayWanted = false;
        g_replayClick = 0;
        return;
    }
    if (now - g_replayWantedAt < 6000) return;
    if (g_replayClick == 0 && now - g_replayClickAt > 2000) {
        Mouse_CursorMoved(0.0f, 0.0f, (float)fx, (float)fy, false);
        g_replayClick = 1;
        g_replayClickAt = now;
    } else if (g_replayClick == 1 && now - g_replayClickAt > 150) {
        Mouse_ButtonPressed(0);
        g_replayClick = 2;
    } else if (g_replayClick == 2 && now - g_replayClickAt > 300) {
        Mouse_ButtonReleased(0);
        g_replayClick = 0;
        wclog(1, "WC3: Replay (clicked)");
    }
}

// In flight: our ship every frame; a guest still in the bay launched (the A key) once the host's ship is out of it.
void flight_tick(double now) {
    const bool flying = wc3_flying();
    if (flying != g_wasFlying) {
        g_wasFlying = flying;
        g_remoteLaunched = false;
        g_launchKey = 0;
        g_lastFrameSent = 0xFFFFFFFFu;
        g_endSent = false;
        g_deathSent = false;
        g_lastStatus = 0;
        g_deathSent = false;
        g_deadSince = -1;
        g_replayKey = 0;
        g_autoKey = 0;
        g_autoWanted = g_autoDone = 0;
        g_hostAutopilots = 0;
        if (!flying) wc3_pilots_reset();
        if (flying && g_replayWanted) {
            g_replayWanted = false;
            wclog(1, "WC3: the mission replayed");
        }
        wclog(1, "WC3: %s", flying ? "flying" : "out of the flight");
    }
    if (!flying || !others()) return;
    static double logAt = 0;
    if (now - logAt > 2000) {
        logAt = now;
        Wc3Ship me, wing;
        int wingSeat = -1;
        for (int i = 0; i < kMaxSeats && wingSeat < 0; i++) if (i != g_net->self && wc3_pilot_ship(i, &wing)) wingSeat = i;
        if (wc3_local_ship(&me) && wingSeat >= 0) {
            unsigned sent, made, mSent, mMade;
            wc3_shot_counts(&sent, &made);
            wc3_missile_counts(&mSent, &mMade);
            wclog(1, "WC3 flight: frame %u me %d %d %d fwd %d %d %d speed %d | pilot%d %d %d %d fwd %d %d %d speed %d | shots sent %u made %u, missiles %u/%u, worlds %u/%u",
                  (unsigned)wc3_flight_frames(), me.pos[0], me.pos[1], me.pos[2], me.mat[3], me.mat[4], me.mat[5],
                  me.speed >> 8, wingSeat + 1, wing.pos[0], wing.pos[1], wing.pos[2], wing.mat[3], wing.mat[4], wing.mat[5], wing.speed >> 8, sent, made,
                  mSent, mMade, g_worldsSent, g_worldsTaken);
        }
    }
    Wc3Ship s;
    const Bit32u frame = wc3_flight_frames();
    if (frame != g_lastFrameSent && wc3_local_ship(&s)) {
        g_lastFrameSent = frame;
        send_pilot(s, frame);
        if (g_net->host) send_world(frame);       // (every frame: the guests' copies smoothed from them)
    }
    // a death (ours, or forced by another's): told once, then the game's Replay chosen until the mission starts again
    const int status = wc3_flight_status();
    const bool dead = wc3_local_dead();
    if (dead && g_deadSince < 0) g_deadSince = now;
    // our ship blown up: told once (the game's flag, or the flight's status leaving 1 for 4: WC4 sets its flag only as
    // the flight ends)
    if (!g_deathSent && (dead || (g_lastStatus == 1 && status == 4))) {
        g_deathSent = true;
        wc3_session_event(3, status);
        wclog(1, "WC3: our ship blown up: told (everybody replays the mission)");
    }
    // then (a game whose death box replays: WC3) the game's Replay chosen, R held every 2 s from 6 s on; (WC4) clicked
    // once its flight is over (replay_tick)
    double fx, fy;
    const bool byClick = wc3_replay_click(&fx, &fy);
    if (byClick && wc3_death_replays() && !g_replayWanted && (dead || (g_lastStatus == 1 && status == 4))) {
        g_replayWanted = true;
        g_replayWantedAt = now;
        g_replayClick = 0;
    }
    if (dead && !byClick && wc3_death_replays() && now - g_deadSince > 6000) {
        if (g_replayKey == 0 && now - g_replayAt > 2000) {
            KEYBOARD_AddKey(KBD_r, true);
            g_replayKey = 1;
            g_replayAt = now;
            wclog(1, "WC3: Replay (the R key)");
        } else if (g_replayKey == 1 && now - g_replayAt > 300) {
            KEYBOARD_AddKey(KBD_r, false);
            g_replayKey = 0;
        }
    }
    // the host's flight over (landed, ejected; not a death: everybody replays then): the guests land
    if (g_net->host && !g_endSent && g_lastStatus == 1 && status != 1 && !dead && status != 4) {
        g_endSent = true;
        wc3_session_event(2, status);
        wclog(1, "WC3: our flight ended (status %d): the guests land", status);
    }
    g_lastStatus = status;
    // (a guest's) the host's autopilots: ours, once launched, until the game has made as many (it refuses one with an
    // enemy near: tried again every 4 s)
    if (!g_net->host && g_autoWanted > g_autoDone && g_autoKey == 0 && now - g_autoTryAt > 4000 && wc3_local_ship(&s) && s.launched &&
        wc3_flight_frames() > 72) {
        g_autoTryAt = now;
        wc3_allow_autopilot();
        g_autoKey = 1;
        wclog(1, "WC3: the host's autopilot (%d of %d): our A key", g_autoDone + 1, g_autoWanted);
    }
    if (g_autoKey == 1) {
        KEYBOARD_AddKey(KBD_a, true);
        g_autoKey = 2;
        g_autoKeyAt = now;
    } else if (g_autoKey == 2 && now - g_autoKeyAt > 150) {
        KEYBOARD_AddKey(KBD_a, false);
        g_autoKey = 0;
    }
    if (!g_net->host && g_remoteLaunched && wc3_local_ship(&s) && !s.launched) {
        if (g_launchKey == 0) {
            KEYBOARD_AddKey(KBD_a, true);
            g_launchKey = 1;
            g_launchKeyAt = now;
            notice(g_net->remotes[0].callsign + " launched: launching");
        } else if (g_launchKey == 1 && now - g_launchKeyAt > 150) {
            KEYBOARD_AddKey(KBD_a, false);
            g_launchKey = 2;
        } else if (g_launchKey == 2 && now - g_launchKeyAt > 3000) {
            g_launchKey = 0;        // (not off yet: again)
        }
    }
}

}  // namespace

void wc3_session_tick() {
    const double now = PIC_FullIndex();
    if (!g_net) {
        if (g_tried && now < g_nextTryMs) return;
        g_tried = true;
        g_nextTryMs = now + 10000;
        if (!configured() || !start()) return;
    }
    if (now - g_pollAt >= kPollMs) {
        g_pollAt = now;
        poll_peers();
        if (!g_net->host && g_net->peers.empty()) {
            wc3_session_shutdown();     // (the host gone: tried again later, as at the start)
            return;
        }
        follow_think(now);
        campaign_think(now);
    }
    if (now - g_stateAt >= kStateEveryMs) send_state(now);
    flight_tick(now);
    replay_tick(now);
    if (g_noticeAt > 0 && now - g_noticeAt > 6000) {
        incoming_text.clear();
        g_noticeAt = -1;
    }
}

void wc3_session_shutdown() {
    if (!g_net) return;
    wclog(1, "WC3: session closed");
    delete g_net;
    g_net = NULL;
    g_tried = false;
    g_follows.clear();
    g_followRunning = false;
    g_choices.clear();
    g_choiceSerial = g_choiceTaken = 0;
    g_choiceWaitSince = 0;
}

bool wc3_session_active() { return others() > 0; }
bool wc3_session_host() { return g_net && g_net->host; }
int wc3_session_self() { return g_net ? g_net->self : -1; }
bool wc3_session_has_seat(int seat) {
    if (!g_net || seat < 0 || seat >= kMaxSeats || seat == g_net->self) return false;
    if (g_net->host) {
        for (size_t i = 0; i < g_net->peers.size(); i++) {
            const Peer *p = g_net->peers[i];
            if (p->player == seat && p->hello && p->conn.is_open()) return true;
        }
        return false;
    }
    if (seat == 0) return !g_net->peers.empty() && g_net->peers[0]->hello;
    const Remote &r = g_net->remotes[seat];
    return r.known && PIC_FullIndex() - r.at < 5000;     // (another guest: its states relayed by the host)
}

// (a test aid as Wing Commander 1's: a callsign with CHEAT in it, our own ship takes no damage)
bool wc3_cheat() {
    static int cheat = -1;
    if (cheat < 0) {
        std::string c = own_callsign();
        for (size_t i = 0; i < c.size(); i++) c[i] = (char)toupper((unsigned char)c[i]);
        cheat = c.find("CHEAT") != std::string::npos ? 1 : 0;
        if (cheat) wclog(1, "WC3: callsign %s: our ship takes no damage", own_callsign().c_str());
    }
    return cheat == 1;
}

void wc3_session_shot(const std::string &shooter, int ordinal, const std::string &gun, const Bit32s at[3], const Wc3Ship *pose) {
    if (!g_net || !others()) return;
    NetworkMessage msg;
    Wc3Shot *sh = msg.mutable_wc3_shot();
    sh->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    sh->set_gun(gun);
    for (int k = 0; k < 3; k++) sh->add_at(at[k]);
    if (!shooter.empty()) {
        sh->set_shooter(shooter);
        sh->set_ordinal((Bit32u)ordinal);
    }
    if (pose) {
        for (int k = 0; k < 3; k++) sh->add_pos(pose->pos[k]);
        for (int k = 0; k < 9; k++) sh->add_mat(pose->mat[k]);
    }
    send_all(msg, false);
}

void wc3_session_missile_gone(int seat, Bit32u serial) {
    if (!g_net || !others()) return;
    NetworkMessage msg;
    Wc3MissileGone *g = msg.mutable_wc3_missile_gone();
    g->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    g->set_seat((Bit32u)seat);
    g->set_serial(serial);
    send_all(msg, false);
}

void wc3_session_missile(const std::string &shooter, int ordinal, const std::string &type, int kind, int hardpoint, const std::string &target, const Wc3Ship *pose,
                         Bit32u serial, int authority) {
    if (!g_net || !others()) return;
    NetworkMessage msg;
    Wc3Missile *mi = msg.mutable_wc3_missile();
    mi->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    mi->set_type(type);
    mi->set_kind((Bit32u)kind);
    mi->set_serial(serial);
    mi->set_authority(authority);
    mi->set_hardpoint(hardpoint);
    mi->set_target(target);
    if (!shooter.empty()) {
        mi->set_shooter(shooter);
        mi->set_ordinal((Bit32u)ordinal);
    }
    if (pose) {
        for (int k = 0; k < 3; k++) mi->add_pos(pose->pos[k]);
        for (int k = 0; k < 9; k++) mi->add_mat(pose->mat[k]);
    }
    send_all(msg, false);
}

void wc3_session_chat(const std::string &text) {
    if (!g_net || !others()) return;
    NetworkMessage msg;
    Chat *chat = msg.mutable_chat();
    chat->set_ship_id(0);
    chat->set_message(text);
    chat->set_callsign(g_net->callsign);
    send_all(msg, false);
    notice(g_net->callsign + ": " + text);
}

void wc3_session_dead(const std::string &name, int ordinal) {
    if (!g_net || !others()) return;       // (any owner's: the host relays a guest's)
    NetworkMessage msg;
    msg.mutable_wc3_dead()->set_name(name);
    msg.mutable_wc3_dead()->set_ordinal((Bit32u)ordinal);
    send_all(msg, false);
    wclog(1, "WC3: %s#%d blown up: told", name.c_str(), ordinal);
}

void wc3_session_event(int kind, int status) {
    if (!g_net) return;
    if (kind == 1 && !others()) { g_hostAutopilots++; return; }
    if (!others()) return;
    NetworkMessage msg;
    msg.mutable_wc3_event()->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    msg.mutable_wc3_event()->set_kind((Bit32u)kind);
    msg.mutable_wc3_event()->set_status(status);
    send_all(msg, false);
    if (kind == 1) {
        g_hostAutopilots++;
        wclog(1, "WC3: autopilot %d: told", g_hostAutopilots);
    }
}

void wc3_session_autopilot_made() {
    g_autoDone++;
    wclog(1, "WC3: our autopilot (%d of the host's %d)", g_autoDone, g_autoWanted);
}

void wc3_session_notice_autopilot() {
    static double at = -1e9;
    if (!g_net || PIC_FullIndex() - at < 4000) return;
    at = PIC_FullIndex();
    notice("The autopilot is " + g_net->remotes[0].callsign + "'s: you follow");
}

bool wc3_session_gump(int room, int gump, Bit32u index) {
    if (!g_net || !others()) return false;
    const bool follows = wc3_follow_all() ||
                         (room == kWc3RoomFlightControl && (gump == kWc3GumpBriefing || gump == kWc3GumpFlightDeck)) ||
                         room == kWc3RoomWingman;
    if (!follows) return false;
    if (!g_net->host) {
        notice(wc3_follow_all() ? g_net->remotes[0].callsign + " leads the way: you follow"
                                : "The briefing and the launch are " + g_net->remotes[0].callsign + "'s: you follow");
        return true;                    // (swallowed)
    }
    NetworkMessage msg;
    Wc3Follow *f = msg.mutable_wc3_follow();
    f->set_serial(++g_followSerial);
    f->set_room(room);
    f->set_gump(gump);
    f->set_index(index);
    f->set_flags_hash(wc3_flags_hash());
    send_all(msg, false);
    wclog(1, "WC3: gump %d's code (index %u) in room %d: the guests follow (serial %u)", gump, (unsigned)index, room,
          (unsigned)g_followSerial);
    return false;
}

bool wc3_session_choice(int *value) {
    if (!g_net || !others()) return false;
    if (g_net->host) {
        NetworkMessage msg;
        Wc3Choice *c = msg.mutable_wc3_choice();
        c->set_serial(++g_choiceSerial);
        c->set_value(*value);
        send_all(msg, false);
        wclog(1, "WC3: our choice %u: %d, the guests' too", (unsigned)g_choiceSerial, *value);
        return false;
    }
    const Bit32u want = g_choiceTaken + 1;
    const double now = PIC_FullIndex();
    std::map<Bit32u, int>::iterator it = g_choices.find(want);
    if (it != g_choices.end()) {
        wclog(1, "WC3: choice %u: the host's %d (ours %d)", (unsigned)want, it->second, *value);
        if (it->second != *value) notice(g_net->remotes[0].callsign + " chose otherwise: the story goes their way");
        *value = it->second;
        g_choices.erase(it);
        g_choiceTaken = want;
        g_choiceWaitSince = 0;
        return false;
    }
    if (g_choiceWaitSince == 0) {
        g_choiceWaitSince = now;
        notice("Waiting for " + g_net->remotes[0].callsign + "'s choice");
        wclog(1, "WC3: choice %u: waiting for the host's", (unsigned)want);
    } else if (now - g_choiceWaitSince > 180000) {
        // (none came in three minutes: ours, and the campaign is the host's again at the next room)
        wclog(1, "WC3: choice %u: the host's never came, ours (%d) kept", (unsigned)want, *value);
        g_choiceTaken = want;
        g_choiceWaitSince = 0;
        return false;
    }
    return true;
}

}  // namespace wc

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
    bool idle, inFlight;
    Remote() : known(false), at(-1e9), room(-1), act(-1), scene(-1), idle(false), inFlight(false) {}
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

struct Follow { Bit32u serial; int room, gump; Bit32u index; };

Net *g_net = NULL;
double g_nextTryMs = 0, g_pollAt = 0, g_stateAt = -1e9, g_noticeAt = -1;
bool g_tried = false;
Bit32u g_followSerial = 0;          // (the host's) follows sent
std::deque<Follow> g_follows;       // (a guest's) the host's follows not yet taken, in order
Bit32u g_followTaken = 0;           // (a guest's) the last serial taken
bool g_followRunning = false;       // (a guest's) a follow's code queued or under way
double g_roomMoveAt = -1e9;
// flight
Bit32u g_lastFrameSent = 0xFFFFFFFFu;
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
    if (!g_net->host && st.has_callsign()) r.callsign = st.callsign();
    if (r.room != wasRoom) wclog(1, "WC3: %s in room %d (act %d scene %d%s)", r.callsign.c_str(), r.room, r.act, r.scene,
                                 r.inFlight ? ", flying" : "");
}

void handle(Peer *p, NetworkMessage &msg) {
    if (msg.has_wc3_hello()) {
        const Wc3Hello &h = msg.wc3_hello();
        if (g_net->host) {
            if (p->hello) return;
            const int player = free_player();
            if (player < 0) {
                wclog(1, "WC3: %s came in with no seat left: turned away", h.callsign().c_str());
                p->conn.close();
                return;
            }
            p->player = player;
            p->callsign = h.callsign();
            p->hello = true;
            g_net->remotes[player] = Remote();
            g_net->remotes[player].callsign = h.callsign();
            NetworkMessage reply;
            reply.mutable_wc3_hello()->set_callsign(g_net->callsign);
            reply.mutable_wc3_hello()->set_player((Bit32u)player);
            reply.mutable_wc3_hello()->set_seats((Bit32u)g_net->seats);
            p->conn.send(reply);
            char line[160];
            snprintf(line, sizeof(line), "%s joined as pilot %d of %d", p->callsign.c_str(), player + 1, g_net->seats);
            notice(line);
        } else {
            p->callsign = h.callsign();
            p->hello = true;
            g_net->self = h.has_player() ? (int)h.player() : 1;
            if (h.has_seats() && h.seats() >= 2) g_net->seats = std::min((int)kMaxSeats, (int)h.seats());
            g_net->remotes[0].callsign = h.callsign();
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
        // (two pilots: the other is our wingman's ship; more: the host's for now)
        if (pl.pos_size() == 3 && pl.mat_size() == 9 && (g_net->host || seat == 0)) {
            Wc3Ship s;
            for (int i = 0; i < 3; i++) s.pos[i] = pl.pos(i);
            for (int i = 0; i < 9; i++) s.mat[i] = pl.mat(i);
            s.speed = pl.speed();
            s.launched = pl.launched();
            wc3_set_remote(&s);
            if (s.launched && !g_remoteLaunched) {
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
        const int seat = g_net->host ? p->player : (int)sh.player();
        if (sh.at_size() == 3 && (g_net->host || seat == 0) && wc3_flying()) {
            const Bit32s at[3] = { sh.at(0), sh.at(1), sh.at(2) };
            wc3_remote_shot(sh.gun(), at);
        }
        NetworkMessage out;
        *out.mutable_wc3_shot() = sh;
        out.mutable_wc3_shot()->set_player((Bit32u)seat);
        relay(p, [&](Peer *to) { to->conn.send(out); });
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
        Follow fl = { f.serial(), f.room(), f.gump(), f.index() };
        g_follows.push_back(fl);
        wclog(1, "WC3: the host ran gump %d's code (index %u) in room %d: to follow (serial %u)", fl.gump,
              (unsigned)fl.index, fl.room, (unsigned)fl.serial);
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
    send_all(msg, true);
    g_stateAt = now;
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
    if (g_net->host || g_follows.empty() || g_followRunning) return;
    if (!wc3_room_idle()) return;
    const Follow &f = g_follows.front();
    const int room = wc3_room();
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
    send_all(msg, true);
}

// In flight: our ship every frame; a guest still in the bay launched (the A key) once the host's ship is out of it.
void flight_tick(double now) {
    const bool flying = wc3_flying();
    if (flying != g_wasFlying) {
        g_wasFlying = flying;
        g_remoteLaunched = false;
        g_launchKey = 0;
        g_lastFrameSent = 0xFFFFFFFFu;
        if (!flying) wc3_set_remote(NULL);
        wclog(1, "WC3: %s", flying ? "flying" : "out of the flight");
    }
    if (!flying || !others()) return;
    static double logAt = 0;
    if (now - logAt > 2000) {
        logAt = now;
        Wc3Ship me, wing;
        if (wc3_local_ship(&me) && wc3_wingman_ship(&wing)) {
            unsigned sent, made;
            wc3_shot_counts(&sent, &made);
            wclog(1, "WC3 flight: frame %u me %d %d %d fwd %d %d %d speed %d | wingman %d %d %d fwd %d %d %d speed %d | shots sent %u made %u",
                  (unsigned)wc3_flight_frames(), me.pos[0], me.pos[1], me.pos[2], me.mat[3], me.mat[4], me.mat[5],
                  me.speed >> 8, wing.pos[0], wing.pos[1], wing.pos[2], wing.mat[3], wing.mat[4], wing.mat[5], wing.speed >> 8, sent, made);
        }
    }
    Wc3Ship s;
    const Bit32u frame = wc3_flight_frames();
    if (frame != g_lastFrameSent && wc3_local_ship(&s)) {
        g_lastFrameSent = frame;
        send_pilot(s, frame);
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
    }
    if (now - g_stateAt >= kStateEveryMs) send_state(now);
    flight_tick(now);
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
}

bool wc3_session_active() { return others() > 0; }
bool wc3_session_host() { return g_net && g_net->host; }

void wc3_session_shot(const std::string &gun, const Bit32s at[3]) {
    if (!g_net || !others()) return;
    NetworkMessage msg;
    Wc3Shot *sh = msg.mutable_wc3_shot();
    sh->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    sh->set_gun(gun);
    for (int k = 0; k < 3; k++) sh->add_at(at[k]);
    send_all(msg, false);
}

bool wc3_session_gump(int room, int gump, Bit32u index) {
    if (!g_net || !others()) return false;
    const bool follows = (room == kWc3RoomFlightControl && (gump == kWc3GumpBriefing || gump == kWc3GumpFlightDeck)) ||
                         room == kWc3RoomWingman;
    if (!follows) return false;
    if (!g_net->host) {
        notice("The briefing and the launch are " + g_net->remotes[0].callsign + "'s: you follow");
        return true;                    // (swallowed)
    }
    NetworkMessage msg;
    Wc3Follow *f = msg.mutable_wc3_follow();
    f->set_serial(++g_followSerial);
    f->set_room(room);
    f->set_gump(gump);
    f->set_index(index);
    send_all(msg, false);
    wclog(1, "WC3: gump %d's code (index %u) in room %d: the guests follow (serial %u)", gump, (unsigned)index, room,
          (unsigned)g_followSerial);
    return false;
}

}  // namespace wc

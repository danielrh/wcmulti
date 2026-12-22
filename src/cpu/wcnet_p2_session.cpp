/*
 *  Privateer 2's session (wcnet_p2.h, docs/privateer2.md).
 *
 *  The user, 2026-12-21: "drop-in drop-out multiplayer ... in privateer 2 the nav points really are separate places so
 *  you can know for certain if players should connect to one another".  A room of the lobby is an open one, as
 *  Privateer's and Raptor's are: every pilot linked to every other (its seat the room's), nobody's game the room's; a
 *  pilot comes and goes as it likes.  A TCP room (the native rigs) is a star: seat 0 listens, the guests open a stream
 *  to it, it relays.
 *
 *  Each pilot's game is its own (its save, its ship, its money).  Each tells its state (P2State): whether it flies,
 *  the nav point it is at, its ship.  Two pilots flying at the same nav point see each other: each one's ship is an
 *  object in the other's game, made by the game's own maker and put where its pilot says (p2_puppet); anywhere else,
 *  nothing of the other is in our game.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <algorithm>
#include <math.h>
#include "wcnet_p2.h"
#include "wcnet_transport.h"
#include "wcnet_lobby.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "net_config.h"
#include "pic.h"

extern std::string incoming_text;   // the line the emulator draws over the picture (sdlmain.cpp)

namespace wc {

namespace {

enum {
    kMaxSeats = kP2Seats,
    kPollMs = 10,
    kLinkEveryMs = 500,             // (an open room) links to the room's pilots tried this often
    kFlyingEveryMs = 50,            // our state in flight: twenty a second
    kIdleEveryMs = 1000,            // ... out of it
    kStaleMs = 3000,                // a report older than this: the pilot not shown
};

struct Peer {
    Connection conn;
    int player;
    std::string callsign;
    bool hello, helloSent;
    Peer() : player(-1), hello(false), helloSent(false) {}
};

struct Remote {
    bool known;
    std::string callsign;
    double at;
    bool flying;
    int nav, type;
    Bit32u flight;
    float pos[3], mat[9];
    bool shown;                     // its ship is in our flight
    Remote() : known(false), at(-1e9), flying(false), nav(-1), type(0), flight(0), shown(false) {}
};

struct P2Net {
    bool host;                      // a TCP star's hub
    bool mesh;                      // an open room of the lobby: everybody linked to everybody
    int self, seats;
    std::string callsign;
    Listener *listener;
    std::vector<Peer *> peers;
    Remote remotes[kMaxSeats];
    double linkedAt;
    P2Net() : host(false), mesh(false), self(-1), seats(2), listener(NULL), linkedAt(-1e9) {}
    ~P2Net() {
        for (size_t i = 0; i < peers.size(); i++) delete peers[i];
        delete listener;
    }
};

P2Net *g_net = NULL;
double g_nextTryMs = 0, g_pollAt = 0, g_stateAt = -1e9, g_noticeAt = -1;
bool g_tried = false;

void notice(const std::string &text) {
    incoming_text = text;
    g_noticeAt = PIC_FullIndex();
    wclog(1, "Privateer 2: %s", text.c_str());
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

void send_hello(Peer *p) {
    if (p->helloSent) return;
    p->helloSent = true;
    NetworkMessage msg;
    P2Hello *h = msg.mutable_p2_hello();
    h->set_callsign(g_net->callsign);
    h->set_player((Bit32u)g_net->self);
    h->set_seats((Bit32u)g_net->seats);
    h->set_mesh(true);
    p->conn.send(msg);
}

bool start() {
    net_config.reset_from_env();
    P2Net *n = new P2Net();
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
        if (g_lobby->max_players() > 0) n->seats = std::min((int)kMaxSeats, g_lobby->max_players());
        where = "room " + g_lobby->code();
        n->mesh = g_lobby->self_id() >= 0 && g_lobby->self_id() < kMaxSeats;
        if (!n->mesh) {
            wclog(0, "Privateer 2: our seat %d in %s is past the %d this game keeps", g_lobby->self_id(), where.c_str(), (int)kMaxSeats);
            delete n;
            return false;
        }
        client = false;
#else
        delete n;
        return false;
#endif
    } else {
#ifdef __EMSCRIPTEN__
        wclog(0, "Privateer 2: the browser build has no TCP transport: set WCROOM (a room code) to play");
        delete n;
        return false;
#endif
        client = net_config.host && net_config.host[0];
        where = client ? std::string(net_config.host) + ":" + net_config.portstr : std::string("port ") + net_config.portstr;
    }
    if (client) {
        Stream *s = tcp_connect(net_config.host, net_config.portstr);
        if (!s) {
            wclog(0, "Privateer 2: could not reach the host at %s", where.c_str());
            delete n;
            return false;
        }
        Peer *p = new Peer();
        p->conn.adopt(s);
        p->player = 0;
        n->peers.push_back(p);
        NetworkMessage msg;
        msg.mutable_p2_hello()->set_callsign(n->callsign);
        p->conn.send(msg);
    } else {
        Listener *l = NULL;
#ifdef C_LOBBYLINK
        if (g_lobby) l = g_lobby->make_listener();
        else
#endif
            l = tcp_listen(net_config.portstr);
        if (!l) {
            wclog(0, "Privateer 2: could not listen on %s", where.c_str());
            delete n;
            return false;
        }
        n->listener = l;
#ifdef C_LOBBYLINK
        if (n->mesh) n->self = g_lobby->self_id();
        else
#endif
        {
            n->host = true;
            n->self = 0;
        }
    }
    g_net = n;
    wclog(1, "Privateer 2: %s at %s, %d seats, callsign %s", n->mesh ? "OPEN ROOM" : n->host ? "HOST" : "GUEST", where.c_str(), n->seats,
          n->callsign.c_str());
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

// (a TCP star's hub) a guest's message to the other guests; an open room relays nothing: everybody hears everybody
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

// whose a message is: the link's (an open room, a star's hub), else the one the hub's relay says
bool direct() { return g_net->host || g_net->mesh; }
int seat_of(const Peer *p, bool has, Bit32u player) { return direct() ? p->player : has ? (int)player : 0; }

bool finite_all(const float *v, int n) {
    for (int i = 0; i < n; i++) {
        if (!(v[i] == v[i]) || fabsf(v[i]) > 1e7f) return false;
    }
    return true;
}

void take_state(const P2State &st, int seat) {
    if (seat < 0 || seat >= kMaxSeats || seat == g_net->self) return;
    Remote &r = g_net->remotes[seat];
    const bool was = r.known && r.flying;
    const int wasNav = r.nav;
    r.known = true;
    r.at = PIC_FullIndex();
    r.flying = st.flying() && st.pos_size() == 3 && st.mat_size() == 9 && st.type() > 0 && st.type() < 0x200;
    r.nav = st.nav();
    r.type = (int)st.type();
    r.flight = st.flight();
    if (r.flying) {
        for (int k = 0; k < 3; k++) r.pos[k] = st.pos(k);
        for (int k = 0; k < 9; k++) r.mat[k] = st.mat(k);
        // (another machine's numbers: only ones a ship can be at go into the game)
        if (!finite_all(r.pos, 3) || !finite_all(r.mat, 9)) r.flying = false;
    }
    if (!direct() && st.has_callsign()) r.callsign = wc_shown_text(st.callsign(), kWcCallsignMost);
    if (r.flying != was || (r.flying && r.nav != wasNav)) {
        if (r.flying) wclog(1, "Privateer 2: %s flies at nav %d (ship type %d)", r.callsign.c_str(), r.nav, r.type);
        else wclog(1, "Privateer 2: %s is out of space", r.callsign.c_str());
    }
}

void handle(Peer *p, NetworkMessage &msg) {
    if (msg.has_p2_hello()) {
        const P2Hello &h = msg.p2_hello();
        // (another player's bytes, of any length: kept, shown and logged as a callsign's printable characters)
        const std::string callsign = wc_shown_text(h.callsign(), kWcCallsignMost);
        if (g_net->mesh) {
            if (p->hello) return;
            p->hello = true;
            p->callsign = callsign;
            g_net->remotes[p->player] = Remote();
            g_net->remotes[p->player].callsign = callsign;
            send_hello(p);
            notice(callsign + " is in the room");
        } else if (g_net->host) {
            if (p->hello) return;
            const int player = free_player();
            if (player < 0) {
                wclog(1, "Privateer 2: %s came in with no seat left: turned away", callsign.c_str());
                p->conn.close();
                return;
            }
            p->player = player;
            p->callsign = callsign;
            p->hello = true;
            g_net->remotes[player] = Remote();
            g_net->remotes[player].callsign = callsign;
            NetworkMessage reply;
            reply.mutable_p2_hello()->set_callsign(g_net->callsign);
            reply.mutable_p2_hello()->set_player((Bit32u)player);
            reply.mutable_p2_hello()->set_seats((Bit32u)g_net->seats);
            p->conn.send(reply);
            notice(callsign + " is in the room");
        } else {
            // (the hub's word for our seat: one of the seats kept here, as an index must be)
            if (h.has_player() && (h.player() < 1 || h.player() >= (Bit32u)kMaxSeats)) {
                wclog(1, "Privateer 2: the host gave us seat %u, past the %d we keep: left", (unsigned)h.player(), (int)kMaxSeats);
                p->conn.close();
                return;
            }
            p->callsign = callsign;
            p->hello = true;
            g_net->self = h.has_player() ? (int)h.player() : 1;
            if (h.has_seats() && h.seats() >= 2) g_net->seats = (int)std::min((Bit32u)kMaxSeats, h.seats());
            g_net->remotes[0].callsign = callsign;
            notice("In " + callsign + "'s room");
        }
    } else if (msg.has_p2_state()) {
        if (!p->hello) return;
        const int seat = seat_of(p, msg.p2_state().has_player(), msg.p2_state().player());
        if (direct() && seat >= 0 && seat < kMaxSeats) g_net->remotes[seat].callsign = p->callsign;
        take_state(msg.p2_state(), seat);
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_p2_state() = msg.p2_state();
            out.mutable_p2_state()->set_player((Bit32u)seat);
            out.mutable_p2_state()->set_callsign(p->callsign);
            relay(p, [&](Peer *to) { to->conn.send_best_effort(out); });
        }
    }
}

// (an open room) a link to every pilot in the room whose channel is up and who has none from us yet (a pilot that says
// something first is taken by the listener instead), as Privateer's open rooms do (wcnet_priv_session.cpp)
void link_mesh() {
#ifdef C_LOBBYLINK
    if (!g_lobby) return;
    for (int s = 0; s < g_net->seats && s < kMaxSeats; s++) {
        if (s == g_net->self) continue;
        bool have = false;
        for (size_t i = 0; i < g_net->peers.size() && !have; i++) have = g_net->peers[i]->player == s && g_net->peers[i]->conn.is_open();
        if (have || !g_lobby->peer_up(s)) continue;
        Stream *st = g_lobby->open_peer(s, 0);
        if (!st) continue;
        Peer *p = new Peer();
        p->player = s;
        p->conn.adopt(st);
        g_net->peers.push_back(p);
        wclog(1, "Privateer 2: linked with pilot %d", s + 1);
        send_hello(p);
    }
#endif
}

void poll_peers() {
    if ((g_net->host || g_net->mesh) && g_net->listener) {
        for (int n = 0; n < 4; n++) {
            Stream *s = g_net->listener->accept(false);
            if (!s) break;
            Peer *p = new Peer();
            if (g_net->mesh) p->player = s->room_seat();
            p->conn.adopt(s);
            g_net->peers.push_back(p);
            wclog(1, "Privateer 2: a %s at %s", g_net->mesh ? "pilot" : "guest", s->describe().c_str());
            if (g_net->mesh) {
                bool twice = false;     // (a link of this seat's already: ours to it)
                for (size_t i = 0; i + 1 < g_net->peers.size() && !twice; i++) twice = g_net->peers[i]->player == p->player && g_net->peers[i]->conn.is_open();
                if (p->player < 0 || p->player >= kMaxSeats || p->player == g_net->self || twice) p->conn.close();
                else send_hello(p);
            }
        }
    }
    const double now = PIC_FullIndex();
    if (g_net->mesh && now - g_net->linkedAt >= kLinkEveryMs) {
        g_net->linkedAt = now;
        link_mesh();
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
            notice(p->callsign + (direct() ? " left the room" : " (the host) is gone: the room is closed"));
            if (direct()) {
                if (p->player >= 0 && p->player < kMaxSeats) g_net->remotes[p->player] = Remote();
            } else {
                for (int s = 0; s < kMaxSeats; s++) g_net->remotes[s] = Remote();
            }
        }
        delete p;
        g_net->peers.erase(g_net->peers.begin() + i);
    }
}

int others() {
    if (!g_net) return 0;
    int n = 0;
    for (size_t i = 0; i < g_net->peers.size(); i++) n += g_net->peers[i]->hello && g_net->peers[i]->conn.is_open();
    return n;
}

void send_state(const P2Local &l, double now) {
    NetworkMessage msg;
    P2State *st = msg.mutable_p2_state();
    st->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    st->set_flying(l.flying);
    st->set_nav(l.nav);
    st->set_type((Bit32u)l.type);
    st->set_flight(l.flight);
    if (l.flying) {
        for (int k = 0; k < 3; k++) st->add_pos(l.pos[k]);
        for (int k = 0; k < 9; k++) st->add_mat(l.mat[k]);
    }
    send_all(msg, true);
    g_stateAt = now;
}

// The others' ships in our flight: those flying at our nav point, heard from lately
void show_others(const P2Local &l, double now) {
    // (our frames can stop for a moment in a flight -- the game loading a ship's shape -- with nothing changed: the
    // others' ships are left as they are until we are plainly out of it, when the game's table is gone anyway)
    static double flewAt = -1e9;
    if (l.flying) flewAt = now;
    else if (now - flewAt < 3000) return;
    for (int s = 0; s < kMaxSeats; s++) {
        Remote &r = g_net->remotes[s];
        const bool show = s != g_net->self && r.known && r.flying && l.flying && r.nav == l.nav && l.nav >= 0 && now - r.at < kStaleMs;
        if (show != r.shown) {
            r.shown = show;
            wclog(1, "Privateer 2: %s %s (nav %d)", r.callsign.c_str(), show ? "is here: its ship in our flight" : "is not here any more", l.nav);
        }
        p2_puppet(s, show, r.type, r.pos, r.mat);
    }
}

}  // namespace

void p2_session_tick() {
    const double now = PIC_FullIndex();
    if (!g_net) {
        if (g_tried && now < g_nextTryMs) return;
        g_tried = true;
        g_nextTryMs = now + 10000;
        if (!configured() || !start()) return;
    }
    if (now - g_pollAt < kPollMs) return;
    g_pollAt = now;
    poll_peers();
    if (!direct() && g_net->peers.empty()) {
        p2_session_shutdown();      // (a TCP star's hub gone: tried again later, as at the start)
        return;
    }
    P2Local l;
    p2_local(&l);
    if (now - g_stateAt >= (l.flying ? kFlyingEveryMs : kIdleEveryMs)) send_state(l, now);
    show_others(l, now);
    if (g_noticeAt > 0 && now - g_noticeAt > 6000) {
        incoming_text.clear();
        g_noticeAt = -1;
    }
}

void p2_session_shutdown() {
    for (int s = 0; s < kP2Seats; s++) p2_puppet(s, false, 0, NULL, NULL);
    if (!g_net) return;
    wclog(1, "Privateer 2: session closed");
    delete g_net;
    g_net = NULL;
    g_tried = false;
}

bool p2_session_active() { return others() > 0; }

}  // namespace wc

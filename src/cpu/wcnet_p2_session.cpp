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
 *  object in the other's game, made by the game's own maker and put where its pilot says (p2_show); anywhere else,
 *  nothing of the other is in our game.  A pilot tells every real ship of its game there, its own first: so the
 *  ships of its missions are seen too.  The ships that come and go by themselves at a nav point (its traffic: the
 *  merchants, the patrols, the pirates) are made by one game alone, the pilot's who has been there longest; the
 *  others' games make none there and show that one's; when it leaves, the next pilot's game takes those ships over
 *  as its own, where they are.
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
    kMaxObjs = 48,                  // a pilot's ships told and taken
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
    bool owner;                     // it says its game makes its nav's traffic
    bool classic;                   // its page's choice of the game's pilots (the room's is the lowest seat's)
    std::vector<P2Obj> objs;        // its game's ships there (its own first)
    bool shown;                     // its ships are in our flight
    Remote() : known(false), at(-1e9), flying(false), nav(-1), type(0), flight(0), owner(false), classic(false), shown(false) {}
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
    r.flying = st.flying();
    r.nav = st.nav();
    r.type = (int)st.type();
    r.flight = st.flight();
    r.owner = st.owner();
    r.classic = st.ram() == 1;
    int origin[3] = { 0, 0, 0 };
    if (st.origin_size() == 3) {
        // (within the game's universe: a few hundred thousand units a side)
        for (int k = 0; k < 3; k++) origin[k] = std::max(-(1 << 24), std::min(st.origin(k), 1 << 24));
    }
    r.objs.clear();
    // (another machine's words: only what a ship can be goes on to the game; at most kMaxObjs of them)
    for (int i = 0; r.flying && i < st.obj_size() && i < kMaxObjs; i++) {
        const ::P2Obj &in = st.obj(i);
        if (in.reg().size() != 12 || in.pos_size() != 3 || in.mat_size() != 9 || in.type() < 19 || in.type() > 133) continue;
        P2Obj b;
        b.reg = in.reg();
        bool text = true;
        for (int k = 0; k < 12 && text; k++) text = b.reg[k] >= 0x20 && b.reg[k] < 0x7F;
        if (!text) continue;
        b.type = (int)in.type();
        b.pilot = std::max(-1, std::min(in.pilot(), 0x7FFF));
        b.clan = std::max(-1, std::min(in.clan(), 0x7FFF));
        b.kind = std::max(0, std::min(in.kind(), 2));
        b.traffic = in.traffic();
        b.dying = in.dying();
        b.self = i == 0;
        for (int k = 0; k < 3; k++) b.pos[k] = in.pos(k);
        for (int k = 0; k < 3; k++) b.origin[k] = origin[k];
        for (int k = 0; k < 9; k++) b.mat[k] = in.mat(k);
        for (int k = 0; k < 8; k++) b.hull[k] = k < in.hull_size() ? (Bit16u)std::min(in.hull(k), (Bit32u)0x7FFF) : 0;
        if (!finite_all(b.pos, 3) || !finite_all(b.mat, 9)) continue;
        r.objs.push_back(b);
    }
    if (r.flying && r.objs.empty()) r.flying = false;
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
    } else if (msg.has_p2_fire()) {
        if (!p->hello) return;
        const P2Fire &f = msg.p2_fire();
        const int seat = seat_of(p, f.has_player(), f.player());
        if (seat >= 0 && seat < kMaxSeats && seat != g_net->self && g_net->remotes[seat].shown) {
            for (int i = 0; i < f.shot_size() && i < 64; i++) {
                const P2Shot &in = f.shot(i);
                if (in.reg().size() != 12 || in.off_size() != 3) continue;
                P2ShotEv ev;
                ev.reg = in.reg();
                ev.type = (int)in.type();
                for (int k = 0; k < 3; k++) ev.off[k] = in.off(k);
                if (finite_all(ev.off, 3)) p2_fire(seat, ev);
            }
        }
        if (g_net->host) {
            NetworkMessage out;
            *out.mutable_p2_fire() = f;
            out.mutable_p2_fire()->set_player((Bit32u)seat);
            relay(p, [&](Peer *to) { to->conn.send_best_effort(out); });
        }
    } else if (msg.has_p2_kill()) {
        if (!p->hello) return;
        const P2Kill &k = msg.p2_kill();
        const int to = k.has_player() ? (int)k.player() : -1;
        if (to == g_net->self || (g_net->mesh && to < 0)) {
            p2_kill_credit((int)std::min(k.type(), (Bit32u)0x200));
        } else if (g_net->host) {
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *q = g_net->peers[i];
                if (q != p && q->hello && q->conn.is_open() && q->player == to) {
                    NetworkMessage out;
                    *out.mutable_p2_kill() = k;
                    out.mutable_p2_kill()->set_from((Bit32u)p->player);
                    q->conn.send(out);
                }
            }
        }
    } else if (msg.has_p2_hit()) {
        if (!p->hello) return;
        const P2Hit &h = msg.p2_hit();
        // (for the ship's own machine: a star's hub passes on what is another seat's)
        const int to = h.has_player() ? (int)h.player() : -1;
        if (to == g_net->self || (g_net->mesh && to < 0)) {
            if (h.target().size() == 12 && h.shooter().size() == 12) p2_hit(h.has_from() ? (int)h.from() : p->player, h.target(), h.shooter(), (int)std::min(h.damage(), (Bit32u)20000), (int)(h.side() & 0xFF));
        } else if (g_net->host) {
            for (size_t i = 0; i < g_net->peers.size(); i++) {
                Peer *q = g_net->peers[i];
                if (q != p && q->hello && q->conn.is_open() && q->player == to) {
                    NetworkMessage out;
                    *out.mutable_p2_hit() = h;
                    out.mutable_p2_hit()->set_from((Bit32u)p->player);
                    q->conn.send(out);
                }
            }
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

int g_ourNav = -1;
Bit32u g_ourFlight = 0;
bool g_claim = true;            // our game makes our nav's traffic
double g_claimedAt = 0;         // when somebody here (we too) last said it makes it

void send_state(const P2Local &l, double now) {
    NetworkMessage msg;
    P2State *st = msg.mutable_p2_state();
    st->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
    st->set_flying(l.flying);
    st->set_nav(l.nav);
    st->set_type((Bit32u)l.type);
    st->set_flight(l.flight);
    st->set_ram(p2_own_classic() ? 1 : 0);
    if (l.flying) {
        st->set_owner(g_claim);
        std::vector<P2Obj> objs;
        p2_own_objects(objs);
        for (int k = 0; k < 3 && !objs.empty(); k++) st->add_origin(objs[0].origin[k]);
        for (size_t i = 0; i < objs.size() && i < (size_t)kMaxObjs; i++) {
            ::P2Obj *o = st->add_obj();
            o->set_reg(objs[i].reg);
            o->set_type((Bit32u)objs[i].type);
            o->set_pilot(objs[i].pilot);
            o->set_clan(objs[i].clan);
            o->set_kind(objs[i].kind);
            if (objs[i].traffic) o->set_traffic(true);
            if (objs[i].dying) o->set_dying(true);
            for (int k = 0; k < 3; k++) o->add_pos(objs[i].pos[k]);
            for (int k = 0; k < 9; k++) o->add_mat(objs[i].mat[k]);
            for (int k = 0; k < 8; k++) o->add_hull(objs[i].hull[k]);
        }
    }
    send_all(msg, true);
    g_stateAt = now;
}

// The guns our real ships fired (to everybody: who is not at our nav has no copy of the ship, and makes nothing), and
// our bolts' hits on the others' ships (each to the ship's own machine: `player` its seat)
void send_events() {
    std::vector<P2ShotEv> shots;
    p2_take_shots(shots);
    if (!shots.empty()) {
        NetworkMessage msg;
        P2Fire *f = msg.mutable_p2_fire();
        f->set_player((Bit32u)(g_net->self < 0 ? 0 : g_net->self));
        for (size_t i = 0; i < shots.size() && i < 64; i++) {
            P2Shot *o = f->add_shot();
            o->set_reg(shots[i].reg);
            o->set_type((Bit32u)shots[i].type);
            for (int k = 0; k < 3; k++) o->add_off(shots[i].off[k]);
        }
        send_all(msg, true);
    }
    std::vector<P2KillEv> kills;
    p2_take_kills(kills);
    for (size_t i = 0; i < kills.size(); i++) {
        NetworkMessage msg;
        P2Kill *k = msg.mutable_p2_kill();
        k->set_player((Bit32u)kills[i].seat);
        k->set_type((Bit32u)kills[i].type);
        for (size_t n = 0; n < g_net->peers.size(); n++) {
            Peer *to = g_net->peers[n];
            if (!to->hello || !to->conn.is_open()) continue;
            if (to->player == kills[i].seat || !direct()) to->conn.send(msg);
        }
    }
    std::vector<P2HitEv> hits;
    p2_take_hits(hits);
    for (size_t i = 0; i < hits.size(); i++) {
        NetworkMessage msg;
        P2Hit *h = msg.mutable_p2_hit();
        h->set_player((Bit32u)hits[i].seat);
        h->set_target(hits[i].target);
        h->set_shooter(hits[i].shooter);
        h->set_damage((Bit32u)hits[i].damage);
        h->set_side((Bit32u)hits[i].side);
        for (size_t k = 0; k < g_net->peers.size(); k++) {
            Peer *to = g_net->peers[k];
            if (!to->hello || !to->conn.is_open()) continue;
            // (the ship's machine itself, or the star's hub, which passes it on)
            if (to->player == hits[i].seat || !direct()) to->conn.send(msg);
        }
    }
}

}   // namespace
int p2_session_follow_nav() {
    if (!g_net) return -1;
    for (int k = 0; k < kP2Seats; k++) {
        const Remote &r = g_net->remotes[k];
        if (r.known && r.flying && r.nav >= 0 && PIC_FullIndex() - r.at < kStaleMs) return r.nav;
    }
    return -1;
}
namespace {
bool here(const Remote &r, const P2Local &l, double now) {
    return r.known && r.flying && l.flying && r.nav == l.nav && l.nav >= 0 && now - r.at < kStaleMs;
}

// The others' ships in our flight: those of the pilots flying at our nav point, heard from lately.
//
// The nav's traffic is made by one game.  No clock is compared: a pilot says whether its game makes it (P2State.owner).
// Come to a nav where a pilot says so, ours makes none; come to one where nobody does, ours does.  Of two that say so
// (come together) the higher seat stops.  The one that made it gone, the lowest seat left says so at once and takes
// that traffic's ships over where they are; nobody saying so for a second and a half, the lowest seat does.
void show_others(const P2Local &l, double now) {
    // (our frames can stop for a moment in a flight -- the game loading a ship's shape -- with nothing changed: the
    // others' ships are left as they are until we are plainly out of it, when the game's table is gone anyway)
    static double flewAt = -1e9;
    if (l.flying) flewAt = now;
    else if (now - flewAt < 3000) return;
    const int self = g_net->self < 0 ? 0 : g_net->self;
    int lowest = self, claimer = -1;
    for (int s = 0; s < kMaxSeats; s++) {
        const Remote &r = g_net->remotes[s];
        if (s == self || !here(r, l, now)) continue;
        lowest = std::min(lowest, s);
        if (r.owner && claimer < 0) claimer = s;
    }
    const bool was = g_claim;
    if (!l.flying) {
        g_claim = true;
        g_ourNav = -1;
    } else if (l.nav != g_ourNav || l.flight != g_ourFlight) {
        g_ourNav = l.nav;
        g_ourFlight = l.flight;
        g_claim = claimer < 0;
        g_claimedAt = now;
        wclog(1, "Privateer 2: at nav %d: its traffic is %s", l.nav, g_claim ? "our game's" : (g_net->remotes[claimer].callsign + "'s game's").c_str());
    } else {
        if (g_claim || claimer >= 0) g_claimedAt = now;
        if (g_claim && claimer >= 0 && claimer < self) g_claim = false;
        else if (!g_claim && claimer < 0 && lowest == self && now - g_claimedAt > 1500) g_claim = true;
    }
    for (int s = 0; s < kMaxSeats; s++) {
        Remote &r = g_net->remotes[s];
        if (s == self) continue;
        const bool show = here(r, l, now);
        if (show != r.shown) {
            r.shown = show;
            wclog(1, "Privateer 2: %s %s (nav %d)", r.callsign.c_str(), show ? "is here: its ships in our flight" : "is not here any more", l.nav);
            // (the one whose traffic we showed is gone: ours at once, if we are the lowest seat left)
            if (!show && l.flying && !g_claim && claimer < 0 && lowest == self) g_claim = true;
        }
        if (show) p2_show(s, r.objs);
    }
    if (g_claim != was && l.flying && l.nav == g_ourNav) {
        if (g_claim) {
            const int n = p2_adopt(-1);
            wclog(1, "Privateer 2: nav %d's traffic is our game's now: %d of its ships taken over", l.nav, n);
        } else {
            wclog(1, "Privateer 2: nav %d's traffic is left to %s's game", l.nav, claimer >= 0 ? g_net->remotes[claimer].callsign.c_str() : "another");
        }
    }
    p2_set_traffic(g_claim);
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
    // (who makes our nav's traffic is settled before we say so: back in flight after a mail or the nav map, at a nav
    // where another pilot's game has taken it meanwhile, ours said "mine" once more first and both gave it up -- the
    // other's ships taken out, ours left with the copies it had: measured, two of five lost)
    show_others(l, now);
    if (now - g_stateAt >= (l.flying ? kFlyingEveryMs : kIdleEveryMs)) send_state(l, now);
    send_events();
    // (the game's pilots, classic or breaking off: the room's choice is its lowest seat's)
    bool classic = p2_own_classic();
    for (int k = 0; k < kP2Seats && k < g_net->self; k++) {
        const Remote &r = g_net->remotes[k];
        if (r.known && now - r.at < kStaleMs) { classic = r.classic; break; }
    }
    p2_set_classic(classic);
    if (g_noticeAt > 0 && now - g_noticeAt > 6000) {
        incoming_text.clear();
        g_noticeAt = -1;
    }
}

void p2_session_shutdown() {
    p2_set_traffic(true);
    p2_set_classic(p2_own_classic());
    if (!g_net) return;
    wclog(1, "Privateer 2: session closed");
    delete g_net;
    g_net = NULL;
    g_tried = false;
}

bool p2_session_active() { return others() > 0; }

}  // namespace wc

/*
 *  Wing Commander III: finding the program in memory, reading it, research aids (wcnet_wc3.h, docs/wc3.md).
 */
#include <algorithm>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wcnet_wc3.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "mem.h"
#include "paging.h"
#include "regs.h"
#include "cpu.h"
#include "pic.h"
#include "lazyflags.h"
#include "wcnet_perf.h"

namespace wc {

namespace {

// The code's first bytes (EIP 0x1000) and a string of its data (0x10FBCC): WC3.EXE 1.4 (GOG's).  (The file's image
// is packed, Phar Lap's way: a 2-byte header per 32 KB block, so file offsets drift from these.)
const Bit8u kHead[] = { 0xC3, 0x90, 0x90, 0x90, 0x55, 0x8B, 0xEC, 0x66, 0xB8, 0x02, 0x09, 0xCD, 0x31, 0x72, 0x09 };
const Bit32u kHeadAt = 0x1000;
const char kName[] = "Wing Commander III -- Version";
const Bit32u kNameAt = 0x10FBCC;

// The gameflow's core state (its debug dump at 0x783CE names them): a bytecode machine running the rooms' scripts.
enum : Bit32u {
    kGfAct = 0xE9100, kGfScene = 0xE9104, kGfMission = 0xE9108, kGfSuspended = 0xE910C, kGfHalt = 0xE9110,
    kGfIp = 0xE9114,
    kGfCode = 0x11FD5C,         // dwords, 0x1200 of them
    kGfFlags = 0x1247C4,        // dwords, 0x100
    kGfRegs = 0x124F34,         // dwords, 0x60
    kPlayerShip = 0x112F7C,     // the player's space object (its name record: "PLAYER")
    kAtGfStatement = 0x816FD,   // (code) the gameflow's statement fetch (ecx = its instruction index)
    kFnGfExecute = 0x81680,     // (code) execute(index, -1): a gump's code run (its id in register 6 first)
    kAtGfRoomCode = 0x845FC,    // (code) the return from execute(index) of a room's code as the room is entered
    kFnGfFrame = 0x863FC,       // (code) a gameflow function run every frame of a room (our calls made at its entry)
    // flight: a space object's update, once a frame each ([esp+4] at the entry, ESI after: its name record)
    kFnObjectUpdate = 0x3315C,
    kAtBrainCall = 0x3364F,     // its brain's think called (the AI pilot's: steering, guns): skipped for a remote pilot's ship
    kAtBrainReturn = 0x33661,   // (where the call returns, its result in EAX)
    kAtAfterMove = 0x33718,     // its flight model (+0x98) has moved it, its weapons (+0x9C) have fired
    kFnGunFire = 0x3E5A8,       // fire(gun): a bolt made at the gun's hardpoint, put in the world
    kObjWeapons = 0x9C,         // the ship's weapons system (its guns' +0x3C)
    kGunShip = 0x24, kGunWeapons = 0x3C, kGunAt = 0x0C,     // a gun: its name at +0 (8), its ship, its weapons, hardpoint
    kObjPos = 0x28, kObjMat = 0x34, kObjSpeed = 0x5C,
    kGfRoomHead = 0xFACE0032,   // a room's code begins: 0xFACE0032, its id (the hangar 7, Flight Control 16, ...)
};

// The returns of the gump classes' click handlers' calls of execute (call + 5): a hotspot clicked.
const Bit32u kClickReturns[] = { 0x75833, 0x76C7E, 0x796DA, 0x7982E, 0x79BBE, 0x79FB6, 0x7A8A3, 0x7AA3F, 0x7C5B8, 0x7D132 };

// The wingmen's objects' names (the gameflow's choices: COBRA, VAGABOND, FLASH, HOBBES, VAQUERO, MANIAC, FLINT): the one
// in our flight is the other pilot's ship.
const char *const kWingmen[] = { "HOBBES", "FLINT", "VAGAB", "COBRA", "MANIAC", "VAQUERO", "FLASH" };

bool g_found = false;
int g_room = -1;
// flight
struct SpaceObj { std::string name; double seen; };
std::map<Bit32u, SpaceObj> g_objects;   // (live objects by their name record, pruned when not seen for 2 s; at most 512)
Bit32u g_flightFrames = 0;
double g_flightAt = -1e9;               // (an object last updated)
Bit32u g_wingman = 0;                   // the other pilot's ship (0 none)
bool g_launched = false;                // (our ship has moved since the flight began)
Wc3Ship g_remote;
bool g_remoteKnown = false;
double g_remoteAt = -1e9;
double g_frameAt = -1e9;            // (the gameflow's frame function last entered)
Bit32u g_base = 0;
Bit16u g_cs = 0;
double g_nextLook = 0;

bool lin_r8(Bit32u lin, Bit8u *v) { return !mem_readb_checked(lin, v); }

bool signature_at(Bit32u base) {
    for (size_t i = 0; i < sizeof(kHead); i++) {
        Bit8u b;
        if (!lin_r8(base + kHeadAt + (Bit32u)i, &b) || b != kHead[i]) return false;
    }
    for (size_t i = 0; i + 1 < sizeof(kName); i++) {
        Bit8u b;
        if (!lin_r8(base + kNameAt + (Bit32u)i, &b) || b != (Bit8u)kName[i]) return false;
    }
    return true;
}

// --- research: the write watch and the EIP profile ------------------------------------------------------------------

struct Watch { Bit32u off, len; std::vector<Bit8u> was; };
std::vector<Watch> g_watches;
std::map<std::pair<Bit32u, Bit32u>, int> g_watchSeen;  // (offset, writer EIP) -> lines logged
int g_watchLines = 0;
Bit32u g_prevEip = 0;
Bit16u g_prevCs = 0;

bool g_profiling = false;
double g_profileUntil = 0;
std::string g_profileName;
std::unordered_map<Bit32u, Bit32u> g_profile;
unsigned long long g_profileN = 0;

void profile_write() {
    std::vector<std::pair<Bit32u, Bit32u> > v(g_profile.begin(), g_profile.end());
    std::sort(v.begin(), v.end(), [](const std::pair<Bit32u, Bit32u> &a, const std::pair<Bit32u, Bit32u> &b) {
        return a.second > b.second;
    });
    const char *dir = getenv("WCNET_DUMP_DIR");
    std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + g_profileName + ".prof";
    FILE *f = fopen(path.c_str(), "w");
    if (f) {
        for (size_t i = 0; i < v.size(); i++) fprintf(f, "%06x %u\n", (unsigned)v[i].first, (unsigned)v[i].second);
        fclose(f);
    }
    wclog(1, "wc3: profile of %llu instructions, %u places, to %s", g_profileN, (unsigned)v.size(), path.c_str());
    g_profile.clear();
    g_profileN = 0;
}

// --- calls into the game: a stack-argument trampoline -------------------------------------------------------------
// (MetaWare's calls: arguments on the stack, the caller pops them; EBX, ESI, EDI, EBP kept by the callee.)  A call is
// made at a hook place (the entry of a function the game runs where the call is safe): the registers kept, the
// arguments and the place (as the return address) pushed, EIP to the function; back at the place with the stack where
// it was less the arguments, the registers are given back and the place's own instruction goes on.

struct Call {
    Bit32u place;                   // (where it is made: a hook place, 0 the room's frame or the research place)
    Bit32u fn;
    int nargs;
    Bit32u args[6];
    bool (*before)(int tag);        // (may decline: the call not made)
    void (*done)(int tag, Bit32u eax);
    int tag;
};
std::deque<Call> g_calls;
struct Saved {
    bool active;
    Bit32u place, eax, ebx, ecx, edx, esi, edi, ebp, esp, flags;
    int nargs;
} g_saved = { false, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
Bit32u g_callPlace = 0;             // (research: !w3callat=; the session's own places otherwise)
// (research: !w3ret=<eip>[:<n>]: who calls a function, its first stack words and the return chain by EBP)
Bit32u g_retAt = 0;
int g_retLeft = 0;

bool run_calls(Bit32u eip) {
    if (g_saved.active && eip == g_saved.place && reg_esp == g_saved.esp - 4u * (Bit32u)g_saved.nargs) {
        const Bit32u result = reg_eax;
        Call done = g_calls.front();
        g_calls.pop_front();
        reg_eax = g_saved.eax; reg_ebx = g_saved.ebx; reg_ecx = g_saved.ecx; reg_edx = g_saved.edx;
        reg_esi = g_saved.esi; reg_edi = g_saved.edi; reg_ebp = g_saved.ebp; reg_esp = g_saved.esp;
        reg_flags = g_saved.flags;
        lflags.type = t_UNKNOWN;
        g_saved.active = false;
        if (done.done) done.done(done.tag, result);
    } else if (g_saved.active) {
        return false;               // (the place reached again inside our call: the game's own business)
    }
    for (;;) {
        // (the first call made here: each is made at its own kind of place)
        std::deque<Call>::iterator it = g_calls.begin();
        while (it != g_calls.end() && it->place != (eip == kFnGfFrame || eip == g_callPlace ? 0u : eip)) ++it;
        if (it == g_calls.end() || !g_found) break;
        if (it != g_calls.begin()) { Call c = *it; g_calls.erase(it); g_calls.push_front(c); }
        FillFlags();
        g_saved.active = true;
        g_saved.place = eip;
        g_saved.eax = reg_eax; g_saved.ebx = reg_ebx; g_saved.ecx = reg_ecx; g_saved.edx = reg_edx;
        g_saved.esi = reg_esi; g_saved.edi = reg_edi; g_saved.ebp = reg_ebp; g_saved.esp = reg_esp;
        g_saved.flags = reg_flags;
        const Call c = g_calls.front();
        g_saved.nargs = c.nargs;
        if (c.before && !c.before(c.tag)) {
            g_calls.pop_front();
            g_saved.active = false;
            continue;
        }
        for (int i = c.nargs - 1; i >= 0; i--) CPU_Push32(c.args[i]);
        CPU_Push32(eip);
        reg_eip = c.fn;
        wclog(2, "wc3: call %06x from %06x (%d arguments)", (unsigned)c.fn, (unsigned)eip, c.nargs);
        return true;
    }
    return false;
}

// (research: the gameflow's state logged as it changes)
void gameflow_watch() {
    static Bit32u was[5] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
    static Bit32u flagsWas[0x100];
    static bool flagsKnown = false;
    Bit32u now[5] = { wc3_r32(kGfAct), wc3_r32(kGfScene), wc3_r32(kGfMission), wc3_r32(kGfSuspended), wc3_r32(kGfHalt) };
    if (memcmp(now, was, sizeof(now)) != 0) {
        wclog(1, "wc3 gameflow: act %d scene %d mission %d suspended %d halt %d ip %d (t=%.1f)", (int)now[0], (int)now[1],
              (int)now[2], (int)now[3], (int)now[4], (int)wc3_r32(kGfIp), PIC_FullIndex() / 1000.0);
        memcpy(was, now, sizeof(now));
    }
    std::string changed;
    for (int i = 0; i < 0x100; i++) {
        const Bit32u v = wc3_r32(kGfFlags + 4 * (Bit32u)i);
        if (flagsKnown && v != flagsWas[i]) {
            char one[32];
            snprintf(one, sizeof(one), " %d=%d", i, (int)v);
            changed += one;
        }
        flagsWas[i] = v;
    }
    flagsKnown = true;
    if (!changed.empty()) wclog(1, "wc3 gameflow flags:%s (t=%.1f)", changed.c_str(), PIC_FullIndex() / 1000.0);
}

bool wingman_name(const std::string &n) {
    for (size_t i = 0; i < sizeof(kWingmen) / sizeof(kWingmen[0]); i++) {
        if (n.compare(0, strlen(kWingmen[i]), kWingmen[i]) == 0) return true;
    }
    return false;
}

std::string object_name(Bit32u rec) {
    std::string n;
    for (int i = 0; i < 8; i++) {
        const Bit8u c = wc3_r8(rec + (Bit32u)i);
        if (!c) break;
        n += (char)c;
    }
    return n;
}

void read_ship(Bit32u rec, Wc3Ship *out) {
    for (int i = 0; i < 3; i++) out->pos[i] = (Bit32s)wc3_r32(rec + kObjPos + 4 * (Bit32u)i);
    for (int i = 0; i < 9; i++) out->mat[i] = (Bit32s)wc3_r32(rec + kObjMat + 4 * (Bit32u)i);
    out->speed = (Bit32s)wc3_r32(rec + kObjSpeed);
}

void write_ship(Bit32u rec, const Wc3Ship &in) {
    for (int i = 0; i < 3; i++) wc3_w32(rec + kObjPos + 4 * (Bit32u)i, (Bit32u)in.pos[i]);
    for (int i = 0; i < 9; i++) wc3_w32(rec + kObjMat + 4 * (Bit32u)i, (Bit32u)in.mat[i]);
    wc3_w32(rec + kObjSpeed, (Bit32u)in.speed);
}

// A flight's object about to be updated: catalogued; the flight's first frame starts the flight's state over.
void object_update(Bit32u rec) {
    const double now = PIC_FullIndex();
    if (now - g_flightAt > 2000) {
        g_objects.clear();
        g_flightFrames = 0;
        g_wingman = 0;
        g_launched = false;
        wclog(1, "wc3: a flight begins");
    }
    g_flightAt = now;
    if (rec == wc3_r32(kPlayerShip)) {
        g_flightFrames++;
        // (the flight's pace, every 5 emulated seconds: frames a second, the emulator against real time, its cycles)
        static double markAt = 0, markReal = 0;
        static Bit32u markFrames = 0;
        if (g_flightFrames == 1 || now < markAt) { markAt = now; markReal = perf_now_ms(); markFrames = g_flightFrames; }
        else if (now - markAt >= 5000) {
            const double real = perf_now_ms();
            wclog(1, "wc3: flight %.1f frames/s, emulator at %.0f%% of real time, %d cycles", (g_flightFrames - markFrames) * 1000.0 / (now - markAt),
                  100.0 * (now - markAt) / std::max(1.0, real - markReal), (int)CPU_CycleMax);
            markAt = now; markReal = real; markFrames = g_flightFrames;
        }
    }
    std::map<Bit32u, SpaceObj>::iterator it = g_objects.find(rec);
    if (it == g_objects.end()) {
        if (g_objects.size() >= 512) {
            for (std::map<Bit32u, SpaceObj>::iterator j = g_objects.begin(); j != g_objects.end();) {
                if (now - j->second.seen > 2000) g_objects.erase(j++); else ++j;
            }
            if (g_objects.size() >= 512) return;
        }
        SpaceObj o;
        o.name = object_name(rec);
        o.seen = now;
        g_objects[rec] = o;
        wclog(1, "wc3: object %06x %s", (unsigned)rec, o.name.c_str());
        if (!g_wingman && wingman_name(o.name)) {
            g_wingman = rec;
            wclog(1, "wc3: %s is the wingman's ship: the other pilot's", o.name.c_str());
        }
    } else {
        it->second.seen = now;
    }
}

// The guns of a ship: gun records near its weapons system whose ship and weapons say so (a window of 64 KB around it:
// the game allocates a ship's parts together), at most 16.
int ship_guns(Bit32u ship, Bit32u *out, int cap) {
    const Bit32u weapons = wc3_r32(ship + kObjWeapons);
    if (!weapons) return 0;
    int n = 0;
    const Bit32u lo = weapons > 0x10000 ? weapons - 0x10000 : 0;
    for (Bit32u a = lo; a < weapons + 0x10000 && n < cap; a += 4) {
        if (wc3_r32(a + kGunShip) == ship && wc3_r32(a + kGunWeapons) == weapons && wc3_r8(a) >= 'A' && wc3_r8(a) <= 'Z') out[n++] = a;
    }
    return n;
}

// The other pilot's shots to make here (their guns' names and hardpoints), made at its ship's next update.
struct RemoteShot { std::string gun; Bit32s at[3]; };
std::deque<RemoteShot> g_remoteShots;
unsigned g_shotsSent = 0, g_shotsMade = 0;

void make_remote_shots(Bit32u ship) {
    if (g_remoteShots.empty()) return;
    Bit32u guns[16];
    const int n = ship_guns(ship, guns, 16);
    while (!g_remoteShots.empty()) {
        const RemoteShot s = g_remoteShots.front();
        g_remoteShots.pop_front();
        // (the same weapon at the nearest hardpoint; else any gun nearest)
        Bit32u best = 0;
        double bestD = 1e30;
        for (int pass = 0; pass < 2 && !best; pass++) {
            for (int i = 0; i < n; i++) {
                if (pass == 0 && object_name(guns[i]) != s.gun) continue;
                double d = 0;
                for (int k = 0; k < 3; k++) { const double e = (double)(Bit32s)wc3_r32(guns[i] + kGunAt + 4 * (Bit32u)k) - s.at[k]; d += e * e; }
                if (d < bestD) { bestD = d; best = guns[i]; }
            }
        }
        if (!best) {
            wclog(2, "wc3: the other pilot's %s shot: no gun on its ship here", s.gun.c_str());
            continue;
        }
        const Bit32u args[1] = { best };
        wc3_queue_call_at(kAtAfterMove, kFnGunFire, 1, args, NULL, NULL, 0);
        g_shotsMade++;
    }
}

// (a remote pilot's ship: where its last report has it now, the report's speed carried on along its nose)
void apply_remote(Bit32u rec) {
    if (!g_remoteKnown || !wc3_session_active()) return;
    Wc3Ship s = g_remote;
    const double dt = (PIC_FullIndex() - g_remoteAt) / 1000.0;
    if (dt > 0 && dt < 1.0) {
        // 240 units a second per kps (speed 24.8): forward = the matrix's second row (8.8)
        const double units = (double)s.speed / 256.0 * 240.0 * dt;
        for (int i = 0; i < 3; i++) s.pos[i] += (Bit32s)(units * (double)s.mat[3 + i] / 256.0);
    }
    write_ship(rec, s);
}

void check_hooks_inner(Bit32u eip) {
    if (eip == g_callPlace && g_callPlace && run_calls(eip)) return;
    if (eip == g_retAt && g_retLeft > 0) {
        g_retLeft--;
        std::string chain;
        Bit32u bp = reg_ebp;
        for (int i = 0; i < 8 && bp; i++) {
            char one[16];
            snprintf(one, sizeof(one), " %06x", (unsigned)wc3_r32(bp + 4));
            chain += one;
            const Bit32u next = wc3_r32(bp);
            if (next <= bp) break;
            bp = next;
        }
        wclog(1, "wc3 ret: %06x called from %06x, stack %08x %08x %08x, ebp chain%s (t=%.2f)", (unsigned)eip,
              (unsigned)wc3_r32(reg_esp), (unsigned)wc3_r32(reg_esp + 4), (unsigned)wc3_r32(reg_esp + 8),
              (unsigned)wc3_r32(reg_esp + 12), chain.c_str(), PIC_FullIndex() / 1000.0);
    }
    if (eip == kFnGfFrame) {
        g_frameAt = PIC_FullIndex();
        if (!g_callPlace && run_calls(eip)) return;
    }
    if (eip == kFnGfExecute && !g_saved.active) {
        const Bit32u ret = wc3_r32(reg_esp), ip = wc3_r32(reg_esp + 4);
        if (ret == kAtGfRoomCode && ip < 0x1200 && wc3_r32(kGfCode + 4 * ip) == kGfRoomHead) {
            const int room = (int)wc3_r32(kGfCode + 4 * (ip + 1));
            if (room != g_room) wclog(1, "wc3: room %d entered", room);
            g_room = room;
        }
        bool click = false;
        for (size_t i = 0; i < sizeof(kClickReturns) / sizeof(kClickReturns[0]); i++) click = click || ret == kClickReturns[i];
        if (click && wc3_session_gump(g_room, (int)wc3_r32(kGfRegs + 4 * 6), ip)) {
            reg_eip = CPU_Pop32();      // (swallowed: back to the handler as if the code had run and done nothing)
            reg_eax = 0;
            return;
        }
    }
    if (eip == kFnGfExecute && getenv("WC3_GFCALLS")) {
        // (research: every run of a gump's code: its index, the gump's id, the room, the caller, the first words)
        const Bit32u ip = wc3_r32(reg_esp + 4), ret = wc3_r32(reg_esp);
        const Bit32u room = wc3_r32(kGfCode) == kGfRoomHead ? wc3_r32(kGfCode + 4) : 0xFFFFFFFF;
        char words[128] = "";
        for (int i = 0; i < 8 && ip < 0x1200; i++) {
            char one[16];
            snprintf(one, sizeof(one), " %08x", (unsigned)wc3_r32(kGfCode + 4 * (ip + (Bit32u)i)));
            strncat(words, one, sizeof(words) - strlen(words) - 1);
        }
        wclog(1, "wc3 exec: index %d gump %d room %d from %06x:%s (t=%.1f)", (int)ip, (int)wc3_r32(kGfRegs + 4 * 6), (int)room,
              (unsigned)ret, words, PIC_FullIndex() / 1000.0);
    }
    if (eip == kAtGfStatement) {
        // (research, WC3_GFTRACE=1: every statement the gameflow runs, its index and words)
        const Bit32u ip = reg_ecx;
        char words[96] = "";
        for (int i = 0; i < 6; i++) {
            char one[16];
            snprintf(one, sizeof(one), " %08x", (unsigned)wc3_r32(kGfCode + 4 * (ip + (Bit32u)i)));
            strncat(words, one, sizeof(words) - strlen(words) - 1);
        }
        wclog(1, "wc3 gf: [%4u]%s (t=%.1f)", (unsigned)ip, words, PIC_FullIndex() / 1000.0);
    }
}

}  // namespace

void wc3_queue_call_at(Bit32u place, Bit32u fn, int nargs, const Bit32u *args, bool (*before)(int), void (*done)(int, Bit32u), int tag) {
    if (g_calls.size() >= 32 || nargs < 0 || nargs > 6) {
        wclog(1, "wc3: call %06x not queued (%u waiting, %d arguments)", (unsigned)fn, (unsigned)g_calls.size(), nargs);
        return;     // (a list has a cap)
    }
    Call c;
    c.place = place;
    c.fn = fn;
    c.nargs = nargs;
    for (int i = 0; i < nargs; i++) c.args[i] = args[i];
    c.before = before;
    c.done = done;
    c.tag = tag;
    g_calls.push_back(c);
}

void wc3_queue_call(Bit32u fn, int nargs, const Bit32u *args, bool (*before)(int), void (*done)(int, Bit32u), int tag) {
    wc3_queue_call_at(0, fn, nargs, args, before, done, tag);
}

bool wc3_in_call() { return g_saved.active; }

int wc3_room() { return g_room; }
bool wc3_room_idle() { return g_found && g_room >= 0 && PIC_FullIndex() - g_frameAt < 250 && !g_saved.active; }
int wc3_gameflow_act() { return g_found ? (int)wc3_r32(kGfAct) : -1; }
int wc3_gameflow_scene() { return g_found ? (int)wc3_r32(kGfScene) : -1; }
bool wc3_in_flight() { return g_found && wc3_r32(kGfAct) == 4 && wc3_r32(kGfScene) >= 1 && wc3_r32(kGfHalt) == 1; }
void wc3_set_gump_register(int gump) { wc3_w32(kGfRegs + 4 * 6, (Bit32u)gump); }
void wc3_run_gump_code(Bit32u index, bool (*before)(int), void (*done)(int, Bit32u), int tag) {
    const Bit32u args[2] = { index, 0xFFFFFFFFu };
    wc3_queue_call(kFnGfExecute, 2, args, before, done, tag);
}
void wc3_go_flight_control() {
    // (a hotspot's way out of a room: register 3 the way, 3 Flight Control; register 4 set, the room left)
    wc3_w32(kGfRegs + 4 * 3, 3);
    wc3_w32(kGfRegs + 4 * 4, 1);
    wclog(1, "wc3: to Flight Control from room %d", g_room);
}

bool wc3_found() { return g_found; }
Bit32u wc3_base() { return g_base; }

Bit8u wc3_r8(Bit32u off) { Bit8u v = 0; if (mem_readb_checked(g_base + off, &v)) v = 0; return v; }
Bit16u wc3_r16(Bit32u off) { Bit16u v = 0; if (mem_readw_checked(g_base + off, &v)) v = 0; return v; }
Bit32u wc3_r32(Bit32u off) { Bit32u v = 0; if (mem_readd_checked(g_base + off, &v)) v = 0; return v; }
void wc3_w8(Bit32u off, Bit8u v) { mem_writeb_checked(g_base + off, v); }
void wc3_w16(Bit32u off, Bit16u v) { mem_writew_checked(g_base + off, v); }
void wc3_w32(Bit32u off, Bit32u v) { mem_writed_checked(g_base + off, v); }

void wc3_tick() {
    const double now = PIC_FullIndex();
    if (g_found && SegValue(cs) == g_cs && getenv("WC3_GFLOG")) gameflow_watch();
    if (g_found) wc3_session_tick();
    if (now < g_nextLook) return;
    g_nextLook = now + 500;
    if (g_found) {
        static int misses = 0;
        if (SegValue(cs) != g_cs) return;      // (the extender's or DOS's code running: its pages, not the game's)
        if (signature_at(g_base)) {
            misses = 0;
        } else if (++misses >= 3) {
            wclog(1, "wc3: the program is gone");
            g_found = false;
            wc3_session_shutdown();
            misses = 0;
        }
        return;
    }
    if (!cpu.pmode || !cpu.code.big) return;
    const Bit32u base = (Bit32u)SegPhys(cs);
    if (!signature_at(base)) return;
    g_found = true;
    g_base = base;
    g_cs = SegValue(cs);
    if (getenv("WC3_GFTRACE")) wc_net_watch32[kAtGfStatement & 0xFFFF] = true;
    wc_net_watch32[kFnGfExecute & 0xFFFF] = true;
    wc_net_watch32[kFnGfFrame & 0xFFFF] = true;
    wc_net_watch32[kFnObjectUpdate & 0xFFFF] = true;
    wc_net_watch32[kAtBrainCall & 0xFFFF] = true;
    wc_net_watch32[kAtAfterMove & 0xFFFF] = true;
    wc_net_watch32[kFnGunFire & 0xFFFF] = true;
    g_room = -1;
    if (getenv("WC3_GFCALLS")) wc_net_watch32[kFnGfExecute & 0xFFFF] = true;
    wclog(1, "wc3: Wing Commander III found, segment base %08x (CS %04x), paging %s", (unsigned)base, (unsigned)g_cs,
          PAGING_Enabled() ? "on" : "off");
}

bool wc3_flying() { return g_found && PIC_FullIndex() - g_flightAt < 500; }
Bit32u wc3_flight_frames() { return g_flightFrames; }
bool wc3_local_ship(Wc3Ship *out) {
    const Bit32u rec = wc3_r32(kPlayerShip);
    if (!wc3_flying() || !rec) return false;
    read_ship(rec, out);
    out->launched = g_launched;
    return true;
}
bool wc3_wingman_ship(Wc3Ship *out) {
    if (!wc3_flying() || !g_wingman) return false;
    read_ship(g_wingman, out);
    out->launched = true;
    return true;
}
void wc3_remote_shot(const std::string &gun, const Bit32s at[3]) {
    if (g_remoteShots.size() >= 32) g_remoteShots.pop_front();     // (a list has a cap)
    RemoteShot s;
    s.gun = gun;
    for (int k = 0; k < 3; k++) s.at[k] = at[k];
    g_remoteShots.push_back(s);
}
void wc3_shot_counts(unsigned *sent, unsigned *made) { *sent = g_shotsSent; *made = g_shotsMade; }

void wc3_set_remote(const Wc3Ship *in) {
    if (!in) {
        g_remoteKnown = false;
        return;
    }
    g_remote = *in;
    g_remoteKnown = true;
    g_remoteAt = PIC_FullIndex();
}

void wc3_check_hooks(Bit32u eip) {
    if (SegValue(cs) != g_cs) return;
    if (eip == kFnObjectUpdate) {
        object_update(wc3_r32(reg_esp + 4));
        return;
    }
    if (eip == kAtBrainCall) {
        if (reg_esi == g_wingman && g_wingman && g_remoteKnown && wc3_session_active()) {
            reg_eip = kAtBrainReturn;   // (the AI's think skipped: the other pilot flies it)
            reg_eax = 1;
        }
        return;
    }
    if (eip == kAtAfterMove) {
        if (g_saved.active && g_saved.place == eip) {
            run_calls(eip);         // (back from a shot of ours made here, or the next made)
            return;
        }
        const Bit32u player = wc3_r32(kPlayerShip);
        if (reg_esi == player && !g_launched && (Bit32s)wc3_r32(player + kObjSpeed) != 0) {
            g_launched = true;
            wclog(1, "wc3: launched (frame %u)", (unsigned)g_flightFrames);
        }
        if (reg_esi == g_wingman && g_wingman) {
            apply_remote(reg_esi);
            if (g_remoteKnown && wc3_session_active()) {
                make_remote_shots(reg_esi);
                run_calls(eip);     // (the other pilot's guns fired from where its ship now is)
            }
        }
        return;
    }
    if (eip == kFnGunFire) {
        // a gun fired: one of our own ship's is told to the others (not one we fire for the other pilot)
        const Bit32u gun = wc3_r32(reg_esp + 4);
        if (!g_saved.active && gun && wc3_r32(gun + kGunShip) == wc3_r32(kPlayerShip) && wc3_session_active()) {
            Bit32s at[3];
            for (int k = 0; k < 3; k++) at[k] = (Bit32s)wc3_r32(gun + kGunAt + 4 * (Bit32u)k);
            wc3_session_shot(object_name(gun), at);
            g_shotsSent++;
        }
        return;
    }
    check_hooks_inner(eip);
}

bool wc3_tracing() {
    if (g_profiling && PIC_FullIndex() >= g_profileUntil) {
        g_profiling = false;
        profile_write();
    }
    return g_found && (!g_watches.empty() || g_profiling);
}

void wc3_trace_step() {
    const Bit32u eip = reg_eip;
    if (g_profiling && SegValue(cs) == g_cs) {
        g_profile[eip]++;
        g_profileN++;
    }
    for (size_t k = 0; k < g_watches.size() && SegValue(cs) == g_cs; k++) {
        Watch &w = g_watches[k];
        for (Bit32u i = 0; i < w.len; i++) {
            const Bit8u now = wc3_r8(w.off + i);
            if (now == w.was[i]) continue;
            // a 32-bit value's first changed byte: the dword around it logged once per writer
            const Bit32u at = w.off + (i & ~3u);
            int &seen = g_watchSeen[std::make_pair(at, g_prevEip)];
            if (seen < 3 && g_watchLines < 4000) {
                seen++;
                g_watchLines++;
                wclog(1, "wc3 watch: ds:%06x -> %08x by %04x:%06x (t=%.1f)", (unsigned)at, (unsigned)wc3_r32(at),
                      (unsigned)g_prevCs, (unsigned)g_prevEip, PIC_FullIndex() / 1000.0);
            }
            for (Bit32u j = 0; j < w.len; j++) w.was[j] = wc3_r8(w.off + j);
            break;
        }
    }
    g_prevEip = eip;
    g_prevCs = SegValue(cs);
}

bool wc3_script_item(const std::string &item, double t) {
    if (item.compare(0, 9, "!w3watch=") == 0) {
        // !w3watch=<hex offset>:<hex length>[,...] watches the game's memory (segment offsets): every change logged
        // with the instruction that made it; !w3watch=off stops
        g_watches.clear();
        g_watchSeen.clear();
        g_watchLines = 0;
        std::string spec = item.substr(9);
        if (spec != "off") {
            for (size_t p = 0; p < spec.size();) {
                size_t comma = spec.find(',', p);
                std::string one = spec.substr(p, comma == std::string::npos ? std::string::npos : comma - p);
                Watch w;
                w.off = (Bit32u)strtoul(one.c_str(), NULL, 16);
                size_t colon = one.find(':');
                w.len = colon == std::string::npos ? 4 : (Bit32u)strtoul(one.c_str() + colon + 1, NULL, 16);
                if (w.len > 0x1000) w.len = 0x1000;
                for (Bit32u i = 0; i < w.len; i++) w.was.push_back(wc3_r8(w.off + i));
                g_watches.push_back(w);
                if (comma == std::string::npos) break;
                p = comma + 1;
            }
        }
        wclog(1, "key script %.1fs: wc3 watch %s (%u ranges)", t, spec.c_str(), (unsigned)g_watches.size());
        return true;
    }
    if (item.compare(0, 8, "!w3poke=") == 0) {
        // !w3poke=<hex offset>:<hex dword>[,...] writes the game's memory (segment offsets)
        std::string spec = item.substr(8);
        for (size_t p = 0; p < spec.size();) {
            size_t comma = spec.find(';', p);
            std::string one = spec.substr(p, comma == std::string::npos ? std::string::npos : comma - p);
            const Bit32u off = (Bit32u)strtoul(one.c_str(), NULL, 16);
            size_t colon = one.find(':');
            const Bit32u v = colon == std::string::npos ? 0 : (Bit32u)strtoul(one.c_str() + colon + 1, NULL, 16);
            wclog(1, "key script %.1fs: wc3 poke %06x: %08x -> %08x", t, (unsigned)off, (unsigned)wc3_r32(off), (unsigned)v);
            wc3_w32(off, v);
            if (comma == std::string::npos) break;
            p = comma + 1;
        }
        return true;
    }
    if (item.compare(0, 10, "!w3callat=") == 0) {
        // !w3callat=<hex EIP>: research calls (!w3call=) made there (the entry of a function the game runs often)
        g_callPlace = (Bit32u)strtoul(item.c_str() + 10, NULL, 16);
        wc_net_watch32[g_callPlace & 0xFFFF] = true;
        if (g_callPlace < 0x10000) wc_net_watch[g_callPlace] = true;
        wclog(1, "key script %.1fs: wc3 calls at %06x", t, (unsigned)g_callPlace);
        return true;
    }
    if (item.compare(0, 8, "!w3call=") == 0) {
        // !w3call=<hex function>[:<hex argument>...]: the game's function called at the place !w3callat= named
        std::vector<Bit32u> v;
        for (size_t p = 8; p < item.size();) {
            v.push_back((Bit32u)strtoul(item.c_str() + p, NULL, 16));
            size_t colon = item.find(':', p);
            if (colon == std::string::npos) break;
            p = colon + 1;
        }
        if (!v.empty()) {
            wc3_queue_call(v[0], (int)v.size() - 1, v.data() + 1, NULL, [](int, Bit32u eax) {
                wclog(1, "wc3: research call returned %08x", (unsigned)eax);
            }, 0);
        }
        wclog(1, "key script %.1fs: wc3 call %s", t, item.c_str() + 8);
        return true;
    }
    if (item.compare(0, 8, "!w3tail=") == 0) {
        // !w3tail=<units>: our ship put that far behind the wingman's (the other pilot's), facing its way, at its speed
        // (a test aid: the other's shots and flight in view; 240 units a second at 1 kps)
        const Bit32u me = wc3_r32(kPlayerShip);
        if (me && g_wingman) {
            Wc3Ship w;
            read_ship(g_wingman, &w);
            const double back = atof(item.c_str() + 8);
            for (int k = 0; k < 3; k++) w.pos[k] -= (Bit32s)(back * w.mat[3 + k] / 256.0);
            write_ship(me, w);
            wclog(1, "key script %.1fs: wc3 tail: %.0f units behind the wingman", t, back);
        }
        return true;
    }
    if (item.compare(0, 7, "!w3ret=") == 0) {
        g_retAt = (Bit32u)strtoul(item.c_str() + 7, NULL, 16);
        size_t colon = item.find(':');
        g_retLeft = colon == std::string::npos ? 4 : atoi(item.c_str() + colon + 1);
        wc_net_watch32[g_retAt & 0xFFFF] = true;
        if (g_retAt < 0x10000) wc_net_watch[g_retAt] = true;
        wclog(1, "key script %.1fs: wc3 callers of %06x", t, (unsigned)g_retAt);
        return true;
    }
    if (item.compare(0, 8, "!w3prof=") == 0) {
        // !w3prof=<name>:<seconds> counts the program's EIPs for that long, then writes them, most frequent first,
        // to WCNET_DUMP_DIR/<name>.prof
        std::string spec = item.substr(8);
        size_t colon = spec.find(':');
        g_profileName = spec.substr(0, colon);
        g_profileUntil = PIC_FullIndex() + 1000.0 * (colon == std::string::npos ? 2.0 : atof(spec.c_str() + colon + 1));
        g_profile.clear();
        g_profileN = 0;
        g_profiling = true;
        wclog(1, "key script %.1fs: wc3 profile %s", t, spec.c_str());
        return true;
    }
    return false;
}

}  // namespace wc

/*
 *  Privateer 2: The Darkening: finding the program in memory and watching it (wcnet_p2.h, docs/privateer2.md).
 *
 *  DARK.EXE is an LE program (a code object, image 0x10000, and a data object, image 0xA0000) loaded by DOS4GW.EXE
 *  into extended memory, flat (every selector's base 0, paging off): EIP and every pointer the program holds are
 *  linear addresses, and where the two objects land is the extender's choice.  The code is looked for by the first
 *  bytes of its space debug screen (image 0x49744), whose `mov esi, <table>` gives the data object's place.
 */
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wcnet_p2.h"
#include "wcnet_log.h"
#include "wc_net.h"
#include "mem.h"
#include "paging.h"
#include "regs.h"
#include "cpu.h"
#include "pic.h"
#include "dos_inc.h"
#include "vga.h"
#include "keyboard.h"
#include "mouse.h"

namespace wc {

namespace {

// The window: push ebx/ecx/edx/esi/edi/ebp; sub esp, 0x38; mov ebp, eax; mov ecx, 9; mov edi, esp; mov esi, 0xA7570
const Bit8u kKey[] = { 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x83, 0xEC, 0x38, 0x89, 0xC5, 0xB9, 0x09, 0x00, 0x00, 0x00, 0x89, 0xE7, 0xBE };
const Bit32u kKeyImage = 0x49744, kKeyOperand = 0xA7570;
const Bit32u kCodeLo = 0x10000, kCodeHi = 0x10000 + 0x87D71, kDataLo = 0xA0000, kDataHi = 0xA0000 + 0xAC210;

// Image addresses (code).
enum {
    kPlayMovie = 0x52344,       // play a film (eax its name, edx, ebx): opened, played (0x5279C), closed
    kLaunchTest = 0x1224A,      // the rooms' loop, each turn (the lift-off itself is 0x10B76, called by the way out's action at 0x1406E)
    kMovieEsc = 0x52F37,        // in the film's loop: `test al, al` after the Esc key is asked for (nonzero: the film ends)
};

// Image addresses (data) and the space structure's layout (S: one static structure for the flight).
enum {
    kS = 0xEB930,               // the space structure
    kObjects = 0x11E8,          // S + : the objects, 0x95 of 0x3A0 bytes: 0..0x1C the system's fixtures, 0x1D.. the ships
    kObjSize = 0x3A0, kObjCount = 0x95, kFirstShip = 0x1D,
    kPlayerIndex = 0x2785C,     // S + : the player's object
    kOrigin = 0x278A4,          // S + : the origin, x, y, z (dwords, 16 units each): the game re-centres on the player
                                // when it is 1024 from it (0x34B61), every place moved; a place is 16 * origin + pos
    // an object: +0 type (word; 0 none), +4 its registration (text), +0x28 its 3D node (heap), +0x2A the pilot, +0x30 the
    // target's index (word, -1 none), +0x32 life, +0x34 0/1/2 (2: of this place), +0x92 here (byte), +0xF4 the clan,
    // +0x1CA the nav it is at (word), +0x1CC the nav it is bound for
    kObjPilot = 0x2A, kObjKind = 0x34, kObjHull = 0xF6,     // (+0xF6: four words of shields, four of armour)
    kObjNode = 0x28, kObjTarget = 0x30, kObjHere = 0x92, kObjClan = 0xF4, kObjNav = 0x1CA, kObjDest = 0x1CC,
    kTypes = 0xB32C8, kTypeSize = 0x48,     // the types: +0 name, +2 shape, +4 strategy, +6 life ...
    // a 3D node: +0x2C a 3x3 matrix (floats), +0x50 x, y, z (floats), +0x5C its object
    kNodeMatrix = 0x2C, kNodePos = 0x50, kNodeObj = 0x5C,
};
// Image addresses (code), the flight's.
enum {
    kSpawn = 0x379DF,           // make an object: eax S, edx type, ebx pilot (-1: the type's), ecx clan; pushed: z, y, x
                                // (floats), then the object it comes from (-1); the callee pops them; eax its index, -1 none
    kTraffic = 0x35552,         // the nav's traffic made (eax S, edx how: 0 none), its eight calls of the maker returning at:
    kTrafficRet0 = 0x356AB, kTrafficRet1 = 0x357DA, kTrafficRet2 = 0x3594D, kTrafficRet3 = 0x35AB0, kTrafficRet4 = 0x35C1F,
    kTrafficRet5 = 0x35D74, kTrafficRet6 = 0x35EC9, kTrafficRet7 = 0x3603E,
    kSpawn2 = 0x37CC6,          // another maker (eax S, edx, ebx ...)
    kDelete = 0x38273,          // take an object out: eax S, edx its index
    kStrategyNext = 0x3EE0E,    // the strategies' loop (0x3EC40, the objects from 0x94 down, edi; its top 0x3EDEF): an object, not an empty
                                // slot (those were three quarters of the hook's trips), about to be looked at
    kMove = 0x3EDDD,            // ... an object's strategy done for the frame, its movement next (0x42B1E; edi its index):
                                // the strategy's orders are in the object: +0xB0 the throttle wanted (0..1), +0xC0, +0xC4,
                                // +0xC8 the turns wanted
    kKeysStick = 0x4080C,       // the player's controls (script order 0x19, 0x402E1), the mouse's way (control method 0): the
                                // pointer's place is S + 0x148 (right +, 240 the stop) and S + 0x14A (down +, the nose up),
                                // the dead zone taken off, about to be made the turns wanted; S + 0x14C the left button
                                // (the guns), S + 0x14E the right (roll alone); ebp S
    kKeysAfter = 0x408DA,       // ... those made (every method's way joins here)
    kStrategySkip = 0x3EDE6,    // ... its `dec edi`: on to the next
    kFire = 0x3D6A2,            // a gun fired: eax S, edx the ship's index, ebx the bolt's type; pushed: the gun's place z, y, x
                                // (the callee pops): a bolt made in the bolts' table (S + 0x22E08, 200 of 0x1C)
    kBoltHit = 0x3884C,         // the bolts' collisions (0x38717): a bolt (edi) has struck an object (esi, its index
                                // [esp+0x94], the side byte [esp+0xA8]): the bolt ended, the damage taken (0x3E400)
    kBoltHitNext = 0x388D0,     // ... on to the next object
    kDamage = 0x3E400,          // damage taken: eax S, edx the object's index, ebx the damage, ecx the side
    kBumpRetA = 0x392F2, kBumpRetB = 0x3933F,   // (in 0x38717) back from the damage of a bump, each ship's (15 a frame of contact)
    kGod = 0x121D50,            // (data, a byte) 1: the player's ship takes no damage (the options' invulnerability)
    kObjVel = 0xD0,             // an object's velocity, x, y, z (floats)
    kMissileHitRet = 0x39089,   // (in 0x38717) back from the damage of a missile (edi its object) on an object
    kDie = 0x4323B,             // an object's strategy changed: eax S, edx its index, ebx the strategy (0x90: destroyed), ecx 0
    kBounty = 0x37928,          // the player paid: eax S, edx the credits (a type's bounty: the types' dword at +0x10)
    kKills = 0x121F34,          // (data) the player's kills (to 10,000)
    kObjFlags = 0x106,          // an object's word: 0x20 destroyed (its end running: nothing strikes it)
    kBoltDamage = 0xB5908,      // (data) a bolt type's damage: word [(type - 0x39) * 12]
    kMissionStart = 0x4F455,    // a mission begun: eax its number * 4, edx the mission slot, ebx 0 (slot 0, 1: MISSIONM.IFF's,
                                // the board's; else numbers under 72 MISSIONR.IFF's, the rest MISSION0..9.IFF's by forties);
                                // the slots at d:0x12122C, 0x224 each; an object's mission words at +0x1D0 (the slot first)
    kFlight = 0x290C7,          // the flight (eax S): entered at a launch, left at a landing or the flight's end
    kSpaceFrame = 0x2A9AD,      // each frame of the flight (0x2A56C, its loop): the call of the first of the frame's parts
};

bool g_armed = false, g_found = false;
double g_armedUntilMs = 0, g_nextScanMs = 0, g_nextReportMs = 0;
Bit32u g_top = 0;
Bit32u g_codeDelta = 0, g_dataDelta = 0;    // linear - image
bool g_skipMovies = false;

inline bool ram(Bit32u a, Bit32u n) {
    return (a < 0xA0000u && n <= 0xA0000u - a) || (a >= 0x100000u && a < g_top && n <= g_top - a);
}
inline Bit32u r32(Bit32u a) { return ram(a, 4) ? host_readd(MemBase + a) : 0; }
inline Bit16u r16(Bit32u a) { return ram(a, 2) ? host_readw(MemBase + a) : 0; }
inline Bit8u r8(Bit32u a) { return ram(a, 1) ? MemBase[a] : 0; }
inline void w32(Bit32u a, Bit32u v) { if (ram(a, 4)) host_writed(MemBase + a, v); }
inline void w16(Bit32u a, Bit16u v) { if (ram(a, 2)) host_writew(MemBase + a, v); }
inline void w8(Bit32u a, Bit8u v) { if (ram(a, 1)) MemBase[a] = v; }
inline Bit32u C(Bit32u image) { return image + g_codeDelta; }      // a code address, linear
inline Bit32u Dt(Bit32u image) { return image + g_dataDelta; }     // a data address, linear

// An address as the log names it: the image's when it is in one of the objects.
std::string name_of(Bit32u lin) {
    char b[32];
    const Bit32u c = lin - g_codeDelta, d = lin - g_dataDelta;
    if (c >= kCodeLo && c < kCodeHi) snprintf(b, sizeof b, "c:%05x", c);
    else if (d >= kDataLo && d < kDataHi + 0x100000 && lin >= Dt(kDataLo)) snprintf(b, sizeof b, "d:%06x", d);
    else snprintf(b, sizeof b, "%08x", lin);
    return b;
}

// The watched places, and the research aid's (break points: the registers logged, a few times each).
std::map<Bit32u, int> g_breaks;     // linear -> times left
Bit32u g_frames = 0;
double g_lastFrameMs = -1e9;

inline Bit32u S() { return Dt(kS); }
inline Bit32u obj(int i) { return S() + kObjects + (Bit32u)i * kObjSize; }
inline float rf(Bit32u a) { Bit32u v = r32(a); float f; memcpy(&f, &v, 4); return f; }

// A call into the game, made at the frame's place: the registers kept and put back, eax handed to `done`.
struct Call {
    Bit32u fn, eax, edx, ebx, ecx;
    std::vector<Bit32u> pushed;     // in the order pushed
    void (*done)(int tag, Bit32u eax);
    int tag;
};
std::vector<Call> g_calls;
bool g_inCall = false;
Call g_call;
Bit32u g_saved[8];

void queue_call(Bit32u fn, Bit32u eax, Bit32u edx, Bit32u ebx, Bit32u ecx, const std::vector<Bit32u> &pushed, void (*done)(int, Bit32u), int tag) {
    Call c;
    c.fn = fn; c.eax = eax; c.edx = edx; c.ebx = ebx; c.ecx = ecx; c.pushed = pushed; c.done = done; c.tag = tag;
    if (g_calls.size() < 64) g_calls.push_back(c);
}

// At the frame's place: true while a call of ours is under way (the frame's own work waits)
bool run_calls() {
    if (g_inCall) {
        const Bit32u result = reg_eax;
        reg_eax = g_saved[0]; reg_ebx = g_saved[1]; reg_ecx = g_saved[2]; reg_edx = g_saved[3];
        reg_esi = g_saved[4]; reg_edi = g_saved[5]; reg_ebp = g_saved[6];
        if (reg_esp != g_saved[7]) wclog(0, "Privateer 2: a call of ours to c:%05x left the stack at %08x, not %08x", g_call.fn - g_codeDelta, reg_esp, g_saved[7]);
        reg_esp = g_saved[7];
        g_inCall = false;
        if (g_call.done) g_call.done(g_call.tag, result);
    }
    if (g_calls.empty()) return false;
    g_call = g_calls.front();
    g_calls.erase(g_calls.begin());
    g_saved[0] = reg_eax; g_saved[1] = reg_ebx; g_saved[2] = reg_ecx; g_saved[3] = reg_edx;
    g_saved[4] = reg_esi; g_saved[5] = reg_edi; g_saved[6] = reg_ebp; g_saved[7] = reg_esp;
    for (size_t i = 0; i < g_call.pushed.size(); i++) {
        reg_esp -= 4;
        w32(reg_esp, g_call.pushed[i]);
    }
    reg_esp -= 4;
    w32(reg_esp, C(kSpaceFrame));
    reg_eax = g_call.eax; reg_edx = g_call.edx; reg_ebx = g_call.ebx; reg_ecx = g_call.ecx;
    reg_eip = g_call.fn;
    g_inCall = true;
    return true;
}

inline Bit32u fbits(float f) { Bit32u v; memcpy(&v, &f, 4); return v; }
inline void wf(Bit32u a, float f) { w32(a, fbits(f)); }

// The puppets: objects of ours in the game's table (another machine's ships), made by the game's own maker, left out
// of its strategies, put where their machine says every frame.  One is known by its registration, the text the
// game gave it on the machine it is real on, written over the one our maker gave: the same name everywhere.
enum { kMaxPuppets = 64, kPuppetGraceMs = 700 };
struct Puppet {
    std::string reg;            // 12 characters
    int seat;                   // whose it is
    int type, pilot, clan, kind;
    bool traffic;               // made by its machine's traffic (the nav's owner's)
    int slot;                   // its object (-1: none yet)
    bool making;                // its maker called, not back yet
    double wantedAt;            // when it was last asked for
    float pos[3], mat[9];
    int origin[3];
    Bit16u hull[8];
    bool hasHull;
    bool pilot_ship;            // its pilot's own ship (the first it tells)
    bool spent;
    Puppet() : hasHull(false), pilot_ship(false), spent(false), seat(-1), type(0), pilot(-1), clan(0), kind(1), traffic(false), slot(-1), making(false), wantedAt(0) {}
};
std::vector<Puppet> g_puppets;
std::string g_makingReg;        // the puppet whose maker is under way
int g_makingSeat = -1;
Bit32u g_flight = 0;            // the flights so far (a new one: the table is the game's again, our slots forgotten)
bool g_trafficOn = true;        // the game's own traffic at our nav (off: another pilot's game makes it)
std::vector<std::string> g_trafficRegs;     // the ships our game's traffic made (their registrations)
unsigned g_trafficSkipped = 0;

std::vector<P2KillEv> g_killsOut;
// (the copies whose end we ran: their names, not shown again while their machine still tells them)
struct Ended { std::string reg; int seat; double at; };
std::vector<Ended> g_ended;
unsigned g_bumps = 0, g_bumpsOurs = 0;
unsigned g_ends = 0, g_forwarded = 0, g_skippedDamage = 0, g_credits = 0;
std::vector<P2ShotEv> g_shotsOut;
std::vector<P2HitEv> g_hitsOut;
unsigned g_shotsMade = 0, g_hitsTold = 0, g_hitsTaken = 0, g_replicaHits = 0, g_spared = 0;
bool g_friendlyFire = false;    // WCP2FF=1: a pilot's guns hurt the other pilots' ships

std::string reg_of(int slot) {
    std::string r(12, ' ');
    for (int k = 0; k < 12; k++) {
        const char c = (char)r8(obj(slot) + 4 + k);
        r[k] = c >= 0x20 && c < 0x7F ? c : ' ';
    }
    return r;
}

// A type the others are shown: a ship (its type's strategy one of the ships': the fighters', the cargo ships', the
// clans', the military's)
bool g_launchWanted = false;
bool is_ship_type(int type) {
    if (type < 19 || type > 133) return false;
    const int strategy = (Bit16s)r16(Dt(kTypes) + (Bit32u)type * kTypeSize + 4);
    return strategy >= 46 && strategy <= 58;
}
// ... or a missile or torpedo (objects too: flown by their own machine, seen in the others')
bool is_missile_type(int type) {
    if (type < 19 || type > 133) return false;
    const int strategy = (Bit16s)r16(Dt(kTypes) + (Bit32u)type * kTypeSize + 4);
    return strategy >= 76 && strategy <= 80;
}
bool is_shown_type(int type) { return is_ship_type(type) || is_missile_type(type); }
bool ended_lately(const std::string &reg, int seat) {
    for (size_t i = 0; i < g_ended.size(); i++) {
        if (g_ended[i].reg == reg && g_ended[i].seat == seat) return true;
    }
    return false;
}

// A puppet by its name: a pilot's own ships (its wingmen and cargo ships carry their pilots' names: the same hired by
// two pilots are two ships) are that pilot's; a nav's traffic (the game's random registrations) is whoever's makes it now
Puppet *puppet_by_reg(const std::string &reg, int seat, bool traffic) {
    for (size_t i = 0; i < g_puppets.size(); i++) {
        if (g_puppets[i].reg == reg && (seat < 0 || g_puppets[i].seat == seat || (traffic && g_puppets[i].traffic))) return &g_puppets[i];
    }
    return NULL;
}

int puppet_of_slot(int slot) {
    for (size_t i = 0; i < g_puppets.size(); i++) {
        if (g_puppets[i].slot == slot && slot >= 0) return (int)i;
    }
    return -1;
}

bool puppet_stands(const Puppet &p) {
    return p.slot >= kFirstShip && p.slot < kObjCount && r16(obj(p.slot)) == (Bit16u)p.type && reg_of(p.slot) == p.reg;
}

void puppet_made(int, Bit32u eax) {
    Puppet *p = puppet_by_reg(g_makingReg, g_makingSeat, true);
    g_makingReg.clear();
    const int slot = (int)eax;
    if (!p) {
        // (not wanted any more while its maker ran: out again)
        if (slot >= kFirstShip && slot < kObjCount) queue_call(C(kDelete), S(), (Bit32u)slot, 0, 0, std::vector<Bit32u>(), NULL, 0);
        return;
    }
    p->making = false;
    if (slot < kFirstShip || slot >= kObjCount) {
        wclog(1, "Privateer 2: no room for pilot %d's ship '%s' (type %d)", p->seat + 1, p->reg.c_str(), p->type);
        p->wantedAt = -1e9;     // (dropped; asked for again, it is tried again)
        return;
    }
    p->slot = slot;
    for (int k = 0; k < 12; k++) w8(obj(slot) + 4 + k, (Bit8u)p->reg[k]);
    w16(obj(slot) + kObjKind, (Bit16u)p->kind);
    wclog(2, "Privateer 2: pilot %d's ship '%s' made: object %d, type %d", p->seat + 1, p->reg.c_str(), slot, p->type);
}

bool is_traffic_reg(const std::string &reg) {
    return std::find(g_trafficRegs.begin(), g_trafficRegs.end(), reg) != g_trafficRegs.end();
}

void puppets_frame() {
    const double now = PIC_FullIndex();
    const int me = (int)r32(S() + kPlayerIndex);
    for (size_t i = 0; i < g_puppets.size();) {
        Puppet &p = g_puppets[i];
        if (p.slot >= 0 && !puppet_stands(p)) {     // (gone: the game took it out, or a new flight)
            p.slot = -1;
            if (is_missile_type(p.type)) p.spent = true;        // (a missile's copy that struck here: not made again)
        }
        // (a nav's traffic waits longer for its next owner's word; a missile gone is gone at once)
        if (now - p.wantedAt > (p.traffic ? 3 * kPuppetGraceMs : is_missile_type(p.type) ? 250 : kPuppetGraceMs)) {
            if (p.making) {     // (its maker's answer takes it out)
                i++;
                continue;
            }
            if (p.slot >= 0) queue_call(C(kDelete), S(), (Bit32u)p.slot, 0, 0, std::vector<Bit32u>(), NULL, 0);
            wclog(2, "Privateer 2: pilot %d's ship '%s' taken out", p.seat + 1, p.reg.c_str());
            g_puppets.erase(g_puppets.begin() + i);
            continue;
        }
        if (p.slot < 0) {
            // (one maker at a time: its answer is the puppet's whose name is kept)
            if (!p.making && !p.spent && g_makingReg.empty() && me >= kFirstShip) {
                std::vector<Bit32u> pushed;
                for (int k = 2; k >= 0; k--) pushed.push_back(fbits(p.pos[k] + 16.0f * (float)(p.origin[k] - (int)r32(S() + kOrigin + 4 * k))));
                pushed.push_back(0xFFFFFFFFu);
                queue_call(C(kSpawn), S(), (Bit32u)p.type, (Bit32u)p.pilot, (Bit32u)p.clan, pushed, puppet_made, 0);
                p.making = true;
                g_makingReg = p.reg;
                g_makingSeat = p.seat;
            }
            i++;
            continue;
        }
        const Bit32u node = r32(obj(p.slot) + kObjNode);
        if (ram(node, 0x60)) {
            for (int k = 0; k < 9; k++) wf(node + kNodeMatrix + 4 * k, p.mat[k]);
            // (its place by our origin)
            for (int k = 0; k < 3; k++) wf(node + kNodePos + 4 * k, p.pos[k] + 16.0f * (float)(p.origin[k] - (int)r32(S() + kOrigin + 4 * k)));
        }
        // (no bumps with a copy -- the bumps' loop at 0x390B2 takes only objects with this bit: a copy cannot be pushed,
        // and what rams it would stay in it; each ship's own machine has its bumps with its own game's ships)
        w8(obj(p.slot) + 2, (Bit8u)(r8(obj(p.slot) + 2) & ~4));
        // (its clan its own machine's: a convoy engaged there is an enemy here too)
        if ((Bit16s)r16(obj(p.slot) + kObjClan) != p.clan) w16(obj(p.slot) + kObjClan, (Bit16u)p.clan);
        // (its shields and armour its own machine's: what our target display shows)
        if (p.hasHull) for (int k = 0; k < 8; k++) w16(obj(p.slot) + kObjHull + 2 * k, p.hull[k]);
        i++;
    }
    for (size_t i = 0; i < g_ended.size();) {
        if (now - g_ended[i].at > 30000) g_ended.erase(g_ended.begin() + i);
        else i++;
    }
    // our traffic's ships: those still standing; with the traffic another machine's, ours taken out
    for (size_t i = 0; i < g_trafficRegs.size();) {
        int slot = -1;
        for (int k = kFirstShip; k < kObjCount && slot < 0; k++) {
            if (r16(obj(k)) && reg_of(k) == g_trafficRegs[i] && puppet_of_slot(k) < 0) slot = k;
        }
        if (slot >= 0 && !g_trafficOn && slot != me) {
            queue_call(C(kDelete), S(), (Bit32u)slot, 0, 0, std::vector<Bit32u>(), NULL, 0);
            wclog(2, "Privateer 2: our traffic's ship '%s' (object %d) taken out: this nav's traffic is another pilot's", g_trafficRegs[i].c_str(), slot);
            slot = -1;
        }
        if (slot < 0) g_trafficRegs.erase(g_trafficRegs.begin() + i);
        else i++;
    }
}

// (the rig's aim, !p2aim: our ship turned at the nearest object of a type each frame, for a while)
int g_aimType = 0;
double g_aimUntil = 0;
bool g_aimRows = true;
// The break-off (the user, 2026-12-22: "a new mode (default instead of classic) where the ai rams you less.  This will
// have to use tactics like those from privateer 1 or wing commander to ensure the enemies don't crash.  The game felt
// too much like bumper cars when I played").  The game's pilots fly their attack runs straight through their target.
// Here, between a ship's strategy and its movement: a ship with another ship close ahead and near its line, closing,
// breaks off as Wing Commander's pilots do -- its turn orders replaced by a hard turn away from the other (yaw and
// pitch, each away from the side the other is on) for kBreakTurnMs, then straight on at its own throttle until
// kBreakMs is up, when its strategy has it again (and comes round for another pass).  WCP2RAM=classic: the game's own.
enum { kBreakTurnMs = 450, kBreakMs = 1100 };
const float kBreakAhead = 1.1f;         // the other within this many seconds ahead at the closing speed ...
const float kBreakNear = 230.0f;        // ... or this near, whatever the speed
const float kBreakWide = 100.0f;        // ... and this near the ship's line
bool g_breakOff = true;
bool g_ownClassic = false;      // (the page's own choice)
struct Break { double until, turnUntil; float yaw, pitch; float lastDist; int lastWith; };
Break g_break[kObjCount];
unsigned g_breakOffs = 0;
// (measured for the rigs: our ship's nearest real ship each frame)
unsigned g_nearFrames40 = 0, g_nearFrames80 = 0;
float g_nearest = 1e9f;

int g_steerType = 0;            // (the rig's !p2steer: the real ships of that type given these turns for a while)
float g_steer[3];
double g_steerUntil = 0;
int g_weakType = 0;             // (the rig's !p2weak: the real ships of that type kept at one point of shields and armour)
int g_huntType = 0;             // (the rig's !p2hunt: the real ships of that type kept after our ship)
int g_zapClan = 0, g_zapBolts = 12;         // (the rig's !p2zap)
double g_zapAt = 0, g_zapMs = 700;
unsigned g_zaps = 0;
bool g_zapPlaced[0x42];
// A bolt of ours just made by the game (at our ship, flying as it points): put 10 from the target (a miss gone in a few frames), flying at it
void zap_bolt(int tag, Bit32u) {
    const int target = tag / 16, k = tag % 16, me = (int)r32(S() + kPlayerIndex);
    const Bit32u tn = r32(obj(target) + kObjNode);
    if (!r16(obj(target)) || !ram(tn, 0x60)) return;
    for (int i = 0; i < 0x42; i++) {
        const Bit32u b = S() + 0x22E08 + 0x1C * i, n = r32(b + 4);
        if (!r16(b) || (Bit16s)r16(b + 8) != me || g_zapPlaced[i] || !ram(n, 0x60)) continue;
        g_zapPlaced[i] = true;
        if (r16(b + 0xA) > 8) w16(b + 0xA, 8);
        // (the side it comes from: twelve ways round)
        const float a = k * 0.5236f, u[3] = { cosf(a) * 0.8f, 0.6f * ((k & 1) ? 1.f : -1.f), sinf(a) * 0.8f };
        float speed = 0;
        for (int c = 0; c < 3; c++) speed += rf(b + 0x10 + 4 * c) * rf(b + 0x10 + 4 * c);
        speed = sqrtf(speed);
        // (an upright frame about u: the bolt flies along minus its third row)
        float r[3] = { u[2], 0, -u[0] }, len = sqrtf(r[0] * r[0] + r[2] * r[2]);
        for (int c = 0; c < 3; c++) r[c] /= len;
        const float up[3] = { u[1] * r[2] - u[2] * r[1], u[2] * r[0] - u[0] * r[2], u[0] * r[1] - u[1] * r[0] };
        for (int c = 0; c < 3; c++) {
            wf(n + kNodePos + 4 * c, rf(tn + kNodePos + 4 * c) + u[c] * 10);
            wf(b + 0x10 + 4 * c, -u[c] * speed);
            wf(n + kNodeMatrix + 4 * c, r[c]);
            wf(n + kNodeMatrix + 12 + 4 * c, up[c]);
            wf(n + kNodeMatrix + 24 + 4 * c, u[c]);
        }
        return;
    }
}
int g_holdType = 0;             // (the rig's !p2hold)
float g_holdDist = 14, g_holdRate = 40, g_holdTilt = 25, g_holdUp = 0;
bool g_followGo = false;
int g_follow = 0;               // (the rig's !p2follow: 1 after another pilot, else to our mission's nav; 2 our mission's only)
bool g_stop = false;            // (the rig's !p2stop: our ship's throttle held shut)
void aim_frame() {
    if (g_follow) {
        // (the rig's !p2follow: 1 bound for the nav another pilot flies at; 2 for our mission's nav; 3 for our mission's
        // once another pilot is at our nav)
        const Bit32u o = obj((int)r32(S() + kPlayerIndex));
        const int ours = (Bit16s)r16(o + kObjNav), other = p2_session_follow_nav();
        int nav = -1;
        if (g_follow == 1) {
            nav = other;
        } else if (g_follow == 2 || other == ours || g_followGo) {
            g_followGo = true;
            // (the mission's hostile ships' nav first: an escorted ship waits where the mission began)
            for (int pass = 0; pass < 2 && nav < 0; pass++) {
                for (int i = kFirstShip; i < kObjCount && nav < 0; i++) {
                    const Bit32u m = obj(i);
                    if (!r16(m) || (Bit16s)r16(m + 0x1D0) == -1 || (Bit16s)r16(m + kObjNav) == ours || r8(m + kObjHere)) continue;
                    if (pass == 0 && (Bit16s)r16(m + kObjClan) < 4) continue;
                    nav = (Bit16s)r16(m + kObjNav);
                }
            }
        }
        if (nav >= 0 && nav != ours && (Bit16s)r16(o + kObjDest) != nav) {
            w16(o + kObjDest, (Bit16u)nav);
            wclog(1, "Privateer 2: the rig is bound for nav %d", nav);
        }
    }
    for (int i = 0; i < 0x42; i++) {
        if (!r16(S() + 0x22E08 + 0x1C * i)) g_zapPlaced[i] = false;
    }
    if (g_zapClan && PIC_FullIndex() >= g_zapAt && g_calls.size() < 4) {
        // (the rig's !p2zap: the nearest hostile ship here shot: a dozen bolts of our ship's, of the strongest gun,
        // made by the game's own maker and put beside the ship, flying at it -- the game's own collisions and damage
        // do the rest, in our game or, a copy struck, in its own machine's, as with any bolt of ours)
        g_zapAt = PIC_FullIndex() + g_zapMs;
        const int me = (int)r32(S() + kPlayerIndex);
        const Bit32u mn = r32(obj(me) + kObjNode);
        int best = -1;
        float bestD = 1e30f;
        for (int i = kFirstShip; i < kObjCount; i++) {
            const Bit32u o = obj(i), n = r32(o + kObjNode);
            const int type = r16(o);
            const bool copy = puppet_of_slot(i) >= 0;
            if (i == me || !type || !is_ship_type(type) || !ram(n, 0x60) || (!copy && !r8(o + kObjHere))) continue;
            if ((Bit16s)r16(o + kObjClan) < g_zapClan || (r16(o + kObjFlags) & 0x20)) continue;
            const int pu = puppet_of_slot(i);
            if (pu >= 0 && (g_puppets[pu].pilot_ship || g_puppets[pu].spent)) continue;
            float d = 0;
            for (int k = 0; k < 3; k++) { const float v = rf(n + kNodePos + 4 * k) - rf(mn + kNodePos + 4 * k); d += v * v; }
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best >= 0) {
            int gun = 0, most = 0;
            for (int k = 0; k < 9; k++) {
                const int dmg = (Bit16s)r16(Dt(kBoltDamage) + 12 * k);
                if (dmg > most) { most = dmg; gun = k; }
            }
            std::vector<Bit32u> pushed(3, fbits(0));
            for (int k = 0; k < g_zapBolts; k++) queue_call(C(kFire), S(), (Bit32u)me, (Bit32u)(0x39 + gun), 0, pushed, zap_bolt, best * 16 + k);
            g_zaps++;
        }
    }
    if (g_holdType) {
        // (the rig's !p2hold=<type>:<distance>[:<degrees a second>[:<tilt>]]: the real ships of that type held that far
        // ahead of ours and turned about, to be looked at from every side; their throttle full, for the flames)
        const int me = (int)r32(S() + kPlayerIndex);
        const Bit32u mn = r32(obj(me) + kObjNode);
        const float ang = (float)(PIC_FullIndex() / 1000.0 * g_holdRate * 3.14159265 / 180.0), tilt = g_holdTilt * 3.14159265f / 180.f;
        const float cy = cosf(ang), sy = sinf(ang), cx = cosf(tilt), sx = sinf(tilt);
        // (turned about our up, then tipped toward us: rows right, up, back in our frame)
        const float local[9] = { cy, 0, -sy,  sy * sx, cx, cy * sx,  sy * cx, -sx, cy * cx };
        float ours[9];
        for (int k = 0; k < 9; k++) ours[k] = rf(mn + kNodeMatrix + 4 * k);
        for (int i = kFirstShip; i < kObjCount; i++) {
            const Bit32u o = obj(i), n = r32(o + kObjNode);
            if (i == me || r16(o) != g_holdType || puppet_of_slot(i) >= 0 || !ram(n, 0x60)) continue;
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
                float v = 0;
                for (int k = 0; k < 3; k++) v += local[3 * r + k] * ours[3 * k + c];
                wf(n + kNodeMatrix + 4 * (3 * r + c), v);
            }
            for (int c = 0; c < 3; c++) wf(n + kNodePos + 4 * c, rf(mn + kNodePos + 4 * c) - ours[6 + c] * g_holdDist + ours[3 + c] * g_holdUp);
            wf(o + 0xB0, 1.0f);
        }
    }
    if (g_stop) {
        const Bit32u o = obj((int)r32(S() + kPlayerIndex));
        wf(o + 0xB0, 0);
        wf(o + 0xCC, 0);
    }
    if (g_huntType) {
        const int me = (int)r32(S() + kPlayerIndex);
        for (int i = kFirstShip; i < kObjCount; i++) {
            if (i != me && r16(obj(i)) == g_huntType && puppet_of_slot(i) < 0) w16(obj(i) + kObjTarget, (Bit16u)me);
        }
    }
    if (g_weakType) {
        for (int i = kFirstShip; i < kObjCount; i++) {
            if (r16(obj(i)) == g_weakType && puppet_of_slot(i) < 0) for (int k = 0; k < 8; k++) w16(obj(i) + kObjHull + 2 * k, 1);
        }
    }
    if (!g_aimType || PIC_FullIndex() > g_aimUntil) return;
    const int me = (int)r32(S() + kPlayerIndex);
    const Bit32u mine = r32(obj(me) + kObjNode);
    int best = -1;
    float bestD = 1e30f, dir[3] = { 0, 0, -1 };
    for (int i = kFirstShip; i < kObjCount; i++) {
        if (i == me || r16(obj(i)) != g_aimType) continue;
        const Bit32u node = r32(obj(i) + kObjNode);
        float d[3], len = 0;
        for (int k = 0; k < 3; k++) d[k] = rf(node + kNodePos + 4 * k) - rf(mine + kNodePos + 4 * k), len += d[k] * d[k];
        if (len < bestD && len > 1) {
            bestD = len;
            best = i;
            for (int k = 0; k < 3; k++) dir[k] = d[k] / sqrtf(len);
        }
    }
    if (best < 0) return;
    // the ship's axes: back (it flies along -z), right, up
    float z[3] = { -dir[0], -dir[1], -dir[2] }, up[3] = { 0, 1, 0 }, x[3], y[3];
    if (fabsf(z[1]) > 0.95f) up[0] = 1, up[1] = 0;
    x[0] = up[1] * z[2] - up[2] * z[1]; x[1] = up[2] * z[0] - up[0] * z[2]; x[2] = up[0] * z[1] - up[1] * z[0];
    const float xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (int k = 0; k < 3; k++) x[k] /= xl;
    y[0] = z[1] * x[2] - z[2] * x[1]; y[1] = z[2] * x[0] - z[0] * x[2]; y[2] = z[0] * x[1] - z[1] * x[0];
    const float *axes[3] = { x, y, z };
    for (int a = 0; a < 3; a++) {
        for (int k = 0; k < 3; k++) wf(mine + kNodeMatrix + 4 * (g_aimRows ? a * 3 + k : k * 3 + a), axes[a][k]);
    }
}

FILE *g_brainFile = NULL;      // (the rigs' recorder of a fight: brain_frame)
void brain_event(const char *what, int slot) {
    if (g_brainFile) fprintf(g_brainFile, "%s,%.2f,%d\n", what, PIC_FullIndex() / 1000., slot);
}
bool break_off(int i, float near = kBreakNear, float ahead = kBreakAhead) {
    const Bit32u o = obj(i);
    const int type = r16(o), me = (int)r32(S() + kPlayerIndex);
    if (i == me || !is_ship_type(type) || puppet_of_slot(i) >= 0 || (r16(o + kObjFlags) & 0x20) || (Bit16s)r16(o + 0x48) == 0x90) return false;
    const Bit32u node = r32(o + kObjNode);
    if (!ram(node, 0x60)) return false;
    const double now = PIC_FullIndex();
    Break &b = g_break[i];
    if (now < b.until) {
        // (breaking off: the turn, then straight on)
        const bool turning = now < b.turnUntil;
        wf(o + 0xC0, turning ? b.pitch : 0);
        wf(o + 0xC4, 0);
        wf(o + 0xC8, turning ? b.yaw : 0);
        return true;
    }
    float pos[3], x[3], y[3], f[3];
    for (int k = 0; k < 3; k++) {
        pos[k] = rf(node + kNodePos + 4 * k);
        x[k] = rf(node + kNodeMatrix + 4 * k);
        y[k] = rf(node + kNodeMatrix + 12 + 4 * k);
        f[k] = -rf(node + kNodeMatrix + 24 + 4 * k);
    }
    // the nearest ship ahead (our own, the other pilots', any other)
    int with = -1;
    float best = 1e9f, bx = 0, by = 0;
    for (int k = kFirstShip; k < kObjCount; k++) {
        if (k == i) continue;
        const Bit32u ok = obj(k);
        const int tk = r16(ok);
        if (!tk || (k != me && !is_ship_type(tk))) continue;
        const Bit32u nk = r32(ok + kObjNode);
        if (!ram(nk, 0x60)) continue;
        float r[3], d2 = 0, ahead = 0, rx = 0, ry = 0;
        for (int a = 0; a < 3; a++) {
            r[a] = rf(nk + kNodePos + 4 * a) - pos[a];
            d2 += r[a] * r[a];
            ahead += r[a] * f[a];
            rx += r[a] * x[a];
            ry += r[a] * y[a];
        }
        const float d = sqrtf(d2);
        if (ahead <= 0 || d >= best) continue;
        if (rx * rx + ry * ry > kBreakWide * kBreakWide) continue;
        best = d;
        with = k;
        bx = rx;
        by = ry;
    }
    if (with < 0) {
        b.lastWith = -1;
        return false;
    }
    // (how fast it closes: by the last frame's distance to the same ship, 1/40 s ago or so)
    float closing = 0;
    if (b.lastWith == with && b.lastDist > best) closing = (b.lastDist - best) * 40.0f;
    b.lastWith = with;
    b.lastDist = best;
    if (best > near && best > closing * ahead) return false;
    if (closing <= 0 && best > near * 0.5f) return false;
    b.until = now + kBreakMs;
    brain_event("B", i);
    b.turnUntil = now + kBreakTurnMs;
    b.yaw = bx >= 0 ? 1.0f : -1.0f;         // (the other to the right: left; +0xC8 positive turns left)
    b.pitch = by >= 0 ? -1.0f : 1.0f;       // (the other above: down; +0xC0 positive pitches up)
    g_breakOffs++;
    wf(o + 0xC0, b.pitch);
    wf(o + 0xC4, 0);
    wf(o + 0xC8, b.yaw);
    return true;
}

// The pilots' brains (the user, 2026-12-23: "in the original priv 2 the enemies weren't fun to dogfight.  But wc1 and
// privateer 1 were both excellent fun.  Can we see if we can make the brains mod like wc1 or priv 1.  We also don't
// want to make them too easy.  The flinch to avoid collision might do that", "So we may need to make up in other
// maneuvers").  The game's pilots run scripts (SPACE.IFF's FORM MAN_: +0x48 the script, +0x4A its instruction;
// docs/privateer2.md, 5a): a fighter with a target flies script 96 or 154 -- straight at it, firing by dice with no
// look at its aim, through it, then a canned break, weave or dive that looks at nothing.  With the brain a fighter
// that has a target is kept in its script's firing pass (the game steers and its dice fire) and between the
// script and the movement the layer has its say, as Wing Commander's pilots did:
//   - it fires only with its nose on the target (the game's own "guns held" bit, +0x106 bit 2);
//   - it breaks off a collision later, by its skill, and then turns tight back or extends and returns;
//   - with the target's nose on it and its own not on the target -- or struck so -- it SOMETIMES jinks: hard
//     turns, a new way every half second or so, at times a kick-stop that lets the pursuer pass;
//   - behind its target it matches the target's speed and stays there;
//   - badly hurt it runs: a minute at most (or 1,800 away), then back to the fight, and not again for five.
// Skill (0.2..1) grows with the player's own standing (d:0x121F38, 0..15, as the game's dice do) and differs a
// little by ship.  WCP2RAM=classic: none of it.
enum { kBrainPass, kBrainExtend, kBrainTurn, kBrainEvade, kBrainFlee };
struct Brain {
    int state;
    double until, since, segUntil, threatSince, clearSince, fleeUntil, noFleeUntil, noEvadeUntil;
    int kind;
    float pitch, yaw, roll, throttle, full, skill;
    int bestArmour, lastHull, depth96, depth154;
    bool held, was;
    char reg[13];
};
Brain g_brain[kObjCount];
unsigned g_brainRand = 12345;
float brain_rand() { g_brainRand = g_brainRand * 1664525u + 1013904223u; return (float)((g_brainRand >> 8) & 0xFFFF) / 65536.f; }
unsigned g_brainStates[5] = { 0, 0, 0, 0, 0 };
void brain_hold(Bit32u o, Brain &b, bool hold) {
    // (the guns held: ours to give back only if ours)
    if (hold && !b.held && !(r16(o + kObjFlags) & 4)) { w16(o + kObjFlags, (Bit16u)(r16(o + kObjFlags) | 4)); b.held = true; }
    else if (!hold && b.held) { w16(o + kObjFlags, (Bit16u)(r16(o + kObjFlags) & ~4)); b.held = false; }
}
void brain_steer(Bit32u o, const float *rel, const float *x, const float *y, const float *f, bool away) {
    // (as the game steers: the way to go in the ship's own frame, yaw against its right, pitch with its up, gain 4)
    float rx = 0, ry = 0, rz = 0, len = 0;
    for (int k = 0; k < 3; k++) { const float d = away ? -rel[k] : rel[k]; rx += d * x[k]; ry += d * y[k]; rz += d * f[k]; len += d * d; }
    len = sqrtf(len);
    if (len < 1) return;
    float yaw = -4.f * rx / len, pitch = 4.f * ry / len;
    if (rz < 0 && fabsf(rx) < 0.2f * len && fabsf(ry) < 0.2f * len) yaw = 1;      // (dead astern: round to the left)
    wf(o + 0xC0, std::max(-1.f, std::min(1.f, pitch)));
    wf(o + 0xC4, 0);
    wf(o + 0xC8, std::max(-1.f, std::min(1.f, yaw)));
}
// (!p2bot=<seconds>:<type>:<skill>: skill 1 the careful pilot below, 0.5 a middling one -- its lead short and
// 0.2 s stale, its hand slower, its mark wider; the user: "I want to make sure it's still killable by a mediocre
// pilot")
// The rigs' test pilot (the user, 2026-12-23: "Can you write a smart bot that acts as players and tries to fight
// the new and the old ais and see how wel It does", "will the smart test pilot be able to judge the relative
// strengths of ships?").  !p2bot=<seconds>[:<type>]: for that long our own ship is flown as a careful player would
// -- turned by its own turn orders at its own rates (not set on its target as !p2aim does), at the point its
// bolts will meet the nearest enemy (the game's own lead: the distance over the bolt's 8 a frame, by the two ships'
// speeds), the guns' key held only with the nose within 4.5 degrees of that point inside 450, the throttle full to
// close and eased near --, against two pirates of the type (108 the Ecantona) kept after it, two more as both die.
// At the end a line: its kills, what its guns took off the pirates, what was taken off it (the damage's calls on
// our ship and their sum: flown with !p2god=1 the fight goes its length), the share of the time each side had its
// nose on the other.
struct Bot {
    bool on, firing;
    double until, start, nextWave;
    int type, kills, calls, taken, damage, frames, aimed, threat, target, live, count;
    float prev[3], mine[3], full, skill, lead[3], boltSpeed;
    bool burning;
    double firstKill, leadAt;
    int hull[kObjCount];
    bool alive[kObjCount];
};
Bot g_bot;
void bot_key(bool down) {
    if (g_bot.firing == down) return;
    g_bot.firing = down;
    // (the left mouse button: in these rigs the space bar's key does not fire the guns -- seen with !p2bolts: no bolt
    // of our ship's with it held, and so none in the test pilot's first fights)
    if (down) Mouse_ButtonPressed(0); else Mouse_ButtonReleased(0);
}
bool bot_enemy(int i) {
    const Bit32u o = obj(i);
    return (Bit16s)r16(o) == g_bot.type && (Bit16s)r16(o + kObjClan) == 8 && puppet_of_slot(i) < 0 && !(r16(o + kObjFlags) & 0x20)
           && (Bit16s)r16(o + 0x48) != 0x90 && ram(r32(o + kObjNode), 0x60);
}
void bot_frame() {
    Bot &b = g_bot;
    if (!b.on) return;
    const double now = PIC_FullIndex();
    const int me = (int)r32(S() + kPlayerIndex);
    b.live = 0;
    for (int i = kFirstShip + 1; i < kObjCount; i++) {
        const bool live = i != me && bot_enemy(i);
        if (live) {
            int hull = 0;
            for (int k = 0; k < 8; k++) hull += (Bit16s)r16(obj(i) + kObjHull + 2 * k);
            if (b.alive[i] && hull < b.hull[i]) b.taken += b.hull[i] - hull;
            b.hull[i] = hull;
            b.live++;
        } else if (b.alive[i]) { b.kills++; if (!b.firstKill) b.firstKill = now; }
        b.alive[i] = live;
    }
    if (now >= b.until) {
        bot_key(false);
        if (b.burning) { b.burning = false; KEYBOARD_AddKey(KBD_tab, false); }
        b.on = false;
        g_huntType = 0;
        const double secs = (now - b.start) / 1000.;
        wclog(1, "P2 bot (skill %.1f, its bolts %.1f a frame): %.0f s against %d at a time of type %d (%s pilots): kills %d (%.2f a minute), the first at %.0f s; taken off the pirates %d; on our ship %d damage in %d calls; "
                 "our nose on a pirate's lead %.0f%% of the frames, a pirate's nose on us %.0f%%",
              b.skill, b.boltSpeed, secs, b.count, b.type, g_breakOff ? "the new" : "the game's own", b.kills, b.kills * 60. / secs, b.firstKill ? (b.firstKill - b.start) / 1000. : -1., b.taken, b.damage, b.calls,
              100. * b.aimed / std::max(1, b.frames), 100. * b.threat / std::max(1, b.frames));
        return;
    }
    if (!b.live && now > b.nextWave && g_calls.size() < 40) {
        // (two more, ahead and to each side)
        const Bit32u node = r32(obj(me) + kObjNode);
        static const float where[2][3] = { { -200, 40, 600 }, { 250, -30, 700 } };
        for (int n = 0; n < b.count && ram(node, 0x60); n++) {
            std::vector<Bit32u> pushed;
            for (int k = 2; k >= 0; k--) {
                pushed.push_back(fbits(rf(node + kNodePos + 4 * k) + where[n][0] * rf(node + kNodeMatrix + 4 * k)
                                       + where[n][1] * rf(node + kNodeMatrix + 12 + 4 * k) - where[n][2] * rf(node + kNodeMatrix + 24 + 4 * k)));
            }
            pushed.push_back(0xFFFFFFFFu);
            queue_call(C(kSpawn), S(), (Bit32u)b.type, 0xFFFFFFFFu, 8, pushed, NULL, 0);
        }
        b.nextWave = now + 4000;
        g_huntType = b.type;
    }
}
void bot_move() {
    Bot &b = g_bot;
    const int me = (int)r32(S() + kPlayerIndex);
    const Bit32u o = obj(me), node = r32(o + kObjNode);
    if (!ram(node, 0x60)) return;
    float pos[3], x[3], y[3], f[3];
    for (int k = 0; k < 3; k++) {
        pos[k] = rf(node + kNodePos + 4 * k);
        x[k] = rf(node + kNodeMatrix + 4 * k);
        y[k] = rf(node + kNodeMatrix + 12 + 4 * k);
        f[k] = -rf(node + kNodeMatrix + 24 + 4 * k);
    }
    b.full = std::max(b.full, rf(o + 0xB0));
    b.frames++;
    // (its own bolts' speed: a bolt's own velocity, +0x10 of its record, places a frame -- the lead was by the game's
    // 8 a frame for the first gun's)
    for (int n = 0; n < 200; n++) {
        const Bit32u bo = S() + 0x22E08 + 0x1C * (Bit32u)n;
        if (!r16(bo) || (Bit16s)r16(bo + 8) != me) continue;
        float v2 = 0;
        for (int k = 0; k < 3; k++) v2 += rf(bo + 0x10 + 4 * k) * rf(bo + 0x10 + 4 * k);
        const float sp = sqrtf(v2);
        if (sp > 2 && sp < 200) b.boltSpeed = b.boltSpeed > 0 ? b.boltSpeed * 0.9f + sp * 0.1f : sp;
        break;
    }
    // the nearest pirate; whether any has its nose on us
    int t = -1;
    float best = 1e9f;
    bool threat = false, kept = false;
    for (int i = kFirstShip + 1; i < kObjCount; i++) {
        if (i == me || !bot_enemy(i)) continue;
        const Bit32u n = r32(obj(i) + kObjNode);
        float d2 = 0, toUs = 0;
        for (int k = 0; k < 3; k++) { const float d = rf(n + kNodePos + 4 * k) - pos[k]; d2 += d * d; toUs += d * rf(n + kNodeMatrix + 24 + 4 * k); }
        const float d = sqrtf(d2);
        // (the one it has, kept while it lives, as a player keeps a target -- the nearest each frame let both
        // pirates' shields come back: no kill in five minutes --; else the nearest)
        if (i == b.target) best = d, t = i, kept = true;
        else if (!kept && d < best) best = d, t = i;
        if (d < 520 && d > 1 && toUs / d > 0.985f) threat = true;
    }
    if (threat) b.threat++;
    if (t < 0) { bot_key(false); wf(o + 0xC0, 0); wf(o + 0xC4, 0); wf(o + 0xC8, 0); return; }
    const Bit32u tn = r32(obj(t) + kObjNode);
    float tp[3], rel[3], aim[3];
    const bool same = t == b.target;
    for (int k = 0; k < 3; k++) {
        tp[k] = rf(tn + kNodePos + 4 * k);
        rel[k] = tp[k] - pos[k];
        // (the lead: the two ships' speeds a frame, over the frames a bolt takes -- the distance over 8)
        // (a bolt flies at its gun's own speed along the nose -- 8.00 a frame, read off the bolts' records: it takes
        // nothing of its ship's speed --, so the lead is by the target's own speed, not the two ships' difference
        // as the first cut had it)
        float v = same ? tp[k] - b.prev[k] : 0;
        if (fabsf(v) > 40) v = 0;       // (the origin moved)
        // (a lesser pilot leads short, and by what it saw a moment ago)
        if (same && PIC_FullIndex() < b.leadAt) v = b.lead[k]; else b.lead[k] = v;
        aim[k] = rel[k] + v * b.skill * best / (b.boltSpeed > 0 ? b.boltSpeed : 8.f);
        b.prev[k] = tp[k];
        b.mine[k] = pos[k];
    }
    if (PIC_FullIndex() >= b.leadAt) b.leadAt = PIC_FullIndex() + (1.f - b.skill) * 400.;
    b.target = t;
    // (the user: "Can you teach the bot to lock a target and improve it a bit": the game's own target is the one
    // it fights -- the target's box, the guns' and missiles' lock, the cockpit's screen --)
    if ((Bit16s)r16(o + kObjTarget) != t) w16(o + kObjTarget, (Bit16u)t);
    float ax = 0, ay = 0, az = 0, al = 0;
    for (int k = 0; k < 3; k++) { ax += aim[k] * x[k]; ay += aim[k] * y[k]; az += aim[k] * f[k]; al += aim[k] * aim[k]; }
    al = std::max(1.f, sqrtf(al));
    // (a lesser pilot's hand is slower on the stick)
    const float gain = 4.f * (0.4f + 0.6f * b.skill);
    float yaw = -gain * ax / al, pitch = gain * ay / al;
    if (az < 0 && fabsf(ax) < 0.2f * al && fabsf(ay) < 0.2f * al) yaw = 1;
    wf(o + 0xC0, std::max(-1.f, std::min(1.f, pitch)));
    wf(o + 0xC4, 0);
    wf(o + 0xC8, std::max(-1.f, std::min(1.f, yaw)));
    const float off = acosf(std::max(-1.f, std::min(1.f, az / al))) * 57.29578f;
    // (the throttle: full to close, eased near and in a hard turn)
    // (behind its target -- the target's nose well away from us -- it matches the target's speed and stays there;
    // far off and pointed at it, the afterburner's key)
    float tAhead = 0;
    for (int k = 0; k < 3; k++) tAhead += rel[k] * rf(tn + kNodeMatrix + 24 + 4 * k);      // (> 0: we are behind it)
    const bool behind = tAhead > 0.3f * best;
    if (b.full > 0) {
        float want = b.full * (best > 300 && off < 60 ? 1.f : best < 120 ? 0.45f : 0.7f);
        if (behind && best < 350 && off < 40) want = std::max(0.25f * b.full, std::min(b.full, rf(obj(t) + 0xCC) + (best - 140.f) * 0.004f * b.full));
        wf(o + 0xB0, want);
    }
    const bool burn = best > 700 && off < 20;
    if (burn != b.burning) { b.burning = burn; KEYBOARD_AddKey(KBD_tab, burn); }
    // (its mark: the target's own breadth at that distance -- some 12 units a side -- and a lesser pilot's wider)
    const float mark = std::max(2.5f, atanf(12.f / std::max(40.f, best)) * 57.29578f) + 6.f * (1.f - b.skill);
    const bool aimed = off < mark && best < 500;
    if (aimed) b.aimed++;
    bot_key(aimed);
}
// (the guns' dice: the game fires on one frame in 23 - 2 x L0, L0 the first word of the standing's row at
// d:0xA7C34 -- 2 for a beginner, 10 from the sixth standing on.  A pilot that fires only with its nose on the target
// fires far less often than one that fires all the time: its dice are three steps better, 10 at most.)
Bit32s g_brainDice[16];
bool g_brainDiced[16];
void brain_dice() {
    const int level = std::max(0, std::min(15, (int)r32(Dt(0x121F38))));
    const Bit32u at = Dt(0xA7C34) + 20 * (Bit32u)level;
    if (g_breakOff && !g_brainDiced[level]) {
        g_brainDice[level] = (Bit32s)r32(at);
        if (g_brainDice[level] < 0 || g_brainDice[level] > 10) return;      // (not the table we read)
        g_brainDiced[level] = true;
        w32(at, (Bit32u)std::min(10, g_brainDice[level] + 3));
    } else if (!g_breakOff) {
        for (int l = 0; l < 16; l++) if (g_brainDiced[l]) { w32(Dt(0xA7C34) + 20 * (Bit32u)l, (Bit32u)g_brainDice[l]); g_brainDiced[l] = false; }
    }
}
void brain_move(int i) {
    const Bit32u o = obj(i);
    const int type = (Bit16s)r16(o), me = (int)r32(S() + kPlayerIndex);
    Brain &b = g_brain[i];
    const int script = (Bit16s)r16(o + 0x48), t = (Bit16s)r16(o + kObjTarget);
    const bool fighter = i != me && is_ship_type(type) && puppet_of_slot(i) < 0 && !(r16(o + kObjFlags) & 0x20) && script != 0x90;
    const bool attack = script == 96 || script == 154 || script == 106 || (script >= 156 && script <= 158) || (script >= 162 && script <= 166);
    const Bit32u node = r32(o + kObjNode), tn = fighter && t >= kFirstShip && t < kObjCount && r16(obj(t)) ? r32(obj(t) + kObjNode) : 0;
    if (!fighter || !attack || !ram(node, 0x60) || !ram(tn, 0x60) || memcmp(b.reg, MemBase + o + 4, 12)) {
        // (not ours to fly: its guns given back; a new ship in the slot starts anew)
        if (fighter) brain_hold(o, b, false);
        const bool held = b.held;
        if (!fighter || memcmp(b.reg, MemBase + o + 4, 12)) {
            memset(&b, 0, sizeof b);
            if (fighter && ram(o + 4, 12)) memcpy(b.reg, MemBase + o + 4, 12);
            b.held = fighter && held;
            brain_hold(o, b, false);
        }
        if (!fighter || !attack || !ram(node, 0x60) || !ram(tn, 0x60)) { break_off(i); return; }
    }
    const double now = PIC_FullIndex();
    if (!b.was) {
        b.was = true;
        const float level = (float)std::max(0, std::min(15, (int)r32(Dt(0x121F38)))) / 15.f;
        b.skill = 0.2f + 0.6f * level + 0.2f * brain_rand();
        b.state = kBrainPass;
    }
    // where the target is, and how the two stand
    float pos[3], x[3], y[3], f[3], rel[3], tf[3], d2 = 0, ahead = 0, tAhead = 0;
    for (int k = 0; k < 3; k++) {
        pos[k] = rf(node + kNodePos + 4 * k);
        x[k] = rf(node + kNodeMatrix + 4 * k);
        y[k] = rf(node + kNodeMatrix + 12 + 4 * k);
        f[k] = -rf(node + kNodeMatrix + 24 + 4 * k);
        tf[k] = -rf(tn + kNodeMatrix + 24 + 4 * k);
        rel[k] = rf(tn + kNodePos + 4 * k) - pos[k];
        d2 += rel[k] * rel[k];
        ahead += rel[k] * f[k];
        tAhead -= rel[k] * tf[k];
    }
    const float dist = std::max(1.f, sqrtf(d2));
    const float off = acosf(std::max(-1.f, std::min(1.f, ahead / dist))) * 57.29578f;      // our nose off the target
    const float aspect = acosf(std::max(-1.f, std::min(1.f, tAhead / dist))) * 57.29578f;  // the target's nose off us
    const float s = b.skill;
    b.full = std::max(b.full, rf(o + 0xB0));
    // (the script kept in its firing pass: the canned break, weave and dive are ours now)
    const int stage = (Bit16s)r16(o + 0x4A), depth = (Bit16s)r16(o + 0x4C);
    if (script == 96) {
        if (stage >= 13 && stage <= 20) b.depth96 = depth;
        else if (stage >= 21 && b.depth96) { w16(o + 0x4A, 13); w16(o + 0x4C, (Bit16u)b.depth96); }
    } else if (script == 154) {
        if (stage >= 13 && stage <= 21) b.depth154 = depth;
        else if (stage >= 22 && b.depth154) { w16(o + 0x4A, 14); w16(o + 0x4C, (Bit16u)b.depth154); }
    }
    // hurt: struck this frame; badly hurt: runs
    int hull = 0, armour = 0;
    for (int k = 0; k < 4; k++) hull += (Bit16s)r16(o + kObjHull + 2 * k), armour += (Bit16s)r16(o + kObjHull + 8 + 2 * k);
    hull += armour;
    const bool struck = b.lastHull && hull < b.lastHull;
    b.lastHull = hull;
    b.bestArmour = std::max(b.bestArmour, armour);
    // (the user: "Worried the run will cause it to be undefeatable but still block jump.  Maybe the run timer is 1
    // minute and it can't run for 5": it runs a minute at most, comes back to fight, and does not run again for five)
    if (b.state != kBrainFlee && now > b.noFleeUntil && armour < (int)(b.bestArmour * (0.40f - 0.25f * s))) {
        b.state = kBrainFlee;
        b.fleeUntil = now + 60000;
        g_brainStates[kBrainFlee]++;
        brain_event("R", i);
    }
    // threatened: the target's nose on us, near, and ours not on it
    const bool threat = aspect < 14 && dist < 450 && off > 50;
    if (!threat) b.threatSince = now;
    if (aspect < 35) b.clearSince = now;
    // (the user, of the first cut, which evaded every time: "I think the evading may be too strong.  Maybe we can do
    // a rule that they only evade sometimes", and "How does wing commander and privateer deal with occasional
    // dodging": as Wing Commander's pilots -- read in its code, retrovega/tests/wc1/README.md --, who pick a
    // manoeuvre from their class's table only when the last has run out, by the situation, and whose rows for
    // "hit" and "tailed" say "nothing new" more often than not.  Here: struck with its nose off the target, or
    // tailed (the target's nose on it), a pilot throws once: nothing new (hit: 0.65 to 0.3 by skill; tailed: 0.35
    // to 0.1), else a break of a quarter turn, a string of jinks, a half loop, or (the better pilots) a
    // kick-stop; the manoeuvre is flown to its end, and the next throw comes 2.5 s after that at the soonest)
    if ((b.state == kBrainPass || b.state == kBrainTurn || b.state == kBrainExtend) && now > b.noEvadeUntil) {
        const bool tailed = threat && now - b.threatSince > 900 - 600 * s, hit = struck && off > 40;
        if (tailed || hit) {
            // (the user, after the test pilot's fights -- it took six times as much off the new pilots as off the game's
            // own --: "Raise dodge odds a bit": nothing new was 0.75 to 0.4 struck and 0.45 to 0.2 tailed)
            // (then, the same day: "I'm worried the dodging is too much.  Maybe you can set it much closer to the previous
            // values instead": 0.72 to 0.37 struck, 0.42 to 0.17 tailed)
            // (and after the middling test pilot's fights -- a tenth of what it took off the game's own pilots --:
            // "perhaps decrease dodge percentage a bit too": 0.80 to 0.45 struck, 0.52 to 0.27 tailed)
            const float nothing = tailed ? 0.52f - 0.25f * s : 0.80f - 0.35f * s;
            if (brain_rand() < nothing) {
                b.noEvadeUntil = now + 2500 + 1500 * brain_rand();
                brain_event("e", i);
            } else {
                const float r = brain_rand();
                b.kind = r < 0.35f ? 0 : r < 0.65f ? 1 : r < 0.85f || s < 0.4f ? 2 : 3;      // break, jinks, half loop, kick-stop
                b.state = kBrainEvade;
                b.until = now + (b.kind == 0 ? 1500 : b.kind == 1 ? 1500 + 1000 * brain_rand() : b.kind == 2 ? 1700 : 1600);
                b.since = now;
                b.segUntil = 0;
                b.yaw = brain_rand() < 0.5f ? 1.f : -1.f;
                b.roll = brain_rand() < 0.5f ? 1.f : -1.f;
                b.noEvadeUntil = b.until + 2500 + 1500 * brain_rand();
                g_brainStates[kBrainEvade]++;
                brain_event("E", i);
            }
        }
    }
    // its guns: only with its nose on the target
    brain_hold(o, b, !(off < 16 - 9 * s && dist < 520) || b.state == kBrainFlee || b.state == kBrainEvade);
    switch (b.state) {
    case kBrainFlee:
        if (dist > 1800 || now > b.fleeUntil) { b.state = kBrainTurn; b.until = now + 2500; b.noFleeUntil = now + 300000; brain_event("r", i); break; }
        brain_steer(o, rel, x, y, f, true);
        if (b.full > 0) wf(o + 0xB0, b.full);
        return;
    case kBrainEvade: {
        // (flown to its end, whatever the pursuer does)
        if (now > b.until) { b.state = kBrainTurn; b.until = now + 2500; break; }
        const double in = now - b.since;
        float pitch = 0, yaw = 0, roll = 0, throttle = 1;
        if (b.kind == 0) {                          // a break: hard over a quarter turn, then straight on
            if (in < 900) yaw = b.yaw, roll = b.roll * 0.5f;
        } else if (b.kind == 1) {                   // jinks: a new way every half second or so
            if (now > b.segUntil) {
                b.segUntil = now + 450 + 450 * brain_rand();
                b.yaw = brain_rand() < 0.5f ? 1.f : -1.f;
                b.pitch = (brain_rand() < 0.5f ? 1.f : -1.f) * (0.5f + 0.5f * brain_rand());
                b.roll = brain_rand() < 0.5f ? 1.f : -1.f;
            }
            pitch = b.pitch; yaw = b.yaw; roll = b.roll;
        } else if (b.kind == 2) {                   // a half loop: up and over
            pitch = 1;
        } else {                                    // a kick-stop: the pursuer goes by; then hard over and away
            if (in < 900) throttle = 0.15f; else yaw = b.yaw;
        }
        wf(o + 0xC0, pitch);
        wf(o + 0xC4, roll);
        wf(o + 0xC8, yaw);
        if (b.full > 0) wf(o + 0xB0, b.full * throttle);
        return;
    }
    case kBrainExtend:
        // (straight on and away, rolling; then round)
        if (now > b.until) { b.state = kBrainTurn; b.until = now + 2500; break; }
        wf(o + 0xC0, 0);
        wf(o + 0xC4, b.roll);
        wf(o + 0xC8, 0);
        if (b.full > 0) wf(o + 0xB0, b.full);
        return;
    case kBrainTurn:
        // (round to the target, throttled back for the tighter turn)
        if (off < 25 || now > b.until) { b.state = kBrainPass; break; }
        brain_steer(o, rel, x, y, f, false);
        if (b.full > 0) wf(o + 0xB0, b.full * 0.55f);
        return;
    }
    if (b.state != kBrainPass) return;
    // the pass: the game steers and fires.  A collision broken off later the better the pilot; after it, a tight turn
    // back or an extension
    const bool breaking = g_break[i].until > now;
    if (break_off(i, 150.f - 60.f * s, 0.75f - 0.25f * s)) {
        if (!breaking) return;
        return;
    }
    if (breaking) return;
    if (g_break[i].until && g_break[i].until <= now && g_break[i].until > now - 200) {
        g_break[i].until = 0;
        if (brain_rand() < 0.3f + 0.5f * s) { b.state = kBrainTurn; b.until = now + 2500; }
        else { b.state = kBrainExtend; b.until = now + 1200 + 1000 * brain_rand(); b.roll = brain_rand() < 0.5f ? 1.f : -1.f; }
        g_brainStates[b.state]++;
        return;
    }
    // behind its target: its speed matched, the place kept
    if (s > 0.3f && aspect > 100 && off < 30 && dist < 400 && b.full > 0) {
        const float want = rf(obj(t) + 0xCC) + (dist - 150.f) * 0.6f;
        wf(o + 0xB0, std::max(0.2f * b.full, std::min(b.full, want)));
    }
}

void near_frame() {
    const int me = (int)r32(S() + kPlayerIndex);
    const Bit32u mine = r32(obj(me) + kObjNode);
    if (me < kFirstShip || !ram(mine, 0x60)) return;
    float best = 1e9f;
    for (int k = kFirstShip; k < kObjCount; k++) {
        if (k == me || !is_ship_type(r16(obj(k)))) continue;
        const Bit32u nk = r32(obj(k) + kObjNode);
        if (!ram(nk, 0x60)) continue;
        float d2 = 0;
        for (int a = 0; a < 3; a++) {
            const float r = rf(nk + kNodePos + 4 * a) - rf(mine + kNodePos + 4 * a);
            d2 += r * r;
        }
        best = std::min(best, sqrtf(d2));
    }
    if (best < 40) g_nearFrames40++;
    if (best < 80) g_nearFrames80++;
    g_nearest = std::min(g_nearest, best);
}

unsigned g_hitsNoFlight = 0, g_hitsNoShip = 0, g_hitsQueueFull = 0;      // hits told to us and not taken, by why
void log_ships(double t) {
    const int me = (int)r32(S() + kPlayerIndex);
    wclog(1, "key script %.1fs: P2 objects (ours %d, frames %u, puppets %d, traffic %s, %d of ours, %u skipped):", t, me, g_frames,
          (int)g_puppets.size(), g_trafficOn ? "ours" : "another's", (int)g_trafficRegs.size(), g_trafficSkipped);
    wclog(1, "  origin %d %d %d", (int)r32(S() + kOrigin), (int)r32(S() + kOrigin + 4), (int)r32(S() + kOrigin + 8));
    for (int i = 0; i < kObjCount; i++) {
        const Bit32u o = obj(i);
        if (!r16(o)) continue;
        char id[16] = "";
        for (int k = 0; k < 12; k++) id[k] = (char)r8(o + 4 + k);
        const Bit32u node = r32(o + kObjNode);
        if (i < kFirstShip && r8(o + kObjHere) == 0) {
            // (a fixture elsewhere: its name and nav alone)
            wclog(1, "  %3d  fixture type %3d '%-12s' nav %d", i, r16(o), reg_of(i).c_str(), (Bit16s)r16(o + kObjNav));
            continue;
        }
        if ((Bit16s)r16(o + 0x1D0) != -1 && i >= kFirstShip) wclog(1, "  (the next: mission slot %d)", (Bit16s)r16(o + 0x1D0));
        wclog(1, "  %3d%s type %3d '%-12s' here %d kind %d clan %d nav %d -> %d target %d life %d node %08x pos %.0f %.0f %.0f", i, puppet_of_slot(i) >= 0 ? "*" : is_traffic_reg(reg_of(i)) ? "t" : " ", r16(o), id,
              r8(o + kObjHere), (Bit16s)r16(o + 0x34), (Bit16s)r16(o + kObjClan), (Bit16s)r16(o + kObjNav), (Bit16s)r16(o + kObjDest),
              (Bit16s)r16(o + kObjTarget), (Bit16s)r16(o + 0x32), node, node ? rf(node + kNodePos) : 0, node ? rf(node + kNodePos + 4) : 0,
              node ? rf(node + kNodePos + 8) : 0);
        if (i >= kFirstShip && (is_ship_type(r16(o)) || i == me)) {
            wclog(1, "       vel %.2f %.2f %.2f  b0 %.2f c0 %.2f %.2f %.2f cc %.2f e0 %.2f %.2f %.2f", rf(o + kObjVel), rf(o + kObjVel + 4), rf(o + kObjVel + 8),
                  rf(o + 0xB0), rf(o + 0xC0), rf(o + 0xC4), rf(o + 0xC8), rf(o + 0xCC), rf(o + 0xE0), rf(o + 0xE4), rf(o + 0xE8));
            if (node) wclog(1, "       matrix %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f", rf(node + kNodeMatrix), rf(node + kNodeMatrix + 4), rf(node + kNodeMatrix + 8),
                            rf(node + kNodeMatrix + 12), rf(node + kNodeMatrix + 16), rf(node + kNodeMatrix + 20), rf(node + kNodeMatrix + 24),
                            rf(node + kNodeMatrix + 28), rf(node + kNodeMatrix + 32));
            wclog(1, "       flags %04x strategy %d stage %d shields %d %d %d %d armour %d %d %d %d", r16(o + kObjFlags), (Bit16s)r16(o + 0x48), (Bit16s)r16(o + 0x4A), r16(o + kObjHull), r16(o + kObjHull + 2), r16(o + kObjHull + 4), r16(o + kObjHull + 6),
                  r16(o + kObjHull + 8), r16(o + kObjHull + 10), r16(o + kObjHull + 12), r16(o + kObjHull + 14));
        }
    }
    wclog(1, "  bumps (frames of contact, each ship's) %u, with our ship %u; break-offs %u (%s); a ship within 40 of ours %u frames, within 80 %u, the nearest %.0f",
          g_bumps, g_bumpsOurs, g_breakOffs, g_breakOff ? "on" : "classic", g_nearFrames40, g_nearFrames80, g_nearest);
    wclog(1, "  the player's kills %d; the rig's volleys %u", (int)r32(Dt(kKills)), g_zaps);
    wclog(1, "  hits told to us and not taken: %u out of flight, %u the ship gone, %u the queue full", g_hitsNoFlight, g_hitsNoShip, g_hitsQueueFull);
    wclog(1, "  shots made here %u, hits told %u, taken %u, copies' bolts ended %u, pilots spared %u; copies' ends run %u, missile hits told %u, damage left to the ship's own game %u, kills credited %u",
          g_shotsMade, g_hitsTold, g_hitsTaken, g_replicaHits, g_spared, g_ends, g_forwarded, g_skippedDamage, g_credits);
}

std::vector<Bit32u> g_places;
// (the aid !p2watch: memory compared at every instruction of the program while it lasts, a change logged with where)
struct MemWatch { Bit32u lin, len; std::vector<Bit8u> last; int left; };
std::vector<MemWatch> g_memWatch;
double g_memWatchUntil = 0;

void watch(Bit32u lin, bool on) { wc_net_watch32[lin & 0xFFFF] = on; }

// (the places themselves for the core: only they leave it -- other code passing an address with a place's low word
// did, 30,000 times a second in a flight: the strategies' loop of 149 objects and three more)
void exact(Bit32u lin) {
    if (!lin || wc_net_exact32_n >= 700) return;
    for (Bit32u h = (lin * 2654435761u) >> 22;; h = (h + 1) & 1023) {
        if (wc_net_exact32[h] == lin) return;
        if (!wc_net_exact32[h]) { wc_net_exact32[h] = lin; wc_net_exact32_n++; return; }
    }
}
void set_watch(bool on) {
    if (!on || g_memWatch.empty()) memset(wc_net_watch32, 0, sizeof wc_net_watch32);
    memset(wc_net_exact32, 0, sizeof wc_net_exact32);
    wc_net_exact32_n = 0;
    for (size_t i = 0; i < g_places.size(); i++) watch(g_places[i], on);
    for (std::map<Bit32u, int>::iterator it = g_breaks.begin(); it != g_breaks.end(); ++it) watch(it->first, on);
    // (every instruction is looked at while a memory watch lasts: no set then)
    if (on && g_memWatch.empty()) {
        for (size_t i = 0; i < g_places.size(); i++) exact(g_places[i]);
        for (std::map<Bit32u, int>::iterator it = g_breaks.begin(); it != g_breaks.end(); ++it) exact(it->first);
    }
}

void forget(const char *why) {
    if (g_found) set_watch(false);
    p2_session_shutdown();
    g_found = false;
    g_places.clear();
    g_breaks.clear();
    wclog(1, "Privateer 2: %s", why);
}

bool scan() {
    if (PAGING_Enabled()) return false;
    g_top = (Bit32u)MEM_TotalPages() << 12;
    const Bit32u n = (Bit32u)sizeof kKey;
    for (Bit32u p = 0x100000; p + n + 4 <= g_top;) {
        const Bit8u *hit = (const Bit8u *)memchr(MemBase + p, kKey[0], g_top - n - 4 - p + 1);
        if (!hit) break;
        p = (Bit32u)(hit - MemBase);
        if (memcmp(hit, kKey, n) == 0) {
            // (the extender's read buffer can hold the code as the file has it: there the operand is not an address)
            const Bit32u operand = host_readd(MemBase + p + n);
            const Bit32u data = operand - kKeyOperand;
            if (operand >= 0x100000 && operand < g_top && (data & 0xFFF) == 0 && data + kDataHi <= g_top
                && memcmp(MemBase + data + 0xA1418, "FOR YOUR PLEASURE", 17) == 0) {
                g_codeDelta = p - kKeyImage;
                g_dataDelta = data;
                return true;
            }
        }
        p++;
    }
    return false;
}

void dump_file(const char *name, Bit32u lin, Bit32u len) {
    const char *dir = getenv("WCNET_DUMP_DIR");
    if (!ram(lin, len)) {
        wclog(1, "Privateer 2: no memory at %08x + %x", lin, len);
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s.bin", dir ? dir : ".", name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(MemBase + lin, 1, len, f);
    fclose(f);
    wclog(1, "Privateer 2: %s = %08x + %x (%s)", path, lin, len, name_of(lin).c_str());
}

}  // namespace

bool p2_found() { return g_found; }

bool p2_local(P2Local *out) {
    memset(out, 0, sizeof *out);
    out->nav = -1;
    if (!g_found) return false;
    out->flight = g_flight;
    out->flying = PIC_FullIndex() - g_lastFrameMs < 1500;
    if (!out->flying) return true;
    const int me = (int)r32(S() + kPlayerIndex);
    if (me < kFirstShip || me >= kObjCount) {
        out->flying = false;
        return true;
    }
    const Bit32u o = obj(me), node = r32(o + kObjNode);
    out->type = r16(o);
    out->nav = (Bit16s)r16(o + kObjNav);
    if (!out->type || !ram(node, 0x60)) {
        out->flying = false;
        return true;
    }
    for (int k = 0; k < 3; k++) out->pos[k] = rf(node + kNodePos + 4 * k);
    for (int k = 0; k < 9; k++) out->mat[k] = rf(node + kNodeMatrix + 4 * k);
    return true;
}

bool g_markOn = false;          // (the radar's red mark: a convoy unengaged, its way from us)
double g_markX = 0, g_markY = 0;
extern float g_markPos[3];
// The cockpits (wcnet_p2_cockpit.cpp; the user, 2026-12-22: "This can be an option in launch, or ideally toggled with
// the ` key"): on unless WCP2COCKPIT=0, the ` key flips them.  Shown in a flight seen from the pilot's seat: the
// camera (object 29) where the player's ship is, looking its way -- the chase and the other views stay bare.
bool g_cockpitOn = true;
int variant_owned_ship();
float g_radarUp = 1.f;          // (the matrix's second row against the screen's up)
float g_speedUnit = 0.111f;    // (the dealer's speed figure in units a second: measured, a Straith's 350 is 39 a second -- VELOCITY 200 --, its afterburner 76)
enum { kDealer = 0xA7E7C, kDealerRow = 0x54, kOwnShip = 0x121F40 };
// (what the cockpit's moving parts show, gathered at each of the flight's frames: cockpit_frame)
int g_stickX = 0, g_stickY = 0, g_hullBest = 0, g_hullNow = 0, g_shieldBest = 0, g_shieldNow = 0;
double g_stickXMs = -1e9, g_stickYMs = -1e9, g_hurtMs = -1e9, g_speedMs = 0;
float g_prevMat[9], g_prevPos[3], g_speed = 0;
bool g_prevOk = false, g_lockOn = false;
int g_wallFrames = 0, g_wallWorst = 0, g_wallSecs = 0, g_wallThis = 0;
double g_wallStart = 0, g_wallSec = 0, g_wallEmu = 0;
double p2_wall_ms();
inline double wall_ms() { return p2_wall_ms(); }
void cockpit_frame() {
    const int me = (int)r32(S() + kPlayerIndex);
    if (me < kFirstShip || me >= kObjCount) { g_prevOk = false; return; }
    const Bit32u mn = r32(obj(me) + kObjNode);
    if (!ram(mn, 0x60)) { g_prevOk = false; return; }
    float mat[9], pos[3];
    for (int k = 0; k < 9; k++) mat[k] = rf(mn + kNodeMatrix + 4 * k);
    for (int k = 0; k < 3; k++) pos[k] = rf(mn + kNodePos + 4 * k);
    const double now = PIC_FullIndex();
    if (g_prevOk) {
        // (the ship's turning since the last frame: its nose's new way along its old right and its old up)
        float yaw = 0, pitch = 0, d = 0;
        for (int k = 0; k < 3; k++) {
            yaw += mat[6 + k] * g_prevMat[k];
            pitch += mat[6 + k] * g_prevMat[3 + k];
            const float v = pos[k] - g_prevPos[k];
            d += v * v;
        }
        // (the matrix's third row is the tail's way: the nose's is its opposite)
        yaw = -yaw; pitch = -pitch;
        const float kTurn = 0.004f;
        if (yaw > kTurn) g_stickX = 1, g_stickXMs = now; else if (yaw < -kTurn) g_stickX = -1, g_stickXMs = now;
        else if (now - g_stickXMs > 120) g_stickX = 0;
        if (pitch > kTurn) g_stickY = 1, g_stickYMs = now; else if (pitch < -kTurn) g_stickY = -1, g_stickYMs = now;
        else if (now - g_stickYMs > 120) g_stickY = 0;
        // (its speed, units a second, smoothed; a nav's new origin moves every place at once: left out)
        const double dt = now - g_speedMs;
        if (dt > 1 && dt < 500 && d < 400.f * 400.f) g_speed += (float)(sqrtf(d) * 1000. / dt - g_speed) * 0.2f;
    }
    g_speedMs = now;
    memcpy(g_prevMat, mat, sizeof mat);
    memcpy(g_prevPos, pos, sizeof pos);
    g_prevOk = true;
    // (the hull: hurt when it is under the best this flight has seen; new for five seconds after it falls)
    // (kObjHull: four words of shields, four of armour)
    int hull = 0, shield = 0;
    for (int k = 0; k < 4; k++) shield += (Bit16s)r16(obj(me) + kObjHull + 2 * k), hull += (Bit16s)r16(obj(me) + kObjHull + 8 + 2 * k);
    if (hull > g_hullBest || g_frames < 3) g_hullBest = hull;
    if (shield > g_shieldBest || g_frames < 3) g_shieldBest = shield;
    if (hull < g_hullNow) g_hurtMs = now;
    g_hullNow = hull;
    g_shieldNow = shield;
    // (somebody has us for a target: a ship of the game's own, not the camera)
    g_lockOn = false;
    for (int i = kFirstShip + 1; i < kObjCount && !g_lockOn; i++) {
        if (i != me && r16(obj(i)) && is_ship_type((Bit16s)r16(obj(i))) && (Bit16s)r16(obj(i) + kObjTarget) == me) g_lockOn = true;
    }
    // (the rigs' meter: the flight's frames in each second of the wall's clock)
    if (g_wallStart > 0) {
        const double w = wall_ms();
        if (w - g_wallSec >= 1000.) {
            if (g_wallSecs == 0 || g_wallThis < g_wallWorst) g_wallWorst = g_wallThis;
            g_wallSecs++;
            g_wallThis = 0;
            g_wallSec += 1000.;
        }
        g_wallThis++;
        g_wallFrames++;
    }
}
// The rigs' recorder of a fight (!p2brain=<name>: WCNET_DUMP_DIR/<name>.csv; !p2brain alone ends it): ten times a
// second a line for every real ship but ours -- where it is from us, how its nose and ours stand, its speed, what
// its strategy asks of it -- and a line at each shot and each break-off.  For reading how the game's pilots fight.
float g_brainPos[kObjCount][3];
double g_brainAt[kObjCount], g_brainNext = 0;
void brain_frame() {
    if (!g_brainFile) return;
    const double now = PIC_FullIndex();
    if (now < g_brainNext) return;
    g_brainNext = now + 100;
    const int me = (int)r32(S() + kPlayerIndex);
    const Bit32u mn = r32(obj(me) + kObjNode);
    if (!ram(mn, 0x60)) return;
    float mp[3], mf[3];
    for (int k = 0; k < 3; k++) mp[k] = rf(mn + kNodePos + 4 * k), mf[k] = -rf(mn + kNodeMatrix + 24 + 4 * k);
    for (int i = kFirstShip + 1; i < kObjCount; i++) {
        const Bit32u o = obj(i);
        const int type = (Bit16s)r16(o);
        if (i == me || !type || !is_ship_type(type) || puppet_of_slot(i) >= 0) continue;
        const Bit32u n = r32(o + kObjNode);
        if (!ram(n, 0x60)) continue;
        float p[3], f[3], d2 = 0, toMe = 0, fromMe = 0, moved = 0;
        for (int k = 0; k < 3; k++) {
            p[k] = rf(n + kNodePos + 4 * k);
            f[k] = -rf(n + kNodeMatrix + 24 + 4 * k);
            const float d = mp[k] - p[k];
            d2 += d * d; toMe += d * f[k]; fromMe -= d * mf[k];
            const float m = p[k] - g_brainPos[i][k];
            moved += m * m;
            g_brainPos[i][k] = p[k];
        }
        const float dist = sqrtf(d2);
        const double dt = now - g_brainAt[i];
        g_brainAt[i] = now;
        int sh = 0, ar = 0;
        for (int k = 0; k < 4; k++) sh += (Bit16s)r16(o + kObjHull + 2 * k), ar += (Bit16s)r16(o + kObjHull + 8 + 2 * k);
        // S: time, slot, type, clan, target, strategy, stage, distance, its nose off us (degrees), our nose off it,
        // speed (units a second), throttle wanted, pitch, roll, yaw wanted, shields, armour
        fprintf(g_brainFile, "S,%.2f,%d,%d,%d,%d,%d,%d,%.0f,%.0f,%.0f,%.1f,%.2f,%.3f,%.3f,%.3f,%d,%d\n", now / 1000., i, type, (int)(Bit16s)r16(o + kObjClan),
                (int)(Bit16s)r16(o + kObjTarget), (int)(Bit16s)r16(o + 0x48), (int)(Bit16s)r16(o + 0x4A), dist,
                dist > 1 ? acosf(std::max(-1.f, std::min(1.f, toMe / dist))) * 57.29578f : 0, dist > 1 ? acosf(std::max(-1.f, std::min(1.f, fromMe / dist))) * 57.29578f : 0,
                dt > 1 && dt < 1000 ? sqrtf(moved) * 1000. / dt : 0., rf(o + 0xB0), rf(o + 0xC0), rf(o + 0xC4), rf(o + 0xC8), sh, ar);
    }
}
double p2_cockpit_ms() { return PIC_FullIndex(); }
bool p2_cockpit_view(P2CockpitState *st) {
    // (a flight's frame in the last half second: the game's own screens over a flight -- the hotkeys, the diary, the
    // options, the map -- run no flight frames, and the cockpit must be off them at once; a slow machine's long
    // frame is still the flight)
    if (!g_found || !g_cockpitOn || PIC_FullIndex() - g_lastFrameMs > 500) return false;
    const int me = (int)r32(S() + kPlayerIndex);
    if (me < kFirstShip || me >= kObjCount) return false;
    const Bit32u mn = r32(obj(me) + kObjNode), cn = r32(obj(kFirstShip) + kObjNode);
    if (!ram(mn, 0x60) || !ram(cn, 0x60)) return false;
    float d = 0, dot = 0;
    for (int k = 0; k < 3; k++) {
        const float v = rf(mn + kNodePos + 4 * k) - rf(cn + kNodePos + 4 * k);
        d += v * v;
        dot += rf(mn + kNodeMatrix + 24 + 4 * k) * rf(cn + kNodeMatrix + 24 + 4 * k);
    }
    if (d > 4.f || dot < 0.99f) return false;
    st->ship = variant_owned_ship();
    if (st->ship < 0) return false;
    st->stickX = g_stickX;
    st->stickY = g_stickY;
    // (the throttle: the speed against the ship's top speed as the dealer has it; the afterburner past it)
    const float top = (float)(Bit32s)r32(Dt(kDealer) + (Bit32u)(Bit32s)r32(Dt(kOwnShip)) * kDealerRow + 24) * g_speedUnit;
    st->throttle = top > 1 ? std::min(1.f, g_speed / top) : 0;
    st->speed = top > 1 ? g_speed / top : 0;
    st->burner = top > 1 && g_speed > top * 1.15f;
    st->lock = g_lockOn;
    // (the master warning: the armour hurt, or the shields under a quarter)
    st->warn = g_hullNow < g_hullBest || g_shieldNow * 4 < g_shieldBest;
    st->warnNew = PIC_FullIndex() - g_hurtMs < 5000;
    st->target = (Bit16s)r16(obj(me) + kObjTarget) >= 0;
    // (the painted damage: the armour gone, of the flight's best)
    st->damage = g_hullBest > 0 ? std::max(0.f, 1.f - (float)g_hullNow / (float)g_hullBest) : 0;
    return true;
}
float g_markPos[3];
// (the user, 2026-12-23: "the radar seems to fit in none of them. it gets cut off", "I think we gotta jam it into
// the round display somehow", "maybe that small space only works with the original WC style radar": the game's
// own scope is a tilted disc with a stalk to each contact -- the cockpit's is Wing Commander's, drawn from the
// objects themselves)
int p2_cockpit_contacts(P2Contact *out, int max) {
    if (!g_found) return 0;
    const int me = (int)r32(S() + kPlayerIndex);
    if (me < kFirstShip || me >= kObjCount) return 0;
    const Bit32u mn = r32(obj(me) + kObjNode);
    if (!ram(mn, 0x60)) return 0;
    float m[9], at[3];
    for (int k = 0; k < 9; k++) m[k] = rf(mn + kNodeMatrix + 4 * k);
    for (int k = 0; k < 3; k++) at[k] = rf(mn + kNodePos + 4 * k);
    const int chosen = (Bit16s)r16(obj(me) + kObjTarget);
    int n = 0;
    for (int i = -1; i < kObjCount && n < max; i++) {
        float p[3];
        int kind = 0;
        if (i < 0) {
            // (a convoy passing far off, left alone: its flashing mark)
            if (!g_markOn || PIC_FullIndex() - g_lastFrameMs > 500 || (((Bit64u)PIC_FullIndex() / 300) & 1)) continue;
            for (int k = 0; k < 3; k++) p[k] = g_markPos[k];
            kind = 5;
        } else {
            if (i == me || i == kFirstShip) continue;
            const int type = (Bit16s)r16(obj(i));
            if (!type) continue;
            const Bit32u node = r32(obj(i) + kObjNode);
            if (!ram(node, 0x60)) continue;
            if (i < kFirstShip) kind = 3;
            else if (is_missile_type(type)) kind = 4;
            else if (!is_ship_type(type) || !r8(obj(i) + kObjHere)) continue;
            else if (puppet_of_slot(i) >= 0 && (Bit16s)r16(obj(i) + kObjKind) == 1) kind = 2;
            else {
                const int clan = (Bit16s)r16(obj(i) + kObjClan);
                kind = clan == 4 || clan == 8 || (Bit16s)r16(obj(i) + kObjTarget) == me ? 1 : 0;
            }
            for (int k = 0; k < 3; k++) p[k] = rf(node + kNodePos + 4 * k);
        }
        float r = 0, u = 0, f = 0;
        for (int k = 0; k < 3; k++) {
            const float d = p[k] - at[k];
            r += d * m[k]; u += d * m[3 + k]; f -= d * m[6 + k];
        }
        const float side = sqrtf(r * r + u * u);
        if (side + fabsf(f) < 1.f) continue;
        const float rad = atan2f(side, f) / 3.14159265f;
        out[n].x = side > 1e-3f ? rad * r / side : 0;
        out[n].y = side > 1e-3f ? rad * u / side * g_radarUp : 0;
        out[n].kind = (unsigned char)kind;
        out[n].target = i >= 0 && i == chosen;
        n++;
    }
    return n;
}
void p2_cockpit_flip() {
    g_cockpitOn = !g_cockpitOn;
    wclog(1, "Privateer 2: the cockpits are %s", g_cockpitOn ? "on" : "off");
}
// The radar's red mark (the emulator's overlay): where, in shares of the picture; false: none now (or its dark half)
bool p2_radar_mark(double *x, double *y) {
    if (!g_found || !g_markOn || PIC_FullIndex() - g_lastFrameMs > 500) return false;
    if (((Bit64u)PIC_FullIndex() / 300) & 1) return false;
    *x = g_markX; *y = g_markY;
    if (p2_cockpit_radar(x, y)) return false;     // (the cockpit's own scope shows it: p2_cockpit_contacts)
    return true;
}
const char *kil_word(int type);
bool kil_named(const std::string &reg, const char *word);
void p2_own_objects(std::vector<P2Obj> &out) {
    out.clear();
    if (!g_found || PIC_FullIndex() - g_lastFrameMs >= 1500) return;
    const int me = (int)r32(S() + kPlayerIndex);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = kFirstShip; i < kObjCount; i++) {
            if ((i == me) != (pass == 0)) continue;
            const Bit32u o = obj(i), node = r32(o + kObjNode);
            const int type = r16(o);
            if (!type || !ram(node, 0x60) || puppet_of_slot(i) >= 0) continue;
            if (i != me && !is_shown_type(type)) continue;
            // (a mission's ships wait in the table, at no place, until their pilot comes to their nav: not here yet)
            if (i != me && !r8(o + kObjHere)) continue;
            P2Obj b;
            b.reg = reg_of(i);
            // (a copy whose end runs here is its own machine's to tell)
            bool notOurs = false;
            for (size_t k = 0; k < g_ended.size() && !notOurs; k++) notOurs = g_ended[k].reg == b.reg;
            if (notOurs) continue;
            // (a Kilrathi ship is told by the name we give it, a frame after it is made: not by its first)
            if (kil_word(type) && b.reg.compare(0, 8, "DERELICT") != 0 && !kil_named(b.reg, kil_word(type))) continue;
            b.dying = (r16(o + kObjFlags) & 0x20) != 0;
            if (!g_makingReg.empty() && b.reg == g_makingReg && puppet_of_slot(i) < 0 && g_inCall) continue;
            b.type = type;
            b.pilot = (Bit16s)r16(o + kObjPilot);
            b.clan = (Bit16s)r16(o + kObjClan);
            b.kind = (Bit16s)r16(o + kObjKind);
            b.self = i == me;
            b.traffic = is_traffic_reg(b.reg);
            for (int k = 0; k < 8; k++) b.hull[k] = r16(o + kObjHull + 2 * k);
            for (int k = 0; k < 3; k++) b.pos[k] = rf(node + kNodePos + 4 * k);
            for (int k = 0; k < 3; k++) b.origin[k] = (int)r32(S() + kOrigin + 4 * k);
            for (int k = 0; k < 9; k++) b.mat[k] = rf(node + kNodeMatrix + 4 * k);
            if (out.size() < 48) out.push_back(b);
        }
    }
}

bool p2_own_classic() { return g_ownClassic; }
void p2_set_classic(bool classic) {
    if (g_breakOff == !classic) return;
    g_breakOff = !classic;
    wclog(1, "Privateer 2: the game's pilots %s", classic ? "fly as shipped (classic)" : "break off before they ram");
}

void p2_take_kills(std::vector<P2KillEv> &out) {
    out.swap(g_killsOut);
    g_killsOut.clear();
}

void p2_kill_credit(int type) {
    if (!g_found || PIC_FullIndex() - g_lastFrameMs >= 1500 || g_calls.size() > 48 || !is_ship_type(type)) return;
    const Bit32u bounty = r32(Dt(kTypes) + (Bit32u)type * kTypeSize + 0x10);
    if (bounty > 0 && bounty < 1000000) queue_call(C(kBounty), S(), bounty, 0, 0, std::vector<Bit32u>(), NULL, 0);
    const Bit32u kills = r32(Dt(kKills));
    if (kills < 10000) w32(Dt(kKills), kills + 1);
    g_credits++;
    wclog(1, "Privateer 2: a kill of ours on another pilot's machine: a ship of type %d, %u credits", type, bounty);
}

void p2_take_shots(std::vector<P2ShotEv> &out) {
    out.swap(g_shotsOut);
    g_shotsOut.clear();
}

void p2_take_hits(std::vector<P2HitEv> &out) {
    out.swap(g_hitsOut);
    g_hitsOut.clear();
}

void p2_fire(int seat, const P2ShotEv &shot) {
    if (!g_found || PIC_FullIndex() - g_lastFrameMs >= 1500 || g_calls.size() > 48) return;
    const Puppet *p = puppet_by_reg(shot.reg, seat, true);
    if (!p || p->slot < 0 || !puppet_stands(*p)) return;
    // (a bolt's type: one of the guns' -- the table of their damage runs from 0x39)
    if (shot.type < 0x39 || shot.type > 0x39 + 8) return;
    std::vector<Bit32u> pushed;
    pushed.push_back(fbits(shot.off[2]));
    pushed.push_back(fbits(shot.off[1]));
    pushed.push_back(fbits(shot.off[0]));
    queue_call(C(kFire), S(), (Bit32u)p->slot, (Bit32u)shot.type, 0, pushed, NULL, 0);
    g_shotsMade++;
}

int g_hitSeat[kObjCount], g_hitType[kObjCount];
void hit_done(int slot, Bit32u eax) {
    if (!eax || slot < 0 || slot >= kObjCount || g_killsOut.size() >= 64) return;
    P2KillEv ev;
    ev.seat = g_hitSeat[slot];
    ev.type = g_hitType[slot];
    g_killsOut.push_back(ev);
}

void p2_hit(int seat, const std::string &target, const std::string &shooter, int damage, int side) {
    // (not taken: our game out of flight ten seconds -- a mail, the nav map -- or the ship gone since, or too much queued)
    if (!g_found || damage <= 0 || damage > 20000) return;
    // (our frames can stop a moment in a flight -- the game loading a ship's shape, a comm's picture: the hit waits in
    // the queue for the next frame; the table does not change meanwhile, and a new flight empties the queue)
    if (PIC_FullIndex() - g_lastFrameMs >= 10000) { g_hitsNoFlight++; return; }
    if (g_calls.size() > 48) { g_hitsQueueFull++; return; }
    int slot = -1;
    for (int k = kFirstShip; k < kObjCount && slot < 0; k++) {
        if (r16(obj(k)) && reg_of(k) == target && puppet_of_slot(k) < 0) slot = k;
    }
    if (slot < 0) { g_hitsNoShip++; return; }
    // (as the bolts' collisions leave it: who struck it last -- our copy of the shooter, if it is here -- and the damage counted)
    const Puppet *by = puppet_by_reg(shooter, seat, true);
    if (by && by->slot >= 0) w16(obj(slot) + 0x3A, (Bit16u)by->slot);
    w16(obj(slot) + 0x3C, (Bit16u)(r16(obj(slot) + 0x3C) + damage));
    // (its end by this hit: the kill is that pilot's)
    g_hitSeat[slot] = seat;
    g_hitType[slot] = r16(obj(slot));
    queue_call(C(kDamage), S(), (Bit32u)slot, (Bit32u)damage, (Bit32u)(side == 0xFF ? 0xFFFFFFFFu : (Bit32u)(side & 0xFF)), std::vector<Bit32u>(), hit_done, slot);
    g_hitsTaken++;
}

void p2_show(int seat, const std::vector<P2Obj> &objs) {
    const double now = PIC_FullIndex();
    for (size_t i = 0; i < objs.size(); i++) {
        const P2Obj &b = objs[i];
        if (b.reg.size() != 12 || b.type < 19 || b.type > 133) continue;
        if (ended_lately(b.reg, seat)) continue;
        Puppet *p = puppet_by_reg(b.reg, seat, b.traffic);
        if (p && p->type != b.type) continue;       // (another ship of that name: the old one out first)
        // (the game's scene is 2,048 units about its origin on each axis: an object further is taken out, 0x349D4 --
        // a nav's traffic removed, the others hidden.  A ship of another pilot's out there is not in ours: its copy
        // is let go, and comes back when it is within)
        bool far = false;
        for (int k = 0; k < 3 && !far; k++) {
            const float at = 16.f * (float)(b.origin[k] - (int)r32(S() + kOrigin + 4 * k)) + b.pos[k];
            far = fabsf(at) > (p ? 1980.f : 1880.f);
        }
        if (far && !(b.dying && p)) continue;
        if (b.dying) {
            // (destroyed on its own machine: our copy let go, its end run by the game here as there)
            if (p && p->slot >= 0 && !p->making && puppet_stands(*p)) {
                const int slot = p->slot;
                w16(obj(slot) + kObjFlags, (Bit16u)(r16(obj(slot) + kObjFlags) | 0x20));
                queue_call(C(kDie), S(), (Bit32u)slot, 0x90, 0, std::vector<Bit32u>(), NULL, 0);
                Ended e;
                e.reg = b.reg; e.seat = seat; e.at = now;
                g_ended.push_back(e);
                g_ends++;
                wclog(2, "Privateer 2: pilot %d's ship '%s' destroyed: its end runs here", seat + 1, b.reg.c_str());
                g_puppets.erase(g_puppets.begin() + (p - &g_puppets[0]));
            }
            continue;
        }
        if (!p) {
            // (a traffic's ship of that name real here: ours, taken over from its pilot, not theirs)
            bool real = false;
            for (int k = kFirstShip; k < kObjCount && !real && b.traffic; k++) real = r16(obj(k)) && reg_of(k) == b.reg && puppet_of_slot(k) < 0;
            if (real || g_puppets.size() >= kMaxPuppets) continue;
            g_puppets.push_back(Puppet());
            p = &g_puppets.back();
            p->reg = b.reg;
            p->type = b.type;
        }
        p->seat = seat;
        p->pilot = b.pilot;
        p->clan = b.clan;
        p->kind = b.kind;
        p->traffic = b.traffic;
        p->wantedAt = now;
        memcpy(p->pos, b.pos, sizeof p->pos);
        memcpy(p->mat, b.mat, sizeof p->mat);
        memcpy(p->origin, b.origin, sizeof p->origin);
        memcpy(p->hull, b.hull, sizeof p->hull);
        p->hasHull = true;
        p->pilot_ship = b.self;
    }
}

void p2_set_traffic(bool on) {
    if (on != g_trafficOn) wclog(1, "Privateer 2: this nav's traffic is %s", on ? "our game's" : "another pilot's game's");
    g_trafficOn = on;
}

int p2_adopt(int seat) {
    int n = 0;
    for (size_t i = 0; i < g_puppets.size();) {
        Puppet &p = g_puppets[i];
        if ((seat >= 0 && p.seat != seat) || !p.traffic || p.slot < 0 || p.making || !puppet_stands(p)) {
            i++;
            continue;
        }
        // (ours from now: its strategy runs again, and it counts as our traffic's)
        if (g_trafficRegs.size() < 128) g_trafficRegs.push_back(p.reg);
        g_puppets.erase(g_puppets.begin() + i);
        n++;
    }
    return n;
}

void p2_program_loaded(const char *name, Bit16u psp) {
    if (strcmp(name, "DARK.EXE") != 0) return;
    if (g_found) forget("DARK.EXE started again");
    g_armed = true;
    g_found = false;
    g_nextScanMs = PIC_FullIndex() + 500;
    g_armedUntilMs = PIC_FullIndex() + 60000;
    const char *ramMode = getenv("WCP2RAM");
    g_ownClassic = ramMode && !strcmp(ramMode, "classic");
    g_breakOff = !g_ownClassic;
    memset(g_break, 0, sizeof g_break);
    const char *ff = getenv("WCP2FF");
    g_friendlyFire = ff && ff[0] == '1';
    const char *skip = getenv("WCP2MOVIES");
    g_skipMovies = skip && skip[0] == '0';
    wclog(1, "DARK.EXE started (PSP %04X): looking for Privateer 2's program", psp);
}

// The ships' looks changed (WCP2SHIPS=classic: the game's own).  The user, 2026-12-22: "the talon ship mesh and hard
// points should be swapped with the skull mesh and hard points. That way the unknown ship is the skull and every time
// there's a 'Skull' ship it looks like the priv_d1": the pirates' Skull (type 92, shape 72 skul_d1) flies as shape 93
// (priv_d1, the game's own little delta-winged fighter, till now the shape of type 124 alone), and type 124 as the
// skull.  A type's shape is the word at +2 of its record; its hardpoints a record of 19 places (228 bytes; the types
// with records listed at d:0xB10C8, the records at d:0xB10F0): eight missile launchers, eight guns, the two engines'
// flames, one more.  Type 124 has no record, so the Skull's is made for its new shape (write_hardpoints).
enum { kRowTypes = 0xB10C8, kRows = 0xB10F0, kRowSize = 228 };
void write_hardpoints(Bit32u at, const float rec[19][3]) {
    for (int n = 0; n < 19; n++) for (int k = 0; k < 3; k++) wf(at + 12 * n + 4 * k, rec[n][k]);
}
void ships_setup() {
    const char *mode = getenv("WCP2SHIPS");
    if (mode && !strcmp(mode, "classic")) return;
    enum { kSkullType = 92, kPrivType = 124, kSkullShape = 72, kPrivShape = 93 };
    const Bit32u skull = Dt(kTypes) + kSkullType * kTypeSize, priv = Dt(kTypes) + kPrivType * kTypeSize;
    if ((Bit16s)r16(skull + 2) != kSkullShape || (Bit16s)r16(priv + 2) != kPrivShape) {
        wclog(1, "Privateer 2: the Skull's and the delta's shapes are not where they were (%d, %d): left alone", (Bit16s)r16(skull + 2), (Bit16s)r16(priv + 2));
        return;
    }
    int row = -1;
    for (int k = 0; k < 64 && row < 0 && r8(Dt(kRowTypes) + k) != 0xFF; k++) if (r8(Dt(kRowTypes) + k) == kSkullType) row = k;
    w16(skull + 2, kPrivShape);
    w16(priv + 2, kSkullShape);
    if (row >= 0) {
        // (the delta's own places: launchers under the wings and the body, guns at the nose prongs' tips, the flames
        // at the tail's two nozzles)
        static const float rec[19][3] = {
            { -1.20f, 0.20f, 2.00f }, { 1.20f, 0.20f, 2.00f }, { -0.70f, -0.30f, 0.50f }, { 0.70f, -0.30f, 0.50f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
            { -0.69f, -0.49f, -2.95f }, { 0.69f, -0.49f, -2.95f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
            { -0.46f, 0.31f, 3.30f }, { 0.46f, 0.31f, 3.30f }, { 0.00f, -0.40f, 0.80f } };
        write_hardpoints(Dt(kRows) + (Bit32u)row * kRowSize, rec);
    }
    wclog(1, "Privateer 2: the Skull (type %d) flies as the delta (shape %d), its hardpoints' row %d made for it; type %d as the skull", kSkullType, kPrivShape, row, kPrivType);
}

// The Kilrathi (the user, 2026-12-22: a heavy fighter "like a jalthi or at least krant" and a Dralthi, made of the
// game's own ships' pieces; "ml1b_d1 ... with the wings turned backwards is an excellent krant candidate"; the Dralthi
// "K3": ML03's lobes flattened and rounded either side of an open channel, the Krant's fuselage and canopy between).
// The game has no room for a ship more: its types' table (136), its shapes' (132) and its hardpoints' rows are full.
// So: two types the game never makes (125 and 128, fixtures' records of shape 3) become the Krant and the Dralthi,
// their records copied from two of the game's fighters (91 and 93: their flying, guns, shields, bounty); two shapes
// are freed for them (86, a decoy's second shape no type uses, and 110, the last of the twelve debris shapes: type 79
// takes the eleventh's); their files are krant_d1.iff and dralt_d1.iff in KILGEO.IFF (SPACEGEO.IFF and the two
// models), their colours kiltab.tab in KILTEX.IFF: the program's two archives' names are changed to those when both
// are on drive C.  Their hardpoints (19 places: eight launchers, eight guns, the engines' two flames, one more)
// have no row in the table: the row's finder (0x2FC37) is answered for the two types with rows kept in the
// program's unused space debug screen (image 0x49744..0x49D79: no caller, nothing points at it), where their files'
// names are too.  The Krant's places are ML1B's own (type 112's row), its wings' fore and aft turned about z = 1.3;
// the Dralthi's: three guns by the canopy (left, centre, right), the launchers at the lobes' tips, raised (the
// user's), the flames at the fuselage's tail as scaled and set back.
enum { kKrantType = 125, kDralthiType = 128, kTransportType = 132, kKrantShape = 86, kDralthiShape = 110, kTransportShape = 109, kShapes = 0xB75E4, kRowFinder = 0x2FC37,
       kLoadouts = 0xB59B0, kDeadCode = 0x49800, kDeadNames = 0x49D00 };
bool g_kilrathi = false, g_kilEverywhere = false, g_spawnLog = false;
Bit32s g_kilRow[2] = { 0, 0 };
void kilrathi_setup() {
    const char *mode = getenv("WCP2SHIPS");
    if (mode && !strcmp(mode, "classic")) return;
    if (!p2_ships_files()) return;
    const Bit32u types = Dt(kTypes);
    if ((Bit16s)r16(types + kKrantType * kTypeSize + 2) != 3 || (Bit16s)r16(types + kDralthiType * kTypeSize + 2) != 3
        || (Bit16s)r16(types + 79 * kTypeSize + 2) != kDralthiShape) {
        wclog(1, "Privateer 2: the Kilrathi's types and shapes are not where they were: left alone");
        return;
    }
    static const char *const names[2] = { "krant_d1.iff", "dralt_d1.iff" };
    static const int donors[2] = { 91, 93 }, kinds[2] = { kKrantType, kDralthiType }, shapes[2] = { kKrantShape, kDralthiShape };
    // (eight launchers, eight guns, the two flames, one more: x, y, z)
    static const float rows[2][19][3] = {
        // the Krant: ML1B's own places, those on the wings turned fore and aft about z = 1.3; two guns more at the
        // nose prongs' tips and two launchers under the body (its record's donor has four guns and six launchers)
        { { 2.37f, -0.37f, 0.48f }, { -2.37f, -0.37f, 0.48f }, { 1.50f, -0.12f, 1.11f }, { -1.50f, -0.12f, 1.11f }, { 0.40f, -0.10f, 0.50f }, { -0.40f, -0.10f, 0.50f }, { 0, 0, 0 }, { 0, 0, 0 },
          { 2.00f, -0.12f, 1.61f }, { -2.00f, -0.12f, 1.61f }, { 0.59f, 0.16f, -3.10f }, { -0.59f, 0.16f, -3.10f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
          { 0.75f, 0.00f, 3.20f }, { -0.75f, 0.00f, 3.20f }, { 0.00f, -0.12f, 0.25f } },
        // the Dralthi (the user: "the 3 gun hardpoints should be near the canopy in the front section... left center
        // right. missile hardpoints should be at the tips of the wings (raised)"); the flames at the fuselage's tail
        // (ML1B's, 80% wide, 70% long, set back 1.1)
        { { 4.20f, 0.25f, 0.00f }, { -4.20f, 0.25f, 0.00f }, { 4.20f, 0.25f, 0.60f }, { -4.20f, 0.25f, 0.60f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
          { -0.68f, 0.15f, 0.05f }, { 0.00f, 0.00f, -0.60f }, { 0.68f, 0.15f, 0.05f }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
          { 0.60f, -0.12f, 3.34f }, { -0.60f, -0.12f, 3.34f }, { 0.00f, -0.20f, 1.30f } } };
    const Bit32s rowsAt = (Bit32s)Dt(kRows), low = (Bit32s)C(kDeadCode);
    Bit32s first = -((rowsAt - low) / 228);       // (the row number, under zero, whose place is the first at or over the dead code's)
    while (rowsAt + first * 228 < low) first++;
    for (int k = 0; k < 2; k++) {
        g_kilRow[k] = first + k;
        const Bit32u row = (Bit32u)(rowsAt + g_kilRow[k] * 228), name = C(kDeadNames) + 0x20 * k;
        write_hardpoints(row, rows[k]);
        for (size_t i = 0; i <= strlen(names[k]); i++) w8(name + (Bit32u)i, (Bit8u)names[k][i]);
        // (the type: the donor's record, our shape; the donor's guns and launchers)
        const Bit32u type = types + (Bit32u)kinds[k] * kTypeSize, donor = types + (Bit32u)donors[k] * kTypeSize;
        const Bit16u nameId = r16(type);
        for (int i = 0; i < kTypeSize; i++) w8(type + i, r8(donor + i));
        w16(type + 2, (Bit16u)shapes[k]);
        (void)nameId;
        for (int i = 0; i < 54; i++) w8(Dt(kLoadouts) + (Bit32u)kinds[k] * 54 + i, r8(Dt(kLoadouts) + (Bit32u)donors[k] * 54 + i));
        // (the Dralthi's guns are three: its donor's fourth left out)
        if (kinds[k] == kDralthiType) w16(Dt(kLoadouts) + (Bit32u)kinds[k] * 54 + 2 * 13, 0xFFFF);
        // (the shape: one file, one detail)
        const Bit32u shape = Dt(kShapes) + 32 * (Bit32u)shapes[k];
        w32(shape, name);
        w32(shape + 4, 0);
        w32(shape + 8, 0);
        w32(shape + 24, 1);
    }
    w16(types + 79 * kTypeSize + 2, kTransportShape - 1);
    // (the transport: type 132, a capital ship's record no mission makes and no shape of its own, takes a cargo
    // ship's record -- type 42: no guns -- and shape 109: the debris types 78 and 79 show the tenth piece's)
    {
        const Bit32u type = types + (Bit32u)kTransportType * kTypeSize, donor = types + 42u * kTypeSize, name = C(kDeadNames) + 0x60;
        static const char file[] = "kiltr_d1.iff";
        for (size_t i = 0; i < sizeof file; i++) w8(name + (Bit32u)i, (Bit8u)file[i]);
        for (int i = 0; i < kTypeSize; i++) w8(type + i, r8(donor + i));
        w16(type + 2, (Bit16u)kTransportShape);
        for (int i = 0; i < 54; i++) w8(Dt(kLoadouts) + (Bit32u)kTransportType * 54 + i, r8(Dt(kLoadouts) + 42u * 54 + i));
        w16(types + 78 * kTypeSize + 2, kTransportShape - 1);
        const Bit32u shape = Dt(kShapes) + 32 * (Bit32u)kTransportShape;
        w32(shape, name);
        w32(shape + 4, 0);
        w32(shape + 8, 0);
        w32(shape + 24, 1);
    }
    static const char geo[] = "kilgeo.iff", texn[] = "kiltex.iff";
    for (size_t i = 0; i < sizeof geo; i++) w8(Dt(0xA0EB8) + (Bit32u)i, (Bit8u)geo[i]);
    for (size_t i = 0; i < sizeof texn; i++) w8(Dt(0xA0EC5) + (Bit32u)i, (Bit8u)texn[i]);
    g_places.push_back(C(kRowFinder));
    g_kilrathi = true;
    g_kilEverywhere = getenv("WCP2KILALL") != NULL;     // (the rigs': every nav a Kilrathi lane)
    wclog(1, "Privateer 2: the Kilrathi: the Krant is type %d (shape %d, row %d), the Dralthi type %d (shape %d, row %d); KILGEO.IFF and KILTEX.IFF the archives",
          kKrantType, kKrantShape, g_kilRow[0], kDralthiType, kDralthiShape, g_kilRow[1]);
}

// ---- two ships more to fly (the user, 2026-12-22/23: "it would be nice if we could fly the papagod Ecantona and
// Military light fighters once we get far enough on the campaign ... They would only be purchasable at the
// respective bases"; "price it 25% more" (than my 130,000 and 150,000); "Ok to not be able to buy the donor ships at
// those two places if the campaign had advanced to that point"; "Maybe it happens as soon as you team up with cis").
// The player's ship is one of the dealer's eighteen rows (d:0xA7E7C, 0x54 each; d:0x121F40 the one owned; the type
// flown = 19 + row) and nothing has room for a nineteenth: each new ship is a VARIANT of a row.  At its one place,
// once the story's stage (d:0x122D44, the save's LAND) is reached, the donor's row is the new ship's (name, price,
// figures); bought there, the word the save's PSHI chunk has to spare (d:0x121DA0, after the list of the ships on
// sale) says so; at a lift-off the player's ship is made of the new ship's type (its shape, hardpoints, handling)
// while the cockpit, the mounts and the equipment stay the row's.
enum { kDealerAvail = 0xA865C, kDealerList = 0x285FE, kDealerOpen = 0x1CCB5, kDealerBought = 0x1CF46,
       kOwnSpawned = 0x29B3E, kVariantWord = 0x121DA0, kStage = 0x122D44,
       kShipGiven = 0x175C2, kNewGame = 0x489CC, kSaleList = 0x121D54 };
struct Variant { int donor, type, place, stage; Bit32s price, speed, second, shield[3], armour; const char *name; };
// (the military light fighter, ML1B, for the Heretic's row at Hades -- the CIS's -- from the talk with Hassan in his
// office on; the Ecantona, PR2B, for the Skecis Mk II's row at Massanas, a captured ship on the smugglers' moon, from
// the escort of Hugo Carmichael on: the stages and the figures are my choices)
static const Variant kVariants[2] = {
    { 3, 112, 3, 32, 162500, 960, 470, { 100, 100, 100 }, 1150, NULL },
    { 11, 108, 16, 34, 187500, 900, 450, { 100, 100, 100 }, 1300, "Ecantona" } };
// (the user, 2026-12-22: "Very often I do fly as the Heretic. Can we somehow change the code so that if I fly as a
// heretic then the Light Fighter takes the Skecis MkOO slot during purchasing at Hades? And likewise if I land in a
// Skecis Mk II at Massanas then it takes the Heretic slot, and we swap it right in post somehow?"  The two donors'
// rows are kDonorRows; a new ship is sold in its donor's row, or -- to a pilot who flies the plain ship of that row -- in
// the other's; bought there, the ship owned is made the donor's row and the word says the rest.)
static const int kDonorRows[2] = { 3, 11 };
bool g_variants = false;
int g_rowIs[2] = { -1, -1 };          // which new ship each of the two rows shows (-1 its own)
Bit32u g_variantRow[2][kDealerRow / 4];
Bit8u g_variantAvail[2][2];           // [row][new ship]: the row on sale at the new ship's place, as the game has it
Bit32s g_variantBought = -2, g_variantAdded = -1;
Bit32u g_variantText[2] = { 0, 0 };
static int variant_owned() {
    // (which of the two the player's ship is: -1 none)
    const Bit32s word = (Bit32s)r32(Dt(kVariantWord)), own = (Bit32s)r32(Dt(kOwnShip));
    for (int k = 0; k < 2; k++) if (word == kVariants[k].donor + 1 && own == kVariants[k].donor) return k;
    return -1;
}
int variant_owned_ship() {
    const Bit32s own = (Bit32s)r32(Dt(kOwnShip));
    if (own < 0 || own >= 18) return -1;
    const int k = g_variants ? variant_owned() : -1;
    return k >= 0 ? 18 + k : (int)own;
}
static void variant_sync(bool dealer) {
    const Bit32s place = (Bit32s)r32(Dt(0x121F2C)), stage = (Bit32s)r32(Dt(kStage)), own = (Bit32s)r32(Dt(kOwnShip));
    const int owned = variant_owned();
    int want[2] = { -1, -1 }, slot[2] = { -1, -1 };
    for (int k = 0; k < 2; k++) {
        if (owned == k) want[k] = k;
        else if (place == kVariants[k].place && stage >= kVariants[k].stage) slot[k] = own == kVariants[k].donor ? 1 - k : k, want[slot[k]] = k;
    }
    const Bit32u table = r32(Dt(0x121208));
    for (int r = 0; r < 2; r++) {
        const Bit32u row = Dt(kDealer) + (Bit32u)kDonorRows[r] * kDealerRow;
        for (int k = 0; k < 2; k++)
            w8(Dt(kDealerAvail) + (Bit32u)kDonorRows[r] * 36 + (Bit32u)kVariants[k].place, slot[k] == r ? 1 : g_variantAvail[r][k]);
        if (want[r] != g_rowIs[r]) {
            g_rowIs[r] = want[r];
            for (int i = 0; i < kDealerRow / 4; i++) w32(row + 4 * i, g_variantRow[r][i]);
            if (want[r] >= 0) {
                const Variant &v = kVariants[want[r]];
                if (!v.name) w32(row, r16(Dt(kTypes) + (Bit32u)v.type * kTypeSize));
                w32(row + 20, (Bit32u)v.price);
                w32(row + 24, (Bit32u)v.speed);
                w32(row + 28, (Bit32u)v.second);
                for (int i = 0; i < 3; i++) w32(row + 32 + 4 * i, (Bit32u)v.shield[i]);
                w32(row + 44, (Bit32u)v.armour);
            }
            wclog(1, "P2 ships: the dealer's row %d is %s (place %d, stage %d, row owned %d, new ship owned %d)", kDonorRows[r],
                  want[r] >= 0 ? (want[r] ? "the Ecantona's" : "the Military Light's") : "its own", (int)place, (int)stage, (int)own, owned);
        }
        // (a name of ours: the row's own text's place in the texts' table -- d:0x121208, places from its start -- is
        // our text's while the row is the new ship's: the game's name for the type, "Papogod Ecantona", is wider
        // than the dealer's column)
        if (table) {
            const Bit32u entry = table + 4 * g_variantRow[r][0], text = C(kDeadCode) + 0x200 + 0x20 * (Bit32u)r;
            const char *name = want[r] >= 0 ? kVariants[want[r]].name : NULL;
            if (name) {
                for (size_t i = 0; i <= strlen(name); i++) w8(text + (Bit32u)i, (Bit8u)name[i]);
                if (r32(entry) != text - table) g_variantText[r] = r32(entry), w32(entry, text - table);
            } else if (r32(entry) == text - table) w32(entry, g_variantText[r]);
        }
    }
    if (dealer) for (int k = 0; k < 2; k++) if (slot[k] >= 0) {
        // (a game loaded at the place, or a row the game does not sell here: the list on sale has the row)
        const Bit32u list = Dt(kSaleList);
        const Bit32s n = (Bit32s)r32(list);
        bool there = false;
        for (Bit32s i = 1; i <= n && i <= 18; i++) if ((Bit32s)r32(list + 4 * i) == kDonorRows[slot[k]]) there = true;
        if (!there && n >= 0 && n < 18) {
            w32(list + 4 * (n + 1), (Bit32u)kDonorRows[slot[k]]), w32(list, (Bit32u)(n + 1));
            if (slot[k] != k) g_variantAdded = kDonorRows[slot[k]];
        }
    }
}
// (the dealer's pictures of a ship: a chunk of seventeen, "1.40", the count, a place and a zero for each, then each
// picture: its height 174 and width 224 as words, a zero, the left, top, right and bottom of what is drawn, and for
// each row from the top its items -- 0 the row's end, 1 n = n clear, an odd c = (c - 1) / 2 colours as they are, an
// even c = c / 2 of the next colour.  The chunk is read and unpacked by 0x51020 into its size + 0x2800 bytes; back
// in the dealer -- 0x1CD0A at its opening, 0x1D04E at another row chosen, the row at [esp + 0x2C] -- a new ship's
// row has ours written over the row's own: drawn from the game's files (p2_ship_pictures) in the nearest of the
// screen's colours.)
enum { kDealerPicA = 0x1CD0A, kDealerPicB = 0x1D04E, kPicW = 224, kPicH = 174, kPics = 17 };
std::vector<Bit8u> g_variantPacked[2][2];   // [new ship][row]
int g_variantPicsState[2][2] = { { 0, 0 }, { 0, 0 } };
static void variant_pack(const std::vector<Bit32u> &pics, std::vector<Bit8u> &out);
static void variant_picture(Bit32u buf, int k, int r) {
    static const char *const files[2] = { "ml1b_d1.iff", "pr2b_d1.iff" };
    if (g_variantPicsState[k][r] < 0 || r32(buf) != 0x30342E31u || r32(buf + 4) != kPics) return;
    // (the room: the row's own pictures' length and the unpacker's margin)
    Bit32u end = 0;
    for (int fr = 0; fr < kPics; fr++) {
        const Bit32u at = r32(buf + 8 + 8 * fr);
        if (at > 0x80000) return;
        const Bit32s rows = (Bit32s)r32(buf + at + 20) - (Bit32s)r32(buf + at + 12) + 1;
        Bit32u p = buf + at + 24;
        for (Bit32s y = 0; y < rows && p - buf < 0x80000; y++) {
            for (;;) {
                const Bit8u c = r8(p++);
                if (!c) break;
                if (c == 1 || !(c & 1)) p++; else p += (c - 1) / 2;
                if (p - buf >= 0x80000) return;
            }
        }
        end = std::max(end, p - buf);
    }
    // (ours, made once: as large as the room lets them be)
    std::vector<Bit8u> &out = g_variantPacked[k][r];
    if (!g_variantPicsState[k][r]) {
        g_variantPicsState[k][r] = -1;
        static const float sizes[] = { 98, 90, 82, 75, 68, 60 };
        for (size_t i = 0; i < sizeof sizes / sizeof sizes[0] && g_variantPicsState[k][r] < 0; i++) {
            std::vector<Bit32u> pics;
            if (!p2_ship_pictures(files[k], sizes[i], pics)) break;
            variant_pack(pics, out);
            if (out.size() <= end + 0x2000) g_variantPicsState[k][r] = 1;
        }
        if (g_variantPicsState[k][r] < 0) { wclog(1, "P2 ships: no pictures of the new ship of row %d: the row's own stay", kDonorRows[r]); return; }
    }
    if (out.size() > end + 0x2000) return;
    for (size_t i = 0; i < out.size(); i++) w8(buf + (Bit32u)i, out[i]);
    wclog(1, "P2 ships: the dealer's pictures of row %d are the new ship's (%u bytes; the row's own %u)", kDonorRows[r], (unsigned)out.size(), (unsigned)end);
}
static void variant_pack(const std::vector<Bit32u> &pics, std::vector<Bit8u> &out) {
    Bit8u dac[256][3];
    for (int i = 0; i < 256; i++) dac[i][0] = vga.dac.rgb[i].red, dac[i][1] = vga.dac.rgb[i].green, dac[i][2] = vga.dac.rgb[i].blue;
    std::map<Bit32u, Bit8u> nearest;
    out.assign(8 + 8 * kPics, 0);
    memcpy(&out[0], "1.40", 4);
    out[4] = kPics;
    for (int fr = 0; fr < kPics; fr++) {
        const Bit32u *img = &pics[(size_t)fr * kPicW * kPicH];
        int l = kPicW, t = kPicH, r = -1, b = -1;
        for (int y = 0; y < kPicH; y++) for (int x = 0; x < kPicW; x++) if (img[y * kPicW + x]) l = std::min(l, x), r = std::max(r, x), t = std::min(t, y), b = std::max(b, y);
        if (r < 0) l = t = r = b = 0;
        const Bit32u at = (Bit32u)out.size();
        for (int i = 0; i < 4; i++) out[8 + 8 * fr + i] = (Bit8u)(at >> (8 * i));
        const Bit32u head[6] = { (Bit32u)kPicH | ((Bit32u)kPicW << 16), 0, (Bit32u)l, (Bit32u)t, (Bit32u)r, (Bit32u)b };
        for (int i = 0; i < 6; i++) for (int j = 0; j < 4; j++) out.push_back((Bit8u)(head[i] >> (8 * j)));
        for (int y = t; y <= b; y++) {
            // (the row's colours)
            Bit8u row[kPicW];
            bool on[kPicW];
            int last = l - 1;
            for (int x = l; x <= r; x++) {
                const Bit32u c = img[y * kPicW + x];
                on[x] = c != 0;
                if (!c) continue;
                last = x;
                const Bit32u key = ((c >> 18) & 0x3F) << 12 | ((c >> 10) & 0x3F) << 6 | ((c >> 2) & 0x3F);
                std::map<Bit32u, Bit8u>::iterator it = nearest.find(key);
                if (it == nearest.end()) {
                    int best = 1, bestD = 1 << 30;
                    for (int i = 1; i < 255; i++) {
                        const int dr = (int)dac[i][0] - (int)((key >> 12) & 63), dg = (int)dac[i][1] - (int)((key >> 6) & 63), db = (int)dac[i][2] - (int)(key & 63);
                        const int d = 3 * dr * dr + 6 * dg * dg + db * db;
                        if (d < bestD) bestD = d, best = i;
                    }
                    it = nearest.insert(std::make_pair(key, (Bit8u)best)).first;
                }
                row[x] = it->second;
            }
            for (int x = l; x <= last;) {
                int n = 1;
                if (!on[x]) {
                    while (x + n <= last && !on[x + n] && n < 255) n++;
                    out.push_back(1); out.push_back((Bit8u)n);
                } else if (x + 2 <= last && on[x + 1] && on[x + 2] && row[x + 1] == row[x] && row[x + 2] == row[x]) {
                    while (x + n <= last && on[x + n] && row[x + n] == row[x] && n < 127) n++;
                    out.push_back((Bit8u)(2 * n)); out.push_back(row[x]);
                } else {
                    // (colours as they are, up to the next clear one or three alike)
                    while (x + n <= last && on[x + n] && n < 127
                           && !(x + n + 2 <= last && on[x + n + 1] && on[x + n + 2] && row[x + n + 1] == row[x + n] && row[x + n + 2] == row[x + n])) n++;
                    out.push_back((Bit8u)(2 * n + 1));
                    for (int i = 0; i < n; i++) out.push_back(row[x + i]);
                }
                x += n;
            }
            out.push_back(0);
        }
    }
}
void variants_setup() {
    const char *mode = getenv("WCP2SHIPS");
    if (!g_kilrathi || (mode && !strcmp(mode, "classic"))) return;
    // (the places are what we read: the row's own number in it, the purchase's store, the player's ship's maker)
    for (int k = 0; k < 2; k++) {
        const Bit32u row = Dt(kDealer) + (Bit32u)kDonorRows[k] * kDealerRow;
        if (kVariants[k].donor != kDonorRows[k] || (Bit32s)r32(row + 16) != kDonorRows[k] || r16(Dt(kTypes) + (Bit32u)(19 + kDonorRows[k]) * kTypeSize) != r32(row)) return;
        for (int i = 0; i < kDealerRow / 4; i++) g_variantRow[k][i] = r32(row + 4 * i);
        for (int j = 0; j < 2; j++) g_variantAvail[k][j] = r8(Dt(kDealerAvail) + (Bit32u)kDonorRows[k] * 36 + (Bit32u)kVariants[j].place);
    }
    if (r8(C(kDealerBought) - 5) != 0xA3 || r32(C(kDealerBought) - 4) != Dt(kOwnShip) || r8(C(kOwnSpawned) - 5) != 0xE8
        || r8(C(kDealerList) + 4) != 0x89 || r32(C(kShipGiven) - 8) != Dt(kOwnShip) || r32(C(kNewGame) - 8) != Dt(kOwnShip)) {
        wclog(1, "Privateer 2: the ship dealer is not where it was: no new ships to fly");
        return;
    }
    static const Bit32u places[] = { kDealerList, kDealerOpen, kDealerBought, kShipGiven, kNewGame, kDealerPicA, kDealerPicB };
    for (size_t i = 0; i < sizeof places / sizeof places[0]; i++) g_places.push_back(C(places[i]));
    g_variants = true;
}
bool variants_hook(Bit32u eip) {
    if (eip == C(kDealerList)) g_variantAdded = -1;
    if (eip == C(kDealerList) || eip == C(kDealerOpen)) { variant_sync(eip == C(kDealerOpen)); return true; }
    if (eip == C(kDealerBought)) {
        // (the ship bought: eax its row; the new ship if the row was shown as it -- and if that row was the other
        // donor's, the ship owned is the new ship's own donor's: its cockpit and mounts, the row the dealer shows)
        Bit32u word = 0;
        Bit32s row = (Bit32s)reg_eax;
        for (int r = 0; r < 2; r++) if (row == kDonorRows[r] && g_rowIs[r] >= 0) {
            const int donor = kVariants[g_rowIs[r]].donor;
            word = (Bit32u)donor + 1;
            if (row != donor) {
                wclog(1, "P2 ships: the new ship bought in row %d: the ship owned is row %d", (int)row, donor);
                row = donor;
                w32(Dt(kOwnShip), (Bit32u)row), w32(reg_esp + 0x2C, (Bit32u)row);
                reg_eax = (Bit32u)row;
                // (the row we put on sale for it goes from the list)
                const Bit32u list = Dt(kSaleList);
                const Bit32s n = (Bit32s)r32(list);
                for (Bit32s i = 1; i <= n && i <= 18 && g_variantAdded >= 0; i++) if ((Bit32s)r32(list + 4 * i) == g_variantAdded) {
                    for (Bit32s j = i; j < n; j++) w32(list + 4 * j, r32(list + 4 * (j + 1)));
                    w32(list, (Bit32u)(n - 1));
                    g_variantAdded = -1;
                }
            }
            break;
        }
        if (r32(Dt(kVariantWord)) != word || row != g_variantBought) wclog(1, "P2 ships: row %d bought%s", (int)row, word ? ": the new ship" : "");
        g_variantBought = row;
        w32(Dt(kVariantWord), word);
        variant_sync(false);
        return true;
    }
    if (eip == C(kDealerPicA) || eip == C(kDealerPicB)) {
        // (a row's pictures read: eax where they are)
        const Bit32s row = (Bit32s)r32(reg_esp + 0x2C);
        for (int r = 0; r < 2; r++) if (row == kDonorRows[r] && g_rowIs[r] >= 0 && reg_eax) variant_picture(reg_eax, g_rowIs[r], r);
        return true;
    }
    if (eip == C(kShipGiven) || eip == C(kNewGame)) { w32(Dt(kVariantWord), 0); return true; }
    return false;
}

// The Kilrathi jobs (the user, 2026-12-22: "one of the near space port missions could give you a mission to eliminate
// kilrathi in that area as part of the random mission selection"; "lets replace 2 generic pirate jobs. Ideally we
// increase the pool size"): the pool is increased.  A booth picks a job as a random number under 100 (0x28A5C: the
// mission's number 0x48 + 4 x that; its nav any of the 226, never the port's own neighbourhood); the job's file is
// number / 10 of a table of ten names (0x4F4D4, 0x50396), its pay and picture a table of a hundred (0x1ADE8,
// 0x1AE7E).  Jobs 100 and 101 are ours: an eleventh file (KILJOBS.IFF, made on drive C), answered at those four
// places; at the ports near the Kilrathi lanes (Leviatha, Hermes; Hades now and then) a booth's pick is by chance
// one of them.  The game's own hundred are as they were.
enum { kJobPick = 0x28A6D, kJobFileA = 0x4F4D4, kJobFileB = 0x50396, kJobIcon = 0x1ADE8, kJobPay = 0x1AE7E, kPlace = 0x121F2C,
       kFlags = 0x121098, kBoard = 0x122A08, kJobsName = kDeadNames + 0x40 };
bool g_jobs = false;
unsigned g_jobsOffered = 0;
int g_jobForce = -1;        // (the rigs': every pick this job)
static const int kJobPays[2] = { 6000, 6300 }, kJobIcons[2] = { 6, 0 };
void jobs_setup() {
    if (!g_kilrathi || !p2_jobs_file()) return;
    // (the places are the build's we know: the instructions there as read)
    if (r16(C(kJobFileA)) != 0x978B || r32(C(kJobFileA) + 2) != Dt(0xB0F74) || r16(C(kJobFileB)) != 0x938B || r8(C(kJobPick)) != 0x89
        || r8(C(kJobIcon)) != 0x8B || r32(C(kJobIcon) + 3) != Dt(0xB0AC0) || r32(C(kJobPay) + 3) != Dt(0xB0ABC)) {
        wclog(1, "Privateer 2: the booths' job tables are not where they were: no Kilrathi jobs");
        return;
    }
    static const char name[] = "kiljobs.iff";
    for (size_t i = 0; i < sizeof name; i++) w8(C(kJobsName) + (Bit32u)i, (Bit8u)name[i]);
    g_places.push_back(C(kJobPick));
    g_places.push_back(C(kJobFileA));
    g_places.push_back(C(kJobFileB));
    g_places.push_back(C(kJobIcon));
    g_places.push_back(C(kJobPay));
    g_jobs = true;
    wclog(1, "Privateer 2: the Kilrathi jobs (the booths' 101st and 102nd: KILJOBS.IFF) offered at the ports near their lanes");
}
// (true: the place was one of the jobs')
bool jobs_hook(Bit32u eip) {
    if (eip == C(kJobPick)) {
        // (edx: the pick, 0 to 99.  The place we are landed at: 17 Leviatha, 0 Hermes, 3 Hades)
        const int place = (int)r32(Dt(kPlace));
        const int chance = g_jobForce >= 0 ? 100 : place == 17 ? 40 : place == 0 ? 25 : place == 3 ? 10 : 0;
        if (rand() % 100 < chance) {
            // (ecx: the board's entry being filled; a job on an earlier entry is not picked again -- the game would
            // only pick anew, for ever were ours the only answer)
            int job = g_jobForce >= 0 ? g_jobForce : rand() % 2;
            bool on[2] = { false, false };
            for (int i = 0; i < (int)reg_ecx && i < 9; i++) {
                const Bit32u e = Dt(kBoard) + 92 * (Bit32u)i;
                const int id = (int)r32(e + 4) - 0x48 - 400;
                if (r32(e) == 3 && (id == 0 || id == 4)) on[id / 4] = true;
            }
            if (on[job]) job ^= 1;
            if (on[job]) return true;
            reg_edx = 100 + (Bit32u)job;
            // (never "done already": the game's own way of offering a done job again knows a hundred only)
            const Bit32u flag = 0x48 + 4 * (100 + (Bit32u)job) + 0xDC, at = Dt(kFlags) + 2 * (flag >> 4);
            w16(at, (Bit16u)(r16(at) & ~(1u << (flag & 15))));
            g_jobsOffered++;
        }
        return true;
    }
    if (eip == C(kJobFileA)) {
        if (reg_edi == 40) { reg_edx = C(kJobsName); reg_eip = C(kJobFileA + 6); }
        return true;
    }
    if (eip == C(kJobFileB)) {
        if (reg_ebx == 40) { reg_edx = C(kJobsName); reg_eip = C(kJobFileB + 6); }
        return true;
    }
    if (eip == C(kJobIcon)) {
        const int job = (int)reg_eax / 3 - 100;
        if (job >= 0 && job < 2) { reg_eax = (Bit32u)kJobIcons[job]; reg_eip = C(kJobIcon + 7); }
        return true;
    }
    if (eip == C(kJobPay)) {
        const int job = (int)reg_eax / 3 - 100;
        if (job >= 0 && job < 2) { reg_edx = (Bit32u)kJobPays[job]; reg_eip = C(kJobPay + 7); }
        return true;
    }
    return false;
}

// Kilrathi space (the user, 2026-12-22: "a few routes that are generally out of the way", nothing that touches the
// campaign, a "frontier" feel; "lets go with your recommendations"): two lanes no mission's script names, at the far
// side of the map -- nav points 196, 197, 198 (the game's emptiest lane: its own traffic 5 in 100) and 221 to 224 (the
// edge).  Come to one of them, the game whose traffic the nav is may make a Kilrathi patrol: Dralthi, now and then
// a Krant with them, hostile, some way off; the deeper in, the likelier.  They are traffic: told to the others,
// taken over, removed by the game when left behind.
// (their pilot is the game's own faceless one, 0x70: its comm has no picture -- 0x46FCD -- "staticky without any real
// audio", the user's wish for Kilrathi who speak no tongue of the Tri-System)
enum { kKilPilot = 0x70 };
int g_kilNav = -2;
unsigned g_kilFlight = 0, g_kilPatrols = 0;
double g_kilAt = 0;
bool g_kilDone = true;
int kil_chance(int nav) {
    switch (nav) {
    case 196: return 40; case 197: return 60; case 198: return 60;
    case 221: return 35; case 222: return 50; case 223: return 60; case 224: return 70;
    }
    return g_kilEverywhere ? 100 : 0;
}
// (the user, 2026-12-24: "Can you add occasional Kilrathi encounters up to 15 jumps away from the current lanes but
// with decreasing chances down to 0.25%".  A jump: the game's nav table (d:0xB90E0, 226 of 20 bytes: x, y, z) has
// no links of its own that we have read -- two navs under 6,000 apart are taken as a jump apart (a nav's nearest
// neighbour is 2,500 to 5,800 off, 4,300 the middle one; at 6,000 the whole map hangs together, 24 jumps deep).
// The chance in ten thousand by the jumps from the nearest lane's nav: a fifth one jump out, each jump 0.73 of the
// last, 25 -- 0.25% -- at fifteen.)
int g_kilHops[226];
bool g_kilHopsDone = false;
int kil_hops(int nav) {
    if (nav < 0 || nav >= 226) return 99;
    if (!g_kilHopsDone) {
        g_kilHopsDone = true;
        float p[226][3];
        for (int n = 0; n < 226; n++) {
            g_kilHops[n] = kil_chance(n) && !g_kilEverywhere ? 0 : 99;
            for (int k = 0; k < 3; k++) p[n][k] = (float)(Bit32s)r32(Dt(0xB90E0) + 20 * (Bit32u)n + 4 * (Bit32u)k);
        }
        if (g_kilEverywhere) { static const int lanes[7] = { 196, 197, 198, 221, 222, 223, 224 }; for (int k = 0; k < 7; k++) g_kilHops[lanes[k]] = 0; }
        for (int hop = 0; hop < 30; hop++) {
            for (int a = 0; a < 226; a++) {
                if (g_kilHops[a] != hop) continue;
                for (int c = 0; c < 226; c++) {
                    if (g_kilHops[c] <= hop + 1) continue;
                    float d2 = 0;
                    for (int k = 0; k < 3; k++) d2 += (p[a][k] - p[c][k]) * (p[a][k] - p[c][k]);
                    if (d2 < 6000.f * 6000.f) g_kilHops[c] = hop + 1;
                }
            }
        }
    }
    return g_kilHops[nav];
}
int kil_far_chance(int nav) {
    static const int kChance[16] = { 0, 2000, 1462, 1069, 781, 571, 417, 305, 223, 163, 119, 87, 64, 47, 34, 25 };
    const int hops = kil_hops(nav);
    return hops >= 1 && hops <= 15 ? kChance[hops] : 0;
}
// A Kilrathi ship's name: the game shows a ship's registration, and the sessions know a ship by it -- so each of ours
// its own: DRALTHI, KRANT or TRANSPORT and three letters and figures.  (A job's script labels its ships all alike:
// those are renamed here too, at their first frame.)
const char *kil_word(int type) { return type == kKrantType ? "KRANT" : type == kDralthiType ? "DRALTHI" : type == kTransportType ? "TRANSPORT" : NULL; }
bool kil_named(const std::string &reg, const char *word) {
    const size_t n = strlen(word);
    if (reg.compare(0, n, word) != 0 || reg[n] != ' ') return false;
    for (size_t k = n + 1; k < n + 4 && k < 12; k++) if (!isalnum((unsigned char)reg[k])) return false;
    return true;
}
std::string kil_name(int slot, const char *word) {
    static const char set[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    char b[16];
    snprintf(b, sizeof b, "%s %c%c%c", word, set[rand() % 32], set[rand() % 32], set[rand() % 32]);
    std::string reg(b);
    reg.resize(12, ' ');
    for (int k = 0; k < 12; k++) w8(obj(slot) + 4 + k, (Bit8u)reg[k]);
    return reg;
}
void kil_names() {
    for (int i = kFirstShip; i < kObjCount; i++) {
        const char *word = kil_word((Bit16s)r16(obj(i)));
        if (!word || puppet_of_slot(i) >= 0) continue;
        const std::string reg = reg_of(i);
        if (reg.compare(0, 8, "DERELICT") != 0 && !kil_named(reg, word)) kil_name(i, word);
    }
}

// A convoy (the user, 2026-12-22: "I really like the supply convoy. Ideally it would spawn pretty far away from the
// entry point (eg the player could ignore it unlike other spawns) but once engaged it would block jumps"): a
// transport or two and their escort, made far off, of a clan the game counts no enemy (its jump rule counts every
// enemy in the scene, however far: 0x3AF06) -- left alone they pass.  Come near one, or hurt one, and they are the
// Kilrathi's clan: enemies, hunting, and the game's own rule holds the jump.
struct KilShip { std::string reg; int hull; float off[3]; };
bool g_convoyHeld[kObjCount];     // (an object the convoy's, flown by us: no strategy of its own)
float g_convoyWay[3] = { 1, 0, 0 };
double g_convoyMs = 0;
std::vector<KilShip> g_convoy;
bool g_convoyEngaged = false;
unsigned g_convoys = 0, g_convoyFights = 0;
std::string g_derelict;         // (the derelict's registration here, "" none)
float g_derelictAt[3], g_derelictTurn = 0;
int g_derelictOrigin[3];
int hull_sum(int slot) { int s = 0; for (int k = 0; k < 8; k++) s += (Bit16s)r16(obj(slot) + kObjHull + 2 * k); return s; }
int slot_of_reg(const std::string &reg) {
    for (int i = kFirstShip; i < kObjCount; i++) if (r16(obj(i)) && reg_of(i) == reg) return i;
    return -1;
}
void kil_made(int tag, Bit32u eax) {
    const int slot = (int)eax;
    if (slot < kFirstShip || slot >= kObjCount) return;
    w16(obj(slot) + kObjKind, 2);       // (traffic's kind: the game takes it out when it is left 2,048 behind)
    const char *word = kil_word((Bit16s)r16(obj(slot)));
    std::string reg = reg_of(slot);
    if (tag == 2) {
        // (the derelict: nobody's enemy, no strategy of its own -- held where it lies)
        static const char name[13] = "DERELICT    ";
        for (int k = 0; k < 12; k++) w8(obj(slot) + 4 + k, (Bit8u)name[k]);
        reg = g_derelict = reg_of(slot);
    } else if (word) reg = kil_name(slot, word);
    if (g_trafficRegs.size() < 128) g_trafficRegs.push_back(reg);
    if (tag == 1 && g_convoy.size() < 16) {
        KilShip k; k.reg = reg; k.hull = hull_sum(slot);
        // (its place in the convoy: from the first made, the leading transport)
        const int lead = g_convoy.empty() ? slot : slot_of_reg(g_convoy[0].reg);
        const Bit32u n = r32(obj(slot) + kObjNode), ln = lead >= 0 ? r32(obj(lead) + kObjNode) : 0;
        for (int c = 0; c < 3; c++) k.off[c] = ram(n, 0x60) && ram(ln, 0x60) ? rf(n + kNodePos + 4 * c) - rf(ln + kNodePos + 4 * c) : 0;
        g_convoy.push_back(k);
    }
}
void kil_spawn(int type, int clan, const float at[3], int tag) {
    std::vector<Bit32u> pushed;
    for (int c = 2; c >= 0; c--) pushed.push_back(fbits(at[c]));
    pushed.push_back(0xFFFFFFFFu);
    queue_call(C(kSpawn), S(), (Bit32u)type, kKilPilot, (Bit32u)clan, pushed, kil_made, tag);
}
void kil_patrol(int dralthi, int krant) {
    const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
    const float a = (float)(rand() % 628) / 100.f, dist = 550.f + (float)(rand() % 300), up = (float)(rand() % 300) - 150.f;
    for (int k = 0; k < dralthi + krant && g_calls.size() < 40; k++) {
        const float at[3] = { rf(node + kNodePos) + cosf(a) * dist + 70.f * k, rf(node + kNodePos + 4) + up + 25.f * (k & 1),
                              rf(node + kNodePos + 8) + sinf(a) * dist + 40.f * (k / 2) };
        kil_spawn(k < dralthi ? kDralthiType : kKrantType, 4, at, 0);
    }
    g_kilPatrols++;
    wclog(1, "Privateer 2: a Kilrathi patrol at nav %d: %d Dralthi, %d Krant", g_kilNav, dralthi, krant);
}
enum { kConvoyClan = 2, kNavTable = 0xB90E0 };
// (the game's radar shows a ship within some 1,050 of ours, level distance -- measured: one 1,000 and one 1,050 off
// at its rim, one 1,100 off not shown)
static const float kConvoyNear = 950.f, kConvoyFar = 1040.f, kConvoySpeed = 10.f;
void kil_convoy(int transports, int dralthi, int krant, float dist, bool ahead = false) {
    const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
    // (ahead -- the user: "with low probability (5%) the convoy can show up right in front of the player at 500 units
    // so they have trouble not goring it": where our bow points, crossing it)
    float a = (float)(rand() % 628) / 100.f, up = (float)(rand() % 160) - 80.f;
    if (ahead) {
        a = atan2f(-rf(node + kNodeMatrix + 24 + 8), -rf(node + kNodeMatrix + 24));
        dist += 90;     // (the escort flies 90 to either side of the transports: the nearest of them is at the distance)
        up = -dist * rf(node + kNodeMatrix + 24 + 4) - 30;
    }
    const float base[3] = { rf(node + kNodePos) + cosf(a) * dist, rf(node + kNodePos + 4) + up, rf(node + kNodePos + 8) + sinf(a) * dist };
    g_convoy.clear();
    g_convoyEngaged = false;
    // (its way: across our line to it, level, turned in a little so that it passes kConvoyNear from where we came
    // in -- along the radar's rim, never to us)
    const float turn = dist > kConvoyNear && !ahead ? acosf(kConvoyNear / dist) : 0, sgn = rand() & 1 ? 1.f : -1.f;
    g_convoyWay[0] = sgn * -sinf(a) * cosf(turn) - cosf(a) * sinf(turn);
    g_convoyWay[1] = 0;
    g_convoyWay[2] = sgn * cosf(a) * cosf(turn) - sinf(a) * sinf(turn);
    const float side[3] = { g_convoyWay[2], 0, -g_convoyWay[0] };
    for (int k = 0; k < transports + dralthi + krant && g_calls.size() < 40; k++) {
        // (the transports in line astern, 140 apart; the escort either side of them, a little above)
        float at[3] = { base[0], base[1], base[2] };
        float along = 0, across = 0;
        if (k < transports) along = -140.f * k;
        else { const int e = k - transports; across = e & 1 ? 90.f : -90.f; along = 40.f - 70.f * (e / 2); at[1] += 30.f; }
        for (int c = 0; c < 3; c++) at[c] += g_convoyWay[c] * along + side[c] * across;
        kil_spawn(k < transports ? kTransportType : k < transports + dralthi ? kDralthiType : kKrantType, kConvoyClan, at, 1);
    }
    g_convoys++;
    wclog(1, "Privateer 2: a Kilrathi convoy at nav %d, %.0f off: %d transport%s, %d Dralthi, %d Krant", g_kilNav, dist, transports,
          transports == 1 ? "" : "s", dralthi, krant);
}
// The convoy each frame: engaged when a pilot's ship (ours, or another pilot's shown here) is within 450 of one of
// them, or one of them is hurt
void kil_convoy_frame() {
    memset(g_convoyHeld, 0, sizeof g_convoyHeld);
    g_markOn = false;
    if (g_convoy.empty()) return;
    const double now = PIC_FullIndex();
    const float dt = g_convoyMs > 0 && now - g_convoyMs < 500 ? (float)(now - g_convoyMs) / 1000.f : 0;
    g_convoyMs = now;
    const int me = (int)r32(S() + kPlayerIndex);
    // (flown by us: the transports always -- a cargo ship's own strategy takes it to another nav in half a minute --,
    // the escort until the convoy is engaged; the leader goes its way at 14 a second, the others keep their places)
    const float back[3] = { -g_convoyWay[0], 0, -g_convoyWay[2] }, right[3] = { back[2], 0, -back[0] };
    int lead = -1;
    bool engage = false;
    int who = me;
    for (size_t i = 0; i < g_convoy.size(); i++) {
        const int slot = slot_of_reg(g_convoy[i].reg);
        if (slot < 0) continue;
        const bool transport = (Bit16s)r16(obj(slot)) == kTransportType;
        const Bit32u n = r32(obj(slot) + kObjNode);
        if (!ram(n, 0x60)) continue;
        if (transport || !g_convoyEngaged) {
            g_convoyHeld[slot] = true;
            if (lead < 0) {
                lead = slot;
                for (int c = 0; c < 3; c++) wf(n + kNodePos + 4 * c, rf(n + kNodePos + 4 * c) + g_convoyWay[c] * kConvoySpeed * dt);
                for (int c = 0; c < 3; c++) g_convoy[i].off[c] = 0;
            } else {
                // (its place from the first of them still held; a leader lost, the next leads from where it is)
                const Bit32u ln = r32(obj(lead) + kObjNode);
                for (int c = 0; c < 3; c++) wf(n + kNodePos + 4 * c, rf(ln + kNodePos + 4 * c) + g_convoy[i].off[c]);
            }
            for (int c = 0; c < 3; c++) {
                wf(n + kNodeMatrix + 4 * c, right[c]);
                wf(n + kNodeMatrix + 12 + 4 * c, c == 1 ? 1.f : 0.f);
                wf(n + kNodeMatrix + 24 + 4 * c, back[c]);
            }
        }
        if (g_convoyEngaged) continue;
        if (hull_sum(slot) < g_convoy[i].hull) engage = true;
        g_convoy[i].hull = hull_sum(slot);
        for (int p = -1; p < (int)g_puppets.size() && !engage; p++) {
            int ship = me;
            if (p >= 0) {
                if (g_puppets[p].slot < 0 || g_puppets[p].traffic || g_puppets[p].kind != 1) continue;
                ship = g_puppets[p].slot;
            }
            const Bit32u pn = r32(obj(ship) + kObjNode);
            if (!ram(pn, 0x60)) continue;
            float d = 0;
            for (int k = 0; k < 3; k++) { const float v = rf(n + kNodePos + 4 * k) - rf(pn + kNodePos + 4 * k); d += v * v; }
            if (d < 450.f * 450.f) { engage = true; who = ship; }
        }
    }
    if (g_convoyEngaged) return;
    if (!engage) {
        // (the user: "nonverbal lights if far.  Maybe a bright flashing red on the radar.  No text though", "Bright
        // red mark sounds good.  Can be added in post": a red mark at the radar's rim, the convoy's way from us,
        // drawn over the picture by the emulator while the convoy is there and left alone.  The radar of the 640 x
        // 480 cockpit: its middle 320, 396, its rim 61 across, 41 up)
        const Bit32u mn = r32(obj(me) + kObjNode), ln = lead >= 0 ? r32(obj(lead) + kObjNode) : 0;
        if (ram(mn, 0x60) && ram(ln, 0x60)) {
            float r = 0, f = 0;
            for (int c = 0; c < 3; c++) {
                const float d = rf(ln + kNodePos + 4 * c) - rf(mn + kNodePos + 4 * c);
                r += d * rf(mn + kNodeMatrix + 4 * c);
                f -= d * rf(mn + kNodeMatrix + 24 + 4 * c);
            }
            const float h = sqrtf(r * r + f * f);
            if (h > 1) {
                for (int c = 0; c < 3; c++) g_markPos[c] = rf(ln + kNodePos + 4 * c);
                g_markX = (320. + 61. * r / h) / 640.;
                g_markY = (396. - 41. * f / h) / 480.;
                g_markOn = true;
            }
        }
        return;
    }
    g_convoyEngaged = true;
    g_convoyFights++;
    for (size_t i = 0; i < g_convoy.size(); i++) {
        const int slot = slot_of_reg(g_convoy[i].reg);
        if (slot < 0) continue;
        w16(obj(slot) + kObjClan, 4);
        if ((Bit16s)r16(obj(slot)) != kTransportType) w16(obj(slot) + kObjTarget, (Bit16u)who);
    }
    wclog(1, "Privateer 2: the Kilrathi convoy is engaged: its ships enemies now (the jump is held while they live)");
}
// The derelict (the user: "I also like the idea of the derelict"): a dead transport lying where it was left, cargo
// and wreckage adrift about it; nobody's enemy, no strategy, turning slowly
static const float kDerelictPlace[3] = { 620.f, -140.f, -760.f };
void kil_derelict(const float *place = kDerelictPlace, bool hull = true) {
    const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
    // (a fixed place of the nav: 16 * origin + place is the same for every pilot)
    // (the origin is the nav's own place of the map, in sixteens, and whoever comes to a nav comes 70 of them off it
    // on each axis: the place is from there)
    const int nav = (Bit16s)r16(obj((int)r32(S() + kPlayerIndex)) + kObjNav);
    for (int k = 0; k < 3; k++) {
        g_derelictOrigin[k] = (int)r32(S() + kOrigin + 4 * k);
        const int arrive = (nav >= 0 && nav < 226 ? (int)r32(Dt(kNavTable) + 20 * (Bit32u)nav + 4 * k) : g_derelictOrigin[k] - 70) + 70;
        g_derelictAt[k] = place[k] + 16.f * (float)(arrive - g_derelictOrigin[k]);
    }
    (void)node;
    g_derelict.clear();
    // (the hull is the game's that makes the nav's traffic, shown to the others; the containers each game's own, as
    // every pod is)
    if (hull) kil_spawn(kTransportType, 1, g_derelictAt, 2);
    // (its cargo adrift about it: the game's own containers)
    static const int things[12] = { 85, 87, 89, 86, 85, 89, 88, 86, 87, 85, 89, 88 };
    for (int k = 0; k < 12 && g_calls.size() < 40; k++) {
        const float a = 0.52f * k + 0.3f, r = 45.f + 9.f * (float)((k * 7) % 5);
        const float at[3] = { g_derelictAt[0] + cosf(a) * r, g_derelictAt[1] + 12.f * (float)((k * 5) % 7 - 3), g_derelictAt[2] + sinf(a) * r };
        std::vector<Bit32u> pushed;
        for (int c = 2; c >= 0; c--) pushed.push_back(fbits(at[c]));
        pushed.push_back(0xFFFFFFFFu);
        queue_call(C(kSpawn), S(), (Bit32u)things[k], 0xFFFFFFFFu, 1, pushed, NULL, 0);
    }
    wclog(1, "Privateer 2: the Kilrathi derelict at nav %d", g_kilNav);
}
void kil_derelict_frame() {
    if (g_derelict.empty()) {
        // (another game's derelict ours now -- the nav's traffic taken over: held where it lies)
        for (int i = kFirstShip; i < kObjCount; i++) {
            if ((Bit16s)r16(obj(i)) != kTransportType || puppet_of_slot(i) >= 0 || reg_of(i).compare(0, 8, "DERELICT") != 0) continue;
            const Bit32u n = r32(obj(i) + kObjNode);
            if (!ram(n, 0x60)) continue;
            for (int k = 0; k < 3; k++) { g_derelictAt[k] = rf(n + kNodePos + 4 * k); g_derelictOrigin[k] = (int)r32(S() + kOrigin + 4 * k); }
            g_derelict = reg_of(i);
            break;
        }
        if (g_derelict.empty()) return;
    }
    const int slot = slot_of_reg(g_derelict);
    if (slot < 0) { g_derelict.clear(); return; }
    const Bit32u node = r32(obj(slot) + kObjNode);
    if (!ram(node, 0x60)) return;
    // (listing 20 degrees, bow down a little, a turn in five minutes)
    g_derelictTurn += 6.2832f / (300.f * 43.f);
    const float c = cosf(g_derelictTurn), s = sinf(g_derelictTurn), cr = cosf(0.35f), sr = sinf(0.35f);
    const float m[9] = { c * cr, sr, -s * cr, -c * sr, cr, s * sr, s, 0, c };
    for (int k = 0; k < 9; k++) wf(node + kNodeMatrix + 4 * k, m[k]);
    for (int k = 0; k < 3; k++) wf(node + kNodePos + 4 * k, g_derelictAt[k] + 16.f * (float)(g_derelictOrigin[k] - (int)r32(S() + kOrigin + 4 * k)));
}
int kil_convoy_chance(int nav) {
    switch (nav) {
    case 196: return 25; case 197: return 35; case 198: return 30;
    case 221: return 20; case 222: return 35; case 223: return 40; case 224: return 40;
    }
    return 0;
}
void kil_frame() {
    if (!g_kilrathi) return;
    const int nav = (Bit16s)r16(obj((int)r32(S() + kPlayerIndex)) + kObjNav);
    if (nav != g_kilNav || g_flight != g_kilFlight) {
        g_kilNav = nav;
        g_kilFlight = g_flight;
        g_kilAt = PIC_FullIndex();
        g_kilDone = false;
        g_convoy.clear();
        g_derelict.clear();
    }
    // (a few seconds after we come: who makes this nav's traffic is settled by then)
    kil_names();
    kil_convoy_frame();
    kil_derelict_frame();
    if (g_kilDone || PIC_FullIndex() - g_kilAt < 5000) return;
    g_kilDone = true;
    // (the derelict lies at nav 198; a convoy may be passing a lane's nav, far off)
    if (nav == 198) kil_derelict(kDerelictPlace, g_trafficOn);
    if (!g_trafficOn) return;
    if (rand() % 100 < kil_convoy_chance(nav)) {
        const int krant = rand() % 100 < 40 ? 1 : 0;
        const bool ahead = rand() % 100 < 5;
        kil_convoy(rand() % 100 < 30 ? 2 : 1, 2, krant, ahead ? 500.f : kConvoyFar, ahead);
    }
    const int chance = kil_chance(nav), far = chance ? 0 : kil_far_chance(nav);
    if (far) {
        // (off the lanes: a small patrol, by the jumps' chance -- and never where a mission has its ships: a mission's
        // nav is the mission's)
        if (rand() % 10000 >= far) return;
        for (int i = kFirstShip; i < kObjCount; i++) {
            const int type = (Bit16s)r16(obj(i));
            if (type == kKrantType || type == kDralthiType) return;
            if (type && is_ship_type(type) && (Bit16s)r16(obj(i) + kObjNav) == nav && (Bit16s)r16(obj(i) + 0x1D0) != -1) return;
        }
        const int krant = rand() % 100 < 15 ? 1 : 0;
        wclog(1, "Privateer 2: nav %d is %d jumps from the Kilrathi lanes: a patrol by a chance of %d in 10,000", nav, kil_hops(nav), far);
        kil_patrol(krant ? 1 : 1 + rand() % 2, krant);
        return;
    }
    if (!chance || rand() % 100 >= chance) return;
    // (a job's Kilrathi are here already: no patrol on top of them)
    for (int i = kFirstShip; i < kObjCount; i++) {
        const int type = (Bit16s)r16(obj(i));
        if ((type == kKrantType || type == kDralthiType) && (Bit16s)r16(obj(i) + kObjNav) == nav) return;
    }
    const int krant = rand() % 100 < 35 ? 1 : 0;
    kil_patrol(1 + rand() % (krant ? 2 : 3), krant);
}

void p2_tick() {
    if (g_found) p2_session_tick();
    if (!g_armed) return;
    const double now = PIC_FullIndex();
    if (g_found) {
        if (now >= g_nextReportMs) {
            g_nextReportMs = now + 1000;
            if (!ram(C(kKeyImage), sizeof kKey) || memcmp(MemBase + C(kKeyImage), kKey, sizeof kKey) != 0) {
                forget("the program is gone from memory: ended");
            }
        }
        return;
    }
    if (now < g_nextScanMs) return;
    if (now > g_armedUntilMs) {
        g_armed = false;
        wclog(1, "Privateer 2: no program of the build the hooks know (17.0e) appeared within a minute of DARK.EXE: not watched");
        return;
    }
    g_nextScanMs = now + 500;
    if (!scan()) return;
    g_found = true;
    g_nextReportMs = now + 1000;
    g_places.clear();
    g_places.push_back(C(kPlayMovie));
    g_places.push_back(C(kMovieEsc));
    g_places.push_back(C(kLaunchTest));
    g_places.push_back(C(kSpaceFrame));
    g_places.push_back(C(kFlight));
    g_places.push_back(C(kFire));
    g_places.push_back(C(kBoltHit));
    g_places.push_back(C(kDamage));
    g_places.push_back(C(kStrategyNext));
    g_places.push_back(C(kMove));
    g_places.push_back(C(kKeysStick));
    g_places.push_back(C(kKeysAfter));
    g_places.push_back(C(kTraffic));
    {
        const Bit32u rets[] = { kTrafficRet0, kTrafficRet1, kTrafficRet2, kTrafficRet3, kTrafficRet4, kTrafficRet5, kTrafficRet6, kTrafficRet7 };
        for (int i = 0; i < 8; i++) {
            // (each must follow a call of the maker: a build where it does not is not this one)
            if (r8(C(rets[i]) - 5) == 0xE8 && C(rets[i]) + r32(C(rets[i]) - 4) == C(kSpawn)) g_places.push_back(C(rets[i]));
            else wclog(0, "Privateer 2: the traffic's call %d is not where it was looked for", i);
        }
    }
    if (getenv("WCP2_SHAPELOG")) g_places.push_back(C(0x3A309));
    g_spawnLog = getenv("WCP2_SPAWNLOG") != NULL;
    if (g_spawnLog) {
        g_places.push_back(C(kSpawn));
        g_places.push_back(C(kSpawn2));
        g_places.push_back(C(kDelete));
    }
    set_watch(true);
    wclog(1, "Privateer 2: the program's code at image + %08x, its data at image + %08x%s", g_codeDelta, g_dataDelta,
          g_skipMovies ? "; the films are passed by (WCP2MOVIES=0)" : "");
    ships_setup();
    kilrathi_setup();
    jobs_setup();
    variants_setup();
    { const char *c = getenv("WCP2COCKPIT"); g_cockpitOn = !(c && c[0] == '0'); }
    if (g_kilrathi && !g_spawnLog) g_places.push_back(C(kSpawn)), g_places.push_back(C(kSpawn2));
    set_watch(true);
}

std::map<Bit32u, Bit32u> g_hookHits;     // (the rigs': WCP2HOOKSTAT=1, each place's hits, told by !p2wallfps)
bool g_hookStat = false;
// Flown by the keyboard (the user, 2026-12-24: "Can we ensure full keyboard play (arorws to steer a button like space
// to shoot) works...with the appropriate key ramp-up like WC1 how we added to priv").  The game has no keyboard's way:
// its control method (data 0x121D4E) is the mouse's (0) or a joystick's (1, 2), and in the mouse's the arrows only
// turn an outside camera and the space bar does nothing (seen natively: a held arrow turned nothing, no bolt).  So
// where the game has the pointer's place as a stick's (kKeysStick) the arrows are that stick: Wing Commander's ramp,
// a ninth of the stop more every 37 ms, the stop in a third of a second, Shift the stop at once; Down climbs, as a
// stick pulled (the options' orientation turns it over as it does the mouse); the space bar is the left button for
// that frame's guns; `,` and `.` roll as they do in the game's joystick's way (4 a side).  From the first arrow the
// keys have the ship, the pointer's place ignored (a mouse left off the middle would turn for ever), until the
// mouse is moved again.  WCP2KEYS=0: the game as it is.
struct KeyAxis { int dir; double since; };
static bool g_flyHeld[8];              // up, down, left, right, space, shift, `,`, `.`
static KeyAxis g_flyX, g_flyY, g_flyRoll;
static bool g_flyKeys, g_flyTold;
static int g_flyOn = -1, g_flyMouse[2];
static Bit16u g_flyButton;
static bool g_flyButtonSet;
static double g_flyAt = -1e9;          // the flight's controls last read (kKeysStick)
static float fly_ramp(KeyAxis &a, int dir, double now) {
    if (dir != a.dir) { a.dir = dir; a.since = now; }
    if (!dir) return 0;
    int step = g_flyHeld[5] ? 9 : 1 + (int)((now - a.since) / 37.0);
    if (step > 9) step = 9;
    return dir * step / 9.f;
}
static bool fly_on() {
    if (g_flyOn < 0) { const char *e = getenv("WCP2KEYS"); g_flyOn = !(e && e[0] == '0'); }
    return g_flyOn != 0;
}
bool p2_fly_key(int kbdKey, bool pressed) {
    int k = -1;
    switch (kbdKey) {
    case KBD_up: case KBD_kp8: k = 0; break;
    case KBD_down: case KBD_kp2: k = 1; break;
    case KBD_left: case KBD_kp4: k = 2; break;
    case KBD_right: case KBD_kp6: k = 3; break;
    case KBD_space: k = 4; break;
    case KBD_leftshift: case KBD_rightshift: k = 5; break;
    case KBD_comma: k = 6; break;
    case KBD_period: k = 7; break;
    default: return false;
    }
    g_flyHeld[k] = pressed;
    // (an arrow in a flight is the stick's alone: the game's own use of it, the outside camera turned 5 degrees a
    // frame (0x33D2C), would go with every turn.  Outside a flight, and every release, the game's.)
    return pressed && k < 4 && fly_on() && PIC_FullIndex() - g_flyAt < 300;
}
static void fly_stick() {
    if (!fly_on()) return;
    const Bit32u s = reg_ebp;
    const double now = PIC_FullIndex();
    g_flyAt = now;
    const int mx = (Bit16s)r16(s + 0x140), my = (Bit16s)r16(s + 0x142);
    const int dx = (int)g_flyHeld[3] - (int)g_flyHeld[2], dy = (int)g_flyHeld[1] - (int)g_flyHeld[0];
    const int dr = (int)g_flyHeld[7] - (int)g_flyHeld[6];
    const bool any = g_flyHeld[0] || g_flyHeld[1] || g_flyHeld[2] || g_flyHeld[3] || dr;
    if (any) {
        if (!g_flyKeys && !g_flyTold) { g_flyTold = true; wclog(1, "Privateer 2: flown by the keys (the arrows the stick, ramped; the space bar the guns)"); }
        g_flyKeys = true;
        g_flyMouse[0] = mx; g_flyMouse[1] = my;
    } else if (g_flyKeys && (abs(mx - g_flyMouse[0]) > 4 || abs(my - g_flyMouse[1]) > 4)) {
        g_flyKeys = false;      // (the mouse moved: the ship is the mouse's again)
    }
    const float x = fly_ramp(g_flyX, dx, now), y = fly_ramp(g_flyY, dy, now);
    fly_ramp(g_flyRoll, dr, now);
    if (g_flyKeys) {
        // (the stops as the pointer's at the picture's edges: 240 across, 220 down)
        w16(s + 0x148, (Bit16u)(Bit16s)(x * 240));
        w16(s + 0x14A, (Bit16u)(Bit16s)(y * 220));
    }
    if (g_flyHeld[4] && !r16(s + 0x14C)) {
        g_flyButton = r16(s + 0x14C);
        g_flyButtonSet = true;
        w16(s + 0x14C, 1);
    }
}
static void fly_after() {
    const Bit32u s = reg_ebp;
    if (g_flyButtonSet) { g_flyButtonSet = false; w16(s + 0x14C, g_flyButton); }
    if (!fly_on() || !g_flyKeys || !g_flyRoll.dir) return;
    const int me = (int)r32(s + kPlayerIndex);
    if (me < 0 || me >= kObjCount) return;
    const float r = fly_ramp(g_flyRoll, g_flyRoll.dir, PIC_FullIndex());
    wf(obj(me) + 0xC4, 4.f * r);        // (0x4049C, 0x404F6: `.` is +4, `,` -4)
    wf(obj(me) + 0xC8, 0);
}

void p2_check_hooks(Bit32u eip) {
    if (!g_found) return;
    if (g_hookStat) g_hookHits[eip]++;
    if (!g_memWatch.empty()) {
        static Bit32u prev = 0;
        for (size_t i = 0; i < g_memWatch.size(); i++) {
            MemWatch &w = g_memWatch[i];
            if (w.left > 0 && memcmp(MemBase + w.lin, &w.last[0], w.len) != 0) {
                std::string was, now;
                char b[8];
                for (Bit32u k = 0; k < w.len && k < 16; k++) {
                    snprintf(b, sizeof b, "%02x", w.last[k]); was += b;
                    snprintf(b, sizeof b, "%02x", MemBase[w.lin + k]); now += b;
                }
                wclog(1, "P2 watch %s: %s -> %s by %s (now at %s; eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x; ret %s)",
                      name_of(w.lin).c_str(), was.c_str(), now.c_str(), name_of(prev).c_str(), name_of(eip).c_str(), reg_eax, reg_ebx,
                      reg_ecx, reg_edx, reg_esi, reg_edi, reg_ebp, name_of(r32(reg_esp)).c_str());
                memcpy(&w.last[0], MemBase + w.lin, w.len);
                w.left--;
            }
        }
        prev = eip;
        if (PIC_FullIndex() > g_memWatchUntil) {
            g_memWatch.clear();
            set_watch(false);
            set_watch(true);
            wclog(1, "P2 watch: over");
        }
    }
    if (!g_breaks.empty()) {
        std::map<Bit32u, int>::iterator it = g_breaks.find(eip);
        if (it != g_breaks.end() && it->second > 0) {
            it->second--;
            wclog(1, "P2 at c:%05x: eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x  stack %s %08x %08x %08x",
                  eip - g_codeDelta, reg_eax, reg_ebx, reg_ecx, reg_edx, reg_esi, reg_edi, reg_ebp, reg_esp,
                  name_of(r32(reg_esp)).c_str(), r32(reg_esp + 4), r32(reg_esp + 8), r32(reg_esp + 12));
        }
    }
    if (eip == C(kSpaceFrame)) {
        if (run_calls()) return;
        g_frames++;
        g_lastFrameMs = PIC_FullIndex();
        cockpit_frame();
        bot_frame();
        brain_dice();
        brain_frame();
        puppets_frame();
        near_frame();
        aim_frame();
    kil_frame();
        run_calls();
        return;
    }
    if (g_jobs && jobs_hook(eip)) return;
    if (g_variants && variants_hook(eip)) return;
    if (g_variants && eip == C(kSpawn) && r32(reg_esp) == C(kOwnSpawned)) {
        // (the player's own ship made at a lift-off: of the new ship's type)
        const int k = variant_owned();
        if (k >= 0) {
            wclog(1, "P2 ships: the player's ship is made of type %d (the row's is %d)", kVariants[k].type, (int)(Bit16s)reg_edx);
            reg_edx = (Bit32u)kVariants[k].type;
        }
    }
    if (g_kilrathi && (eip == C(kSpawn) || eip == C(kSpawn2))) {
        // (a Kilrathi ship made by anybody -- a job's script too -- has the faceless pilot: no comm of theirs)
        const int type = (int)(Bit16s)reg_edx;
        if (type == kKrantType || type == kDralthiType || type == kTransportType) reg_ebx = kKilPilot;
        if (!g_spawnLog) return;
    }
    if (g_kilrathi && eip == C(kRowFinder)) {
        // (the hardpoints' row of a type: edx the type; ours answered here)
        const int type = (int)reg_edx;
        if (type == kKrantType || type == kDralthiType) {
            reg_eax = (Bit32u)g_kilRow[type == kDralthiType];
            reg_eip = r32(reg_esp);
            reg_esp += 4;
        }
        return;
    }
    if (eip == C(0x3A309)) {
        // (WCP2_SHAPELOG=1: every shape's file loaded: the shape, the detail, the file)
        char name[20]; for (int k = 0; k < 19; k++) name[k] = (char)r8(reg_ebx + k); name[19] = 0;
        wclog(1, "P2 shape %d detail %d loaded: %s", (int)r32(reg_esp + 4), (int)reg_ebp, name);
        return;
    }
    if (eip == C(kSpawn) || eip == C(kSpawn2) || eip == C(kDelete)) {
        // (WCP2_SPAWNLOG=1: every object made and taken out, with who asked)
        if (eip == C(kDelete)) {
            wclog(1, "P2 delete: object %d (type %d) by %s", (int)reg_edx, r16(obj((int)reg_edx)), name_of(r32(reg_esp)).c_str());
        } else {
            wclog(1, "P2 spawn%s: type %d pilot %d clan %d from %d at %.0f %.0f %.0f by %s%s", eip == C(kSpawn) ? "" : "2", (int)(Bit16s)reg_edx,
                  (int)(Bit16s)reg_ebx, (int)(Bit16s)reg_ecx, (int)(Bit16s)r32(reg_esp + 4), rf(reg_esp + 8), rf(reg_esp + 12), rf(reg_esp + 16),
                  name_of(r32(reg_esp)).c_str(), g_inCall ? " (ours)" : "");
        }
        return;
    }
    if (eip == C(kFlight)) {
        // (a flight begun: the table is the game's own again)
        g_flight++;
        for (size_t i = 0; i < g_puppets.size(); i++) g_puppets[i].slot = -1, g_puppets[i].making = false;
        g_makingReg.clear();
        g_trafficRegs.clear();
        g_ended.clear();
        memset(g_break, 0, sizeof g_break);
        g_calls.clear();
        g_inCall = false;
        wclog(1, "Privateer 2: flight %u begins", g_flight);
        g_launchWanted = false;
        return;
    }
    if (eip == C(kStrategyNext)) {
        if (puppet_of_slot((int)reg_edi) >= 0) reg_eip = C(kStrategySkip);
        else if ((int)reg_edi >= 0 && (int)reg_edi < kObjCount && g_convoyHeld[(int)reg_edi]) reg_eip = C(kStrategySkip);
        else if (!g_derelict.empty() && (int)reg_edi >= kFirstShip && (int)reg_edi < kObjCount && (Bit16s)r16(obj((int)reg_edi)) == kTransportType
                 && reg_of((int)reg_edi) == g_derelict) reg_eip = C(kStrategySkip);
        return;
    }
    if (eip == C(kKeysStick)) { fly_stick(); return; }
    if (eip == C(kKeysAfter)) { fly_after(); return; }
    if (eip == C(kMove)) {
        const int i = (int)reg_edi;
        if (g_breakOff && i >= kFirstShip && i < kObjCount) brain_move(i);
        if (g_bot.on && i == (int)r32(S() + kPlayerIndex)) bot_move();
        if (i >= kFirstShip && i < kObjCount && g_steerType && r16(obj(i)) == g_steerType && PIC_FullIndex() < g_steerUntil) {
            for (int k = 0; k < 3; k++) wf(obj(i) + 0xC0 + 4 * k, g_steer[k]);
        }
        return;
    }
    if (eip == C(kFire)) {
        // (a real ship of ours fires: told; a copy's bolt is our own call)
        const int shooter = (int)reg_edx;
        brain_event("F", shooter);
        if (shooter >= kFirstShip && shooter < kObjCount && puppet_of_slot(shooter) < 0 && g_shotsOut.size() < 256) {
            P2ShotEv ev;
            ev.reg = reg_of(shooter);
            ev.type = (int)(Bit16s)reg_ebx;
            for (int k = 0; k < 3; k++) ev.off[k] = rf(reg_esp + 4 + 4 * k);
            g_shotsOut.push_back(ev);
        }
        return;
    }
    if (eip == C(kDamage)) {
        // Damage about to be taken by an object.  A copy takes none here: its own machine's game decides what its
        // ship takes (a bump: both games see it, each takes its own ship's) -- but a real missile of ours on a copy
        // is ours to tell, as a bolt is; and a copy of a missile strikes nothing.
        if (g_inCall && g_call.fn == C(kDamage)) return;        // (a hit told to us, taken now)
        const int target = (int)reg_edx;
        if (target == (int)r32(S() + kPlayerIndex)) brain_event("H", target);
        if (g_bot.on && target == (int)r32(S() + kPlayerIndex)) { g_bot.calls++; g_bot.damage += (int)(Bit32s)reg_ebx; }
        // (the bumps counted: the two calls of the ships' collisions, 0x392ED and 0x3933A; ours: with our own ship)
        if (r32(reg_esp) == C(kBumpRetA) || r32(reg_esp) == C(kBumpRetB)) {
            g_bumps++;
            const int me = (int)r32(S() + kPlayerIndex);
            const int a = (int)r32(reg_esp + 4 + 0x8C + 4), b = (int)r32(reg_esp + 4 + 0x94 + 4);
            if (a == me || b == me) g_bumpsOurs++;
        }
        const bool missile = r32(reg_esp) == C(kMissileHitRet);
        const int by = missile ? (int)((reg_edi - (S() + kObjects)) / kObjSize) : -1;
        const int targetPuppet = puppet_of_slot(target), byPuppet = by >= 0 ? puppet_of_slot(by) : -1;
        if (targetPuppet < 0 && byPuppet < 0) return;
        if (missile && byPuppet < 0 && targetPuppet >= 0 && g_hitsOut.size() < 256) {
            P2HitEv ev;
            ev.seat = g_puppets[targetPuppet].seat;
            ev.target = g_puppets[targetPuppet].reg;
            const int from = (Bit16s)r16(obj(by) + 0x2E);
            ev.shooter = from >= kFirstShip && from < kObjCount ? reg_of(from) : reg_of(by);
            ev.damage = (int)(Bit16s)reg_ebx;
            ev.side = (int)(reg_ecx & 0xFF);
            g_hitsOut.push_back(ev);
            g_forwarded++;
        } else {
            g_skippedDamage++;
        }
        reg_eax = 0;
        reg_eip = r32(reg_esp);
        reg_esp += 4;
        return;
    }
    if (eip == C(kBoltHit)) {
        const Bit32u bolt = reg_edi;
        const int shooter = (Bit16s)r16(bolt + 8), target = (int)r32(reg_esp + 0x94);
        const int shooterPuppet = puppet_of_slot(shooter), targetPuppet = puppet_of_slot(target);
        if (shooterPuppet < 0 && targetPuppet < 0) return;     // (both real here: the game's own)
        // (our own guns on another pilot's own ship: nothing, unless the room is one where pilots can hurt each other)
        const bool spared = shooterPuppet < 0 && shooter == (int)r32(S() + kPlayerIndex) && g_puppets[targetPuppet].pilot_ship && !g_friendlyFire;
        if (spared) {
            g_spared++;
        } else if (shooterPuppet < 0 && g_hitsOut.size() < 256) {
            // (our bolt on another machine's ship: its machine takes the damage)
            P2HitEv ev;
            ev.seat = g_puppets[targetPuppet].seat;
            ev.target = g_puppets[targetPuppet].reg;
            ev.shooter = reg_of(shooter);
            ev.damage = (Bit16s)r16(Dt(kBoltDamage) + (Bit32u)((Bit16s)r16(bolt) - 0x39) * 12);
            ev.side = r8(reg_esp + 0xA8);
            g_hitsOut.push_back(ev);
            g_hitsTold++;
        } else {
            g_replicaHits++;    // (a copy's bolt: seen to strike, hurting nothing: its own machine's bolt decides)
        }
        // the bolt ended as the game ends it, nothing taken here
        w16(bolt, 0);
        w8(r32(bolt + 4) + 0x12, 0);
        reg_eip = C(kBoltHitNext);
        return;
    }
    if (eip == C(kTraffic)) {
        // (this nav's traffic another pilot's game's: none made here)
        if (!g_trafficOn && reg_edx) {
            reg_edx = 0;
            g_trafficSkipped++;
        }
        return;
    }
    if (eip == C(kTrafficRet0) || eip == C(kTrafficRet1) || eip == C(kTrafficRet2) || eip == C(kTrafficRet3) || eip == C(kTrafficRet4)
        || eip == C(kTrafficRet5) || eip == C(kTrafficRet6) || eip == C(kTrafficRet7)) {
        const int slot = (int)reg_eax;
        if (slot >= kFirstShip && slot < kObjCount && g_trafficRegs.size() < 128) g_trafficRegs.push_back(reg_of(slot));
        return;
    }
    if (eip == C(kPlayMovie)) {
        char name[64] = "";
        for (int i = 0; i < 63 && r8(reg_eax + i); i++) name[i] = (char)r8(reg_eax + i), name[i + 1] = 0;
        wclog(2, "Privateer 2: film '%s' (%d, %d) asked from %s%s", name, (int)reg_edx, (int)reg_ebx, name_of(r32(reg_esp)).c_str(),
              g_skipMovies ? ": passed by" : "");
    } else if (eip == C(kLaunchTest)) {
        if (g_launchWanted) {       // (the rig's !p2launch: off this planet, wherever its way out is)
            g_launchWanted = false;
            // (as the rooms' lift-off does, 0x1404F: at a place of kind 0x23 the plot's mission is started first)
            reg_esp -= 4;
            w32(reg_esp, C(kLaunchTest));
            reg_eip = C(0x10B76);
            if (r32(Dt(0x121F2C)) == 0x23) {
                w32(Dt(0xE5A2C), r32(Dt(0x1211A4)));
                reg_esp -= 4;
                w32(reg_esp, C(0x10B76));
                reg_eip = C(0x17B98);
            }
            reg_eax = 0;
            wclog(1, "Privateer 2: the rig lifts off");
            return;
        }
    } else if (eip == C(kMovieEsc)) {
        // (the film ended as the player's Esc ends it: opened and closed as ever, its frames not shown)
        if (g_skipMovies) reg_eax |= 1;
    }
}

// Key-script aids:
//   !p2ships                             the flight's objects logged
//   !p2make=<type>:<dx>:<dy>:<dz>[:<s>]  a puppet of that type made that far from our own ship, kept that long
//   !p2aim=<type>:<seconds>              our ship kept turned at the nearest object of that type (a rig's gunnery)
//   !p2spawn=<type>:<clan>:<dx>:<dy>:<dz> a real ship of our game made that far from our own
//   !p2nav=<n>                           our ship bound for nav n
//   !p2watch=<d|l>:<address>:<len>:<secs>[:<times>]   who writes that memory (every instruction checked meanwhile)
//   !p2bp=<image address>[:<times>]      the registers logged when the code there is reached (default 8 times)
//   !p2dump=<name>                       the data object (and the BSS after it) to WCNET_DUMP_DIR/<name>.bin
//   !p2mem=<name>:<linear>:<length>      any memory, by linear address (hex)
//   !p2r=<image data address>[:<dwords>] dwords logged
//   !p2w=<image data address>:<hex>      a dword written
bool p2_script_item(const std::string &item, double t) {
    if (item.compare(0, 3, "!p2") != 0) return false;
    if (!g_found) {
        wclog(1, "key script %.1fs: %s: Privateer 2's program is not found", t, item.c_str());
        return true;
    }
    if (item == "!p2ships") {
        log_ships(t);
        return true;
    }
    if (item == "!p2launch") {
        g_launchWanted = true;      // !p2launch: at a planet, the lift-off (as the way out's double click does)
        return true;
    }
    if (item == "!p2slots") {
        // !p2slots: the mission slots (d:0x12122C, 0x224 each: +0, +4 running, +8 its number * 4) and the plot's place
        for (int k = 0; k < 6; k++) {
            const Bit32u a = Dt(0x12122C) + 0x224 * k;
            if (!r32(a + 4) && (Bit32s)r32(a + 8) == -1) continue;
            wclog(1, "key script %.1fs: P2 slot %d: %d run %d number %d (%d) %d %d %d %d; flags %04x %04x %04x %04x", t, k,
                  (int)r32(a), (int)r32(a + 4), (int)r32(a + 8), (int)r32(a + 8) / 4, (int)r32(a + 0xC), (int)r32(a + 0x10),
                  (int)r32(a + 0x14), (int)r32(a + 0x18), r16(a + 0x20), r16(a + 0x22), r16(a + 0x24), r16(a + 0x26));
        }
        wclog(1, "key script %.1fs: P2 plot: e5a20 %d %d, e4cb0 %x, 121198 %d, 121460 %d", t, (Bit16s)r16(Dt(0xE5A20)),
              (Bit16s)r16(Dt(0xE5A22)), r32(Dt(0xE4CB0)), (int)r32(Dt(0x121198)), (int)r32(Dt(0x121460)));
        return true;
    }
    if (item.compare(0, 8, "!p2make=") == 0) {
        // !p2make=<type>:<dx>:<dy>:<dz>[:<seconds>]: a puppet of that type that far from our own ship, facing as it does, kept that long
        int type = 0;
        float d[3] = { 0, 0, 0 }, secs = 10;
        sscanf(item.c_str() + 8, "%d:%f:%f:%f:%f", &type, &d[0], &d[1], &d[2], &secs);
        const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
        std::vector<P2Obj> v(1);
        v[0].reg = "TEST-00AA   ";
        v[0].type = type;
        v[0].pilot = -1;
        v[0].clan = 0;
        v[0].kind = 1;
        v[0].self = v[0].traffic = v[0].dying = false;
        memset(v[0].hull, 0, sizeof v[0].hull);
        for (int k = 0; k < 8; k++) v[0].hull[k] = 300;
        for (int k = 0; k < 9; k++) v[0].mat[k] = rf(node + kNodeMatrix + 4 * k);
        for (int k = 0; k < 3; k++) v[0].pos[k] = rf(node + kNodePos + 4 * k) + d[k];
        for (int k = 0; k < 3; k++) v[0].origin[k] = (int)r32(S() + kOrigin + 4 * k);
        p2_show(7, v);
        Puppet *p = puppet_by_reg(v[0].reg, 7, false);
        if (p) p->wantedAt = PIC_FullIndex() + secs * 1000;
        wclog(1, "key script %.1fs: P2 puppet: type %d at %.0f %.0f %.0f", t, type, v[0].pos[0], v[0].pos[1], v[0].pos[2]);
        return true;
    }
    if (item.compare(0, 9, "!p2steer=") == 0) {
        // !p2steer=<type>:<c0>:<c4>:<c8>:<seconds>: the real ships of that type given these turn orders (their strategy's overridden)
        float secs = 3;
        sscanf(item.c_str() + 9, "%d:%f:%f:%f:%f", &g_steerType, &g_steer[0], &g_steer[1], &g_steer[2], &secs);
        g_steerUntil = PIC_FullIndex() + secs * 1000;
        return true;
    }
    if (item.compare(0, 8, "!p2weak=") == 0) {
        g_weakType = atoi(item.c_str() + 8);        // !p2weak=<type>: the real ships of that type kept at one point of shields and armour
        return true;
    }
    if (item == "!p2bolts") {
        // !p2bolts: the live bolts counted by who shot them (+8) and by their type; ours said apart
        std::map<int, int> by, types;
        const int me = (int)r32(S() + kPlayerIndex);
        int live = 0;
        for (int n = 0; n < 200; n++) {
            const Bit32u bo = S() + 0x22E08 + 0x1C * (Bit32u)n;
            if (!r16(bo)) continue;
            live++;
            by[(Bit16s)r16(bo + 8)]++;
            types[r16(bo)]++;
        }
        std::string line;
        for (std::map<int, int>::const_iterator it = by.begin(); it != by.end(); ++it) { char b[32]; snprintf(b, sizeof b, " %d x%d", it->first, it->second); line += b; }
        line += "; by type:";
        for (std::map<int, int>::const_iterator it = types.begin(); it != types.end(); ++it) { char b[32]; snprintf(b, sizeof b, " %d x%d", it->first, it->second); line += b; }
        wclog(1, "key script %.1fs: P2 bolts live %d, our ship is %d; by shooter:%s", t, live, me, line.c_str());
        return true;
    }
    if (item == "!p2kilhops") {
        // !p2kilhops: each nav's jumps from the Kilrathi lanes, counted (the far encounters' chance by them)
        int count[32] = { 0 };
        for (int n = 0; n < 226; n++) count[std::min(31, kil_hops(n))]++;
        std::string line;
        for (int h = 0; h <= 24; h++) { char b[16]; snprintf(b, sizeof b, " %d", count[h]); line += b; }
        wclog(1, "key script %.1fs: P2 navs by their jumps from the Kilrathi lanes (0..24):%s; this nav %d: %d jumps, %d in 10,000", t, line.c_str(),
              g_kilNav, kil_hops(g_kilNav), kil_far_chance(g_kilNav));
        return true;
    }
    if (item.compare(0, 7, "!p2bot=") == 0) {
        float secs = 120;
        int type = 108;
        float skill = 1;
        int count = 2;
        sscanf(item.c_str() + 7, "%f:%d:%f:%d", &secs, &type, &skill, &count);
        memset(&g_bot, 0, sizeof g_bot);
        g_bot.count = std::max(1, std::min(2, count));
        g_bot.skill = std::max(0.f, std::min(1.f, skill));
        g_bot.on = true;
        g_bot.type = type;
        g_bot.target = -1;
        g_bot.start = PIC_FullIndex();
        g_bot.until = g_bot.start + secs * 1000;
        return true;
    }
    if (item.compare(0, 8, "!p2brain") == 0) {
        if (g_brainFile) fclose(g_brainFile), g_brainFile = NULL;
        if (item.size() > 9) {
            const char *dir = getenv("WCNET_DUMP_DIR");
            g_brainFile = fopen((std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(9) + ".csv").c_str(), "w");
        }
        return true;
    }
    if (item.compare(0, 8, "!p2hunt=") == 0) {
        g_huntType = atoi(item.c_str() + 8);        // !p2hunt=<type>: the real ships of that type kept after our ship (0: no more)
        return true;
    }
    if (item.compare(0, 10, "!p2follow=") == 0) {
        g_follow = atoi(item.c_str() + 10);         // !p2follow=<1|2|0>: bound for another pilot's nav (1), our mission's (2); then J
        return true;
    }
    if (item.compare(0, 7, "!p2zap=") == 0) {
        // !p2zap=<clan>[:<ms>[:<bolts>]]: the nearest ship here of that clan or above (4: the hostile ones) shot by a
        // dozen bolts of ours made beside it, every so often (0: no more)
        g_zapClan = 0;
        sscanf(item.c_str() + 7, "%d:%lf:%d", &g_zapClan, &g_zapMs, &g_zapBolts);
        g_zapBolts = std::max(1, std::min(g_zapBolts, 12));
        return true;
    }
    if (item.compare(0, 8, "!p2board") == 0) {
        // !p2board: the booths' board filled anew by the game's own routine (0x2874B: as at a landing), in a flight
        queue_call(C(0x2874B), 0, 0, 0, 0, std::vector<Bit32u>(), NULL, 0);
        return true;
    }
    if (item.compare(0, 7, "!p2job=") == 0) {
        // !p2job=<0|1|-1>: every job a booth picks from now is the Kilrathi strike (0) or sweep (1); -1 the chances again
        g_jobForce = atoi(item.c_str() + 7);
        wclog(1, "P2 jobs: forced %d (the Kilrathi jobs %s; offered so far %u; landed at place %d)", g_jobForce, g_jobs ? "on" : "off",
              g_jobsOffered, (int)r32(Dt(kPlace)));
        return true;
    }
    if (item.compare(0, 10, "!p2convoy=") == 0) {
        // !p2convoy=<transports>:<dralthi>:<krant>:<distance>: a Kilrathi convoy made now
        int tr = 1, dr = 2, kr = 0;
        float dist = 1500;
        int ahead = 0;
        sscanf(item.c_str() + 10, "%d:%d:%d:%f:%d", &tr, &dr, &kr, &dist, &ahead);
        if (g_kilrathi) kil_convoy(tr, dr, kr, dist, ahead != 0);
        return true;
    }
    if (item.compare(0, 11, "!p2derelict") == 0) {
        // !p2derelict[=<x>:<y>:<z>]: the derelict made here (at that place of the nav's)
        float at[3] = { kDerelictPlace[0], kDerelictPlace[1], kDerelictPlace[2] };
        if (item.size() > 12) sscanf(item.c_str() + 12, "%f:%f:%f", &at[0], &at[1], &at[2]);
        if (g_kilrathi) kil_derelict(at);
        return true;
    }
    if (item.compare(0, 7, "!p2kil=") == 0) {
        // !p2kil=<dralthi>:<krant>: a Kilrathi patrol made now, wherever we are (the lanes' own come by chance)
        int dr = 2, kr = 1;
        sscanf(item.c_str() + 7, "%d:%d", &dr, &kr);
        if (g_kilrathi) kil_patrol(dr, kr);
        return true;
    }
    if (item.compare(0, 8, "!p2hold=") == 0) {
        g_holdType = 0;
        sscanf(item.c_str() + 8, "%d:%f:%f:%f:%f", &g_holdType, &g_holdDist, &g_holdRate, &g_holdTilt, &g_holdUp);
        return true;
    }
    if (item.compare(0, 8, "!p2stop=") == 0) {
        g_stop = atoi(item.c_str() + 8) != 0;       // !p2stop=<1|0>: our ship's throttle held shut
        return true;
    }
    if (item.compare(0, 7, "!p2god=") == 0) {
        // !p2god=<1|0>: our ship takes no damage (the game's own invulnerability option)
        w8(Dt(kGod), (Bit8u)(atoi(item.c_str() + 7) ? 1 : 0));
        return true;
    }
    if (item.compare(0, 11, "!p2mission=") == 0) {
        // !p2mission=<n>[:<slot>]: the game's own mission starter called (0x4F455: a mission of the board's file,
        // MISSIONM.IFF, in mission slot 1 as the booth's Accept starts it; a slot from 2: MISSIONR.IFF's)
        int n = 0, slot = 1;
        sscanf(item.c_str() + 11, "%d:%d", &n, &slot);
        queue_call(C(kMissionStart), (Bit32u)(n * 4), (Bit32u)slot, 0, 0, std::vector<Bit32u>(), NULL, 0);
        wclog(1, "key script %.1fs: P2 mission %d asked in slot %d", t, n, slot);
        return true;
    }
    if (item.compare(0, 7, "!p2aim=") == 0) {
        // !p2aim=<type>:<seconds>[:c]: our ship kept turned at the nearest object of that type (c: the matrix by columns)
        float secs = 5;
        char how = 'r';
        sscanf(item.c_str() + 7, "%d:%f:%c", &g_aimType, &secs, &how);
        g_aimUntil = PIC_FullIndex() + secs * 1000;
        g_aimRows = how != 'c';
        return true;
    }
    if (item.compare(0, 12, "!p2spawnrel=") == 0) {
        // !p2spawnrel=<type>:<clan>:<right>:<up>:<ahead>: the same, that far along our ship's own axes (its matrix's
        // first row, its second, the opposite of its third)
        int type = 0, clan = 0;
        float d[3] = { 0, 0, 0 };
        sscanf(item.c_str() + 12, "%d:%d:%f:%f:%f", &type, &clan, &d[0], &d[1], &d[2]);
        const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
        std::vector<Bit32u> pushed;
        for (int k = 2; k >= 0; k--) {
            pushed.push_back(fbits(rf(node + kNodePos + 4 * k) + d[0] * rf(node + kNodeMatrix + 4 * k) + d[1] * rf(node + kNodeMatrix + 12 + 4 * k)
                                   - d[2] * rf(node + kNodeMatrix + 24 + 4 * k)));
        }
        pushed.push_back(0xFFFFFFFFu);
        queue_call(C(kSpawn), S(), (Bit32u)type, 0xFFFFFFFFu, (Bit32u)clan, pushed, NULL, 0);
        return true;
    }
    if (item.compare(0, 9, "!p2spawn=") == 0) {
        // !p2spawn=<type>:<clan>:<dx>:<dy>:<dz>[:<pilot>]: a real ship of our game made that far from our own (the game's own maker)
        int type = 0, clan = 0, pilot = -1;
        float d[3] = { 0, 0, 0 };
        sscanf(item.c_str() + 9, "%d:%d:%f:%f:%f:%d", &type, &clan, &d[0], &d[1], &d[2], &pilot);
        const Bit32u node = r32(obj((int)r32(S() + kPlayerIndex)) + kObjNode);
        std::vector<Bit32u> pushed;
        for (int k = 2; k >= 0; k--) pushed.push_back(fbits(rf(node + kNodePos + 4 * k) + d[k]));
        pushed.push_back(0xFFFFFFFFu);
        queue_call(C(kSpawn), S(), (Bit32u)type, (Bit32u)pilot, (Bit32u)clan, pushed, NULL, 0);
        wclog(1, "key script %.1fs: P2 spawn asked: type %d clan %d", t, type, clan);
        return true;
    }
    if (item.compare(0, 7, "!p2nav=") == 0) {
        // !p2nav=<n>: our ship bound for nav n (the J key jumps there)
        w16(obj((int)r32(S() + kPlayerIndex)) + kObjDest, (Bit16u)atoi(item.c_str() + 7));
        return true;
    }
    if (item.compare(0, 6, "!p2bp=") == 0) {
        unsigned a = 0;
        int times = 8;
        sscanf(item.c_str() + 6, "%x:%d", &a, &times);
        g_breaks[C(a)] = times;
        watch(C(a), true);
        exact(C(a));
        return true;
    }
    if (item.compare(0, 9, "!p2watch=") == 0) {
        // !p2watch=<d|l>:<hex address>:<length>:<seconds>[:<times>]   (d: the data image's, l: linear)
        char kind = 'd';
        unsigned a = 0, n = 4;
        double secs = 2;
        int times = 12;
        if (sscanf(item.c_str() + 9, "%c:%x:%u:%lf:%d", &kind, &a, &n, &secs, &times) >= 3) {
            MemWatch w;
            w.lin = kind == 'd' ? Dt(a) : a;
            w.len = std::min(n, 64u);
            w.left = times;
            if (ram(w.lin, w.len)) {
                w.last.assign(MemBase + w.lin, MemBase + w.lin + w.len);
                g_memWatch.push_back(w);
                g_memWatchUntil = std::max(g_memWatchUntil, PIC_FullIndex() + secs * 1000);
                memset(wc_net_watch32, 1, sizeof wc_net_watch32);
                wc_net_exact32_n = 0;
                wclog(1, "key script %.1fs: P2 watch on %s + %u for %.1f s", t, name_of(w.lin).c_str(), w.len, secs);
            }
        }
        return true;
    }
    if (item.compare(0, 11, "!p2variant=") == 0) {
        // !p2variant=<row>[:<stage>]: the ship owned is the dealer's row, the new ship of it (-1: the plain one);
        // the story's stage set too if given
        int row = -1, stage = -1;
        const int n = sscanf(item.c_str() + 11, "%d:%d", &row, &stage);
        if (n >= 1 && row >= 0) w32(Dt(kOwnShip), (Bit32u)row), w32(Dt(kVariantWord), (Bit32u)row + 1);
        else w32(Dt(kVariantWord), 0);
        if (n >= 2) w32(Dt(kStage), (Bit32u)stage);
        if (g_variants) variant_sync(false);
        wclog(1, "P2 ships: row %d owned, the word %d, stage %d", (int)r32(Dt(kOwnShip)), (int)r32(Dt(kVariantWord)), (int)r32(Dt(kStage)));
        return true;
    }
    if (item.compare(0, 11, "!p2wallfps") == 0 || item == "!p2wallfps") {
        // !p2wallfps: the flight's frames by the wall's clock -- the first call starts the count, the next reports
        // the mean and the fewest of any one second, and how much of the emulated time the wall's time was
        const double w = wall_ms();
        if (g_wallStart > 0 && g_wallSecs > 0) {
            wclog(1, "key script %.1fs: P2 wall fps: %d frames in %.1f s = %.1f a second, the fewest in one second %d; emulated %.1f s (%.0f%% of the wall's)",
                  t, g_wallFrames, (w - g_wallStart) / 1000., g_wallFrames * 1000. / (w - g_wallStart), g_wallWorst,
                  (PIC_FullIndex() - g_wallEmu) / 1000., 100. * (PIC_FullIndex() - g_wallEmu) / (w - g_wallStart));
        }
        if (g_hookStat) {
            std::vector<std::pair<Bit32u, Bit32u> > top;
            for (std::map<Bit32u, Bit32u>::const_iterator it = g_hookHits.begin(); it != g_hookHits.end(); ++it) top.push_back(std::make_pair(it->second, it->first));
            std::sort(top.rbegin(), top.rend());
            std::string line;
            for (size_t i = 0; i < top.size() && i < 12; i++) { char b[48]; snprintf(b, sizeof b, " c:%05x x%u", top[i].second - g_codeDelta, top[i].first); line += b; }
            wclog(1, "P2 hooks' hits since the last count:%s", line.c_str());
            g_hookHits.clear();
        }
        g_hookStat = getenv("WCP2HOOKSTAT") != NULL;
        g_wallStart = g_wallSec = w; g_wallEmu = PIC_FullIndex();
        g_wallFrames = g_wallWorst = g_wallSecs = g_wallThis = 0;
        return true;
    }
    if (item == "!p2hurt") {
        // !p2hurt: our ship's shields gone and a tenth of its armour (the cockpit's master warning tested)
        const int me = (int)r32(S() + kPlayerIndex);
        for (int k = 0; k < 4; k++) {
            w16(obj(me) + kObjHull + 2 * k, 0);
            w16(obj(me) + kObjHull + 8 + 2 * k, (Bit16u)((Bit16s)r16(obj(me) + kObjHull + 8 + 2 * k) * 9 / 10));
        }
        return true;
    }
    if (item == "!p2speed") {
        { const Bit32u po = obj((int)r32(S() + kPlayerIndex)); wclog(1, "key script %.1fs: our ship's +0xB0 %.3f, +0xCC %.3f, the type's +0x14 %08x", t, rf(po + 0xB0), rf(po + 0xCC), r32(Dt(kTypes) + (Bit32u)(Bit16s)r16(po) * kTypeSize + 0x14)); }
        wclog(1, "key script %.1fs: P2 speed %.1f units a second (stick %d %d, armour %d of %d, shields %d of %d, lock %d)", t, g_speed, g_stickX, g_stickY, g_hullNow, g_hullBest, g_shieldNow, g_shieldBest, (int)g_lockOn);
        return true;
    }
    if (item.compare(0, 8, "!p2dump=") == 0) {
        dump_file(item.c_str() + 8, Dt(kDataLo), std::min<Bit32u>(g_top - Dt(kDataLo), 0x200000));
        return true;
    }
    if (item.compare(0, 7, "!p2mem=") == 0) {
        char name[64];
        unsigned a = 0, n = 0;
        if (sscanf(item.c_str() + 7, "%63[^:]:%x:%x", name, &a, &n) == 3) dump_file(name, a, n);
        return true;
    }
    if (item.compare(0, 5, "!p2r=") == 0) {
        unsigned a = 0;
        int n = 4;
        sscanf(item.c_str() + 5, "%x:%d", &a, &n);
        std::string s;
        for (int i = 0; i < n && i < 32; i++) {
            char b[16];
            snprintf(b, sizeof b, " %08x", r32(Dt(a) + 4 * i));
            s += b;
        }
        wclog(1, "key script %.1fs: P2 d:%06x =%s", t, a, s.c_str());
        return true;
    }
    if (item.compare(0, 5, "!p2w=") == 0) {
        unsigned a = 0, v = 0;
        if (sscanf(item.c_str() + 5, "%x:%x", &a, &v) == 2) w32(Dt(a), v);
        return true;
    }
    return false;
}

}  // namespace wc

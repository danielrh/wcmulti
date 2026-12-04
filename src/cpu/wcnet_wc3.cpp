/*
 *  Wing Commander III: finding the program in memory, reading it, research aids (wcnet_wc3.h, docs/wc3.md).
 */
#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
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
#include "dos_inc.h"
#include "../dos/drives.h"
#include "joystick.h"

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
    // missiles: launch(hardpoint) puts the hardpoint's waiting missile in the world (aimed at its target) and makes the
    // next; the weapons system's type (+8) has the hardpoints' count at +8, its hardpoints at +0x18 (0x30 each: the
    // missiles' name at +0, 8 bytes; how many +0x10; the ship +0x28; the waiting missile +0x2C)
    kFnMissileLaunch = 0x3FFBC,
    kWpType = 0x08, kWpHardpoints = 0x18,
    kHpSize = 0x30, kHpCount = 0x10, kHpShip = 0x28, kHpMissile = 0x2C,
    kMslTarget = 0x8C,          // a missile's target: a reference, set with set(&reference, object)
    kFnRefSet = 0xC92B4,
    kFnMakeShip = 0x206F4,      // make(world, type, name, &position, &matrix, pilot record): a mission's ship, in the world
    kWorld = 0xE461C,           // (the mission's world: make's first argument)
    // a ship's pilot loads its profile, PROFILE\<the ship's name>.IFF (the path built here: format(buffer, the profiles'
    // directory, the ship's record (its name at +0), ".IFF")); none for a name the game does not know (it quits to DOS)
    kAtProfilePath = 0x4F200,
    kFnMakeObject = 0x31210,    // make(name record): an object of the class its first 8 bytes name (a missile: a hardpoint)
    // a missile in flight: its update (its class's), its type's "hits?" (the slot of a ship's collide: 1 unless the
    // other is dead; the world's contact of the two then uses the missile up), its destructor (taken out of the world);
    // its life left at +0x7C (counted down by the frame's time: at 0 its type's +0x10 blows it up)
    kFnMissileUpdate = 0x409DC, kFnMissileHits = 0x40754, kFnMissileDtor = 0x413B4,
    kMslLife = 0x7C,
    kHpKind = 0x09,             // a hardpoint's missiles' kind (a byte: the missile's +0xA4; 0x12 the mines' and dumb-fire's)
    kMslOwner = 0x74, kMslWeapons = 0x80, kMslSide = 0x70, kMslKind = 0xA4,     // (as launch sets the next missile's)
    kHpWeapons = 0x24, kObjSide = 0x70,
    kObjMethods = 0x1C,         // a world object's method table: +4 its destructor(object, 2: freed)
    // the joystick: read() times the game port (the PIT's channel 0 around each axis's bit: readings that grow with
    // the emulator's speed) into x, y, throttle, rudder (dwords) and the buttons (pressed bits) and keeps which axes
    // answered; the calibration (C:\WC3\JOY0.DAT, 16 dwords at 0x124BF8) makes steps of the readings
    kFnJoyRead = 0xBCA90,
    kJoyX = 0xF9A9C, kJoyY = 0xF9AA0, kJoyButtons = 0xF9AAC, kJoyAxes = 0xF9AAD,
    kJoyCalibration = 0x124BF8,
    kPlayerTarget = 0xE4FA4,    // our ship's target (T, L): a ship's record, 0 none
    kFnShipDtor = 0x347BC,      // a ship's destructor (taken out of the world: after its death's countdown, or at once)
    kGunShip = 0x24, kGunWeapons = 0x3C, kGunAt = 0x0C,     // a gun: its name at +0 (8), its ship, its weapons, hardpoint
    kObjPos = 0x28, kObjMat = 0x34, kObjSpeed = 0x5C,
    kObjDeath = 0x90, kObjDying = 0x7D,     // a ship blown up: +0x90 0x300 (its death's countdown), +0x7D 1
    kFnCollide = 0x31EF0,       // collide(?, ship, other): what hits a ship (a bolt, a ship), its damage and death
    kFnAutopilot = 0x25458,     // autopilot(?, 0): the player's autopilot to the next nav point (its scene, the jump)
    kFlightStatus = 0xE4638,    // the flight's status: 1 flying, 2 landed (the landing's scene sets it), others ended
    kPlayerDead = 0xE5274,      // the player's ship blown up
    kFnSave = 0x88224,          // save(slot 0..100, description): C:\000000NN.WSG and the index C:\WSG_NDX.WSG
    kFnLoad = 0x88AE0,          // load(slot): the gameflow starts again where the save was made
    kCampaignSlot = 99,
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
struct SpaceObj { std::string name; int ordinal; double seen; bool dying; };
std::map<Bit32u, SpaceObj> g_objects;   // (live objects by their name record, pruned when not seen for 2 s; at most 512)
std::map<std::string, int> g_nameCount; // (each name's ships so far this flight: the next one's ordinal)
// The AI's ships have owners (docs/wc3.md 5.7): by id "name#ordinal", the seat whose game flies that ship, decides
// its hits, fires its guns and missiles for everyone and tells its death; absent, the host's.  A guest gets the ship it
// targets (unless the host targets it), given back two seconds after it stops wanting it.  The host decides and tells
// the map in its world reports.
std::map<std::string, int> g_owners;            // (at most 256)
std::map<std::string, double> g_wantedAt;       // (the host's) a guest's ship last wanted by it
struct Claim { std::string id; double at; };
Claim g_claims[kWc3Seats];                      // (the host's) each guest's target as it last said
// A ship flown elsewhere (another's AI ship, another pilot's) as its owner reports it, drawn smoothly: its last reports
// kept (by the sender's clock), the ship drawn where they put it 100 ms before the newest one, between the two around
// that moment (no hopping: a target to follow, the ITTS a steady lead).  The drawing's clock runs on our frames and is
// pulled gently towards the newest report less 100 ms: the two emulated clocks run at their own paces (a slower
// machine's lags further every second), and reports come bunched or late; neither shows.
struct CopyReport { double t; Wc3Ship s; };
struct Copy {
    CopyReport r[12];                   // (the last reports, oldest first; at most 12)
    int n;
    double at;                          // (when the newest came, our clock)
    double drawT, drawnAt;              // (the drawing's moment by the sender's clock; when we last drew, our clock)
    int taken;                          // (research: reports taken since the last drawing)
    Copy() : n(0), at(-1e9), drawT(-1e9), drawnAt(-1e9), taken(0) {}
};
std::map<std::string, Copy> g_copies;           // (another's AI ships by id; at most 256)
std::set<std::string> g_deadIds;                // (ships their owners told dead; at most 512)
double g_autoAllowUntil = -1e9;         // (a guest's) the autopilot let through until then (the host's)
Bit32u g_flightFrames = 0;
double g_flightAt = -1e9;               // (an object last updated)
Bit32u g_wingman = 0;                   // the mission's wingman's ship (0 none): the first other pilot's
bool g_launched = false;                // (our ship has moved since the flight began)
int g_joyTold = 0;                      // (the joystick's exact readings told once)
double g_joyCheckAt = 0;
// the other pilots by seat: their ships here (the wingman's for the first, ours made for the others), their reports
struct Pilot {
    Bit32u rec;                         // its ship here (0: none yet)
    bool made;                          // (made by us, not the mission's)
    bool known, dead;
    double at;                          // (its last report)
    Wc3Ship s;
    std::string type;                   // its ship's type, as its pilot flies it
    int makeTries;
    double makeAt;
    Copy copy;                          // (its reports smoothed)
};
Pilot g_pilots[kWc3Seats];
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
    std::string str;                // (a string put on the stack above the arguments; its address the argument strArg)
    int strArg;
    std::vector<std::pair<int, int> > blobRefs;     // (more arguments pointing into str: argument, offset)
    bool (*before)(int tag);        // (may decline: the call not made)
    void (*done)(int tag, Bit32u eax);
    int tag;
};
std::deque<Call> g_calls;
struct Saved {
    bool active;
    Bit32u place, eax, ebx, ecx, edx, esi, edi, ebp, esp, flags;
    int nargs;
    Bit32u reserved;                // (the stack taken for a string argument)
} g_saved = { false, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
Bit32u g_callPlace = 0;             // (research: !w3callat=; the session's own places otherwise)
// (research: !w3ret=<eip>[:<n>]: who calls a function, its first stack words and the return chain by EBP)
Bit32u g_retAt = 0;
int g_retLeft = 0;

bool run_calls(Bit32u eip) {
    if (g_saved.active && eip == g_saved.place && reg_esp == g_saved.esp - g_saved.reserved - 4u * (Bit32u)g_saved.nargs) {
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
        Call c = g_calls.front();
        g_saved.nargs = c.nargs;
        g_saved.reserved = 0;
        if (c.before && !c.before(c.tag)) {
            g_calls.pop_front();
            g_saved.active = false;
            continue;
        }
        c = g_calls.front();        // (its before may have filled in its arguments: an object an earlier call made)
        if ((c.strArg >= 0 && c.strArg < c.nargs) || !c.blobRefs.empty()) {
            g_saved.reserved = ((Bit32u)c.str.size() + 4u) & ~3u;
            reg_esp -= g_saved.reserved;
            for (size_t i = 0; i <= c.str.size(); i++) wc3_w8(reg_esp + (Bit32u)i, i < c.str.size() ? (Bit8u)c.str[i] : 0);
            if (c.strArg >= 0 && c.strArg < c.nargs) c.args[c.strArg] = reg_esp;
            for (size_t i = 0; i < c.blobRefs.size(); i++) {
                if (c.blobRefs[i].first >= 0 && c.blobRefs[i].first < c.nargs) c.args[c.blobRefs[i].first] = reg_esp + (Bit32u)c.blobRefs[i].second;
            }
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

std::string id_of(const SpaceObj &o) {
    char n[16];
    snprintf(n, sizeof(n), "#%d", o.ordinal);
    return o.name + n;
}

int self_seat() { const int s = wc3_session_self(); return s < 0 ? 0 : s; }
int owner_of_id(const std::string &id) {
    std::map<std::string, int>::const_iterator it = g_owners.find(id);
    return it == g_owners.end() ? 0 : it->second;
}
int owner_of(Bit32u rec) {
    std::map<Bit32u, SpaceObj>::const_iterator it = g_objects.find(rec);
    return it == g_objects.end() ? 0 : owner_of_id(id_of(it->second));
}
std::string id_of_rec(Bit32u rec) {
    std::map<Bit32u, SpaceObj>::const_iterator it = g_objects.find(rec);
    return it == g_objects.end() ? std::string() : id_of(it->second);
}
Bit32u rec_of_id(const std::string &id) {
    for (std::map<Bit32u, SpaceObj>::const_iterator it = g_objects.begin(); it != g_objects.end(); ++it) {
        if (!it->second.dying && id_of(it->second) == id) return it->first;
    }
    return 0;
}

enum { kDrawBehindMs = 100 };

// (a report taken into a copy, by the sender's clock; an older one overtaken by a newer is dropped)
void copy_take(Copy &c, const Wc3Ship &s, double sentAt) {
    if (c.n && sentAt <= c.r[c.n - 1].t) return;
    if (c.n == 12) { for (int i = 1; i < 12; i++) c.r[i - 1] = c.r[i]; c.n--; }
    c.r[c.n].t = sentAt;
    c.r[c.n].s = s;
    c.n++;
    c.at = PIC_FullIndex();
    c.taken++;
}

// (two attitudes mixed: rows mixed, then made square again; a the first's share)
void mix_attitude(const Bit32s *a, const Bit32s *b, double t, Bit32s *out) {
    double r[3], f[3], u[3];
    for (int k = 0; k < 3; k++) { r[k] = a[k] * (1 - t) + b[k] * t; f[k] = a[3 + k] * (1 - t) + b[3 + k] * t; }
    const double fl = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (fl < 1) { for (int k = 0; k < 9; k++) out[k] = b[k]; return; }
    for (int k = 0; k < 3; k++) f[k] /= fl;
    const double rf = r[0] * f[0] + r[1] * f[1] + r[2] * f[2];
    for (int k = 0; k < 3; k++) r[k] -= rf * f[k];
    const double rl = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (rl < 1e-6) { for (int k = 0; k < 9; k++) out[k] = b[k]; return; }
    for (int k = 0; k < 3; k++) r[k] /= rl;
    u[0] = r[1] * f[2] - r[2] * f[1];
    u[1] = r[2] * f[0] - r[0] * f[2];
    u[2] = r[0] * f[1] - r[1] * f[0];
    for (int k = 0; k < 3; k++) {
        out[k] = (Bit32s)lround(r[k] * 256);
        out[3 + k] = (Bit32s)lround(f[k] * 256);
        out[6 + k] = (Bit32s)lround(u[k] * 256);
    }
}

// (a copy written into a ship: false, no report for 3 s)
bool copy_apply(Copy &c, Bit32u rec) {
    const double now = PIC_FullIndex();
    if (!c.n || now - c.at > 3000) return false;
    static const bool raw = getenv("WC3_NOSMOOTH") && getenv("WC3_NOSMOOTH")[0] == '1';
    const CopyReport &last = c.r[c.n - 1];
    if (raw) {
        // (research: the old way, the newest report carried on along the nose, every report a jump)
        Wc3Ship out = last.s;
        const double units = (double)last.s.speed / 256.0 * 240.0 * std::min(now - c.at, 1000.0) / 1000.0;
        for (int k = 0; k < 3; k++) out.pos[k] += (Bit32s)(units * (double)last.s.mat[3 + k] / 256.0);
        write_ship(rec, out);
        c.taken = 0;
        return true;
    }
    // the drawing's clock: our frame's time on, pulled a tenth of the way to the newest report less 100 ms
    const double want = last.t - kDrawBehindMs;
    if (c.drawnAt < -1e8 || fabs(want - c.drawT) > 1000) c.drawT = want;
    else c.drawT += (now - c.drawnAt) + 0.1 * (want - (c.drawT + (now - c.drawnAt)));
    c.drawnAt = now;
    Wc3Ship out = last.s;
    int i = c.n - 1;
    while (i > 0 && c.r[i - 1].t > c.drawT) i--;
    if (c.drawT >= last.t || c.n == 1) {
        // (past the newest: carried on at its velocity, 200 ms at most)
        const CopyReport &a = c.n > 1 ? c.r[c.n - 2] : last;
        const double span = last.t - a.t, ahead = std::min(c.drawT - last.t, 200.0);
        if (span > 1 && ahead > 0) {
            for (int k = 0; k < 3; k++) out.pos[k] += (Bit32s)lround((double)(last.s.pos[k] - a.s.pos[k]) * ahead / span);
        }
    } else if (i == 0 && c.drawT < c.r[0].t) {
        out = c.r[0].s;                                     // (before the oldest kept: the oldest)
    } else {
        const CopyReport &a = c.r[i - 1], &b = c.r[i];
        const double t = (c.drawT - a.t) / std::max(1.0, b.t - a.t);
        for (int k = 0; k < 3; k++) out.pos[k] = (Bit32s)lround(a.s.pos[k] + (double)(b.s.pos[k] - a.s.pos[k]) * t);
        mix_attitude(a.s.mat, b.s.mat, t, out.mat);
        out.speed = (Bit32s)lround(a.s.speed + (double)(b.s.speed - a.s.speed) * t);
    }
    write_ship(rec, out);
    static const char *track = getenv("WC3_TRACKLOG");
    if (track && track[0] && g_objects.count(rec) && id_of(g_objects[rec]) == track) {
        wclog(1, "wc3 copy %s taken %d behind %.0f kept %d", track, c.taken, last.t - c.drawT, c.n);
    }
    c.taken = 0;
    return true;
}

// An AI's ship: neither ours nor the other pilot's (the wingman's), one of the flight's (catalogued).
bool ai_ship(Bit32u rec) {
    if (!rec || rec == wc3_r32(kPlayerShip) || rec == g_wingman || !g_objects.count(rec)) return false;
    for (int i = 0; i < kWc3Seats; i++) if (g_pilots[i].rec == rec) return false;
    return true;
}

// A ship blown up as the game does it (collide's way for a ship not the player's: its death's countdown, its flag).
void kill_ship(Bit32u rec) {
    wc3_w32(rec + kObjDeath, 0x300);
    wc3_w8(rec + kObjDying, 1);
}

// The other machines' shots to make here: a pilot's (its ship the wingman's; where it was when it fired) or an AI
// ship's (the host's, by its id), made at that ship's next update.
struct RemoteShot { std::string shooter; std::string gun; Bit32s at[3]; bool pose; Wc3Ship s; double when; };
std::deque<RemoteShot> g_remoteShots;
unsigned g_shotsSent = 0, g_shotsMade = 0;

// The other machines' missiles to launch here, the same way (its ship's hardpoint of those missiles), at its target.
struct RemoteMissile { std::string shooter; std::string type; int kind; int hardpoint; std::string target; bool pose; Wc3Ship s; double when;
                       int seat; Bit32u serial; int authority; };

// Every missile in flight that the room shares, here: its id (the launching machine's seat and its serial there) and
// its authority (the seat whose game decides it: the pilot whose ship it was aimed at, else the host).  The authority's
// own copy flies, hits and ends as the game has it and is reported (where it is; when it is gone); everybody else's
// copy is put where those reports have it, never hits anything and never runs out by itself, and is ended when the
// authority's is gone.  (Two machines' homing would otherwise disagree: a hit on one screen, a miss on the other.)
struct Msl {
    Bit32u rec;
    int seat;
    Bit32u serial;
    int authority;
    bool reported, gone;
    Wc3Ship s, prev;
    double at, prevAt, born;
};
std::vector<Msl> g_msls;                // (at most 64)
Bit32u g_mslSerial = 0;                 // our launches' serials
Msl *msl_of(Bit32u rec) {
    for (size_t i = 0; i < g_msls.size(); i++) if (g_msls[i].rec == rec) return &g_msls[i];
    return NULL;
}
Msl *msl_by_id(int seat, Bit32u serial) {
    for (size_t i = 0; i < g_msls.size(); i++) if (g_msls[i].seat == seat && g_msls[i].serial == serial) return &g_msls[i];
    return NULL;
}
void msl_register(Bit32u rec, int seat, Bit32u serial, int authority) {
    if (!rec || msl_by_id(seat, serial)) return;
    if (g_msls.size() >= 64) g_msls.erase(g_msls.begin());     // (a list has a cap)
    Msl m;
    m.rec = rec;
    m.seat = seat;
    m.serial = serial;
    m.authority = authority;
    m.reported = m.gone = false;
    m.at = m.prevAt = -1e9;
    m.born = PIC_FullIndex();
    g_msls.push_back(m);
}
std::deque<RemoteMissile> g_remoteMissiles;
unsigned g_missilesSent = 0, g_missilesMade = 0;
// (research, WC3_MSLTRACE=1: the missiles made here followed for 12 s, each second: where, its target, how far)
struct TracedMissile { Bit32u rec; std::string name; double until, next; };
std::vector<TracedMissile> g_traced;     // (at most 8)
void trace_missiles() {
    const double now = PIC_FullIndex();
    for (size_t i = 0; i < g_traced.size();) {
        TracedMissile &t = g_traced[i];
        if (now > t.until || object_name(t.rec) != t.name) {
            wclog(1, "wc3 missile %06x: %s", (unsigned)t.rec, now > t.until ? "traced 12 s" : "gone (its record reused)");
            g_traced.erase(g_traced.begin() + (long)i);
            continue;
        }
        if (now >= t.next) {
            t.next = now + 1000;
            const Bit32u target = wc3_r32(t.rec + kMslTarget);
            double d = -1;
            if (target) {
                d = 0;
                for (int k = 0; k < 3; k++) {
                    const double e = (double)(Bit32s)wc3_r32(t.rec + kObjPos + 4 * (Bit32u)k) - (double)(Bit32s)wc3_r32(target + kObjPos + 4 * (Bit32u)k);
                    d += e * e;
                }
                d = sqrt(d);
            }
            wclog(1, "wc3 missile %06x %s at %d %d %d, launched %d, target %06x %s, %.0f away", (unsigned)t.rec, t.name.c_str(),
                  (int)wc3_r32(t.rec + kObjPos), (int)wc3_r32(t.rec + kObjPos + 4), (int)wc3_r32(t.rec + kObjPos + 8),
                  (int)wc3_r8(t.rec + 0x96), (unsigned)target, target ? object_name(target).c_str() : "-", d);
        }
        i++;
    }
}
void trace_missile(Bit32u rec) {
    if (!getenv("WC3_MSLTRACE") || !rec || g_traced.size() >= 8) return;
    TracedMissile t = { rec, object_name(rec), PIC_FullIndex() + 12000, 0 };
    g_traced.push_back(t);
}

// A flight's object about to be updated: catalogued; the flight's first frame starts the flight's state over.
void object_update(Bit32u rec) {
    const double now = PIC_FullIndex();
    if (now - g_flightAt > 2000) {
        g_objects.clear();
        g_nameCount.clear();
        g_copies.clear();
        g_deadIds.clear();
        g_owners.clear();
        g_wantedAt.clear();
        for (int i = 0; i < kWc3Seats; i++) g_claims[i] = Claim();
        g_remoteShots.clear();
        g_remoteMissiles.clear();
        g_msls.clear();
        g_flightFrames = 0;
        g_wingman = 0;
        g_launched = false;
        for (int i = 0; i < kWc3Seats; i++) {
            g_pilots[i].rec = 0;
            g_pilots[i].made = false;
            g_pilots[i].dead = false;
            g_pilots[i].makeTries = 0;
            g_pilots[i].makeAt = 0;
        }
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
            wclog(1, "wc3: flight %.1f frames/s, emulator at %.0f%% of real time, %d cycles; our heading %d %d %d", (g_flightFrames - markFrames) * 1000.0 / (now - markAt),
                  100.0 * (now - markAt) / std::max(1.0, real - markReal), (int)CPU_CycleMax, (int)(Bit32s)wc3_r32(rec + kObjMat + 12),
                  (int)(Bit32s)wc3_r32(rec + kObjMat + 16), (int)(Bit32s)wc3_r32(rec + kObjMat + 20));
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
        o.ordinal = g_nameCount[o.name]++;
        o.seen = now;
        o.dying = false;
        it = g_objects.insert(std::make_pair(rec, o)).first;
        wclog(1, "wc3: object %06x %s#%d", (unsigned)rec, o.name.c_str(), o.ordinal);
        static const bool noWingman = getenv("WC3_NOWINGMAN") && getenv("WC3_NOWINGMAN")[0] == '1';
        if (!g_wingman && wingman_name(o.name) && !noWingman) {     // (WC3_NOWINGMAN=1, a test: as a mission without one)
            g_wingman = rec;
            wclog(1, "wc3: %s is the wingman's ship: the first other pilot's", o.name.c_str());
        }
    } else {
        it->second.seen = now;
    }
    // deaths: our own ships' told (those we own), those their owners told made here
    if (!ai_ship(rec) || !wc3_session_active()) return;
    SpaceObj &o = it->second;
    const bool dying = wc3_r8(rec + kObjDying) != 0;
    if (owner_of_id(id_of(o)) == self_seat()) {
        if (dying && !o.dying) {
            o.dying = true;
            wc3_session_dead(o.name, o.ordinal);
        }
    } else if (!dying && g_deadIds.count(id_of(o))) {
        kill_ship(rec);
        o.dying = true;
        wclog(1, "wc3: %s blown up (its owner's)", id_of(o).c_str());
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

// This ship's shots (`shooter`: "" the other pilot's, else an AI ship's id), each fired from its gun of that weapon at
// the nearest hardpoint (any gun nearest if none of that weapon); a pilot's from where it was when it fired.
void make_remote_shots(Bit32u ship, const std::string &shooter) {
    if (g_remoteShots.empty()) return;
    Bit32u guns[16];
    int n = -1;
    const double now = PIC_FullIndex();
    for (std::deque<RemoteShot>::iterator it = g_remoteShots.begin(); it != g_remoteShots.end();) {
        if (now - it->when > 2000) { it = g_remoteShots.erase(it); continue; }     // (its ship never came)
        if (it->shooter != shooter) { ++it; continue; }
        const RemoteShot s = *it;
        it = g_remoteShots.erase(it);
        if (n < 0) n = ship_guns(ship, guns, 16);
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
        if (s.pose) write_ship(ship, s.s);     // (fired from where the pilot was)
        const Bit32u args[1] = { best };
        wc3_queue_call_at(kAtAfterMove, kFnGunFire, 1, args, NULL, NULL, 0);
        g_shotsMade++;
    }
}

// A ship's hardpoints (its weapons system's, at most `cap`).
int ship_hardpoints(Bit32u ship, Bit32u *out, int cap) {
    const Bit32u weapons = wc3_r32(ship + kObjWeapons);
    if (!weapons) return 0;
    const Bit32u type = wc3_r32(weapons + kWpType), first = wc3_r32(weapons + kWpHardpoints);
    if (!type || !first) return 0;
    const int n = std::min((int)std::min<Bit32u>(wc3_r32(type + 8), 64), cap);
    int got = 0;
    for (int i = 0; i < n; i++) {
        const Bit32u hp = first + kHpSize * (Bit32u)i;
        if (wc3_r32(hp + kHpShip) == ship) out[got++] = hp;
    }
    return got;
}

// A pilot's ship here: its seat (-1: not a pilot's).
int pilot_of(Bit32u rec) {
    if (!rec) return -1;
    for (int i = 0; i < kWc3Seats; i++) if (g_pilots[i].rec == rec) return i;
    return -1;
}
std::string seat_name(int seat) {
    char n[8];
    snprintf(n, sizeof(n), "@%d", seat);
    return n;
}
int seat_of_name(const std::string &n) {
    return n.size() == 2 && n[0] == '@' && n[1] >= '0' && n[1] < '0' + kWc3Seats ? n[1] - '0' : -1;
}

// A missile's target for the others: "" none, "@<seat>" a pilot's ship (ours: our seat), else a flight's ship by its id.
std::string target_name(Bit32u obj) {
    if (!obj) return "";
    if (obj == wc3_r32(kPlayerShip)) return seat_name(wc3_session_self() < 0 ? 0 : wc3_session_self());
    const int seat = pilot_of(obj);
    if (seat >= 0) return seat_name(seat);
    std::map<Bit32u, SpaceObj>::const_iterator it = g_objects.find(obj);
    return it == g_objects.end() ? "" : id_of(it->second);
}
Bit32u target_object(const std::string &name) {
    if (name.empty()) return 0;
    if (name == "@t") return wc3_r32(kPlayerTarget);     // (the aids': our own target)
    const int seat = seat_of_name(name);
    if (seat >= 0) return seat == wc3_session_self() ? wc3_r32(kPlayerShip) : g_pilots[seat].rec;
    for (std::map<Bit32u, SpaceObj>::const_iterator it = g_objects.begin(); it != g_objects.end(); ++it) {
        if (!it->second.dying && id_of(it->second) == name) return it->first;
    }
    return 0;
}

// A hardpoint of the copy's ship given the sender's missiles when it has none of them (the other pilot's ship here is
// the wingman's, its loadout not the pilot's): its name and kind written, the next missile made of them (the game's own
// make, then what launch sets on the next missile), the target set, the launch, the displaced missile destroyed (its
// destructor).  Each step a call at the ship's after-move; the steps after the make take the object it made (before).
struct MissileSwap { Bit32u hp, ship, old, made, target; char name[8], was[8]; Bit8u kind, wasKind; bool ok; int seat; Bit32u serial; int authority; };
MissileSwap g_swaps[8];
int g_swapNext = 0;
bool swap_begin(int tag) {
    MissileSwap &w = g_swaps[tag];
    for (int i = 0; i < 8; i++) { w.was[i] = (char)wc3_r8(w.hp + (Bit32u)i); wc3_w8(w.hp + (Bit32u)i, (Bit8u)w.name[i]); }
    w.wasKind = wc3_r8(w.hp + kHpKind);
    wc3_w8(w.hp + kHpKind, w.kind);
    return true;
}
void swap_made(int tag, Bit32u eax) {
    MissileSwap &w = g_swaps[tag];
    if (!eax) {
        for (int i = 0; i < 8; i++) wc3_w8(w.hp + (Bit32u)i, (Bit8u)w.was[i]);     // (the hardpoint as it was)
        wc3_w8(w.hp + kHpKind, w.wasKind);
        wclog(1, "wc3: no %.8s missile could be made here", w.name);
        return;
    }
    w.made = eax;
    w.ok = true;
    wc3_w32(w.hp + kHpMissile, eax);
    wc3_w32(eax + kMslWeapons, wc3_r32(w.hp + kHpWeapons));
    wc3_w32(eax + kMslSide, wc3_r32(w.ship + kObjSide));
    wc3_w32(eax + kMslKind, w.kind);
    trace_missile(eax);
    msl_register(eax, w.seat, w.serial, w.authority);
}
bool swap_owner(int tag) {
    MissileSwap &w = g_swaps[tag];
    if (!w.ok) return false;
    g_calls.front().args[0] = w.made + kMslOwner;
    g_calls.front().args[1] = w.ship;
    return true;
}
bool swap_target(int tag) {
    MissileSwap &w = g_swaps[tag];
    if (!w.ok || !w.target) return false;
    g_calls.front().args[0] = w.made + kMslTarget;
    g_calls.front().args[1] = w.target;
    return true;
}
bool swap_dispose(int tag) { return g_swaps[tag].ok; }
bool missile_name(const std::string &n) {
    if (n.empty() || n.size() > 8) return false;
    for (size_t i = 0; i < n.size(); i++) {
        const char c = n[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}
// This ship's missiles (`shooter` as for shots): launched from its hardpoint of that missile (the same hardpoint if it
// has them; else any loaded), its loadout kept (the sender's game counts the missiles), aimed at the sender's target.
void make_remote_missiles(Bit32u ship, const std::string &shooter) {
    if (g_remoteMissiles.empty()) return;
    const double now = PIC_FullIndex();
    for (std::deque<RemoteMissile>::iterator it = g_remoteMissiles.begin(); it != g_remoteMissiles.end();) {
        if (now - it->when > 2000) { it = g_remoteMissiles.erase(it); continue; }
        if (it->shooter != shooter) { ++it; continue; }
        const RemoteMissile m = *it;
        it = g_remoteMissiles.erase(it);
        Bit32u hps[16];
        const int n = ship_hardpoints(ship, hps, 16);
        Bit32u hp = 0;
        for (int pass = 0; pass < 3 && !hp; pass++) {
            for (int i = 0; i < n && !hp; i++) {
                if (!wc3_r32(hps[i] + kHpMissile)) continue;
                if (pass == 0 && (i != m.hardpoint || object_name(hps[i]) != m.type)) continue;
                if (pass == 1 && object_name(hps[i]) != m.type) continue;
                hp = hps[i];
            }
        }
        if (!hp) {
            wclog(1, "wc3: a %s missile of %s: no loaded hardpoint on its ship here", m.type.c_str(), shooter.c_str());
            continue;
        }
        if ((Bit32s)wc3_r32(hp + kHpCount) <= 1) wc3_w32(hp + kHpCount, 2);     // (the launch makes the next)
        if (m.pose) write_ship(ship, m.s);
        const Bit32u target = target_object(m.target);
        const Bit32u waiting = wc3_r32(hp + kHpMissile);
        if (object_name(hp) != m.type && missile_name(m.type) && m.kind >= 0 && m.kind < 64) {
            // (the sender's missiles made on this hardpoint first: the waiting one displaced, destroyed after)
            const int tag = g_swapNext;
            g_swapNext = (g_swapNext + 1) % 8;
            MissileSwap &w = g_swaps[tag];
            w.hp = hp; w.ship = ship; w.old = waiting; w.made = 0; w.target = target; w.kind = (Bit8u)m.kind; w.ok = false;
            w.seat = m.seat; w.serial = m.serial; w.authority = m.authority;
            memset(w.name, 0, sizeof(w.name));
            memcpy(w.name, m.type.data(), m.type.size());
            wclog(1, "wc3: hardpoint %d here given %s missiles (it had %s)", m.hardpoint, m.type.c_str(), object_name(hp).c_str());
            const Bit32u make[1] = { hp }, none[2] = { 0, 0 };
            wc3_queue_call_at(kAtAfterMove, kFnMakeObject, 1, make, swap_begin, swap_made, tag);
            wc3_queue_call_at(kAtAfterMove, kFnRefSet, 2, none, swap_owner, NULL, tag);
            wc3_queue_call_at(kAtAfterMove, kFnRefSet, 2, none, swap_target, NULL, tag);
            const Bit32u args[1] = { hp };
            wc3_queue_call_at(kAtAfterMove, kFnMissileLaunch, 1, args, NULL, NULL, 0);
            const Bit32u dtor = waiting ? wc3_r32(wc3_r32(waiting + kObjMethods) + 4) : 0;
            if (dtor) {
                const Bit32u kill[2] = { waiting, 2 };
                wc3_queue_call_at(kAtAfterMove, dtor, 2, kill, swap_dispose, NULL, tag);
            }
        } else {
            if (target) {
                const Bit32u ref[2] = { waiting + kMslTarget, target };
                wc3_queue_call_at(kAtAfterMove, kFnRefSet, 2, ref, NULL, NULL, 0);
            }
            const Bit32u args[1] = { hp };
            trace_missile(waiting);
            msl_register(waiting, m.seat, m.serial, m.authority);
            wc3_queue_call_at(kAtAfterMove, kFnMissileLaunch, 1, args, NULL, NULL, 0);
        }
        g_missilesMade++;
        wclog(1, "wc3: %s's %s missile launched here at %s", shooter.c_str(), m.type.c_str(),
              m.target.empty() ? "nothing" : (target ? m.target.c_str() : (m.target + " (not here)").c_str()));
    }
}

// (another's AI ship: where its owner's reports have it now, smoothed; false: none fresh)
bool apply_copy(Bit32u rec, const SpaceObj &o) {
    std::map<std::string, Copy>::iterator it = g_copies.find(id_of(o));
    return it != g_copies.end() && copy_apply(it->second, rec);
}

// (the host's) owners decided, once a frame: a guest gets the ship it targets unless the host targets it; given back
// two seconds after the guest stops wanting it, or when it leaves
void owners_think() {
    if (!wc3_session_active() || !wc3_session_host()) return;
    const double now = PIC_FullIndex();
    const std::string ours = id_of_rec(wc3_r32(kPlayerTarget));
    for (int seat = 1; seat < kWc3Seats; seat++) {
        const Claim &c = g_claims[seat];
        if (c.id.empty() || now - c.at > 1500 || !wc3_session_has_seat(seat) || c.id == ours) continue;
        const Bit32u rec = rec_of_id(c.id);
        if (!rec || !ai_ship(rec) || wc3_r8(rec + kObjDying)) continue;
        const int cur = owner_of_id(c.id);
        if (cur == seat) { g_wantedAt[c.id] = now; continue; }
        if (cur != 0 && now - g_wantedAt[c.id] < 2000) continue;     // (another guest's, still wanted)
        if (g_owners.size() >= 256) continue;                         // (a list has a cap)
        g_owners[c.id] = seat;
        g_wantedAt[c.id] = now;
        wclog(1, "wc3: %s is pilot %d's now (its target)", c.id.c_str(), seat + 1);
    }
    for (std::map<std::string, int>::iterator it = g_owners.begin(); it != g_owners.end();) {
        const bool wanted = now - g_wantedAt[it->first] < 2000 && wc3_session_has_seat(it->second);
        if (wanted && it->first != ours && rec_of_id(it->first)) { ++it; continue; }
        wclog(1, "wc3: %s is ours again (pilot %d %s)", it->first.c_str(), it->second + 1,
              it->first == ours ? "and we target it" : "no longer wants it");
        g_wantedAt.erase(it->first);
        g_owners.erase(it++);
    }
}

// Back to the place's caller as if the function had run and done nothing (at its entry: the return address on top).
void skip_function(Bit32u eax) {
    reg_eip = CPU_Pop32();
    reg_eax = eax;
}

// A pilot whose reports come (within 2 s) and whose ship lives.
bool pilot_fresh(int seat) {
    if (seat < 0 || seat >= kWc3Seats) return false;
    const Pilot &p = g_pilots[seat];
    return p.known && wc3_session_active() && PIC_FullIndex() - p.at < 2000 && !p.dead;
}

// (a pilot's ship: where its reports have it now, smoothed)
void apply_pilot(int seat, Bit32u rec) {
    if (!pilot_fresh(seat)) return;
    copy_apply(g_pilots[seat].copy, rec);
}

// A missile about to be launched from hardpoint `hp` (the game's launch, or the test aid's: its call's before, a hook
// at the entry of a function our calls enter is not run): ours and the host's AI's told and shared; the other pilots'
// ships' own and, on a guest, an AI ship's own never launch (false: skip the launch).
bool missile_launching(Bit32u hp) {
        // a missile launched: ours and the host's AI's told (its hardpoint, its target); the other pilot's ship's own and,
        // on a guest, an AI ship's own never launch (ours made for theirs do: g_saved)
        if (!hp || !wc3_session_active()) return true;
        const Bit32u ship = wc3_r32(hp + kHpShip), missile = wc3_r32(hp + kHpMissile);
        if (!missile) return true;
        Bit32u hps[16];
        const int n = ship_hardpoints(ship, hps, 16);
        int index = -1;
        for (int i = 0; i < n; i++) if (hps[i] == hp) index = i;
        const Bit32u targetRec = wc3_r32(missile + kMslTarget);
        const std::string target = target_name(targetRec);
        const int self = wc3_session_self() < 0 ? 0 : wc3_session_self();
        const int owner = targetRec && targetRec == wc3_r32(kPlayerShip) ? self : pilot_of(targetRec) >= 0 ? pilot_of(targetRec)
                        : ai_ship(targetRec) ? owner_of(targetRec) : 0;
        if (ship == wc3_r32(kPlayerShip)) {
            Wc3Ship pose;
            read_ship(ship, &pose);
            const Bit32u serial = ++g_mslSerial;
            msl_register(missile, self, serial, owner);
            wc3_session_missile("", 0, object_name(hp), wc3_r8(hp + kHpKind), index, target, &pose, serial, owner);
            trace_missile(missile);
            g_missilesSent++;
            wclog(1, "wc3: our %s missile at %s: told", object_name(hp).c_str(), target.empty() ? "nothing" : target.c_str());
        } else if (pilot_of(ship) >= 0) {
            if (pilot_fresh(pilot_of(ship)) || g_pilots[pilot_of(ship)].made) return false;
        } else if (ai_ship(ship)) {
            if (owner_of(ship) == self) {
                const SpaceObj &o = g_objects[ship];
                const Bit32u serial = ++g_mslSerial;
                msl_register(missile, self, serial, owner);
                wc3_session_missile(o.name, o.ordinal, object_name(hp), wc3_r8(hp + kHpKind), index, target, NULL, serial, owner);
                trace_missile(missile);
                g_missilesSent++;
                wclog(1, "wc3: %s's %s missile at %s: told", id_of(o).c_str(), object_name(hp).c_str(), target.empty() ? "nothing" : target.c_str());
            } else {
                return false;
            }
        }
        return true;
}

// (research: !w3dump's dumps, made in the game's own mapping)
struct PendingDump { std::string name; Bit32u off, len; };
std::vector<PendingDump> g_dumps;
void write_dumps() {
    const char *dir = getenv("WCNET_DUMP_DIR");
    for (size_t i = 0; i < g_dumps.size(); i++) {
        const PendingDump &d = g_dumps[i];
        const std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + d.name + ".bin";
        FILE *f = fopen(path.c_str(), "wb");
        if (!f) continue;
        std::vector<Bit8u> buf(std::min<Bit32u>(d.len, 0x1000000));
        for (size_t k = 0; k < buf.size(); k++) buf[k] = wc3_r8(d.off + (Bit32u)k);
        fwrite(buf.data(), 1, buf.size(), f);
        fclose(f);
        wclog(1, "wc3: dump %s: %u bytes from %06x", d.name.c_str(), (unsigned)buf.size(), (unsigned)d.off);
    }
    g_dumps.clear();
}

// (the launch aid's: its launch told and shared as the game's own are)
Bit32u g_aidHp = 0;
bool aid_launch_begin(int) { return missile_launching(g_aidHp); }

// A ship made for a pilot (the maker's call came back with it, or none).
void made_pilot(int seat, Bit32u eax) {
    Pilot &p = g_pilots[seat];
    if (!eax) {
        wclog(1, "wc3: no ship could be made for pilot %d (%s, try %d)", seat + 1, p.type.c_str(), p.makeTries);
        return;
    }
    p.rec = eax;
    p.made = true;
    const Bit32u player = wc3_r32(kPlayerShip);
    if (player) wc3_w32(eax + kObjSide, wc3_r32(player + kObjSide));     // (our side)
    write_ship(eax, p.s);
    wclog(1, "wc3: pilot %d's ship made here (%s, %06x)", seat + 1, object_name(wc3_r32(eax + 0x24) + 0x29).c_str(), (unsigned)eax);
}
void made_pilot_0(int, Bit32u eax) { made_pilot(0, eax); }
void made_pilot_1(int, Bit32u eax) { made_pilot(1, eax); }
void made_pilot_2(int, Bit32u eax) { made_pilot(2, eax); }
void made_pilot_3(int, Bit32u eax) { made_pilot(3, eax); }

// make(world, type, name, &position, &matrix, pilot record) at 0x206F4, at our ship's after-move: the type its pilot's
// without the cockpit's P (HELLCATP: HELLCAT, as the wingmen fly them; the full name if that one cannot be made), the
// name PILOTn, where its pilot's report has it.
void make_pilot(int seat) {
    Pilot &p = g_pilots[seat];
    p.makeTries++;
    p.makeAt = PIC_FullIndex() + 3000;
    std::string type = p.type.substr(0, 8);
    if (p.makeTries == 1 && type.size() > 1 && type[type.size() - 1] == 'P') type.erase(type.size() - 1);
    char name[9];
    snprintf(name, sizeof(name), "PILOT%d", seat + 1);
    std::string blob(64, '\0');
    memcpy(&blob[0], type.data(), type.size());
    memcpy(&blob[8], name, strlen(name));
    for (int i = 0; i < 3; i++) { const Bit32u v = (Bit32u)p.s.pos[i]; memcpy(&blob[16 + 4 * i], &v, 4); }
    for (int i = 0; i < 9; i++) { const Bit32u v = (Bit32u)p.s.mat[i]; memcpy(&blob[28 + 4 * i], &v, 4); }
    const Bit32u args[6] = { wc3_r32(kWorld), 0, 0, 0, 0, 0 };
    static void (*const kDone[kWc3Seats])(int, Bit32u) = { made_pilot_0, made_pilot_1, made_pilot_2, made_pilot_3 };
    wc3_queue_call_at(kAtAfterMove, kFnMakeShip, 6, args, NULL, kDone[seat], seat);
    if (!g_calls.empty() && g_calls.back().fn == kFnMakeShip) {
        g_calls.back().str = blob;
        g_calls.back().blobRefs.push_back(std::make_pair(1, 0));
        g_calls.back().blobRefs.push_back(std::make_pair(2, 8));
        g_calls.back().blobRefs.push_back(std::make_pair(3, 16));
        g_calls.back().blobRefs.push_back(std::make_pair(4, 28));
    }
    wclog(1, "wc3: a ship for pilot %d (%s) to be made", seat + 1, type.c_str());
}

// Each other pilot given its ship here, once a frame (at ours): the first one the mission's wingman's; the others (all
// of them when there is no wingman, a second into the flight) a ship made once its pilot is out of the bay.
void assign_pilots() {
    if (!wc3_session_active()) return;
    const int self = wc3_session_self();
    int first = -1;
    for (int i = 0; i < kWc3Seats && first < 0; i++) if (i != self && wc3_session_has_seat(i)) first = i;
    if (first < 0) return;
    if (g_wingman && !g_pilots[first].rec && pilot_of(g_wingman) < 0) {
        g_pilots[first].rec = g_wingman;
        g_pilots[first].made = false;
        wclog(1, "wc3: pilot %d flies the wingman's ship here (%s)", first + 1, object_name(g_wingman).c_str());
    }
    const double now = PIC_FullIndex();
    for (int i = 0; i < kWc3Seats; i++) {
        Pilot &p = g_pilots[i];
        if (i == self || p.rec || !wc3_session_has_seat(i) || !pilot_fresh(i) || !p.s.launched || p.type.empty()) continue;
        if (i == first && (g_wingman || g_flightFrames < 24)) continue;     // (the wingman's, or not known yet)
        if (p.makeTries >= 2 || now < p.makeAt || g_saved.active) continue;
        make_pilot(i);
    }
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
    c.strArg = -1;
    g_calls.push_back(c);
}

void wc3_queue_call_str(Bit32u place, Bit32u fn, int nargs, const Bit32u *args, int strArg, const std::string &str,
                        bool (*before)(int), void (*done)(int, Bit32u), int tag) {
    wc3_queue_call_at(place, fn, nargs, args, before, done, tag);
    if (!g_calls.empty() && g_calls.back().fn == fn) {
        g_calls.back().strArg = strArg;
        g_calls.back().str = str;
    }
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
    // (the session reads and writes the game's memory: only while the game's own code runs, its pages mapped; in the
    // extender's or DOS's code the same linear addresses are other memory)
    if (g_found && SegValue(cs) == g_cs && cpu.pmode && !GETFLAG(VM)) wc3_session_tick();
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
    wc_net_watch32[kFnMissileLaunch & 0xFFFF] = true;
    wc_net_watch32[kFnJoyRead & 0xFFFF] = true;
    wc_net_watch32[kAtProfilePath & 0xFFFF] = true;
    wc_net_watch32[kFnMissileUpdate & 0xFFFF] = true;
    wc_net_watch32[kFnMissileHits & 0xFFFF] = true;
    wc_net_watch32[kFnMissileDtor & 0xFFFF] = true;
    wc_net_watch32[kFnShipDtor & 0xFFFF] = true;
    wc_net_watch32[kFnCollide & 0xFFFF] = true;
    wc_net_watch32[kFnAutopilot & 0xFFFF] = true;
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
bool wc3_pilot_ship(int seat, Wc3Ship *out) {
    if (seat < 0 || seat >= kWc3Seats || !wc3_flying() || !g_pilots[seat].rec) return false;
    read_ship(g_pilots[seat].rec, out);
    out->launched = true;
    return true;
}
std::string wc3_local_type() {
    const Bit32u rec = wc3_r32(kPlayerShip);
    if (!wc3_flying() || !rec) return "";
    const Bit32u type = wc3_r32(rec + 0x24);
    return type ? object_name(type + 0x29) : "";
}
void wc3_remote_shot(const std::string &shooter, const std::string &gun, const Bit32s at[3], const Wc3Ship *pose) {
    if (g_remoteShots.size() >= 64) g_remoteShots.pop_front();     // (a list has a cap)
    RemoteShot s;
    s.shooter = shooter;
    s.gun = gun;
    for (int k = 0; k < 3; k++) s.at[k] = at[k];
    s.pose = pose != NULL;
    if (pose) s.s = *pose;
    s.when = PIC_FullIndex();
    g_remoteShots.push_back(s);
}

int wc3_ai_ships(std::vector<Wc3AiShip> &out, int cap) {
    const double now = PIC_FullIndex();
    const int self = self_seat();
    for (std::map<Bit32u, SpaceObj>::iterator it = g_objects.begin(); it != g_objects.end() && (int)out.size() < cap; ++it) {
        if (!ai_ship(it->first) || it->second.dying || now - it->second.seen > 500) continue;
        if (owner_of_id(id_of(it->second)) != self) continue;      // (only the ships we own)
        Wc3AiShip a;
        a.name = it->second.name;
        a.ordinal = it->second.ordinal;
        read_ship(it->first, &a.s);
        out.push_back(a);
    }
    return (int)out.size();
}

void wc3_remote_ship(const std::string &name, int ordinal, const Wc3Ship &s, double sentAt) {
    char n[16];
    snprintf(n, sizeof(n), "#%d", ordinal);
    const std::string id = name + n;
    if (owner_of_id(id) == self_seat()) return;                   // (ours: a report from before we got it)
    if (!g_copies.count(id) && g_copies.size() >= 256) return;    // (a list has a cap)
    copy_take(g_copies[id], s, sentAt);
}

void wc3_remote_dead(const std::string &name, int ordinal) {
    char n[16];
    snprintf(n, sizeof(n), "#%d", ordinal);
    const std::string id = name + n;
    if (g_deadIds.size() < 512) g_deadIds.insert(id);
    for (std::map<Bit32u, SpaceObj>::iterator it = g_objects.begin(); it != g_objects.end(); ++it) {
        if (id_of(it->second) != id || it->second.dying) continue;
        if (wc3_r8(it->first + kObjDying) == 0) kill_ship(it->first);
        it->second.dying = true;
        wclog(1, "wc3: %s blown up (its owner's)", id.c_str());
    }
}

void wc3_set_claim(int seat, const std::string &id) {
    if (seat <= 0 || seat >= kWc3Seats) return;
    g_claims[seat].id = id;
    g_claims[seat].at = PIC_FullIndex();
}

void wc3_set_owners(const std::vector<std::pair<std::string, int> > &owners) {
    std::map<std::string, int> next;
    for (size_t i = 0; i < owners.size() && i < 256; i++) next[owners[i].first] = owners[i].second;
    const int self = self_seat();
    for (std::map<std::string, int>::const_iterator it = next.begin(); it != next.end(); ++it) {
        if (it->second == self && owner_of_id(it->first) != self) wclog(1, "wc3: %s is ours now (our target)", it->first.c_str());
    }
    for (std::map<std::string, int>::const_iterator it = g_owners.begin(); it != g_owners.end(); ++it) {
        if (it->second == self && (!next.count(it->first) || next[it->first] != self)) {
            wclog(1, "wc3: %s is no longer ours", it->first.c_str());
            g_copies.erase(it->first);      // (its copy starts again from the next report)
        }
    }
    g_owners.swap(next);
}

void wc3_get_owners(std::vector<std::pair<std::string, int> > &out) {
    for (std::map<std::string, int>::const_iterator it = g_owners.begin(); it != g_owners.end(); ++it) out.push_back(*it);
}

std::string wc3_target_id() {
    const Bit32u t = wc3_found() ? wc3_r32(kPlayerTarget) : 0;
    return t && ai_ship(t) ? id_of_rec(t) : std::string();
}

void wc3_pilot_dead(int seat) {
    if (seat < 0 || seat >= kWc3Seats) return;
    Pilot &p = g_pilots[seat];
    if (p.dead || !p.rec) return;
    p.dead = true;
    if (wc3_r8(p.rec + kObjDying) == 0) kill_ship(p.rec);
    wclog(1, "wc3: pilot %d's ship blown up", seat + 1);
}

bool wc3_local_dead() { return g_found && wc3_r8(kPlayerDead) != 0; }
void wc3_kill_self() {
    // (the player's death flag: the game's own death follows, its camera on the blast, then Replay / Continue)
    if (!g_found || !wc3_flying() || wc3_r8(kPlayerDead)) return;
    wc3_w8(kPlayerDead, 1);
    wclog(1, "wc3: our ship blown up (another pilot's death: everybody replays the mission)");
}
int wc3_flight_status() { return g_found ? (int)wc3_r32(kFlightStatus) : 0; }
void wc3_land() {
    if (wc3_flying() && wc3_r32(kFlightStatus) == 1) {
        wc3_w32(kFlightStatus, 2);
        wclog(1, "wc3: the flight ended as landed");
    }
}
void wc3_allow_autopilot() {
    g_autoAllowUntil = PIC_FullIndex() + 3000;
}
void wc3_shot_counts(unsigned *sent, unsigned *made) { *sent = g_shotsSent; *made = g_shotsMade; }

// A stick's position as the reading the page's JOY0.DAT calibrates: the centre for none, else n of the 16 steps
// (ceil, at least 1) half a step inside the n-th: the game's ceil((reading - top) / step) above the band's top (centre
// + 1), floor((reading - bottom) / step) below its bottom (centre - 1), none between.
Bit32u wc3_joy_reading(float v) {
    if (v == 0) return kWc3JoyCentre;
    const float m = fabsf(v) > 1 ? 1 : fabsf(v);
    int n = (int)ceilf(m * kWc3JoySteps - 1e-4f);
    n = n < 1 ? 1 : n > kWc3JoySteps ? kWc3JoySteps : n;
    const int d = n * kWc3JoyStep - kWc3JoyStep / 2;
    return (Bit32u)(v > 0 ? kWc3JoyCentre + 1 + d : kWc3JoyCentre - 1 - d);
}
void wc3_missile_counts(unsigned *sent, unsigned *made) { *sent = g_missilesSent; *made = g_missilesMade; }
void wc3_remote_missile(const std::string &shooter, const std::string &type, int kind, int hardpoint, const std::string &target, const Wc3Ship *pose,
                        int seat, Bit32u serial, int authority) {
    if (g_remoteMissiles.size() >= 32) g_remoteMissiles.pop_front();     // (a list has a cap)
    RemoteMissile m;
    m.shooter = shooter;
    m.type = type;
    m.kind = kind;
    m.hardpoint = hardpoint;
    m.target = target;
    m.pose = pose != NULL;
    if (pose) m.s = *pose;
    m.when = PIC_FullIndex();
    m.seat = seat;
    m.serial = serial;
    m.authority = authority;
    g_remoteMissiles.push_back(m);
}

int wc3_missile_states(std::vector<Wc3MissileState> &out, int cap) {
    const int self = wc3_session_self() < 0 ? 0 : wc3_session_self();
    for (size_t i = 0; i < g_msls.size() && (int)out.size() < cap; i++) {
        const Msl &m = g_msls[i];
        if (m.authority != self || m.gone) continue;
        Wc3MissileState st;
        st.seat = m.seat;
        st.serial = m.serial;
        for (int k = 0; k < 3; k++) st.pos[k] = (Bit32s)wc3_r32(m.rec + kObjPos + 4 * (Bit32u)k);
        for (int k = 0; k < 9; k++) st.mat[k] = (Bit32s)wc3_r32(m.rec + kObjMat + 4 * (Bit32u)k);
        out.push_back(st);
    }
    return (int)out.size();
}

void wc3_missile_state(const Wc3MissileState &st) {
    Msl *m = msl_by_id(st.seat, st.serial);
    if (!m || m->authority == wc3_session_self() || m->gone) return;
    m->prev = m->s;
    m->prevAt = m->at;
    for (int k = 0; k < 3; k++) m->s.pos[k] = st.pos[k];
    for (int k = 0; k < 9; k++) m->s.mat[k] = st.mat[k];
    m->at = PIC_FullIndex();
    if (!m->reported) m->prevAt = -1e9;
    m->reported = true;
}

void wc3_missile_gone(int seat, Bit32u serial) {
    // (its launch here not made yet: never made)
    for (std::deque<RemoteMissile>::iterator it = g_remoteMissiles.begin(); it != g_remoteMissiles.end(); ++it) {
        if (it->seat == seat && it->serial == serial) {
            g_remoteMissiles.erase(it);
            return;
        }
    }
    Msl *m = msl_by_id(seat, serial);
    if (!m || m->gone) return;
    m->gone = true;
    wc3_w32(m->rec + kMslLife, 0);      // (its life out: the game ends it at its next update, its blast where it is)
    wclog(1, "wc3: missile %d/%u ended here (its authority's is gone)", seat + 1, (unsigned)serial);
}

void wc3_set_pilot(int seat, const Wc3Ship &in, const std::string &type, double sentAt) {
    if (seat < 0 || seat >= kWc3Seats) return;
    Pilot &p = g_pilots[seat];
    p.s = in;
    p.known = true;
    p.at = PIC_FullIndex();
    copy_take(p.copy, in, sentAt);
    if (!type.empty()) p.type = type;
}
void wc3_pilots_reset() {
    for (int i = 0; i < kWc3Seats; i++) g_pilots[i].known = false;
}

// --- the campaign: saved on the host, loaded on a guest ---------------------------------------------------------------

Bit32u wc3_flags_hash() {
    Bit32u h = 2166136261u;
    for (Bit32u i = 0; i < 0x100; i++) {
        const Bit32u v = wc3_r32(kGfFlags + 4 * i);
        for (int b = 0; b < 4; b++) { h ^= (v >> (8 * b)) & 0xFF; h *= 16777619u; }
    }
    return h;
}

namespace {
// The drive the game's hard-disk files are on (WC3\WC3.CFG: C:), a host directory.
localDrive *game_drive() {
    for (int d = 0; d < DOS_DRIVES; d++) {
        if (!Drives[d]) continue;
        const char *info = Drives[d]->GetInfo();
        if (!info || strncmp(info, "local directory", 15)) continue;
        if (Drives[d]->FileExists("WC3\\WC3.CFG")) return static_cast<localDrive *>(Drives[d]);
    }
    return NULL;
}
std::string drive_path(localDrive *drive, const char *dosName) {
    char sys[CROSS_LEN * 2];
    char name[64];
    snprintf(name, sizeof(name), "%s", dosName);
    if (!drive->GetSystemFilename(sys, name)) return std::string();
    return sys;
}
bool read_drive_file(const char *dosName, std::string &out) {
    localDrive *d = game_drive();
    if (!d) return false;
    const std::string path = drive_path(d, dosName);
    FILE *f = path.empty() ? NULL : fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && out.size() < (1u << 20)) out.append(buf, n);
    fclose(f);
    return true;
}
bool write_drive_file(const char *dosName, const std::string &data) {
    localDrive *d = game_drive();
    if (!d) return false;
    const std::string path = drive_path(d, dosName);
    FILE *f = path.empty() ? NULL : fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    d->EmptyCache();        // (DOS's directory cache: the file new, or changed)
    return ok;
}
const char kSaveName[] = "00000099.WSG", kIndexName[] = "WSG_NDX.WSG";

void (*g_savedDone)(bool ok, const std::string &save, const std::string &index) = NULL;
void save_done(int, Bit32u eax) {
    std::string save, index;
    const bool ok = eax != 0 && read_drive_file(kSaveName, save) && read_drive_file(kIndexName, index);
    wclog(1, "wc3: the campaign saved in slot %d (%s, %u + %u bytes)", (int)kCampaignSlot, ok ? "read" : "FAILED",
          (unsigned)save.size(), (unsigned)index.size());
    if (g_savedDone) g_savedDone(ok, save, index);
}
void load_done(int, Bit32u eax) {
    wclog(1, "wc3: the host's campaign loaded (%s)", eax ? "ok" : "FAILED");
}
}  // namespace

void wc3_save_campaign(void (*done)(bool ok, const std::string &save, const std::string &index)) {
    g_savedDone = done;
    const Bit32u args[2] = { (Bit32u)kCampaignSlot, 0 };
    wc3_queue_call_str(0, kFnSave, 2, args, 1, "MULTIPLAYER", NULL, save_done, 0);
}

bool wc3_load_campaign(const std::string &save, const std::string &index) {
    if (!write_drive_file(kSaveName, save) || (!index.empty() && !write_drive_file(kIndexName, index))) {
        wclog(1, "wc3: the host's campaign could not be written to C:");
        return false;
    }
    const Bit32u args[1] = { (Bit32u)kCampaignSlot };
    wc3_queue_call_at(0, kFnLoad, 1, args, NULL, load_done, 0);
    return true;
}

// A built-in pad on the port: the game made calibrated (its axes answered, the calibration the page's JOY0.DAT's).  The
// game never turns a joystick on by itself: WC3.CFG's Joystick reads nothing until the options' calibration has run in
// that session (it marks x and y answered, 0xF9AAD, and fills 0x124BF8; nothing at startup loads JOY0.DAT), so the hooks
// do that half a second into each (and again whenever it is undone: a calibration started and given up).
void joy_ready() {
    if (!JOYSTICK_IsEnabled(0) || JOYSTICK_IsEnabled(1)) return;
    const double now = PIC_FullIndex();
    if (now < g_joyCheckAt) return;
    g_joyCheckAt = now + 500;
    const char *mode = getenv("WC3_JOY");
    if (mode && strcmp(mode, "game") == 0) return;
    const bool axes = (wc3_r8(kJoyAxes) & 3) == 3;
    const bool calibrated = wc3_r32(kJoyCalibration + 0x10) != 0 && wc3_r32(kJoyCalibration + 0x20) != 0;
    if (axes && calibrated) return;
    if (!calibrated) {
        for (int i = 0; i < 16; i++) wc3_w32(kJoyCalibration + 4 * (Bit32u)i, (Bit32u)kWc3JoyCalibration[i]);
    }
    wc3_w8(kJoyAxes, (Bit8u)(wc3_r8(kJoyAxes) | 3));
    wclog(1, "wc3: the built-in joystick made ready (%s)", calibrated ? "its axes" : "calibrated as JOY0.DAT, its axes");
}

void wc3_check_hooks(Bit32u eip) {
    if (SegValue(cs) != g_cs) return;
    joy_ready();
    if (eip == kFnObjectUpdate) {
        if (!g_traced.empty()) trace_missiles();
        static const char *track = getenv("WC3_TRACKLOG");
        const Bit32u rec = wc3_r32(reg_esp + 4);
        if (track && track[0] && g_objects.count(rec) && id_of(g_objects[rec]) == track) {
            // (research: that ship where it was drawn last frame, every frame, on every machine: smoothness, lag)
            wclog(1, "wc3 track %s %.1f %d %d %d owner %d", track, PIC_FullIndex(), (int)wc3_r32(rec + kObjPos),
                  (int)wc3_r32(rec + kObjPos + 4), (int)wc3_r32(rec + kObjPos + 8), owner_of(rec));
        }
        if (!g_dumps.empty()) write_dumps();
        object_update(wc3_r32(reg_esp + 4));
        return;
    }
    if (eip == kAtBrainCall) {
        // the AI's think skipped: for the other pilot's ship (the pilot flies it), and on a guest for every AI ship (the
        // host's flies it; one the host has not told of is held)
        const int pilot = pilot_of(reg_esi);
        if ((pilot >= 0 && (g_pilots[pilot].made || pilot_fresh(pilot))) ||
            (wc3_session_active() && ai_ship(reg_esi) && owner_of(reg_esi) != self_seat())) {
            reg_eip = kAtBrainReturn;
            reg_eax = 1;
        }
        return;
    }
    if (eip == kFnCollide) {
        // a ship hit: only its own machine's game decides (the guests' ships theirs, the AI's the host's)
        const Bit32u ship = wc3_r32(reg_esp + 8);
        {
            const Msl *m = msl_of(wc3_r32(reg_esp + 12));     // (a missile's copy not ours to decide hits nothing)
            if (m && m->authority != (wc3_session_self() < 0 ? 0 : wc3_session_self())) {
                skip_function(0);
                return;
            }
        }
        if (!g_traced.empty()) {
            const Bit32u other = wc3_r32(reg_esp + 12), first = wc3_r32(reg_esp + 4);
            for (size_t i = 0; i < g_traced.size(); i++) {
                if (g_traced[i].rec == other || g_traced[i].rec == ship || g_traced[i].rec == first) {
                    wclog(1, "wc3 missile %06x: collide(%06x %s, %06x %s, %06x %s)", (unsigned)g_traced[i].rec, (unsigned)first,
                          object_name(first).c_str(), (unsigned)ship, object_name(ship).c_str(), (unsigned)other, object_name(other).c_str());
                }
            }
        }
        if (ship == wc3_r32(kPlayerShip) && wc3_cheat()) {
            skip_function(0);       // (the CHEAT callsign)
            return;
        }
        // (a pilot's ship: its pilot's game; an AI's: its owner's; anything else: the host's)
        const int pilot = pilot_of(ship);
        const bool elsewhere = ship == wc3_r32(kPlayerShip) ? false
            : pilot >= 0 ? (pilot_fresh(pilot) || g_pilots[pilot].made)
            : ai_ship(ship) ? owner_of(ship) != self_seat()
            : !wc3_session_host();
        if (wc3_session_active() && wc3_flying() && !g_saved.active && elsewhere) {
            skip_function(0);
        }
        return;
    }
    if (eip == kFnAutopilot) {
        if (!wc3_session_active() || g_saved.active) return;
        if (wc3_session_host()) {
            wc3_session_event(1, 0);
        } else if (!g_launched) {
            wc3_session_autopilot_made();   // (the bay's launch: ours, as the host's was its first)
        } else if (PIC_FullIndex() > g_autoAllowUntil) {
            skip_function(0);       // (the host leads the autopilot)
            wc3_session_notice_autopilot();
        } else {
            g_autoAllowUntil = -1e9;
            wc3_session_autopilot_made();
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
        if (reg_esi == player) {
            assign_pilots();
            owners_think();
            run_calls(eip);         // (a ship made for a pilot; a test aid's launch of ours: !w3launch)
            return;
        }
        const int pilot = pilot_of(reg_esi);
        if (pilot >= 0) {
            if (pilot_fresh(pilot) && wc3_r8(reg_esi + kObjDying) == 0) {
                apply_pilot(pilot, reg_esi);
                make_remote_shots(reg_esi, seat_name(pilot));
                make_remote_missiles(reg_esi, seat_name(pilot));
                run_calls(eip);     // (that pilot's guns fired from where its ship now is)
            }
        } else if (wc3_session_active() && ai_ship(reg_esi) && owner_of(reg_esi) != self_seat() && wc3_r8(reg_esi + kObjDying) == 0) {
            const SpaceObj &o = g_objects[reg_esi];
            if (apply_copy(reg_esi, o)) {
                make_remote_shots(reg_esi, id_of(o));
                make_remote_missiles(reg_esi, id_of(o));
                run_calls(eip);     // (its guns fired as the host's did)
            }
        }
        return;
    }
    if (eip == kAtProfilePath) {
        // a ship made for a pilot (PILOTn): the player's profile (PLAYER.IFF: a pilot flown by a person)
        const Bit32u ship = wc3_r32(reg_esp + 8), player = wc3_r32(kPlayerShip);
        const std::string name = ship ? object_name(ship) : "";
        if (player && name.size() == 6 && name.compare(0, 5, "PILOT") == 0 && name[5] >= '1' && name[5] <= '4') {
            wc3_w32(reg_esp + 8, player);
            wclog(1, "wc3: %s's pilot given the player's profile", name.c_str());
        }
        return;
    }
    if (eip == kFnJoyRead) {
        // a built-in pad on the port (the page's, or !joystick=1): the readings given exact, as the page's JOY0.DAT
        // has them (WC3_JOY=game: the game's own timing of the port)
        if (!JOYSTICK_IsEnabled(0) || JOYSTICK_IsEnabled(1)) return;
        const char *mode = getenv("WC3_JOY");
        if (mode && strcmp(mode, "game") == 0) return;
        wc3_w32(kJoyX, wc3_joy_reading(JOYSTICK_GetMove_X(0)));
        wc3_w32(kJoyY, wc3_joy_reading(JOYSTICK_GetMove_Y(0)));
        wc3_w8(kJoyButtons, (Bit8u)((JOYSTICK_GetButton(0, 0) ? 1 : 0) | (JOYSTICK_GetButton(0, 1) ? 2 : 0)));
        wc3_w8(kJoyAxes, (Bit8u)(wc3_r8(kJoyAxes) | 3));
        if (!g_joyTold) {
            g_joyTold = 1;
            wclog(1, "wc3: the joystick's readings exact (centre %d, %d a step, %d steps either way)", kWc3JoyCentre,
                  kWc3JoyStep, kWc3JoySteps);
        }
        skip_function(0);
        return;
    }
    if (eip == kFnMissileUpdate) {
        // a shared missile not ours to decide: put where its authority's reports have it, kept in the air until the
        // authority's is gone (none reported for 3 s: ended here too)
        Msl *m = msl_of(wc3_r32(reg_esp + 4));
        if (!m || m->authority == (wc3_session_self() < 0 ? 0 : wc3_session_self()) || m->gone) return;
        const double now = PIC_FullIndex();
        if (now - (m->reported ? m->at : m->born) > 3000) {
            m->gone = true;
            wc3_w32(m->rec + kMslLife, 0);
            wclog(1, "wc3: missile %d/%u: no word from pilot %d for 3 s: ended here", m->seat + 1, (unsigned)m->serial, m->authority + 1);
            return;
        }
        wc3_w32(m->rec + kMslLife, 60000);
        if (!m->reported) return;
        Wc3Ship s = m->s;
        const double dt = std::min(300.0, now - m->at), span = m->at - m->prevAt;
        if (span > 1 && span < 600) {
            for (int k = 0; k < 3; k++) s.pos[k] += (Bit32s)((double)(m->s.pos[k] - m->prev.pos[k]) * dt / span);
        }
        for (int k = 0; k < 3; k++) wc3_w32(m->rec + kObjPos + 4 * (Bit32u)k, (Bit32u)s.pos[k]);
        for (int k = 0; k < 9; k++) wc3_w32(m->rec + kObjMat + 4 * (Bit32u)k, (Bit32u)s.mat[k]);
        return;
    }
    if (eip == kFnMissileHits) {
        // (a missile's contact: a copy not ours to decide hits nothing)
        const Msl *m = msl_of(wc3_r32(reg_esp + 8));
        for (size_t i = 0; i < g_traced.size(); i++) {
            if (g_traced[i].rec != wc3_r32(reg_esp + 8)) continue;
            const Bit32u other = wc3_r32(reg_esp + 12);
            wclog(1, "wc3 missile %06x: meets %06x %s%s", (unsigned)g_traced[i].rec, (unsigned)other, object_name(other).c_str(),
                  m && m->authority != (wc3_session_self() < 0 ? 0 : wc3_session_self()) ? " (a copy: passes)" : "");
        }
        if (m && m->authority != (wc3_session_self() < 0 ? 0 : wc3_session_self())) skip_function(0);
        return;
    }
    if (eip == kFnShipDtor) {
        // a ship taken out of the world (after its death, or the nav point's ships unloaded by an autopilot's jump:
        // not a death to tell): its catalogue entry gone with it
        std::map<Bit32u, SpaceObj>::iterator it = g_objects.find(wc3_r32(reg_esp + 4));
        if (it != g_objects.end()) g_objects.erase(it);
        return;
    }
    if (eip == kFnMissileDtor) {
        // a missile taken out of the world: ours to decide told gone
        const Bit32u rec = wc3_r32(reg_esp + 4);
        for (size_t i = 0; i < g_msls.size(); i++) {
            if (g_msls[i].rec != rec) continue;
            const Msl m = g_msls[i];
            g_msls.erase(g_msls.begin() + (long)i);
            if (m.authority == (wc3_session_self() < 0 ? 0 : wc3_session_self()) && wc3_session_active()) {
                wc3_session_missile_gone(m.seat, m.serial);
                wclog(1, "wc3: missile %d/%u gone: told", m.seat + 1, (unsigned)m.serial);
            }
            break;
        }
        return;
    }
    if (eip == kFnMissileLaunch) {
        // a missile launched (the game's own; ours made for others' are not seen here: g_saved)
        if (g_saved.active) return;
        if (!missile_launching(wc3_r32(reg_esp + 4))) skip_function(0);
        return;
    }
    if (eip == kFnGunFire) {
        // a gun fired: our own ship's told to the others, the host's AI's too; on a guest an AI ship's own (not one of
        // ours made for the host's) and the other pilot's ship's own never fire
        const Bit32u gun = wc3_r32(reg_esp + 4);
        if (g_saved.active || !gun || !wc3_session_active()) return;
        const Bit32u ship = wc3_r32(gun + kGunShip);
        Bit32s at[3];
        for (int k = 0; k < 3; k++) at[k] = (Bit32s)wc3_r32(gun + kGunAt + 4 * (Bit32u)k);
        if (ship == wc3_r32(kPlayerShip)) {
            Wc3Ship pose;
            read_ship(ship, &pose);
            wc3_session_shot("", 0, object_name(gun), at, &pose);
            g_shotsSent++;
        } else if (pilot_of(ship) >= 0) {
            if (pilot_fresh(pilot_of(ship)) || g_pilots[pilot_of(ship)].made) skip_function(0);
        } else if (ai_ship(ship)) {
            if (owner_of(ship) == self_seat()) {
                const SpaceObj &o = g_objects[ship];
                wc3_session_shot(o.name, o.ordinal, object_name(gun), at, NULL);
            } else {
                skip_function(0);
            }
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
                size_t comma = spec.find(';', p);    // (ranges by ';': the key script's items are by ',')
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
    if (item.compare(0, 10, "!w3target=") == 0) {
        // !w3target=<id>: our target set to that ship (a test aid: as T picks one)
        const Bit32u rec = target_object(item.substr(10));
        if (rec) wc3_w32(kPlayerTarget, rec);
        wclog(1, "key script %.1fs: wc3 target %s (%s)", t, item.c_str() + 10, rec ? "there" : "none");
        return true;
    }
    if (item.compare(0, 8, "!w3dump=") == 0) {
        // !w3dump=<name>:<hex offset>:<hex length>: the game's memory (segment offsets) written to
        // WCNET_DUMP_DIR/<name>.bin at the next ship update (the game's own mapping: a dump made between instructions
        // can see another program's pages)
        const std::string spec = item.substr(8);
        const size_t c1 = spec.find(':'), c2 = c1 == std::string::npos ? c1 : spec.find(':', c1 + 1);
        if (c2 != std::string::npos && g_dumps.size() < 8) {
            PendingDump d = { spec.substr(0, c1), (Bit32u)strtoul(spec.substr(c1 + 1, c2 - c1 - 1).c_str(), NULL, 16),
                              (Bit32u)strtoul(spec.substr(c2 + 1).c_str(), NULL, 16) };
            g_dumps.push_back(d);
        }
        wclog(1, "key script %.1fs: wc3 dump %s", t, spec.c_str());
        return true;
    }
    if (item.compare(0, 8, "!w3save=") == 0) {
        // !w3save=<slot>[:<description>]: the game saved there, as Duty Logs' Save does (a test aid: C:\000000NN.WSG and
        // the index WSG_NDX.WSG; at the room's frame, so in the Victory's rooms only)
        std::string spec = item.substr(8), desc = "TEST";
        const size_t colon = spec.find(':');
        if (colon != std::string::npos) { desc = spec.substr(colon + 1); spec = spec.substr(0, colon); }
        const Bit32u args[2] = { (Bit32u)atoi(spec.c_str()), 0 };
        wc3_queue_call_str(0, kFnSave, 2, args, 1, desc.substr(0, 20), NULL, [](int slot, Bit32u eax) {
            wclog(1, "wc3: saved in slot %d (%08x)", slot, (unsigned)eax);
        }, (int)args[0]);
        wclog(1, "key script %.1fs: wc3 save %s", t, item.c_str() + 8);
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
    if (item.compare(0, 10, "!w3status=") == 0) {
        // !w3status=<n>: the flight's status (2 landed: as the landing's scene leaves it)
        wclog(1, "key script %.1fs: wc3 flight status %d -> %d", t, (int)wc3_r32(kFlightStatus), atoi(item.c_str() + 10));
        wc3_w32(kFlightStatus, (Bit32u)atoi(item.c_str() + 10));
        return true;
    }
    if (item.compare(0, 8, "!w3near=") == 0) {
        // !w3near=<name#ordinal>:<units>: our ship put that far behind that ship, facing its way (a test aid: shots that
        // hit; 240 units a second at 1 kps)
        const size_t colon = item.find(':');
        const std::string id = item.substr(8, colon == std::string::npos ? std::string::npos : colon - 8);
        const double back = colon == std::string::npos ? 20000 : atof(item.c_str() + colon + 1);
        const Bit32u rec = target_object(id);       // (a ship's id, "@n" a pilot's, "@t" our target)
        const Bit32u me = wc3_r32(kPlayerShip);
        if (rec && me) {
            Wc3Ship w;
            read_ship(rec, &w);
            for (int k = 0; k < 3; k++) w.pos[k] -= (Bit32s)(back * w.mat[3 + k] / 256.0);
            write_ship(me, w);
        }
        wclog(1, "key script %.1fs: wc3 near %s %.0f (%s)", t, id.c_str(), back, rec ? "there" : "none");
        return true;
    }
    if (item.compare(0, 8, "!w3make=") == 0) {
        // !w3make=<type>: a ship of that type made 2000 units ahead of ours, as one is made for a pilot (a test aid)
        const Bit32u me = wc3_r32(kPlayerShip);
        if (me && wc3_flying()) {
            Pilot &p = g_pilots[kWc3Seats - 1];
            read_ship(me, &p.s);
            for (int k = 0; k < 3; k++) p.s.pos[k] += (Bit32s)(2000.0 * p.s.mat[3 + k] / 256.0);
            p.type = item.substr(8);
            p.makeTries = 1;
            make_pilot(kWc3Seats - 1);
        }
        wclog(1, "key script %.1fs: wc3 make %s", t, item.c_str() + 8);
        return true;
    }
    if (item.compare(0, 10, "!w3launch=") == 0) {
        // !w3launch=<target id>[:<shooter id>]: the next missile of our ship (or of that ship: an AI's, the host's)
        // launched at the target (a test aid: no lock to wait for); the launch goes through the game's own launch, so
        // it is told and shared as any launch is
        std::string id = item.substr(10), shooter;
        const size_t colon = id.find(':');
        if (colon != std::string::npos) { shooter = id.substr(colon + 1); id = id.substr(0, colon); }
        const Bit32u me = shooter.empty() ? wc3_r32(kPlayerShip) : target_object(shooter), target = target_object(id);
        Bit32u hps[16];
        const int n = me ? ship_hardpoints(me, hps, 16) : 0;
        Bit32u hp = 0;
        for (int i = 0; i < n && !hp; i++) if (wc3_r32(hps[i] + kHpMissile)) hp = hps[i];
        if (hp && wc3_flying()) {
            const Bit32u missile = wc3_r32(hp + kHpMissile);
            if (target) {
                const Bit32u ref[2] = { missile + kMslTarget, target };
                wc3_queue_call_at(kAtAfterMove, kFnRefSet, 2, ref, NULL, NULL, 0);
            }
            const Bit32u args[1] = { hp };
            g_aidHp = hp;
            wc3_queue_call_at(kAtAfterMove, kFnMissileLaunch, 1, args, aid_launch_begin, NULL, 0);
        }
        wclog(1, "key script %.1fs: wc3 launch %s at %s (%s)", t, hp ? object_name(hp).c_str() : "nothing", id.c_str(),
              target ? "there" : "none");
        return true;
    }
    if (item.compare(0, 8, "!w3kill=") == 0 || item.compare(0, 8, "!w3face=") == 0) {
        // !w3kill=<name#ordinal> blows that ship up (the game's way); !w3face=<name#ordinal> turns our ship towards it,
        // !w3face=-<name#ordinal> away from it; !w3face=<id>:<ship id> turns that ship instead (ids as missiles' targets:
        // "@n" a pilot's ship) (test aids: a kill, a shot that hits, a heat seeker behind us, an enemy's aim)
        std::string id = item.substr(8), subject;
        const bool away = !id.empty() && id[0] == '-';
        if (away) id = id.substr(1);
        const size_t colon = id.find(':');
        if (colon != std::string::npos && item[3] == 'f') { subject = id.substr(colon + 1); id = id.substr(0, colon); }
        const Bit32u rec = target_object(id);
        const Bit32u me = subject.empty() ? wc3_r32(kPlayerShip) : target_object(subject);
        if (rec && item[3] == 'k') {
            kill_ship(rec);
        } else if (rec && me) {
            Wc3Ship a, b;
            read_ship(me, &a);
            read_ship(rec, &b);
            double f[3], len = 0;
            for (int k = 0; k < 3; k++) { f[k] = ((double)b.pos[k] - a.pos[k]) * (away ? -1 : 1); len += f[k] * f[k]; }
            len = sqrt(len);
            if (len > 1) {
                for (int k = 0; k < 3; k++) f[k] /= len;
                double up[3] = { 0, 0, 1 };
                if (fabs(f[2]) > 0.95) { up[0] = 0; up[1] = 1; up[2] = 0; }
                double r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
                double rl = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                for (int k = 0; k < 3; k++) r[k] /= rl;
                double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
                for (int k = 0; k < 3; k++) {
                    a.mat[k] = (Bit32s)lround(r[k] * 256);
                    a.mat[3 + k] = (Bit32s)lround(f[k] * 256);
                    a.mat[6 + k] = (Bit32s)lround(u[k] * 256);
                }
                write_ship(me, a);
            }
        }
        wclog(1, "key script %.1fs: wc3 %s %s (%s)", t, item[3] == 'k' ? "kill" : "face", id.c_str(), rec ? "there" : "none");
        return true;
    }
    if (item.compare(0, 8, "!w3tail=") == 0) {
        // !w3tail=<units>: our ship put that far behind the wingman's (the other pilot's), facing its way, at its speed
        // (a test aid: the other's shots and flight in view; 240 units a second at 1 kps)
        const Bit32u me = wc3_r32(kPlayerShip);
        Bit32u wing = g_wingman;
        for (int i = 0; i < kWc3Seats && !wing; i++) wing = g_pilots[i].rec;
        if (me && wing) {
            Wc3Ship w;
            read_ship(wing, &w);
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

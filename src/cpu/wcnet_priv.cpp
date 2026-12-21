/*
 *  Privateer: finding the program and watching it (wcnet_priv.h, docs/privateer.md).
 *
 *  PRCD.EXE (the CD-ROM edition's program, 937,760 bytes: a Borland C++ 1991 overlay program of 454 segments and 183
 *  overlays, DGROUP at paragraph 0x6E4D of the image) is loaded by DOS for PRIV.EXE, Origin's loader, so the layer
 *  knows where it is from the start.  scripts/wcexe.py reads it as it reads the Wing Commanders
 *  (`scripts/wcexe.py -e <game>/PRCD.EXE segs`).
 */
#include <stdio.h>
#include <stdlib.h>
#include "wc_fprof.h"
#include <string.h>
#include <string>
#include <map>
#include <vector>
#include <deque>
#include <algorithm>
#include "wcnet_priv.h"
#include "wcnet_priv_ships.h"
#include "wcnet_priv_hires.h"
#include "wcnet_priv_native.h"
#include "wcnet_log.h"
#include "wcnet_game.h"
#include "wc_net.h"
#include "mem.h"
#include "regs.h"
#include "pic.h"
#include "cpu.h"
#include "callback.h"
#include "lazyflags.h"
#include "paging.h"
#include "keyboard.h"
#include "vga.h"
#include <math.h>
#include <ctype.h>
Bitu SBLASTER_DebugState(void);     // (src/hardware/sblaster.cpp: the stall watcher asks)

namespace wc {

namespace {

enum {
    kDgroupPara = 0x6E4D,           // DGROUP, paragraphs from the image's start
    kSeg088 = 0x3632,               // seg088's paragraph: the controls (wcnet_priv_controls.cpp)
    kAfterKeyboard = 0x0BAD,        // seg088:0BAD, after the call of the keyboard's routine
    kControlsEntry = 0x0B2E,        // seg088:0B2E, the player's controls, once a frame in flight: where our calls are made
    kControlsJoin = 0x0BBD,         // seg088:0BBD, where the control modes' readings meet (wcnet_priv_controls.cpp)
    kSeg133 = 0x4CF0,               // seg133: the input devices, all read once a flight frame (seg133:008E)
    kStickPoll = 0x0081,            // seg133:0081, the game port's turn of it (empty_port_poll)
    kStickPollDone = 0x008D,        // ... its retf
    kStickPresent = 0x6A96,         // ds:6A96, a byte a stick: found at the program's start (seg235:000F)
    kStickRead = 0x6A8A,            // ds:6A8A, the port's last reading: 6 bytes a stick (x, y, buttons)
    kStickReadX = 0x6ABC,           // ds:6ABC and 6AC0, its copy of both sticks' x and of their y (seg235:00EA)
    kStickReadY = 0x6AC0,
    kSeg099 = 0x3D67,               // seg099: placing an object (seg099:0074)
    kPlace = 0x0074,                // seg099:0074(this, type far, cast near, appearance far, pos near, matrix near): spawn
                                    // (seg111:07B1: the type found or loaded, its factory, the appearance), the place and the
                                    // attitude set, the object added to the scene's list (ds:66CE); returns the object
    kPlayerShip = 0x66B4,           // the player's ship object (a near pointer: the objects are in DGROUP's heap); 0 at a base
    kPlayerRecord = 0x66B2,         // the player's record in flight ("PLAYTYPE", "PLAYER"); 0 at a base
    kRecordSystemName = 0x54,       // ... its near pointer to the system's name (the destination display's "System")
    kShipPos = 0x14,                // its place, int32 x, y, z (z up; Troy's Achilles at 15360000, 0, -10240000)
    kShipMatrix = 0x23,             // its attitude, 3x3 int32 (1.0 = 256: the constructor seg053:064B makes it at +0x25 of
                                    // the object, which begins 2 bytes before what ds:66B4 points at)
    kShipVtable = 0x20EF,           // a ship's vtable (at the pointer's +0)
    kShipType = 0x06,               // its type object (near: "TARSTYPE" at the type's +2)
    kShipController = 0x4C,         // its controller (near: the AI's, vtable 0x14A8; the player's, 0x2A06)
    kAiControllerVtable = 0x14A8,
    kPilotBrain = 0x13,             // the pilot's brain (near; the pilot: the AI's control record's +0x23)
    kBrainTarget = 0x12,            // the brain's target (near, a kept pointer: set by seg083:01AF)
    kSeg083 = 0x346A,
    kPointerSet = 0x01AF,           // seg083:01AF(field near, object): the game's setter of a kept pointer
    kKeptPointers = 0x67FD,         // the game's list of kept pointers (a count; the far array of 200 at +2)
    kRecordAppearance = 0x75,       // the player record's appearance name ("CLUNKER" the Tarsus), what the game spawns us with
    kShipAlive = 0x20,              // its alive flag (base+0x22: cleared by the hit routine's death path, seg053:1385)
    kShipAppearance = 0x10,         // its appearance object (far; the name at +0x18)
    kShipModel = 0x56,              // its damage model (far; base+0x58, seg053:175F): armour quadrants int16 at +0x35+6q
    kModelArmor = 0x35,
    kModelShield = 0x31,            // ... each quadrant's shield an int32 just before its armour (seg101:0CF0)
    kSphereList = 0x66C2,           // the system's spheres: a count, then (+2) an array of far pointers to 19-byte records
    kSceneList = 0x66CE,            // the scene's objects: +2 the first node; a node is {next, object}
    kSeg077 = 0x31D3,               // seg077: the encounter wings
    kWingSpawn = 0x0265,            // seg077:0265(wing far): the wing's ships made (the user's nav-point owner decides)
    kWingSphere = 0x18,             // the wing's sphere id (a byte; the next the system's)
    kWingCastIndex = 0x16,          // the wing's cast: its index in the list at +0x1A (near: +0x12 the count, +0x14 8-byte names)
    kWingCastList = 0x1A,
    kWingShips = 0x3B,              // its ships (a near array, one word a ship, 0 not yet made)
    kWingCount = 0x53,              // how many (the spawn's loop bound; the formation is made for that many, seg077:003B)
    kWingMaxCount = 8,              // (no wing extended past 8: the formations')
    kWingArrayWords = 8,
    kHitPlace = 0x1206,             // seg053:1206, in the hit routine (0F6D) just before the damage goes to the model:
                                    // [bp+0xA] the ship, [bp+0xC] the quadrant, [bp-6] the damage
    kSeg101 = 0x3EF1,               // seg101: the damage model
    kModelShields = 0x0CF0,         //   (model far, quadrant, damage) -> what the shields let through
    kModelArmorHit = 0x0C7D,        //   (model far, quadrant, damage): off the armour
    kModelIntact = 0x0C53,          //   (model far) -> AL 1 while every quadrant's armour holds
    kSeg034 = 0x1835,
    kDamageDisplay = 0x0489,        // seg034:0489(0x6803, quadrant, damage): the cockpit's damage display (the player's)
    kDamageDisplayObj = 0x6803,
    kSeg120 = 0x489B,
    kSeg239 = 0x6496,
    kArchiveOpen = 0x0081,          // seg239:0081(?, name): a file looked up in the game's archives (PRIV.TRE)
    kSeg106 = 0x41AB,
    kBaseZone = 0x03B6,             // seg106:030F, a base's frame: its distance to the player's ship ([bp-4], world units) under
                                    // 0xDAC00 (3,500 m) lands the player at once (ovr372:015B); under 0x138800 (5,000 m) the
                                    // approach (a cleared landing); else 0x0433, both reset
    kBaseZoneFar = 0x0433,
    kFireGuns = 0x0004,             // seg120:0004(weapons far, n): a ship's guns fired (the weapons' +0xA is the ship)
    kFireLaunchers = 0x03E5,        // seg120:03E5(weapons far, n): the launcher's button -- a missile from the pilot's seat, the
                                    // tractor beam of the seat's own station from a turret's (seg120:05F5)
    kControlFire = 0x1E,            // the control record's fire bits: 4 the guns, 2 the launcher, 1 the afterburner (Tab)
    kShipWeapons = 0x4E,            // a ship's weapons record (far; seg120:0004's first argument)
    kSeg125 = 0x4B2B,
    kView = 0x143C,                 // the view: 0 forward, 1 2 the sides, 3 back, 4 5 the turrets (seg038)
    kTurrets = 0x143D,              // the player's ship's two turrets (near pointers, 0 none): +4 its attitude within the ship
    kTurretMatrix = 0x04,           //   (3x3 int32), +0x28 its place, +0x34 / +0x38 its yaw and pitch (256 a degree; limits
    kTurretYaw = 0x34,              //   at +0x3C..+0x48), +0x4C its turn rate, +0x4E it is there (ovr394:0295 turns it from
    kTurretPitch = 0x38,            //   the control record while its view is on)
    kTurretThere = 0x4E,
    kShipCargo = 0x5E,              // a ship's cargo system (far): +0x24 the hold's size, +0x28 the units in it (priv_ship_hold)
    kShipEnergy = 0x52,             // a ship's energy object (far): +0xA the guns' pool's size (points), +0xC the pool now (x 256)
    kEnergyVtable = 0x19FA,
    kWeaponsSeat = 0x3F,            // the weapons record's seat: the station whose guns fire (seg125:024B, from the view)
    kGunStation = 0x22, kGunOn = 0x35, kGunEnergy = 0x33,
    kStub273 = 0x6A66,              // stub273's paragraph: the thunks of the overlay that builds the base's ship
    kSeg214 = 0x5F03,               // seg214's paragraph: the IFF reader
    kTableSeek = 0x03DF,            // seg214:03DF(reader, index): a table's row sought (wcnet_priv_ships.cpp: the hull's row of APPRCOCK.IFF)
    kShipLoad = 0x0020,             // stub273:0020 -> ovr273:0000 (wcnet_priv_crew.cpp, priv_crew_ship_load)
    kStub360 = 0x6C4C,              // stub360's paragraph: the comm menu (ovr360; see comm_menu_check)
    kCommMenuUpdate = 0x002A,       // stub360:002A -> ovr360:003E(menu): its contacts and its message list kept up
    kCommMenuDraw = 0x002F,         // stub360:002F -> ovr360:0249(menu, ...): drawn (its lines laid out by ovr362:017F)
    kKeptRelease = 0x00AD,          // seg083:00AD(list near, object): an object's death -- every kept pointer to it zeroed
    kKeptForget = 0x0121,           // seg083:0121(list near, field far): one kept pointer zeroed and forgotten
    kWeaponsUpdate = 0x0158,        // seg125:0158(weapons far, scene, control record far): a ship's guns (and launcher) as its record says
    kScene = 0x66C6,                // the scene (its object list at +8, ds:66CE)
    kPodVtable = 0x1584,            // a cargo pod (CDBRTYPE, made by seg036:0C90 as cargo is expelled or a ship dies)
    kPodList = 0x4B,                // its cargo list: a word, the first record's node (far) at +2, the last at +6; a node
                                    // is {next far, record far}; a record (the commodity, its names, its units) some 0x28 bytes
    kPodUnits = 0x56,               // the units in the pod (the records' sum)
    kCargoRecordBytes = 0x28,
    kCargoBlockBytes = 0x38,        // a cargo record lives at +0x10 of a far block that begins with the commodity's name (12
                                    // bytes, "Iron"), a word -3 and the block's own segment; the record's +0 points back at the block
    kCargoRecordAt = 0x10,
    kFarMalloc = 0x089D,            // seg000:089D(size dword): the game's far malloc, dx:ax
    kCredits = 0x655A,              // the player's credits, a 32-bit global (the exchange's add and sub at ovr286:103C)
    kNearHeapTop = 0x3FFC,          // the near heap's end (the game's own allocator, seg142:012B: error 1308 when SP is below it)
    kNearFreeList = 0x3FF8,
    kNearHeapLock = 0x4001,         // set by the allocator while it works on the ring (a walk then could see it torn)         // the head of its free blocks' ring (a block: size at +0, bit 0 used; +2 the block before; +4/+6 the ring)
    // A ship's cast (its AI file, DATA/AIDS: name, lines, face), the ship's own copy in the far heap: the controller's
    // +0xA is a far pointer to it; the name block (far) at its +0xA ("Merchant", 12 bytes), its face at +0xE (the
    // cast file's INFO; 14 the merchant woman), the message sets (far) at +0xF.. : the lines the player may send
    // (friendly, neutral, hostile), then the lines received (+0x1B, +0x1F, +0x23), then the fight's; a set is a
    // count and a far pointer to its block of that many ids and the strings.  The pilot object (near) is at the plan's +0x23
    // (the plan: the controller's +2, far): +6 the line said, +8 its timer, +0xA bit 0 speaking.
    kCtlCast = 0x0A,
    kCtlPlan = 0x02,
    kCastName = 0x0A,
    kCastRecv0 = 0x1B,
    kPlanPilot = 0x23,
    kPilotLine = 0x06,
    kPilotTimer = 0x08,
    kPilotFlags = 0x0A,
    kPilotFlags2 = 0x1D,            // bit 4 set as the game's own hail functions (seg013:0A60..) set a line
    kCommPending = 0x0E23,          // ds:0E23: a byte the same functions set to 1 when 0 (a hail waits to be played)
    kComm = 0x67E4,                 // ds:67E4: the comm line (seg098: 01F9 takes a line, 03A0 runs it each frame)
    kCtlComm = 0x08,                // a controller's comm record (the speaker: +8 its face frame, +0xA its voice)
    kCastFace = 0x0E,               // the cast copy's portrait id (chosen as the ship is made: a merchant's 14 or 47)
    kSeg081 = 0x332F,
    kSceneRemove = 0x00AD,          // seg081:00AD(list, object): the object out of the scene
    kShipDelete = 0x3BA7,           // seg053:3BA7(ship, 1): the ship's destructor (the vtable's +4), its memory given back
    kSignatureOff = 0x0074,         // "Type PRIV to run Privateer, or RF to run Righteous Fire."
};
const char kSignature[] = "Type PRIV to run Privateer";

bool g_found;
bool g_rf;
Bit16u g_frameSp;
Bit16u g_privLoadSeg, g_ds, g_psp;
double g_nextReportMs;

// The code trace (a test aid, "!privtrace=<name>:<seconds>"): every instruction's CS:IP counted for a while, written
// to WCNET_DUMP_DIR/<name>.trace as "cs:ip count" lines (cs - the load segment is scripts/wcexe.py's paragraph).
bool g_tracing;
double g_traceEndMs;
std::string g_traceName;
std::map<Bit32u, unsigned> g_trace;
std::map<Bit32u, unsigned> g_traceFirst;    // (each place's first run, in order: the 4th column)
unsigned g_traceSeq;
bool g_traceToFlightEnd;                    // (!privtrace=^<name>:<s>: ended too when the flight ends -- a landing's last frames)

Bit16u g_watch, g_watchLast;     // (with the trace: "!privwatchctl=<offset>:<seconds>" logs who changes a word of the
Bit32u g_watchPrev;             // last spawned ship's controller)
void trace_step(double now) {
    const Bit32u here = ((Bit32u)SegValue(cs) << 16) | (reg_eip & 0xffff);
    if (g_watch) {
        const Bit16u v = priv_r16(g_watch);
        if (v != g_watchLast) {
            wclog(1, "Privateer: watch ds:%04X %04X -> %04X by %04x:%04x (load segment %04X)", g_watch, g_watchLast, v, g_watchPrev >> 16,
                  g_watchPrev & 0xffff, g_privLoadSeg);
            g_watchLast = v;
        }
        g_watchPrev = here;
    }
    unsigned &count = g_trace[here];
    if (!count++) g_traceFirst[here] = g_traceSeq++;
    if (now < g_traceEndMs && !(g_traceToFlightEnd && !priv_in_flight())) {
        wc_net_countdown = 0;   // (the next instruction comes here too)
        return;
    }
    g_tracing = false;
    g_watch = 0;
    const char *dir = getenv("WCNET_DUMP_DIR");
    std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + g_traceName + ".trace";
    FILE *f = fopen(path.c_str(), "w");
    if (f) {
        for (std::map<Bit32u, unsigned>::const_iterator it = g_trace.begin(); it != g_trace.end(); ++it) {
            fprintf(f, "%04x:%04x %u %u\n", it->first >> 16, it->first & 0xffff, it->second, g_traceFirst[it->first]);
        }
        fclose(f);
    }
    wclog(1, "Privateer: code trace of %u places to %s (load segment %04X)", (unsigned)g_trace.size(), path.c_str(), g_privLoadSeg);
    g_trace.clear();
    g_traceFirst.clear();
    g_traceSeq = 0;
}

PhysPt ds_at(Bit16u off) { return ((PhysPt)g_ds << 4) + off; }

// The slow-frame log (a test aid; include/wc_fprof.h): WCPRIVSLOW=<ms> measures every flight frame -- wall and
// emulated time, the guest's instructions (a sample of its CS:IP every periodic tick, 1000 instructions), the host's
// time by the main loop's buckets, the software interrupts by number, AH and caller -- writes a row a frame to
// WCNET_DUMP_DIR/fprof.csv and logs each frame longer than <ms> on the wall clock, with where its time went.
double g_slowMs = -1;                   // -1: not read yet, 0: off
double g_fpWall = -1, g_fpEmu, g_fpWall0;
double g_fpMs[FP_N];
unsigned g_fpCount[FP_N];
std::vector<Bit32u> g_fpPCs;
struct FpIntSite { unsigned n; Bit16u stack[8]; Bit16u chain[6]; bool v86; };
std::map<unsigned long long, FpIntSite> g_fpInts;
unsigned g_fpIntsAll;
Bit32u g_fpTlbClears, g_fpTlbInits;
std::vector<Bit32u> g_fpSeeks;          // DOS seeks of the frame (from the start: CX:DX), the first 48
unsigned g_fpReads, g_fpReadBytes;      // DOS reads of the frame
FILE *g_fpCsv;
unsigned g_fpFrame, g_fpSlow;
double g_fpProbe;                       // this probe's own time at the last frame (in the next frame's callbacks)

void fprof_int(Bitu num, Bitu oldeip) {
    g_fpIntsAll++;
    if (num == 0x21 && reg_ah == 0x42 && reg_al == 0 && g_fpSeeks.size() < 48) g_fpSeeks.push_back(((Bit32u)reg_cx << 16) | reg_dx);
    if (num == 0x21 && reg_ah == 0x3F) {
        g_fpReads++;
        g_fpReadBytes += reg_cx;
    }
    if (g_fpInts.size() > 4096) return;
    const Bit16u ip = (Bit16u)(oldeip - 2);
    const unsigned long long key = ((unsigned long long)(num & 0xff) << 40) | ((unsigned long long)reg_ah << 32) |
                                   ((unsigned long long)(Bit16u)SegValue(cs) << 16) | ip;
    FpIntSite &site = g_fpInts[key];
    if (site.n++) return;
    site.v86 = !cpu.pmode || (reg_flags & FLAG_VM);
    if (!site.v86) return;
    const PhysPt ssb = SegPhys(ss);
    for (int k = 0; k < 8; k++) {
        if (mem_readw_checked(ssb + (Bit16u)(reg_sp + 2 * k), &site.stack[k])) site.stack[k] = 0xDEAD;
    }
    Bit16u bp = reg_bp;
    for (int k = 0; k < 3; k++) {       // (a far frame: [bp] the caller's bp, [bp+2] the return IP, [bp+4] its CS)
        Bit16u next = 0;
        if (mem_readw_checked(ssb + (Bit16u)(bp + 2), &site.chain[2 * k]) ||
            mem_readw_checked(ssb + (Bit16u)(bp + 4), &site.chain[2 * k + 1]) || mem_readw_checked(ssb + bp, &next)) {
            site.chain[2 * k] = site.chain[2 * k + 1] = 0xDEAD;
        }
        bp = next;
    }
}

std::map<Bit32u, std::pair<unsigned, unsigned>> g_fpHooks;     // CS:IP -> calls, of them handled

std::map<Bit32u, unsigned> g_fpTlbBy;
void fprof_tlb_clear() { g_fpTlbBy[((Bit32u)(Bit16u)SegValue(cs) << 16) | (reg_eip & 0xffff)]++; }

void fprof_hooks_dump() {
    {
        std::vector<std::pair<unsigned, Bit32u>> v;
        for (const auto &it : g_fpTlbBy) v.push_back({ it.second, it.first });
        std::sort(v.rbegin(), v.rend());
        std::string line;
        char buf[48];
        for (size_t k = 0; k < v.size() && k < 16; k++) {
            snprintf(buf, sizeof buf, " %04X:%04X %u", (unsigned)(v[k].second >> 16), (unsigned)v[k].second & 0xffff, v[k].first);
            line += buf;
        }
        wclog(1, "Privateer: TLB clears by the guest's CS:IP at the time:%s", line.c_str());
        for (size_t k = 0; k < v.size() && k < 2; k++) {
            const Bit16u cs = (Bit16u)(v[k].second >> 16), ip = (Bit16u)v[k].second;
            std::string bytes;
            for (int i = -16; i < 32; i++) {
                Bit8u b = 0;
                if (mem_readb_checked(((PhysPt)cs << 4) + (Bit16u)(ip + i), &b)) b = 0xEE;
                snprintf(buf, sizeof buf, "%s%02X", i == 0 ? " [" : i == 1 ? "] " : " ", b);
                bytes += buf;
            }
            wclog(1, "Privateer: TLB clears: the code at %04X:%04X-16:%s (linear, as the V86 machine sees it)", cs, ip, bytes.c_str());
        }
    }
    std::vector<std::pair<unsigned, Bit32u>> v;
    unsigned all = 0, handled = 0;
    for (const auto &it : g_fpHooks) {
        v.push_back({ it.second.first, it.first });
        all += it.second.first;
        handled += it.second.second;
    }
    std::sort(v.rbegin(), v.rend());
    std::string line;
    char buf[64];
    for (size_t k = 0; k < v.size() && k < 40; k++) {
        snprintf(buf, sizeof buf, " %04X:%04X %u/%u", (unsigned)(v[k].second >> 16), (unsigned)v[k].second & 0xffff, v[k].first,
                 g_fpHooks[v[k].second].second);
        line += buf;
    }
    wclog(1, "Privateer: core hook calls over %u frames: %u (%u handled), at %u places; the busiest (calls/handled):%s", g_fpFrame,
          all, handled, (unsigned)g_fpHooks.size(), line.c_str());
}

void fprof_sample() {
    if (g_slowMs > 0 && g_fpPCs.size() < (1u << 20)) g_fpPCs.push_back(((Bit32u)(Bit16u)SegValue(cs) << 16) | (reg_eip & 0xffff));
}

void fprof_frame() {
    if (g_slowMs < 0) {
        const char *env = getenv("WCPRIVSLOW");
        g_slowMs = env && env[0] ? atof(env) : 0;
        if (g_slowMs <= 0) return;
        wc_fprof_on = true;
        wc_fprof_int = fprof_int;
        const char *hooks = getenv("WCPRIVSLOW_HOOKS");
        wc_fprof_hooks = hooks && hooks[0] ? atoi(hooks) : 0;
        if (wc_fprof_hooks) wc_tlb_clear_probe = fprof_tlb_clear;
        const char *dir = getenv("WCNET_DUMP_DIR");
        const std::string path = std::string(dir && dir[0] ? dir : ".") + "/fprof.csv";
        g_fpCsv = fopen(path.c_str(), "w");
        if (g_fpCsv) {
            fprintf(g_fpCsv, "frame,emu_ms,wall_ms,frame_wall,frame_emu,kinstr,core,corehook,corehook_n,callback,net,"
                             "events,vsync,present,ticks,yield,yield_n,yield_max,idle,idle_n,idle_max,other,ints,int67,int21,core_max,cb_max,cb_id,probe,tlb_clears,tlb_inits,framehook\n");
        }
        wclog(1, "Privateer: frames longer than %.1f ms logged (load segment %04X), each frame to %s", g_slowMs,
              g_privLoadSeg, path.c_str());
    }
    if (g_slowMs <= 0) return;
    const double wall = wc_fprof_now(), emu = PIC_FullIndex();
    if (g_fpWall < 0) g_fpWall0 = wall;
    if (g_fpWall >= 0 && emu - g_fpEmu < 2000) {
        double d[FP_N];
        unsigned n[FP_N];
        for (int b = 0; b < FP_N; b++) {
            d[b] = wc_fprof_ms[b] - g_fpMs[b];
            n[b] = wc_fprof_count[b] - g_fpCount[b];
        }
        const double w = wall - g_fpWall, e = emu - g_fpEmu;
        const double other = w - d[FP_CORE] - d[FP_CALLBACK] - d[FP_EVENTS] - d[FP_TICKS] - d[FP_YIELD] - d[FP_IDLE];
        unsigned int67 = 0, int21 = 0;
        for (const auto &it : g_fpInts) {
            if ((it.first >> 40) == 0x67) int67 += it.second.n;
            if ((it.first >> 40) == 0x21) int21 += it.second.n;
        }
        g_fpFrame++;
        if (wc_fprof_hooks && g_fpFrame % 500 == 0) fprof_hooks_dump();
        if (g_fpCsv) {
            fprintf(g_fpCsv, "%u,%.2f,%.2f,%.2f,%.2f,%u,%.2f,%.2f,%u,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%u,%.2f,%.2f,%u,%.2f,"
                    "%.2f,%u,%u,%u,%.2f,%.2f,%u,%.2f,%u,%u,%.2f\n", g_fpFrame, g_fpEmu, g_fpWall - g_fpWall0, w, e, (unsigned)g_fpPCs.size(),
                    d[FP_CORE], d[FP_COREHOOK], n[FP_COREHOOK], d[FP_CALLBACK], d[FP_NET], d[FP_EVENTS], d[FP_VSYNC],
                    d[FP_PRESENT], d[FP_TICKS], d[FP_YIELD], n[FP_YIELD], wc_fprof_max[FP_YIELD], d[FP_IDLE], n[FP_IDLE],
                    wc_fprof_max[FP_IDLE], other, g_fpIntsAll, int67, int21,
                    wc_fprof_max[FP_CORE], wc_fprof_cb_max, (unsigned)wc_fprof_cb_max_id, g_fpProbe,
                    wc_tlb_clears - g_fpTlbClears, wc_tlb_inits - g_fpTlbInits, d[FP_FRAMEHOOK]);
        }
        if (w > g_slowMs) {
            g_fpSlow++;
            wclog(1, "Privateer: slow frame %u (#%u) at emulated %.3f s: %.1f ms (emulated %.1f), guest %uk instructions; "
                  "host: core %.1f (its hooks %.1f, %u calls), callbacks %.1f (network wait %.1f), events %.1f (hi-res "
                  "retrace %.1f, present %.1f), ticks %.1f, yielded %.1f (%u, longest %.1f), idle %.1f (%u, longest %.1f), "
                  "unaccounted %.1f; the frame's hook %.1f; longest core run %.1f, longest callback %.1f (number %u, called at %04X:%04X: %s); this log %.1f; core and events and callbacks and ticks sampled 1 in 16",
                  g_fpSlow, g_fpFrame, g_fpEmu / 1000, w, e, (unsigned)g_fpPCs.size(), d[FP_CORE],
                  d[FP_COREHOOK], n[FP_COREHOOK], d[FP_CALLBACK], d[FP_NET], d[FP_EVENTS], d[FP_VSYNC], d[FP_PRESENT],
                  d[FP_TICKS], d[FP_YIELD], n[FP_YIELD], wc_fprof_max[FP_YIELD], d[FP_IDLE], n[FP_IDLE],
                  wc_fprof_max[FP_IDLE], other, d[FP_FRAMEHOOK], wc_fprof_max[FP_CORE], wc_fprof_cb_max, (unsigned)wc_fprof_cb_max_id,
                  wc_fprof_cb_max_at >> 16, wc_fprof_cb_max_at & 0xffff, CALLBACK_GetDescription(wc_fprof_cb_max_id), g_fpProbe);
            // the interrupts, most made first
            std::vector<std::pair<unsigned, unsigned long long>> ints;
            for (const auto &it : g_fpInts) ints.push_back({ it.second.n, it.first });
            std::sort(ints.rbegin(), ints.rend());
            std::string line;
            char buf[256];
            for (size_t k = 0; k < ints.size() && k < 8; k++) {
                const unsigned long long key = ints[k].second;
                const FpIntSite &site = g_fpInts[key];
                snprintf(buf, sizeof buf, "%sint %02X/%02X x%u at %04X:%04X", k ? "; " : "", (unsigned)(key >> 40),
                         (unsigned)(key >> 32) & 0xff, ints[k].first, (unsigned)(key >> 16) & 0xffff, (unsigned)key & 0xffff);
                line += buf;
                if (site.v86 && k < 4) {
                    snprintf(buf, sizeof buf, " (stack %04X %04X %04X %04X %04X %04X; bp chain %04X:%04X %04X:%04X %04X:%04X)",
                             site.stack[0], site.stack[1], site.stack[2], site.stack[3], site.stack[4], site.stack[5],
                             site.chain[1], site.chain[0], site.chain[3], site.chain[2], site.chain[5], site.chain[4]);
                    line += buf;
                }
            }
            wclog(1, "Privateer: slow frame %u: %u interrupts: %s", g_fpSlow, g_fpIntsAll, ints.empty() ? "none" : line.c_str());
            if (g_fpReads || !g_fpSeeks.empty()) {
                line.clear();
                for (const Bit32u at : g_fpSeeks) {
                    snprintf(buf, sizeof buf, " %X", at);
                    line += buf;
                }
                wclog(1, "Privateer: slow frame %u: %u DOS reads, %u bytes; seeks to%s", g_fpSlow, g_fpReads, g_fpReadBytes, line.c_str());
            }
            // the guest's code: by segment, then the busiest places
            std::map<Bit16u, unsigned> bySeg;
            std::map<Bit32u, unsigned> byPc;
            for (const Bit32u pc : g_fpPCs) {
                bySeg[pc >> 16]++;
                byPc[pc]++;
            }
            std::vector<std::pair<unsigned, Bit32u>> segs, pcs;
            for (const auto &it : bySeg) segs.push_back({ it.second, it.first });
            for (const auto &it : byPc) pcs.push_back({ it.second, it.first });
            std::sort(segs.rbegin(), segs.rend());
            std::sort(pcs.rbegin(), pcs.rend());
            line.clear();
            for (size_t k = 0; k < segs.size() && k < 10; k++) {
                snprintf(buf, sizeof buf, "%s%04X %u", k ? ", " : "", (unsigned)segs[k].second, segs[k].first);
                line += buf;
            }
            line += "; places";
            for (size_t k = 0; k < pcs.size() && k < 10; k++) {
                snprintf(buf, sizeof buf, " %04X:%04X %u", (unsigned)(pcs[k].second >> 16), (unsigned)pcs[k].second & 0xffff,
                         pcs[k].first);
                line += buf;
            }
            wclog(1, "Privateer: slow frame %u: code (samples of 1000 instructions, by CS): %s", g_fpSlow, line.c_str());
            if (g_fpCsv) fflush(g_fpCsv);
        }
    }
    g_fpWall = wall;
    g_fpEmu = emu;
    for (int b = 0; b < FP_N; b++) {
        g_fpMs[b] = wc_fprof_ms[b];
        g_fpCount[b] = wc_fprof_count[b];
        wc_fprof_max[b] = 0;
    }
    wc_fprof_cb_max = 0;
    g_fpPCs.clear();
    g_fpInts.clear();
    g_fpIntsAll = 0;
    g_fpSeeks.clear();
    g_fpReads = g_fpReadBytes = 0;
    g_fpTlbClears = wc_tlb_clears;
    g_fpTlbInits = wc_tlb_inits;
    g_fpProbe = wc_fprof_now() - wall;
}


// Calls of the game's functions from the layer (TIE Fighter's way, for a 16-bit program): at seg088:0B2E's entry the
// registers are kept, the call's data put on the stack (SS is DGROUP there: the game passes stack addresses as near
// pointers itself), its arguments pushed and a far return to that same entry, and the function entered; back at the
// entry with the stack where it was left, its result is taken, everything given back, and the game's own call goes on.
struct PrivCall {
    Bit16u para, off;               // the function (a root segment's paragraph, as scripts/wcexe.py gives it)
    std::vector<Bit8u> data;        // put on the stack first; an argument kStackArg + n is the address of data[n]
    std::vector<Bit32u> args;       // the words in the order the function declares them
    void (*done)(int tag, Bit16u ax, Bit16u dx);
    void (*doneObj)(int tag, Bit16u obj);      // (a spawn's: the object made, 0 none)
    void (*cancel)(int tag);                    // the call dropped before it ran (its guard failed, or the flight changed)
    void (*before)(int tag);                    // just before it runs (what the function must find set)
    int tag;
    int castSlot;                               // (a spawn's cast name: its slot, -1 none)
    // the object the call works on: checked just before it runs (still that kind, in the scene, its damage model the
    // same): what was queued in one frame may have died, been freed or been left behind by the next
    Bit16u guardObj, guardVtable, guardModelOff, guardModelSeg;
    // ... and what the arguments were read from, read again (false: they are stale -- the call dropped).  A jump makes
    // the scene anew, and the near heap's first fit gives a new object the old one's address: the vtable and the scene
    // pass, but a far record read from the old one (the weapons a gunner's volley was queued with, an AI's brain) is
    // freed memory by then; the game's routine run on it wrote into whatever had the block (the user, 2026-11-30, a
    // crew's pilot jumping New Detroit <-> New Constantinople six times: the game's error 0404, a memory handler asked
    // for that is not there -- a corrupted block's)
    bool (*guardArgs)(const PrivCall &c);
    PrivCall() : para(0), off(0), done(NULL), doneObj(NULL), cancel(NULL), before(NULL), tag(0), castSlot(-1), guardObj(0), guardVtable(0), guardModelOff(0),
                 guardModelSeg(0), guardArgs(NULL) {}
};
enum { kStackArg = 0x10000, kCastArg = 0x40000 };     // kCastArg + slot: the near address of that cast's name
// Our ships' cast names (a ship keeps a near pointer to its cast's name, +0xE): one 9-byte slot a cast in a block of the
// game's own near heap (16 slots, 144 bytes, made once a program run by its malloc, seg000:0861, at the first spawn);
// until it is there, or should it fail, the old scratch in the program's unused usage line (one name for all)
enum { kCastSlots = 16, kCastSlotBytes = 9, kNearMallocRoot = 0x0861 };
Bit16u g_castBlock;
bool g_castBlockAsked;
std::string g_castNames[kCastSlots];
int g_castNext;
Bit16u cast_slot_address(int slot);
std::deque<PrivCall> g_calls;
struct Saved {
    bool active;
    Bit16u ip, cs, sp, back;        // the place, the stack pointer before and after our part
    Bit32u eax, ebx, ecx, edx, esi, edi, ebp, flags;
    Bit16u ds, es;
} g_saved;

static bool call_guard_ok(const PrivCall &c) {
    if (!c.guardObj) {
        return true;
    }
    if (priv_r16(c.guardObj) != c.guardVtable || !priv_scene_has(c.guardObj)) {
        return false;
    }
    if (c.guardModelSeg && (priv_r16((Bit16u)(c.guardObj + 0x56)) != c.guardModelOff || priv_r16((Bit16u)(c.guardObj + 0x58)) != c.guardModelSeg)) {
        return false;
    }
    if (c.guardArgs && !c.guardArgs(c)) {
        return false;
    }
    return true;
}

static void call_dropped(const PrivCall &c, const char *why) {
    wclog(2, "Privateer: a call of ours to %04X:%04X dropped (%s)", c.para, c.off, why);
    if (c.cancel) {
        c.cancel(c.tag);
    } else if (c.doneObj) {
        c.doneObj(c.tag, 0);
    }
}

// Every call queued and not yet running dropped: the flight they were queued in is over (a landing, a death, a jump)
void calls_flush(const char *why) {
    const size_t keep = g_saved.active ? 1 : 0;     // (the one running finishes: it returns to our place)
    while (g_calls.size() > keep) {
        PrivCall c = g_calls.back();
        g_calls.pop_back();
        call_dropped(c, why);
    }
}

bool run_calls() {
    if (g_saved.active && reg_ip == g_saved.ip && SegValue(cs) == g_saved.cs && reg_sp == g_saved.back) {
        const Bit16u ax = reg_ax, dx = reg_dx;
        PrivCall done = g_calls.front();
        g_calls.pop_front();
        reg_esp = (reg_esp & 0xffff0000) | g_saved.sp;
        reg_eax = g_saved.eax;
        reg_ebx = g_saved.ebx;
        reg_ecx = g_saved.ecx;
        reg_edx = g_saved.edx;
        reg_esi = g_saved.esi;
        reg_edi = g_saved.edi;
        reg_ebp = g_saved.ebp;
        SegSet16(ds, g_saved.ds);
        SegSet16(es, g_saved.es);
        reg_flags = g_saved.flags;
        lflags.type = t_UNKNOWN;
        g_saved.active = false;
        if (done.done) {
            done.done(done.tag, ax, dx);
        }
        if (done.doneObj) {
            done.doneObj(done.tag, ax);
        }
    } else if (g_saved.active) {
        return false;               // (the place reached again inside our call: the game's own business)
    }
    while (!g_calls.empty() && !call_guard_ok(g_calls.front())) {
        PrivCall c = g_calls.front();
        g_calls.pop_front();
        call_dropped(c, "its object is gone");
    }
    if (g_calls.empty()) {
        return false;
    }
    FillFlags();
    const PrivCall &c = g_calls.front();
    if (c.before) c.before(c.tag);
    const Bit16u castAt = cast_slot_address(c.castSlot);
    g_saved.active = true;
    g_saved.ip = reg_ip;
    g_saved.cs = SegValue(cs);
    g_saved.sp = reg_sp;
    g_saved.eax = reg_eax;
    g_saved.ebx = reg_ebx;
    g_saved.ecx = reg_ecx;
    g_saved.edx = reg_edx;
    g_saved.esi = reg_esi;
    g_saved.edi = reg_edi;
    g_saved.ebp = reg_ebp;
    g_saved.ds = SegValue(ds);
    g_saved.es = SegValue(es);
    g_saved.flags = reg_flags;
    const Bit16u dataAt = (Bit16u)((reg_sp - c.data.size()) & ~1u);
    for (size_t i = 0; i < c.data.size(); i++) {
        mem_writeb(SegPhys(ss) + (Bit16u)(dataAt + i), c.data[i]);
    }
    reg_sp = dataAt;
    for (size_t i = c.args.size(); i-- > 0;) {
        const Bit32u a = c.args[i];
        CPU_Push16(a >= kCastArg ? castAt : a >= kStackArg ? (Bit16u)(dataAt + (a - kStackArg)) : (Bit16u)a);
    }
    g_saved.back = reg_sp;
    CPU_Push16(g_saved.cs);
    CPU_Push16(g_saved.ip);
    SegSet16(ds, g_ds);
    SegSet16(cs, (Bit16u)(g_privLoadSeg + c.para));
    reg_eip = c.off;
    return true;
}

bool queue_call(const PrivCall &c) {
    if (g_calls.size() >= 16) {
        wclog(1, "Privateer: calls queued past 16: %04X:%04X dropped", c.para, c.off);   // (a list has a cap)
        return false;
    }
    g_calls.push_back(c);
    return true;
}

// The cast name a spawn of ours gives its ship (the ship keeps a near pointer to it, so it must stay): in the tail of
// the program's usage line at DGROUP:0074 ("..., or RF to run Righteous Fire.", printed only when PRCD.EXE is run
// alone), which no flight reads.  The type's and appearance's names go on the stack with the call's data.
enum { kScratch = 0x0074 + 28, kScratchSize = 29 };
// The AI held for these ships' controllers (puppets: wcnet_priv_session.cpp): their think, seg042:0944, returns at once.
enum { kSeg042 = 0x1DFE, kNpcThink = 0x0944, kHeldCap = 32, kSeg053 = 0x23BA };   // (held: 7 pilots and 16 encounter ships at most)
// The game's error report, seg050:0006(code): 1303 is its near heap with no block big enough (the program then ends,
// and PRIV.EXE starts it again at its title).
enum { kSeg050 = 0x20F8, kGameError = 0x0006 };
// The game's near malloc, seg142:012B(size): watched for the largest request and the stack's headroom at each (SP less
// the heap's end at ds:3FFC: the allocator's own test, error 1308 when SP is below it), ours (a call of the layer's in
// progress) apart from the game's
enum { kSeg142 = 0x4E42, kNearMalloc = 0x012B };
// A dying ship's hold ejected as cargo pods: seg053:0C0B calls seg036:1692(hold far, scene, 1) with the ship's
// allocation in DI (the ship less 2; measured with PRIVWATCH: a merchant killed, its 3-4 pods made by seg036:0C90).  A puppet's death must drop nothing: its owner's game drops the real pods and shares
// them (else every game drops its own and shares them too: the cargo of one death in every game times every game)
enum { kDeathEject = 0x0C0B, kDeathEjectAfter = 0x0C10 };
// A dead ship's handler, seg053:0A0B(this, scene, ship): called only for a ship whose alive byte is 0 -- its death begun
// (an explosion, at 0B6F a pilot angry at the player taken out of the game's lists, seg026:0079 and seg013:0748, the
// pilot's comm line stopped, the cargo) and, when its time is out, its explosion's sound (0A5D: sound 0x1B with no
// place, so as loud 50 km off as beside us: measured) and its removal from the scene.  A ship of ours seen here died
// (not merely left behind: section 18); a puppet we give back (the memory governor's, one with no word for 20 s, one
// gone from its owner's game, a parked one) dies here without its sound.  (Its 0B6F block left out too, at first --
// taken for a kill's credit -- a given-back puppet our shots had angered stayed in those lists after the game freed it:
// the 8-pilot load test's owner reported error 1407 seconds after two give-backs, its flight ended.)
// The brain's choice of a target, seg014:0531: at 05B4 "cmp word [0E3E], 0" (a hostile ship bearing on us), at 05BE the
// ship in AX stored as the target (mov [bp-6], ax; push ax; the field; call seg083:01AF); at 066C the player's ship is
// in AX (seg085:001D's answer: a brain hostile to the player with no target takes the player), stored the same way
enum { kSeg014 = 0x1089, kBrainThreat = 0x05B4, kBrainThreatTake = 0x05BE, kBrainPlayer = 0x066C, kKeptPointersHold = 180 };
enum { kDeadShip = 0x0A0B, kDeathSound = 0x0A5D, kDeathSoundAfter = 0x0A73 };
// The stack's high-water mark (a measurement): DGROUP's top 0xFFF6 - _stklen (ds:620A) up is the stack, below it the
// heap (seg142:0004).  At a frame's entry the unused stack below SP (less 256 bytes) is painted with a pattern; the
// lowest byte no longer the pattern is the deepest the stack has been since, interrupts and all.
enum { kStackLen = 0x620A, kStackPaint = 0x5A };
struct StackPaint {
    bool painted;
    Bit16u from, to;            // painted [from, to)
    int deepest;                // the lowest headroom over the heap's end seen (1 << 30: none)
    StackPaint() : painted(false), from(0), to(0), deepest(1 << 30) {}
} g_paint;


// A ship's AI target.  The controller's +2 (far) is its control record, a block of Origin's far heap of 4 paragraphs
// (60 bytes of data: the stick, the fire bits, the pilot at +0x23); the heap's blocks are paragraphs with a header --
// the size at seg:0000 (signed, negative while in use; seg143:056E walks them), the block before's segment at seg:0002,
// the data from seg:0004 -- and the AI's own data made with the record lies in the blocks right after it, where its
// target stands as its ship (near, at several places) and its damage model (far: the ship's +0x56, offset then
// segment): measured, 4-6 places within 1 KB after the record.  The controller and the pilot hold no pointer to it.  So
// the target is a ship whose pointer and model pointer are both in one of the blocks after the record (each block
// checked: in use, its back link the block before's), and a new target is written in that block's data alone.  (The
// first way scanned 1 KB from the record's data as if one block, headers and all, and wrote every word equal to the old
// target or its model's segment: the next blocks' headers' links among them -- measured, writes at +740..+894 of a
// 60-byte record; the game's heap check, seg143:054E, then reported error 1407 and the flight ended: the 8-pilot load
// test's owner, seconds after its AIs were turned on pilots.)
enum { kPlanBlocksCap = 12, kBlockBytesCap = 0x800, kPlanSpan = 0x400 };

struct FarBlock { Bit16u seg; int bytes; };               // data from seg:0004, that many bytes
static bool far_block(Bit16u seg, FarBlock *out) {
    Bit16u w = 0;
    if (!seg || seg < 0x0100 || mem_readw_checked((PhysPt)seg << 4, &w)) return false;
    const int paras = -(Bit16s)w;                         // (in use: negative)
    if (paras < 2 || paras * 16 > kBlockBytesCap) return false;
    out->seg = seg;
    out->bytes = paras * 16 - 4;
    return true;
}

// The blocks of a ship's AI: its control record's and the ones right after it in the far heap, kPlanSpan bytes at most
static int plan_blocks(Bit16u ship, FarBlock out[], int cap) {
    const Bit16u ctl = priv_r16((Bit16u)(ship + kShipController));
    const Bit16u poff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, pseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    if (poff != 4 || !far_block(pseg, &out[0])) return 0;
    int n = 1, span = out[0].bytes + 4;
    Bit16u prev = pseg;
    int prevParas = span / 16;
    while (n < cap && span < kPlanSpan) {
        const Bit16u next = (Bit16u)(prev + prevParas);
        Bit16u size = 0, link = 0;
        if (mem_readw_checked((PhysPt)next << 4, &size) || mem_readw_checked(((PhysPt)next << 4) + 2, &link) || link != prev) break;
        int paras = (Bit16s)size;
        if (paras < 0) paras = -paras;
        if (paras < 1 || paras * 16 > kBlockBytesCap) break;
        if (far_block(next, &out[n])) n++;          // (in use: its data counts; a free block is stepped over)
        span += paras * 16;
        prev = next;
        prevParas = paras;
    }
    return n;
}

// Where in a block a ship stands as a target: its near pointer's places and its model's far pointer's (false: the model
// pointer is not in the block, so it is no target there)
static bool target_places(const FarBlock &blk, Bit16u ship, std::vector<int> &nearAt, std::vector<int> &modelAt) {
    nearAt.clear();
    modelAt.clear();
    const Bit16u mo = priv_r16((Bit16u)(ship + kShipModel)), ms = priv_r16((Bit16u)(ship + kShipModel + 2));
    if (!ms) return false;
    const PhysPt base = ((PhysPt)blk.seg << 4) + 4;
    for (int k = 0; k + 1 < blk.bytes; k++) {
        Bit16u w = 0, w2 = 0;
        if (mem_readw_checked(base + k, &w)) return false;
        if (w == ship) nearAt.push_back(k);
        if (w == mo && k + 3 < blk.bytes && !mem_readw_checked(base + k + 2, &w2) && w2 == ms) modelAt.push_back(k);
    }
    return !modelAt.empty() && !nearAt.empty();
}

// The ship its AI is after (0: none known)
static Bit16u plan_target(Bit16u ship) {
    FarBlock blocks[kPlanBlocksCap];
    const int nb = plan_blocks(ship, blocks, kPlanBlocksCap);
    Bit16u ships[48];
    const int ns = priv_scene_ships(ships, 48);
    std::vector<int> nearAt, modelAt;
    for (int b = 1; b < nb; b++) {          // (the maneuver records; the plan's own block holds none)
        for (int i = 0; i < ns; i++) {
            if (ships[i] == ship || !priv_ship_is_alive(ships[i])) continue;
            if (target_places(blocks[b], ships[i], nearAt, modelAt)) return ships[i];
        }
    }
    return 0;
}

// How angry a ship's pilot is at the player: its anger count (the pilot's +0x1A) and, as 0x100, its mood's bit 1 (+0x19):
// both raised by a hit of the player's (the hit routine, seg053:1157) and by a hostile line of the player's comm (a
// taunt: measured, "Live or die.  Your choice." to a pirate, +0x19 FC -> FE, +0x1A 0 -> 1).  The pilot is a near object
// at the control record's +0x23 (the controller's +2, far).  -1: no pilot to read.  Reads only; at the frame.
static int pilot_anger_of(Bit16u ship) {
    const Bit16u ctl = priv_r16((Bit16u)(ship + kShipController));
    const Bit16u poff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, pseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    Bit16u pilot = 0;
    if (!pseg || mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + 0x23), &pilot) || !pilot) return -1;
    return priv_r8((Bit16u)(pilot + 0x1A)) | ((priv_r8((Bit16u)(pilot + 0x19)) & 2) << 7);
}

// An AI ship's brain and its target, as the game keeps them.  The AI's think (seg042:0944) has the control record's
// method give it the pilot (a near object: the record's +0x23; its +0 the ship itself) and runs it (seg013:00AE); the
// pilot's +0x13 is its brain (near), whose +0x12 is the ship it is after: copied each think to ds:0E42 for the
// maneuvers (seg014:0B04), chosen by the brain itself among the scene's ships (seg014:0538-0760: the nearest by its
// relation, seg014:1C83 -- the player by the pilot's own attitude, brain+0x6; any other ship by the factions' table at
// ds:65B6 -- one in trouble, the player when it has nobody) and always written through the game's own pointer setter,
// seg083:01AF(field, ship): the field's old ship let go, the new one stored and the field registered in the game's list
// of such pointers (ds:67FD: a count, then a far array of 200), which the game clears when a ship is destroyed (bolts'
// shooters, missiles', the comm's speaker are kept the same way).  0: not an AI ship's brain we can vouch for.
static Bit16u ai_brain(Bit16u ship) {
    if (!priv_ship_is_alive(ship)) return 0;
    const Bit16u ctl = priv_r16((Bit16u)(ship + kShipController));
    if (!ctl || priv_r16(ctl) != kAiControllerVtable) return 0;
    const Bit16u roff = priv_r16((Bit16u)(ctl + 2)), rseg = priv_r16((Bit16u)(ctl + 4));
    Bit16u pilot = 0;
    if (!rseg || mem_readw_checked(((PhysPt)rseg << 4) + (Bit16u)(roff + 0x23), &pilot) || !pilot) return 0;
    if (priv_r16(pilot) != ship) return 0;                      // (the pilot's +0 is its own ship)
    const Bit16u brain = priv_r16((Bit16u)(pilot + kPilotBrain));
    return brain > 0x6000 && brain < 0xF000 ? brain : 0;
}

// The brain's attitude to its own game's player (brain+6: 0 and 1 hostile, 2 neutral, 3 and 4 friendly -- the cases of
// seg014:0191's count and of 078E); -1: no AI brain to vouch for
static int ai_attitude_of(Bit16u ship) {
    const Bit16u brain = ai_brain(ship);
    return brain ? priv_r8((Bit16u)(brain + 6)) : -1;
}

static Bit16u ai_target_of(Bit16u ship) {
    const Bit16u brain = ai_brain(ship);
    return brain ? priv_r16((Bit16u)(brain + kBrainTarget)) : 0;
}

// The ship's target set by the game's own setter (queued for the frame's call place, guarded by the ship): false when
// it is no AI ship we can vouch for, or the call cannot be queued
// (the brain's field still the ship's, the target still a ship of the scene: the setter keeps the field's address in
// the game's list of kept pointers, cleared when the target dies -- a stale one is a write into freed memory later)
static bool ai_target_args_ok(const PrivCall &c) {
    return ai_brain(c.guardObj) && (Bit16u)(ai_brain(c.guardObj) + kBrainTarget) == (Bit16u)c.args[0] && priv_ship_is_alive((Bit16u)c.args[1]) &&
           priv_scene_has((Bit16u)c.args[1]);
}
static bool ai_set_target(Bit16u ship, Bit16u target) {
    const Bit16u brain = ai_brain(ship);
    if (!brain || !target || !priv_ship_is_alive(target)) return false;
    PrivCall c;
    c.para = kSeg083;
    c.off = kPointerSet;
    c.args.push_back((Bit16u)(brain + kBrainTarget));
    c.args.push_back(target);
    c.guardObj = ship;
    c.guardVtable = kShipVtable;
    c.guardModelOff = priv_r16((Bit16u)(ship + 0x56));
    c.guardModelSeg = priv_r16((Bit16u)(ship + 0x58));
    c.guardArgs = ai_target_args_ok;
    c.tag = target;
    return queue_call(c);
}

// The game's list of kept pointers: how many of its 200 are taken (a full list is the game's error 6281 and its end)
static int kept_pointers() {
    return (Bit16s)priv_r16(kKeptPointers);
}

// A test aid (!privbrains, at the next frame): every AI ship's target as its brain has it
bool g_brainDump;
static void brain_dump_frame() {
    if (!g_brainDump) return;
    g_brainDump = false;
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    std::string at;
    for (int i = 0; i < n; i++) {
        const Bit16u b = ai_brain(ships[i]);
        if (!b) continue;
        const Bit16u t = priv_r16((Bit16u)(b + kBrainTarget));
        char c[96];
        snprintf(c, sizeof c, " %04X(%s)->%04X(%s)", ships[i], priv_ship_cast_name(ships[i]).c_str(), t, t ? priv_ship_cast_name(t).c_str() : "-");
        at += c;
    }
    wclog(1, "Privateer: AI targets (the player ds:%04X; kept pointers %d of 200):%s", priv_r16(kPlayerShip), kept_pointers(), at.c_str());
}

// A test aid (!privplan, at the next frame): the last spawned ship's plan's blocks and where each live scene ship's
// pointer (n) and model pointer (m) stand in them; also every far pointer in the plan's own block
bool g_planDump;
extern Bit16u g_lastSpawned;
static void plan_dump_frame() {
    if (!g_planDump) return;
    g_planDump = false;
    const Bit16u ship = g_lastSpawned;
    FarBlock blocks[kPlanBlocksCap];
    const int nb = plan_blocks(ship, blocks, kPlanBlocksCap);
    const Bit16u ctl = priv_r16((Bit16u)(ship + kShipController));
    wclog(1, "Privateer: plan of ds:%04X: controller %04X, plan %04X:%04X, %d blocks", ship, ctl, priv_r16((Bit16u)(ctl + 4)), priv_r16((Bit16u)(ctl + 2)), nb);
    Bit16u ships[48];
    const int ns = priv_scene_ships(ships, 48);
    {
        // the controller (near) and the pilot (near, the record's +0x23): ship pointers in them, and far blocks they point at
        std::string at;
        Bit16u pilot = 0;
        const Bit16u roff = priv_r16((Bit16u)(ctl + 2)), rseg = priv_r16((Bit16u)(ctl + 4));
        if (rseg) mem_readw_checked(((PhysPt)rseg << 4) + (Bit16u)(roff + 0x23), &pilot);
        const Bit16u objs[2] = { ctl, pilot };
        for (int o = 0; o < 2; o++) {
            for (int k = 0; objs[o] && k < 0x80; k++) {
                const Bit16u w = priv_r16((Bit16u)(objs[o] + k)), w2 = priv_r16((Bit16u)(objs[o] + k + 2));
                char c[48];
                for (int i = 0; i < ns; i++) {
                    if (w == ships[i]) { snprintf(c, sizeof c, " %s+%02X=n%04X", o ? "pilot" : "ctl", k, ships[i]); at += c; }
                }
                FarBlock fb;
                if (w == 4 && far_block(w2, &fb)) {
                    std::string in;
                    const PhysPt base = ((PhysPt)fb.seg << 4) + 4;
                    for (int j = 0; j + 1 < fb.bytes; j++) {
                        const Bit16u x = mem_readw(base + j), x2 = j + 3 < fb.bytes ? mem_readw(base + j + 2) : 0;
                        for (int i = 0; i < ns; i++) {
                            char d[32];
                            if (x == ships[i]) { snprintf(d, sizeof d, " n%04X@%d", ships[i], j); in += d; }
                            if (x == priv_r16((Bit16u)(ships[i] + kShipModel)) && x2 && x2 == priv_r16((Bit16u)(ships[i] + kShipModel + 2))) {
                                snprintf(d, sizeof d, " m%04X@%d", ships[i], j); in += d;
                            }
                        }
                    }
                    snprintf(c, sizeof c, " %s+%02X->%04X(%d):", o ? "pilot" : "ctl", k, fb.seg, fb.bytes);
                    at += c + (in.empty() ? std::string(" -") : in);
                }
            }
        }
        wclog(1, "Privateer:   controller/pilot (pilot ds:%04X):%s", pilot, at.empty() ? " none" : at.c_str());
    }
    for (int b = 0; b < nb; b++) {
        std::string at;
        const PhysPt base = ((PhysPt)blocks[b].seg << 4) + 4;
        for (int k = 0; k + 1 < blocks[b].bytes; k++) {
            const Bit16u w = mem_readw(base + k), w2 = k + 3 < blocks[b].bytes ? mem_readw(base + k + 2) : 0;
            for (int i = 0; i < ns; i++) {
                char c[40];
                if (w == ships[i]) { snprintf(c, sizeof c, " n%04X@%d", ships[i], k); at += c; }
                if (w == priv_r16((Bit16u)(ships[i] + kShipModel)) && w2 == priv_r16((Bit16u)(ships[i] + kShipModel + 2)) && w2) {
                    snprintf(c, sizeof c, " m%04X@%d", ships[i], k); at += c;
                }
            }
        }
        std::string hex;
        for (int k = 0; b == 0 && k < blocks[b].bytes && k < 64; k++) {
            char c[4];
            snprintf(c, sizeof c, "%02X", mem_readb(base + k));
            hex += c;
            if (k % 2) hex += ' ';
        }
        wclog(1, "Privateer:   block %d %04X (%d bytes):%s%s%s", b, blocks[b].seg, blocks[b].bytes, at.empty() ? " none" : at.c_str(), hex.empty() ? "" : " | ",
              hex.c_str());
    }
}


// Co-op extras (wcnet_priv_session.cpp, priv_session_wing_extras): the wing about to spawn is given more ships of its
// own -- a larger ship array from the game's heap, the old entries copied, its count raised -- so that the game itself
// makes them, with the wing's orders, in its formation, counted wherever the wing is (a mission's objectives too).
// Arrays are taken from the game's heap ahead of time (its malloc, seg000:0861, at a frame's entry: two kept ready
// while in a room); the old array is given back by its free (seg000:03BA) at the next frame.
std::vector<Bit16u> g_wingArrays, g_wingFrees;
bool g_wingArrayAsked;
std::vector<PhysPt> g_wingsExtended;        // (this flight's: a wing extended once)
// Wings whose extras other pilots' games make: waiting for the wing's first ship, whose names they are sent
// (priv_session_wing_shares).  At most 8; given up after 10 s.
struct SharesWaiting { PhysPt wing; int sphere; double since; };
std::vector<SharesWaiting> g_sharesWaiting;

void wing_array_made(int tag, Bit16u ax, Bit16u dx) {
    (void)tag; (void)dx;
    g_wingArrayAsked = false;
    if (ax && g_wingArrays.size() < 4) g_wingArrays.push_back(ax);
}

void wing_array_cancel(int tag) {
    (void)tag;
    g_wingArrayAsked = false;
}

bool queue_call(const PrivCall &c);
static void shares_frame() {
    const double now = PIC_FullIndex();
    for (size_t i = 0; i < g_sharesWaiting.size();) {
        const SharesWaiting &w = g_sharesWaiting[i];
        const Bit16u arr = mem_readw(w.wing + kWingShips);
        const Bit16u first = arr ? priv_r16(arr) : 0;
        const bool made = first && priv_ship_is_alive(first) && priv_scene_has(first);
        if (!made && now - w.since < 10000) {
            i++;
            continue;
        }
        priv_session_wing_shares(w.sphere, made ? first : 0);
        g_sharesWaiting.erase(g_sharesWaiting.begin() + i);
    }
}

static void wing_arrays_frame() {
    shares_frame();
    // the old arrays given back
    for (size_t i = 0; i < g_wingFrees.size(); i++) {
        PrivCall c;
        c.para = 0;
        c.off = 0x03BA;
        c.args.push_back(g_wingFrees[i]);
        queue_call(c);
    }
    g_wingFrees.clear();
    if (!priv_session_active() || g_wingArrays.size() >= 2 || g_wingArrayAsked) {
        return;
    }
    PrivCall c;
    c.para = 0;
    c.off = kNearMallocRoot;
    c.args.push_back(kWingArrayWords * 2);
    c.done = wing_array_made;
    c.cancel = wing_array_cancel;
    if (queue_call(c)) g_wingArrayAsked = true;
}

static void wing_extend(PhysPt wing, int sphere) {
    if (std::find(g_wingsExtended.begin(), g_wingsExtended.end(), wing) != g_wingsExtended.end()) {
        return;                 // (the game calls the spawn again while the wing is armed: extended once)
    }
    const int count = (Bit16s)mem_readw(wing + kWingCount);
    const Bit16u ships = mem_readw(wing + kWingShips);
    // the wing's cast: hostile ones only
    const Bit16u list = mem_readw(wing + kWingCastList), idx = mem_readw(wing + kWingCastIndex);
    std::string cast;
    if (list && idx < priv_r16((Bit16u)(list + 0x12))) {
        const Bit16u at = (Bit16u)(priv_r16((Bit16u)(list + 0x14)) + 8 * idx);
        for (int i = 0; i < 8; i++) {
            const Bit8u c = priv_r8((Bit16u)(at + i));
            if (!c) break;
            cast += (char)c;
        }
    }
    wclog(2, "Privateer: a wing of %d (%s) spawns at nav %d", count, cast.c_str(), sphere);
    bool share = false;
    int extras = priv_session_wing_extras(sphere, cast.c_str(), count, &share);
    if (share && g_sharesWaiting.size() < 8) {
        SharesWaiting w = { wing, sphere, PIC_FullIndex() };
        g_sharesWaiting.push_back(w);
    }
    if (extras <= 0 || count <= 0 || !ships) {
        return;
    }
    if (count + extras > kWingMaxCount) extras = kWingMaxCount - count;
    if (extras <= 0 || g_wingArrays.empty()) {
        wclog(1, "Privateer: co-op: the wing at nav %d (%d %s) not extended: %s", sphere, count, cast.c_str(),
              g_wingArrays.empty() ? "no array ready" : "it is full");
        return;
    }
    const Bit16u arr = g_wingArrays.back();
    g_wingArrays.pop_back();
    for (int i = 0; i < kWingArrayWords; i++) {
        priv_w16((Bit16u)(arr + 2 * i), i < count ? priv_r16((Bit16u)(ships + 2 * i)) : 0);
    }
    mem_writew(wing + kWingShips, arr);
    mem_writew(wing + kWingCount, (Bit16u)(count + extras));
    g_wingFrees.push_back(ships);
    if (g_wingsExtended.size() < 64) g_wingsExtended.push_back(wing);
    priv_session_wing_extended(sphere, extras);
    wclog(1, "Privateer: co-op: the wing at nav %d (%d %s) gets %d more of its own", sphere, count, cast.c_str(), extras);
}

void wings_flight_changed() {
    g_wingsExtended.clear();
    g_sharesWaiting.clear();
}

// A ship made angry at the player, as a hit from the player does (seg053:116A: its pilot -- the plan's +0x23, near --
// has +0x1A raised past the threshold at ds:0E1E and +0x19 bit 1 set); at the frame (the plan is far data)
enum { kPilotAnger = 0x1A, kPilotMood = 0x19, kAngerThreshold = 0x0E1E };
std::vector<Bit16u> g_angers;

bool g_pilotDump;
extern Bit16u g_lastSpawned;
static void pilot_dump_frame() {
    if (!g_pilotDump) return;
    g_pilotDump = false;
    const Bit16u ship = g_lastSpawned;
    const Bit16u ctl = priv_r16((Bit16u)(ship + 0x4C));
    const Bit16u poff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, pseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    Bit16u pilot = 0;
    if (pseg) mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + kPlanPilot), &pilot);
    std::string hex;
    for (int i = 0; pilot && i < 0x40; i++) {
        char b[4];
        snprintf(b, sizeof b, "%02X", priv_r8((Bit16u)(pilot + i)));
        hex += b;
        if (i % 2 == 1) hex += ' ';
    }
    wclog(1, "Privateer: pilot of ds:%04X at ds:%04X: %s", ship, pilot, hex.c_str());
}

// (a test aid: PRIVCOMMLOG=1 logs the game's comm line object, ds:67E4..67F7, whenever it changes: +0 the speaker (its
// ship's controller + 8), +2 the line (far), +6 its category, +7 the line's time, +0xB bit 0 a line on, bit 1 free,
// +0xC the "NAME: text" string (near), +0xE bit 1 shown, +0xF the string's time; and the speaker's voice, +0xA)
static void comm_log_frame() {
    static int on = -1;
    if (on < 0) on = getenv("PRIVCOMMLOG") ? 1 : 0;
    if (!on) return;
    static std::string last;
    std::string hex;
    for (int i = 0; i < 0x13; i++) {
        char b[4];
        snprintf(b, sizeof b, "%02X", priv_r8((Bit16u)(kComm + i)));
        hex += b;
    }
    const Bit16u k = priv_r16(kComm);
    char more[96] = "";
    if (k) { const Bit16u c = priv_ship_controller(k); if (c) snprintf(more, sizeof more, " frame %u voice %04X", priv_r16((Bit16u)(c + kCtlComm + 8)), priv_r16((Bit16u)(c + kCtlComm + 0xA))); }
    const Bit16u str = priv_r16((Bit16u)(kComm + 0xC));
    std::string text;
    for (int i = 0; str && i < 60; i++) {
        const Bit8u c = priv_r8((Bit16u)(str + i));
        if (!c) break;
        text += (char)c;
    }
    const std::string now = hex + more + " \"" + text + "\"";
    if (now != last) {
        wclog(1, "Privateer: comm %s (speech.pak %d, digital %d)", now.c_str(), priv_r8(0x13EB), priv_r8(0x6930));
        last = now;
    }
}

void missile_test_frame();
double g_missTestUntil = -1;
bool g_missTestAsk;
bool g_armorDump;
static void armor_dump_frame() {
    if (!g_armorDump) return;
    g_armorDump = false;
    const Bit16u ship = priv_player_ship();
    const Bit16u moff = ship ? priv_r16((Bit16u)(ship + kShipModel)) : 0, mseg = ship ? priv_r16((Bit16u)(ship + kShipModel + 2)) : 0;
    const PhysPt model = mseg ? ((PhysPt)mseg << 4) + moff : 0;
    std::string hex;
    for (int i = 0x20; model && i < 0x50; i += 2) {
        char b[8];
        snprintf(b, sizeof b, "%04X ", mem_readw(model + i));
        hex += b;
    }
    wclog(1, "Privateer: our ship's damage model at %05X, words +0x20..+0x4E: %s", (unsigned)model, hex.c_str());
}

static void anger_frame() {
    for (size_t i = 0; i < g_angers.size(); i++) {
        const Bit16u ship = g_angers[i];
        if (!priv_ship_is_alive(ship)) continue;
        const Bit16u ctl = priv_r16((Bit16u)(ship + 0x4C));
        const Bit16u poff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, pseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
        if (!pseg) continue;
        Bit16u pilot = 0;
        if (mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + kPlanPilot), &pilot) || !pilot) continue;
        const Bit8u threshold = priv_r8(kAngerThreshold);
        if (priv_r8((Bit16u)(pilot + kPilotAnger)) <= threshold) priv_w8((Bit16u)(pilot + kPilotAnger), (Bit8u)(threshold + 1));
        priv_w8((Bit16u)(pilot + kPilotMood), (Bit8u)(priv_r8((Bit16u)(pilot + kPilotMood)) | 2));
        wclog(2, "Privateer: ds:%04X's pilot (ds:%04X) angry at the player (anger %d over %d)", ship, pilot, priv_r8((Bit16u)(pilot + kPilotAnger)), threshold);
    }
    g_angers.clear();
}

// A test aid's scan for where a ship's AI keeps its target (!privtargetscan=<value>, run at the next frame: the plan
// is far data): the last spawned ship's object, controller and plan searched for a word (our ship by default)
int g_targetScan = -1;
extern Bit16u g_lastSpawned, g_prevSpawned;
static void target_scan_frame() {
    if (g_targetScan < 0) return;
    const Bit16u own = g_targetScan == 1 ? g_prevSpawned : priv_r16(kPlayerShip);     // (=prev: the ship spawned before the last)
    g_targetScan = -1;
    // what of ours the AI may hold: the ship (and its allocation), its controller, the player record and its +0x2C
    Bit16u wants[12];
    int nw = 0;
    wants[nw++] = own;
    wants[nw++] = (Bit16u)(own - 2);
    wants[nw++] = priv_r16((Bit16u)(own + 0x4C));
    wants[nw++] = priv_r16(kPlayerRecord);
    wants[nw++] = (Bit16u)(priv_r16(kPlayerRecord) + 0x2C);
    wants[nw++] = priv_r16((Bit16u)(own + 0x58));       // our damage model (far: its segment word)
    wants[nw++] = priv_r16((Bit16u)(priv_r16((Bit16u)(own + 0x4C)) + 0xC));   // our cast copy (far: its segment)
    wants[nw++] = priv_r16((Bit16u)(priv_r16((Bit16u)(own + 0x4C)) + 0x4));   // our plan (far: its segment)
    const Bit16u ship = g_lastSpawned;
    std::string at;
    char b[48];
    auto check = [&](const char *where, int i, Bit16u w) {
        for (int k = 0; k < nw; k++) {
            if (w == wants[k] && w) { snprintf(b, sizeof b, " %s+%02X=%04X(%d)", where, i, w, k); at += b; }
        }
    };
    for (int i = 0; i < 0x90; i++) check("ship", i, priv_r16((Bit16u)(ship + i)));
    const Bit16u ctl = priv_r16((Bit16u)(ship + 0x4C));
    for (int i = 0; ctl && i < 0x80; i++) check("ctl", i, priv_r16((Bit16u)(ctl + i)));
    const Bit16u poff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, pseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    for (int i = 0; pseg && i < 0x400; i++) {
        Bit16u w = 0;
        if (mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + i), &w)) break;
        check("plan", i, w);
    }
    // the near objects the plan points at (a word pair DS-segment far pointer in the plan)
    for (int i = 0; pseg && i + 3 < 0x400; i += 2) {
        Bit16u o = 0, sg = 0;
        mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + i), &o);
        mem_readw_checked(((PhysPt)pseg << 4) + (Bit16u)(poff + i + 2), &sg);
        if (sg == g_ds && o > 0x6C00 && o < 0xF000) {
            for (int j = 0; j < 0x40; j++) {
                const Bit16u w = priv_r16((Bit16u)(o + j));
                for (int k = 0; k < nw; k++) {
                    if (w == wants[k] && w) { snprintf(b, sizeof b, " plan+%02X->%04X+%02X(%d)", i, o, j, k); at += b; }
                }
            }
        }
    }
    wclog(1, "Privateer: target scan of ds:%04X (controller %04X, plan %04X:%04X) for %04X/%04X/%04X/%04X/%04X/%04X/%04X/%04X:%s", ship, ctl, pseg,
          poff, wants[0], wants[1], wants[2], wants[3], wants[4], wants[5], wants[6], wants[7], at.empty() ? " nothing" : at.c_str());
}

// A test aid (!privdmg, at the next frame): every live ship of the scene with its shields and armour (a puppet: whose,
// and its id there), to set two machines' views of a ship side by side
bool g_dmgDump;
static void dmg_dump_frame() {
    if (!g_dmgDump) return;
    g_dmgDump = false;
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    for (int i = 0; i < n; i++) {
        if (!priv_ship_is_alive(ships[i]) || priv_session_puppet_parked(ships[i])) continue;
        Bit32s a[4], sh[4];
        priv_ship_armor(ships[i], a);
        priv_ship_shields(ships[i], sh);
        int seat = -1;
        Bit32u id = 0;
        char who[32] = "ours";
        if (priv_session_puppet_of(ships[i], &seat, &id)) snprintf(who, sizeof who, "pilot %d's %04X", seat + 1, (unsigned)id);
        else if (ships[i] == priv_player_ship()) snprintf(who, sizeof who, "OUR SHIP");
        wclog(1, "Privateer: damage of ds:%04X %s (%s): shields %d %d %d %d, armour %d %d %d %d", ships[i], priv_ship_cast_name(ships[i]).c_str(), who,
              (int)sh[0], (int)sh[1], (int)sh[2], (int)sh[3], (int)a[0], (int)a[1], (int)a[2], (int)a[3]);
    }
}

static void stack_paint_load() {
    // at the program's load, before anything ran: the stack's place below its top 1 KB
    if (!getenv("PRIVSTACK")) return;
    const Bit16u stklen = priv_r16(kStackLen);
    g_paint.from = (Bit16u)((0xFFF6 - stklen) & ~1) + 16;
    g_paint.to = 0xFFF6 - 1024;
    for (Bit32u a = g_paint.from; a < g_paint.to; a++) priv_w8((Bit16u)a, kStackPaint);
    g_paint.painted = true;
    g_paint.deepest = 1 << 30;
    wclog(1, "Privateer: stack painted %04X-%04X at the load (_stklen %04X: the stack %04X-FFF6; the heap from [0163] %04X)", g_paint.from,
          g_paint.to, stklen, (Bit16u)(0xFFF6 - stklen), priv_r16(0x0163));
}

static void stack_paint_frame() {
    if (g_paint.painted) {
        Bit32u a = g_paint.from;
        while (a < g_paint.to && priv_r8((Bit16u)a) == kStackPaint) a++;
        const int headroom = (int)a - (int)g_paint.from;
        if (headroom < g_paint.deepest) {
            g_paint.deepest = headroom;
            wclog(1, "Privateer: the stack has been within %d bytes of the heap's end (%04X; painted down to %04X, SP now %04X)", headroom + 16,
                  (Bit16u)a, g_paint.from, reg_sp);
        }
    }
}

struct AllocWatch {
    int largest, largestSecond, count;
    int headroomGame, headroomOurs;     // the lowest seen (1 << 30: none yet)
    AllocWatch() : largest(0), largestSecond(0), count(0), headroomGame(1 << 30), headroomOurs(1 << 30) {}
} g_alloc;
std::vector<Bit16u> g_heldAi;
// A held controller let think for some frames: a puppet's line is played (its text on the comm line) only as its
// own AI's think runs; the ship's place and attitude are ours again at the next frame, and its guns are kept quiet
std::vector<std::pair<Bit16u, int> > g_thinkFrames;

// A hit applied in steps, each a call of the game's (priv_hit_apply): the shields, the armour, the display, the
// death check.
struct HitJob {
    Bit16u obj, modelOff, modelSeg;
    int loc, damage, left;
    bool ours;                  // the player's own ship (the cockpit's display)
};
std::vector<HitJob> g_hits;     // (by tag; a slot is reused when its job is done)
void hit_step(int tag, Bit16u ax, Bit16u dx);
void hit_cancel(int tag) {
    if (tag >= 0 && tag < (int)g_hits.size()) g_hits[tag].obj = 0;
}

bool queue_call(const PrivCall &c);
void hit_call(int tag, Bit16u para, Bit16u off, const std::vector<Bit32u> &args) {
    PrivCall c;
    c.para = para;
    c.off = off;
    c.args = args;
    c.done = hit_step;
    c.cancel = hit_cancel;
    c.guardObj = g_hits[tag].obj;
    c.guardVtable = kShipVtable;
    c.guardModelOff = g_hits[tag].modelOff;
    c.guardModelSeg = g_hits[tag].modelSeg;
    c.tag = tag;
    if (!queue_call(c)) {
        g_hits[tag].obj = 0;
    }
}

// tag's step done: the result ax (dx) of the last call; the next call queued.  The off/seg words of the call's data
// tell which step it was by the job's own state (left < 0: the shields' call is out).
void hit_step(int tag, Bit16u ax, Bit16u dx) {
    (void)dx;
    if (tag < 0 || tag >= (int)g_hits.size() || !g_hits[tag].obj) {
        return;
    }
    HitJob &h = g_hits[tag];
    std::vector<Bit32u> a;
    if (h.left == -1) {
        // the shields' word: what they let through
        h.left = (Bit16s)ax;
        if (h.left > 0) {
            a.push_back(h.modelOff); a.push_back(h.modelSeg); a.push_back((Bit16u)h.loc); a.push_back((Bit16u)h.left);
            hit_call(tag, kSeg101, kModelArmorHit, a);
            h.left = -2;
            return;
        }
        h.left = -3;        // (nothing through: no armour call; the display still)
    }
    if (h.left == -2 || h.left == -3) {
        h.left = -4;
        if (h.ours) {
            a.push_back(kDamageDisplayObj); a.push_back((Bit16u)h.loc); a.push_back((Bit16u)h.damage);
            hit_call(tag, kSeg034, kDamageDisplay, a);
            return;
        }
    }
    if (h.left == -4) {
        h.left = -5;
        a.push_back(h.modelOff); a.push_back(h.modelSeg);
        hit_call(tag, kSeg101, kModelIntact, a);
        return;
    }
    if (h.left == -5) {
        if ((ax & 0xff) == 0 && priv_ship_is_alive(h.obj)) {
            priv_ship_kill(h.obj);
            wclog(1, "Privateer: a hit from another machine destroyed ds:%04X", h.obj);
        }
        h.obj = 0;
    }
}
Bit16u g_lastSpawned, g_prevSpawned;
void spawn_done(int tag, Bit16u ax, Bit16u dx) {
    (void)dx;
    g_prevSpawned = g_lastSpawned;
    g_lastSpawned = ax;
    wclog(1, "Privateer: spawn %d made the object ds:%04X", tag, ax);
}

// The cast names' slots (above): the slot of a cast, or -1 when none is free.  A ship keeps the pointer to its cast's
// name (+0xE) and the game reads the name again later (a comm's cast loaded by it), so a slot is given to another cast
// only when no ship of the scene points at it and it was not given out in the last 5 s (a spawn queued with it): a slot
// taken over under a ship gave that ship another cast's name -- its face one cast's, its voice another's (the user,
// 2026-11-09: "a random drayman I met had a male face but female voice--I worry this could be corruption")
double g_castGiven[kCastSlots];
static bool cast_slot_in_use(int slot) {
    const Bit16u at = cast_slot_address(slot);
    if (!at) return false;
    if (PIC_FullIndex() - g_castGiven[slot] < 5000) return true;
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    for (int i = 0; i < n; i++) {
        if (priv_r16((Bit16u)(ships[i] + 0xE)) == at) return true;
    }
    return false;
}
int cast_slot(const char *cast) {
    for (int i = 0; i < kCastSlots; i++) {
        if (g_castNames[i] == cast) { g_castGiven[i] = PIC_FullIndex(); return i; }
    }
    for (int k = 0; k < kCastSlots; k++) {
        const int slot = (g_castNext + k) % kCastSlots;
        if (!g_castNames[slot].empty() && cast_slot_in_use(slot)) continue;
        g_castNext = (slot + 1) % kCastSlots;
        g_castNames[slot] = cast;
        g_castGiven[slot] = PIC_FullIndex();
        return slot;
    }
    return -1;
}

void cast_block_made(int tag, Bit16u ax, Bit16u dx) {
    (void)tag; (void)dx;
    g_castBlock = ax;
    wclog(1, "Privateer: our ships' cast names at ds:%04X (%d slots)%s", ax, (int)kCastSlots, ax ? "" : ": none given, the old scratch");
}

// The slot's name written (each time a call uses it: cheap, and the block is ours alone) and its address
Bit16u cast_slot_address(int slot) {
    if (slot < 0 || slot >= kCastSlots) {
        return 0;
    }
    const std::string &name = g_castNames[slot];
    const Bit16u at = g_castBlock ? (Bit16u)(g_castBlock + kCastSlotBytes * slot) : (Bit16u)kScratch;
    for (int i = 0; i < kCastSlotBytes; i++) {
        priv_w8((Bit16u)(at + i), (Bit8u)(i < (int)name.size() && i < 8 ? name[i] : 0));
    }
    return at;
}

void cast_block_cancel(int tag) {
    (void)tag;
    g_castBlockAsked = false;   // (dropped with a flight's calls: asked again at the next spawn)
}

bool queue_call(const PrivCall &c);
// The block asked for (once a program run) before the first spawn's call
void cast_block_ask() {
    if (g_castBlock || g_castBlockAsked) {
        return;
    }
    PrivCall c;
    c.para = 0;
    c.off = kNearMallocRoot;
    c.args.push_back(kCastSlots * kCastSlotBytes);
    c.done = cast_block_made;
    c.cancel = cast_block_cancel;
    if (queue_call(c)) g_castBlockAsked = true;
}

// A test aid: PRIVWATCH=seg053:064B,seg029:0277,... (root segments, scripts/wcexe.py's names) logs each call of those
// places with its caller (the far return address, as a segment name) and its first four argument words.
struct WatchPlace {
    Bit16u para, off;
    std::string name;
};
std::vector<WatchPlace> g_watchPlaces;
bool g_watchParsed;

const std::vector<WatchPlace> &watch_places() {
    if (!g_watchParsed) {
        g_watchParsed = true;
        const char *env = getenv("PRIVWATCH");
        std::string all = env ? env : "";
        size_t pos = 0;
        while (pos < all.size()) {
            size_t comma = all.find(',', pos);
            if (comma == std::string::npos) comma = all.size();
            std::string tok = all.substr(pos, comma - pos);
            unsigned para = 0, off = 0;
            // "para:off" in hex (the paragraph from scripts/wcexe.py segs)
            if (sscanf(tok.c_str(), "%x:%x", &para, &off) == 2) {
                WatchPlace w = { (Bit16u)para, (Bit16u)off, tok };
                g_watchPlaces.push_back(w);
            }
            pos = comma + 1;
        }
    }
    return g_watchPlaces;
}

// (a far pointer's text, for the watch's log: up to 12 printable characters, or "")
std::string far_text(Bit16u off, Bit16u seg) {
    std::string out;
    for (int i = 0; i < 12; i++) {
        const Bit8u c = mem_readb(((PhysPt)seg << 4) + (Bit16u)(off + i));
        if (!c) break;
        if (c < 32 || c >= 127) return "";
        out += (char)c;
    }
    return out;
}

void log_watched(const WatchPlace &w) {
    // (PRIVWATCH_TRACE=<seconds>: the first watched call starts a code trace of that long, "watched.trace")
    static bool traced;
    const char *tr = getenv("PRIVWATCH_TRACE");
    if (tr && tr[0] && !traced) {
        traced = true;
        g_traceName = "watched";
        g_traceEndMs = PIC_FullIndex() + 1000.0 * atof(tr);
        g_tracing = true;
        g_trace.clear();
        wc_net_countdown = 0;
    }
    const PhysPt sp = SegPhys(ss) + (reg_esp & 0xffff);
    const Bit16u retIp = mem_readw(sp), retCs = mem_readw(sp + 2);
    Bit16u a[6];
    for (int i = 0; i < 6; i++) {
        a[i] = mem_readw(sp + 4 + 2 * i);
    }
    wclog(1, "Privateer: watch %s from %04X:%04X (para %04X) args %04X %04X %04X %04X %04X %04X (\"%s\" \"%s\"); si %04X di %04X",
          w.name.c_str(), retCs, retIp, (Bit16u)(retCs - g_privLoadSeg), a[0], a[1], a[2], a[3], a[4], a[5],
          far_text(a[1], a[2]).c_str(), far_text(a[3], a[4]).c_str(), reg_si, reg_di);
    // (PRIVWATCH_FAR=1: the first argument as a far pointer, 0x60 bytes of it, as words)
    const char *far = getenv("PRIVWATCH_FAR");
    if (far && far[0] == '1') {
        char line[400];
        int n = 0;
        for (int i = 0; i < 0x30 && n < (int)sizeof(line) - 6; i++) {
            n += snprintf(line + n, sizeof(line) - n, "%04X ", mem_readw(((PhysPt)a[1] << 4) + (Bit16u)(a[0] + 2 * i)));
        }
        wclog(1, "Privateer:   %04X:%04X: %s", a[1], a[0], line);
    }
}

}  // namespace

Bit16u priv_ship_target_now(Bit16u ship) { return plan_target(ship); }
Bit16u priv_ai_target(Bit16u ship) { return ai_target_of(ship); }
bool priv_ai_set_target(Bit16u ship, Bit16u target) { return ai_set_target(ship, target); }
int priv_kept_pointers() { return kept_pointers(); }
int priv_ai_attitude(Bit16u ship) { return ai_attitude_of(ship); }
int priv_calls_queued() { return (int)g_calls.size(); }
int priv_ship_pilot_anger(Bit16u ship) { return pilot_anger_of(ship); }

bool priv_found() { return g_found; }
Bit16u priv_load_seg() { return g_found ? g_privLoadSeg : 0; }
Bit16u priv_ds() { return g_found ? g_ds : 0; }
bool priv_righteous_fire() { return g_found && g_rf; }

Bit8u priv_r8(Bit16u off) { return g_found ? mem_readb(ds_at(off)) : 0; }
Bit16u priv_r16(Bit16u off) { return g_found ? mem_readw(ds_at(off)) : 0; }
Bit32u priv_r32(Bit16u off) { return g_found ? mem_readd(ds_at(off)) : 0; }
void priv_w8(Bit16u off, Bit8u v) { if (g_found) mem_writeb(ds_at(off), v); }
void priv_w16(Bit16u off, Bit16u v) { if (g_found) mem_writew(ds_at(off), v); }

void priv_program_loaded(const char *name, Bit16u loadSeg, Bit16u psp) {
    if (strcmp(name, "PRCD.EXE") != 0) {
        return;
    }
    const Bit16u ds = (Bit16u)(loadSeg + kDgroupPara);
    for (size_t i = 0; i < sizeof(kSignature) - 1; i++) {
        if (mem_readb(((PhysPt)ds << 4) + kSignatureOff + i) != (Bit8u)kSignature[i]) {
            wclog(0, "PRCD.EXE is not the Privateer build the hooks know (GOG's CD-ROM edition): not watched");
            return;
        }
    }
    // The command line (PSP:80): PRIV.EXE passes "r" for Righteous Fire.
    std::string tail;
    const Bit8u len = mem_readb(((PhysPt)psp << 4) + 0x80);
    for (Bit8u i = 0; i < len && i < 126; i++) {
        tail += (char)mem_readb(((PhysPt)psp << 4) + 0x81 + i);
    }
    g_rf = false;
    for (size_t i = 0; i < tail.size(); i++) {
        if ((tail[i] == 'r' || tail[i] == 'R') && (i == 0 || tail[i - 1] == ' ') && (i + 1 == tail.size() || tail[i + 1] == ' ')) {
            g_rf = true;
        }
    }
    g_found = true;
    g_wingArrays.clear();       // (a new run of the program: a new heap)
    g_wingFrees.clear();
    g_wingArrayAsked = false;
    g_wingsExtended.clear();
    g_castBlock = 0;
    g_castBlockAsked = false;
    for (int i = 0; i < kCastSlots; i++) { g_castNames[i].clear(); g_castGiven[i] = -1e9; }
    g_castNext = 0;
    g_privLoadSeg = loadSeg;
    g_ds = ds;
    g_psp = psp;
    g_nextReportMs = PIC_FullIndex() + 1000;
    stack_paint_load();
    hooks_game_changed();       // (the dispatcher's table: our places)
    wclog(1, "Privateer%s: PRCD.EXE loaded at %04X (PSP %04X, data segment %04X), command line \"%s\"",
          g_rf ? " (Righteous Fire)" : "", loadSeg, psp, ds, tail.c_str());
}

bool priv_program_ended(Bit16u psp) {
    if (!g_found || psp != g_psp) {
        return false;
    }
    wclog(1, "Privateer: PRCD.EXE ended");
    g_found = false;
    g_ds = g_privLoadSeg = g_psp = 0;
    hooks_game_changed();
    return true;
}

extern int g_heapLowSecond;
static void watch_tick();

static bool hostile_cast_name(const std::string &c);
static bool g_scriptStickOn;                 // !privstick: the page's stick, said every tick as the page does
static double g_scriptStickX, g_scriptStickY;
static void tap_step();
// The comm menu (ovr360; the user, 2026-12-04, the crash to DOS: "maybe fixing the code bug is the way to go").  Its object:
// +0xC four contacts (near objects), +0x18 how many, +0x1A the one chosen, +0x14 a far pointer to the chosen contact's
// message list -- borrowed from that contact's comm data (seg096:0068: the messages for its mood), never the menu's own.
// The list's record: +0 the strings' count, +2 a handle, +6 its memory handler (0..6, the table ds:687C).  A jump takes
// every contact away and frees their comm data, but the menu keeps the list: drawn on the arrival (ovr362:017F ->
// ovr348:0167 -> 012C -> seg134:01F0), a record whose memory had been used again gave the game's error 0403 (a handler
// past 6) or 0404 (one not attached) and the program's end -- 1 in 20-50 jumps of the soak, alone or in a crew (the
// soak's talks left the menu open: C, a contact, a message it has not).  So before the menu is kept up or drawn, a list
// whose record is no longer one is dropped (the game handles a menu without one); a draw that would read a list it has
// not (no contacts, no list: the record at 0000:0000) is not made.
enum { kMemHandlers = 0x687C };
static unsigned g_commMenuDropped;
// The comm menus seen (their objects, near): the death of a menu's chosen contact drops its message list with it
// (the user, 2026-12-05: "can we hook the part of the system that invalidates it and have that also invalidate the
// list no matter if it looks valid or not").  The contacts are kept pointers (ovr362:04BC registers each slot, +0xC +
// 2k, by seg083:01AF), so the game itself zeroes the slot of a contact that goes (seg083:00AD) -- the list beside it is
// dropped there and then, whatever its bytes; and so when the slot is forgotten (seg083:0121) or set to another
// object (seg083:01AF).
static Bit16u g_commMenus[4];
static unsigned g_commMenusDropped;
static Bit16u g_commSlotResetting;      // (a menu's slot being set again: the setter forgets it first, 01AF -> 0194 -> 0121)
static bool comm_menu_slot(Bit16u field) {
    for (int i = 0; i < 4; i++) {
        if (g_commMenus[i] && field >= g_commMenus[i] + 0xC && field < g_commMenus[i] + 0x14 && !((field - g_commMenus[i]) & 1)) return true;
    }
    return false;
}
static void comm_menu_seen(Bit16u menu) {
    for (int i = 0; i < 4; i++) if (g_commMenus[i] == menu) return;
    for (int i = 0; i < 4; i++) if (!g_commMenus[i]) { g_commMenus[i] = menu; return; }
}
static void comm_menu_contact_goes(Bit16u field, Bit16u newObj, const char *how) {
    for (int i = 0; i < 4; i++) {
        const Bit16u menu = g_commMenus[i];
        if (!menu) continue;
        const int chosen = (Bit16s)priv_r16((Bit16u)(menu + 0x1A));
        if (chosen < 0 || chosen > 3) continue;
        const Bit16u slot = (Bit16u)(menu + 0xC + 2 * chosen);
        if (field && field != slot) continue;
        const Bit16u contact = priv_r16(slot);
        if (!field && contact != newObj) continue;          // (a death: the dying object is the chosen contact)
        if (field && contact == newObj) continue;           // (a slot set to the object it holds: no change)
        const Bit16u off = priv_r16((Bit16u)(menu + 0x14)), seg = priv_r16((Bit16u)(menu + 0x16));
        if (!off && !seg) continue;
        priv_w16((Bit16u)(menu + 0x14), 0);
        priv_w16((Bit16u)(menu + 0x16), 0);
        if (++g_commMenusDropped <= 50 || g_commMenusDropped % 100 == 0) {
            wclog(1, "Privateer: the comm menu ds:%04X: its chosen contact ds:%04X %s: its message list %04X:%04X dropped with it (%u so far)", menu,
                  contact, how, seg, off, g_commMenusDropped);
        }
    }
}
static bool comm_record_ok(Bit16u off, Bit16u seg, int *count, Bit32u *handle, int *handler) {
    const PhysPt r = ((PhysPt)seg << 4) + off;
    Bit16u c = 0, h0 = 0, h1 = 0;
    Bit8u h = 0xFF;
    if (mem_readw_checked(r, &c) || mem_readw_checked(r + 2, &h0) || mem_readw_checked(r + 4, &h1) || mem_readb_checked(r + 6, &h)) return false;
    *count = (Bit16s)c; *handle = ((Bit32u)h1 << 16) | h0; *handler = h;
    return (Bit16s)c >= 0 && c < 256 && h <= 6 && priv_r16((Bit16u)(kMemHandlers + 2 * h)) != 0;
}
static bool comm_menu_check(bool draw) {
    const PhysPt sp = SegPhys(ss) + reg_sp;
    const Bit16u menu = mem_readw(sp + 4);
    comm_menu_seen(menu);
    const Bit16u off = priv_r16((Bit16u)(menu + 0x14)), seg = priv_r16((Bit16u)(menu + 0x16));
    const int contacts = (Bit16s)priv_r16((Bit16u)(menu + 0x18));
    int count = -1, handler = -1;
    Bit32u handle = 0;
    const bool none = !off && !seg;
    const bool bad = !none && !comm_record_ok(off, seg, &count, &handle, &handler);
    if (bad) {
        priv_w16((Bit16u)(menu + 0x14), 0);
        priv_w16((Bit16u)(menu + 0x16), 0);
    }
    const bool skip = draw && (bad || (none && contacts == 0));
    if (bad || (skip && ++g_commMenuDropped % 200 == 1)) {
        if (bad) g_commMenuDropped++;
        if (g_commMenuDropped <= 50 || g_commMenuDropped % 100 == 0) {
            // (a list no longer one, its contact's going not seen: an ALARM -- a way the contact went that is not hooked)
            wclog(1, "Privateer: the comm menu ds:%04X (%s): %s (its list %04X:%04X: %d strings, handle %08X, handler %d; %d contacts: %04X %04X %04X %04X, "
                  "chosen %d)%s; %u so far", menu, draw ? "drawn" : "kept up",
                  bad ? "ALARM: its message list is no longer one, its contact's going not seen: dropped" : "no message list to draw",
                  seg, off, count, handle, handler, contacts, priv_r16((Bit16u)(menu + 0xC)), priv_r16((Bit16u)(menu + 0xE)), priv_r16((Bit16u)(menu + 0x10)),
                  priv_r16((Bit16u)(menu + 0x12)), (Bit16s)priv_r16((Bit16u)(menu + 0x1A)), skip ? ", not drawn this frame" : "", g_commMenuDropped);
        }
    }
    if (skip) {
        // (the draw not made: the far call returned from at once; its caller takes its own arguments off)
        reg_eip = mem_readw(sp);
        SegSet16(cs, mem_readw(sp + 2));
        reg_sp += 4;
        return true;
    }
    return false;
}
// The flight's frames stopped while in flight -- a crew's gunner stuck in a jump on a dark, unchanging picture, its game
// still taking the room's messages (the soak, 2026-12-04: four of its first five cycles; the user's "black screen"
// after a jump): where the CPU spends its time then, sampled 2 s every tick, with the call chain by BP, every 30 s
extern double g_flightFrameAt;
// (while a stall is looked at: the files the game asks its archives for -- seg239:0081(?, name), the last 12 and how many)
static bool g_stallNaming = false;
static std::deque<std::string> g_stallOpens;    // (a list has a cap: 12)
static unsigned g_stallOpenCount = 0;
static double g_stallTestUntil = -1;            // (a rig's "!privstalltest": the watcher's report made though frames go on)
static void stall_open_seen() {
    static const bool all = getenv("PRIVOPENS") != NULL;     // (a rig's: every file asked for, logged)
    if (!g_stallNaming && !all) return;
    const Bit16u name = mem_readw(SegPhys(ss) + (Bit16u)(reg_sp + 6));
    std::string n;
    for (int i = 0; i < 48; i++) {
        const Bit8u c = priv_r8((Bit16u)(name + i));
        if (c < 32 || c >= 127) break;
        n += (char)c;
    }
    if (all) wclog(1, "Privateer: a file asked of the archives: %s", n.c_str());
    if (!g_stallNaming) return;
    g_stallOpenCount++;
    if (!g_stallOpens.empty() && g_stallOpens.back() == n) return;
    g_stallOpens.push_back(n);
    while (g_stallOpens.size() > 12) g_stallOpens.pop_front();
}
static void stall_watch(double now) {
    static double sampleUntil = -1, toldAt = -1e9;
    static std::map<Bit32u, unsigned> hist;
    static unsigned stalls, waited;
    const bool stalled = priv_in_flight() && g_flightFrameAt > 0 && (now - g_flightFrameAt > 8000 || now < g_stallTestUntil);
    if (!stalled) {
        if (sampleUntil >= 0 || toldAt > 0) { sampleUntil = -1; hist.clear(); g_stallNaming = false; }
        if (toldAt > 0 && priv_in_flight() && now - g_flightFrameAt < 1000) {
            wclog(1, "Privateer: the flight's frames go on again (stall %u)", stalls);
            toldAt = -1e9;
        }
        return;
    }
    if (sampleUntil < 0) {
        if (now - toldAt < 30000) return;
        sampleUntil = now + 2000;
        hist.clear();
        waited = 0;
        g_stallNaming = true;
        g_stallOpens.clear();
        g_stallOpenCount = 0;
    }
    // (the game runs under its memory manager, JEMM, a protected-mode program of its own: a sample taken inside it --
    // an interrupt or a port it handles for the game -- says nothing of the game's code, and its stack is not the
    // game's.  The user's freeze of 2026-12-18 was reported from inside it: no call chain, and JEMM's hundreds of
    // addresses used up the table before most of the game's were seen.  They count as one place, the table is larger,
    // and the report waits for a moment in the game's own code on the game's own stack.)
    const bool own = !cpu.pmode || (reg_flags & FLAG_VM);
    const Bit16u cseg = SegValue(cs);
    const Bit32u key = own ? ((Bit32u)(Bit16u)(cseg - g_privLoadSeg) << 16) | (Bit16u)reg_ip : 0xFFFFFFFFu;
    if (hist.size() < 4096 || hist.count(key)) hist[key]++;
    if (now < sampleUntil) return;
    if (!(own && SegValue(ss) == g_ds) && ++waited < 50000) return;
    g_stallNaming = false;
    std::vector<std::pair<unsigned, Bit32u> > top;
    unsigned all = 0;
    for (std::map<Bit32u, unsigned>::const_iterator it = hist.begin(); it != hist.end(); ++it) { top.push_back(std::make_pair(it->second, it->first)); all += it->second; }
    std::sort(top.rbegin(), top.rend());
    char where[520];
    int at = 0;
    for (size_t i = 0; i < top.size() && i < 16 && at < (int)sizeof(where) - 24; i++) {
        if (top[i].second == 0xFFFFFFFFu) at += snprintf(where + at, sizeof(where) - at, " (the memory manager) x%u", top[i].first);
        else at += snprintf(where + at, sizeof(where) - at, " %04X:%04X x%u", (unsigned)(top[i].second >> 16), (unsigned)(top[i].second & 0xFFFF), top[i].first);
    }
    char chain[320];
    int ca = 0;
    const PhysPt stack = SegPhys(ss);
    Bit16u bp = reg_bp;
    for (int i = 0; i < 16 && ca < (int)sizeof(chain) - 12; i++) {
        const Bit16u rip = mem_readw(stack + (Bit16u)(bp + 2)), rcs = mem_readw(stack + (Bit16u)(bp + 4));
        ca += snprintf(chain + ca, sizeof(chain) - ca, " %04X:%04X", (Bit16u)(rcs - g_privLoadSeg), rip);
        const Bit16u next = mem_readw(stack + bp);
        if (next <= bp) break;
        bp = next;
    }
    if (!ca) snprintf(chain, sizeof(chain), " -");
    toldAt = now;
    sampleUntil = -1;
    wclog(1, "Privateer: STALL %u: no flight frame for %.1f s (in flight: ship ds:%04X); the CPU at (load-relative, %u samples):%s; "
          "now cs:ip %04X:%04X (raw %04X), ss:sp %04X:%04X, bp %04X; frames by BP:%s; view %d; %s", ++stalls, (now - g_flightFrameAt) / 1000.0,
          priv_r16(kPlayerShip), all, where, (Bit16u)(cseg - g_privLoadSeg), (Bit16u)reg_ip, cseg, SegValue(ss), (Bit16u)reg_sp, (Bit16u)reg_bp,
          chain, priv_view(), priv_crew_stall_state().c_str());
    // (the user, 2026-12-04: "We will need to debug this freeze. It's the key thing. Can we get stack trace and locals
    // and pc": the registers, the code at the hottest places, every frame's return, arguments and locals, the stack's
    // top -- hex for scripts/wcexe.py; natively the data and stack segments to WCNET_DUMP_DIR too)
    auto hex = [](PhysPt a, int n) {
        std::string h;
        char b[4];
        for (int i = 0; i < n; i++) { snprintf(b, sizeof b, "%02X", mem_readb(a + i)); h += b; if (i % 2 == 1) h += ' '; }
        return h;
    };
    wclog(1, "Privateer: STALL %u registers: ax %04X bx %04X cx %04X dx %04X si %04X di %04X ds %04X es %04X ss %04X sp %04X bp %04X cs %04X ip %04X "
          "flags %04X (the load at %04X, the data segment %04X)", stalls, (Bit16u)reg_ax, (Bit16u)reg_bx, (Bit16u)reg_cx, (Bit16u)reg_dx, (Bit16u)reg_si,
          (Bit16u)reg_di, SegValue(ds), SegValue(es), SegValue(ss), (Bit16u)reg_sp, (Bit16u)reg_bp, cseg, (Bit16u)reg_ip, (Bit16u)reg_flags,
          g_privLoadSeg, g_ds);
    for (size_t i = 0, shown = 0; i < top.size() && shown < 3; i++) {
        if (top[i].second == 0xFFFFFFFFu) continue;
        shown++;
        const Bit16u rcs = (Bit16u)((top[i].second >> 16) + g_privLoadSeg), rip = (Bit16u)(top[i].second & 0xFFFF);
        const PhysPt a = ((PhysPt)rcs << 4) + (Bit16u)(rip - 16);
        wclog(1, "Privateer: STALL %u code at %04X:%04X (raw %04X:%04X) from 16 bytes before: %s", stalls, (unsigned)(top[i].second >> 16), rip, rcs, rip,
              hex(a, 48).c_str());
    }
    bp = reg_bp;
    for (int i = 0; i < 16; i++) {
        const Bit16u rip = mem_readw(stack + (Bit16u)(bp + 2)), rcs = mem_readw(stack + (Bit16u)(bp + 4));
        wclog(1, "Privateer: STALL %u frame %d: bp %04X, returns to %04X:%04X (raw %04X); arguments [bp+6..]: %s; locals [bp-32..bp-1]: %s", stalls, i,
              bp, (Bit16u)(rcs - g_privLoadSeg), rip, rcs, hex(stack + (Bit16u)(bp + 6), 16).c_str(), hex(stack + (Bit16u)(bp - 32), 32).c_str());
        const Bit16u next = mem_readw(stack + bp);
        if (next <= bp) break;
        bp = next;
    }
    for (int k = 0; k < 4; k++) {
        wclog(1, "Privateer: STALL %u stack ss:%04X: %s", stalls, (Bit16u)(reg_sp + 64 * k), hex(stack + (Bit16u)(reg_sp + 64 * k), 64).c_str());
    }
    {
        // the Sound Blaster as the emulator has it (its DSP takes no command while it is being reset: a driver waiting
        // on that would wait for ever), and the files the game asked its archives for while we watched
        const Bitu sb = SBLASTER_DebugState();
        std::string names;
        for (size_t i = 0; i < g_stallOpens.size(); i++) names += (i ? ", " : "") + g_stallOpens[i];
        wclog(1, "Privateer: STALL %u sound: the DSP %s, mode %u, DMA mode %u%s%s%s; files asked for while watched: %u%s%s", stalls,
              (sb & 15) == 0 ? "IN RESET" : (sb & 15) == 1 ? "WAITING OUT A RESET" : (sb & 15) == 2 ? "ready" : "high speed", (unsigned)((sb >> 4) & 15),
              (unsigned)((sb >> 8) & 255), (sb & 0x10000) ? ", a transfer under way" : "", (sb & 0x20000) ? ", its interrupt not yet taken" : "",
              (sb & 0x40000) ? ", speaker on" : "", g_stallOpenCount, names.empty() ? "" : ": the last ", names.c_str());
    }
    const char *dir = getenv("WCNET_DUMP_DIR");
    if (dir && dir[0]) {
        const std::string base = std::string(dir) + "/stall" + std::to_string(stalls);
        FILE *f = fopen((base + "-ds.bin").c_str(), "wb");
        for (Bit32u o = 0; f && o < 0x10000; o++) fputc(mem_readb(((PhysPt)g_ds << 4) + o), f);
        if (f) fclose(f);
        f = fopen((base + "-ss.bin").c_str(), "wb");
        for (Bit32u o = 0; f && o < 0x10000; o++) fputc(mem_readb(stack + o), f);
        if (f) fclose(f);
        f = fopen((base + "-mem.bin").c_str(), "wb");
        for (Bit32u o = 0; f && o < 0xA0000; o++) fputc(mem_readb(o), f);      // (the first 640 KB: every segment's code and data)
        if (f) fclose(f);
        wclog(1, "Privateer: STALL %u memory: %s-{ds,ss,mem}.bin", stalls, base.c_str());
    }
    const char *rel = getenv("PRIVSTALLRELEASE");
    if (rel && atoi(rel)) {
        wclog(1, "Privateer: STALL %u: the soak's held keys let go (PRIVSTALLRELEASE): %s", stalls, priv_crew_stall_state().c_str());
        priv_crew_stall_release();
    }
}
void priv_tick() {
    priv_session_tick();
    priv_crew_tick();
    priv_hires_tick();
    if (!g_found) {
        return;
    }
    fprof_sample();
    const double now = PIC_FullIndex();
    if (g_scriptStickOn) {
        priv_controls_stick(g_scriptStickX, g_scriptStickY);
    }
    if (g_tracing) {
        trace_step(now);
    }
    watch_tick();
    tap_step();
    stall_watch(now);
    if (now < g_nextReportMs) {
        return;
    }
    g_nextReportMs = now + 1000;
    stack_paint_frame();
    static unsigned lastFrames;
    const unsigned frames = priv_controls_frames();
    if (frames != lastFrames) {
        int total, largest, blocks, pilots, npcs, pods;
        if (!priv_near_heap_read(total, largest, blocks)) total = largest = blocks = -1;
        priv_session_counts(pilots, npcs, pods);
        // the scene's ships alive but ours, and of them the pirates (a measure for the co-op tests)
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        int alive = 0, pirates = 0;
        for (int i = 0; i < n; i++) {
            if (ships[i] == priv_player_ship() || !priv_ship_is_alive(ships[i])) continue;
            alive++;
            if (hostile_cast_name(priv_ship_cast_name(ships[i]))) pirates++;     // (pirates, Kilrathi, Retros, hunters)
        }
        wclog(2, "Privateer: t=%.1f, %u keyboard frames, controls: %s, near heap free %d (lowest this second %d, ever %d; largest block %d, %d blocks); "
                 "ours here: %d pilots, %d encounter ships, %d pods; %d allocations, the largest %d (ever %d); stack headroom at one: the game's %d, ours %d; "
                 "ships in the scene %d, pirates %d, ours a %s; in %s",
              now / 1000.0, frames - lastFrames, priv_control_mode(), total, g_heapLowSecond < (1 << 30) ? g_heapLowSecond : -1,
              priv_near_heap_lowest(), largest, blocks, pilots, npcs, pods, g_alloc.count, g_alloc.largestSecond, g_alloc.largest,
              g_alloc.headroomGame < (1 << 30) ? g_alloc.headroomGame : -1, g_alloc.headroomOurs < (1 << 30) ? g_alloc.headroomOurs : -1, alive, pirates,
              priv_player_ship() ? priv_player_appearance().c_str() : "-", priv_in_flight() ? priv_system_name().c_str() : "(not flying)");
        g_alloc.count = 0;
        g_alloc.largestSecond = 0;
        lastFrames = frames;
    }
    g_heapLowSecond = 1 << 30;
}

// The video aid's steady turn (!privturn): each frame our matrix is rotated toward the target by at most the rate,
// about the axis perpendicular to our forward and the target's direction (the second row is forward).
// A hostile cast (pirates, Kilrathi, Retros -- RETRO1/2 and COM_*, the missions' -- hunters): the co-op tests'
// "pirates" (as the session's hostile_cast)
static bool hostile_cast_name(const std::string &c) {
    return c.compare(0, 3, "PIR") == 0 || c.compare(0, 3, "KIL") == 0 || c.compare(0, 3, "RET") == 0 || c.compare(0, 3, "BOU") == 0 ||
           c.compare(0, 3, "COM") == 0;       // (COM_AF, COM_DF, COM_SF: Retros -- "This attitude not possible" but hostile)
}
bool priv_hostile_cast(const std::string &c) { return hostile_cast_name(c); }

struct { bool pod; double rate, until; bool pirate, hunt, stalk, ram, steady; } g_turn = { true, 0, -1e9, false, false, false, false, false };
// (the hunt mode's state: the target's last place, for its lead; the trigger held; the last missile)
struct { Bit16u obj; double x, y, z, at; bool firing; double missileAt; bool burning; } g_hunt = { 0, 0, 0, 0, 0, false, -1e9, false };

// The steady pilot (!privturn=...:steady, for pictures -- the user, 2026-12-06, of the clips: "waaaay too wobbly ...
// maybe by letting go of the keys when the target is roughly near the cursor"): the plain turn snaps the nose a
// frame's worth toward the target every frame, and the hunt's lead (the target's speed from one frame to the next)
// jumps about, so the picture shakes.  This one flies as a pilot's hands do: the aim followed smoothly (0.2 s), the
// target's speed for the lead smoothed (0.3 s), the stick let go once the aim is within kSteadyLetGoDeg of the nose
// and taken again only past kSteadyTakeHoldDeg, the turn eased in and out (full rate in a third of a second, as the game's keys are ramped here; never faster
// than it can stop at the edge of the let-go circle).  No roll: the turn is always about an axis across the nose.
// Measured on the post's clips (blog/makingprivateer): the host's view in the cargo-pod take reversed its pan 24
// times a second with the plain turn, about 2 with this one.
const double kSteadyLetGoDeg = 1.5, kSteadyTakeHoldDeg = 4.0, kSteadyAimS = 0.2, kSteadySpeedS = 0.3, kSteadyGain = 4.0;
// (mat: our own attitude kept exactly between frames -- the game's is in 1/256ths, so a slow turn's frame, under 0.2
// degrees, rounded back to the same matrix and the nose stopped short -- while the game's is what we last wrote)
struct { bool have, holding, matOk; double at, aim[3], w[3], v[3], mat[9]; Bit32s wrote[9]; int rereads; } g_steady =
    { false, false, false, 0, { 0, 0, 1 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0 }, { 0 }, 0 };

// (the steady pilot's measure: once a second, the turn's mean rate, how sharply it changed (the mean angular
// acceleration), how often it reversed, and how far the aim was off the nose)
struct { double at, prev[3], rate, accel, off; int frames, reversals; } g_turnStat = { -1e9, { 0, 0, 0 }, 0, 0, 0, 0, 0 };
static void turn_stat(const double w[3], double dt, double offRad, double now) {
    const double dw[3] = { w[0] - g_turnStat.prev[0], w[1] - g_turnStat.prev[1], w[2] - g_turnStat.prev[2] };
    const double wl = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    const double pl = sqrt(g_turnStat.prev[0] * g_turnStat.prev[0] + g_turnStat.prev[1] * g_turnStat.prev[1] + g_turnStat.prev[2] * g_turnStat.prev[2]);
    const double minRate = 2.0 * 3.14159265 / 180;
    if (wl > minRate && pl > minRate && w[0] * g_turnStat.prev[0] + w[1] * g_turnStat.prev[1] + w[2] * g_turnStat.prev[2] < 0) g_turnStat.reversals++;
    g_turnStat.rate += wl;
    g_turnStat.accel += sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]) / dt;
    g_turnStat.off += offRad;
    g_turnStat.frames++;
    for (int k = 0; k < 3; k++) g_turnStat.prev[k] = w[k];
    if (now - g_turnStat.at >= 1000.0) {
        if (g_turnStat.frames > 0 && g_turnStat.at > 0) {
            const double f = 57.2958 / g_turnStat.frames;
            wclog(1, "Privateer: turn (%s): %d frames, rate %.1f deg/s, angular acceleration %.0f deg/s/s, %d reversals, aim %.1f deg off%s",
                  g_turn.steady ? "steady" : "plain", g_turnStat.frames, g_turnStat.rate * f, g_turnStat.accel * f, g_turnStat.reversals, g_turnStat.off * f,
                  g_turn.steady ? (", the game's attitude taken " + std::to_string(g_steady.rereads) + " times").c_str() : "");
            g_steady.rereads = 0;
        }
        g_turnStat.at = now;
        g_turnStat.rate = g_turnStat.accel = g_turnStat.off = 0;
        g_turnStat.frames = g_turnStat.reversals = 0;
    }
}

// !privwing=<seat>:<behind m>:<right m>:<up m> (with a steady hunt; the user, 2026-12-06, of the fight's clip: "I wanted to see
// the other tarsus shooting in my viewpane"): our ship kept that far behind that pilot's ship, to its right and above it in
// its own axes (the offset eased over 0.3 s: its attitude comes 15 times a second), our nose on the hostile nearest its
// nose -- its target -- so the picture has the leader, its bolts and the pirate; or, with :chase, our nose along the
// leader's (a chase camera: the leader still in the picture, at the offset's angle -- +right shows it right of the middle,
// +up below it).  A camera's flight: our place is set, not flown (seat -1: off)
struct { int seat; double behind, right, up; bool chase, have; double off[3], fwd[3], at; } g_wing = { -1, 0, 0, 0, false, false, { 0, 0, 0 }, { 0, 0, 1 }, 0 };

// one frame of the steady pilot toward the unit direction tgt (the lead's, for a hunt); returns how far the nose is off
// the smoothed aim (radians)
static double steady_turn(Bit16u own, const Bit32s pos[3], const double tgt[3], double now) {
    double dt = (now - g_steady.at) / 1000.0;
    if (!g_steady.have || dt <= 0 || dt > 0.25) {
        // (a new turn, or one after a pause: the aim starts where the target is, the stick at rest)
        for (int k = 0; k < 3; k++) { g_steady.aim[k] = tgt[k]; g_steady.w[k] = 0; }
        g_steady.have = true;
        g_steady.holding = false;
        g_steady.matOk = false;
        dt = 0.035;
    }
    g_steady.at = now;
    const double a = 1 - exp(-dt / kSteadyAimS);
    double al = 0;
    for (int k = 0; k < 3; k++) { g_steady.aim[k] += (tgt[k] - g_steady.aim[k]) * a; al += g_steady.aim[k] * g_steady.aim[k]; }
    al = sqrt(al);
    if (al > 1e-9) for (int k = 0; k < 3; k++) g_steady.aim[k] /= al;
    Bit32s m[9];
    priv_player_matrix(m);
    bool same = g_steady.matOk;
    for (int k = 0; k < 9 && same; k++) same = m[k] == g_steady.wrote[k];
    double *M = g_steady.mat;
    if (!same) { for (int k = 0; k < 9; k++) M[k] = m[k] / 256.0; g_steady.rereads++; }
    // (kept orthonormal: forward, then right across it, up from the two)
    double *R = M, *F = M + 3, *U = M + 6;
    double fl = sqrt(F[0] * F[0] + F[1] * F[1] + F[2] * F[2]);
    for (int k = 0; k < 3; k++) F[k] /= fl;
    const double rf = R[0] * F[0] + R[1] * F[1] + R[2] * F[2];
    for (int k = 0; k < 3; k++) R[k] -= rf * F[k];
    const double rl = sqrt(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
    for (int k = 0; k < 3; k++) R[k] /= rl;
    const double un[3] = { R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0] };
    const double us = un[0] * U[0] + un[1] * U[1] + un[2] * U[2] < 0 ? -1.0 : 1.0;     // (the game's handedness kept)
    for (int k = 0; k < 3; k++) U[k] = un[k] * us;
    const double *f = F, *aim = g_steady.aim;
    const double dot = f[0] * aim[0] + f[1] * aim[1] + f[2] * aim[2];
    const double ang = acos(dot > 1 ? 1 : dot < -1 ? -1 : dot);
    double e[3] = { f[1] * aim[2] - f[2] * aim[1], f[2] * aim[0] - f[0] * aim[2], f[0] * aim[1] - f[1] * aim[0] };
    const double el = sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    if (el > 1e-9) for (int k = 0; k < 3; k++) e[k] /= el;
    else if (ang > 1.0) for (int k = 0; k < 3; k++) e[k] = U[k];       // (straight behind: about our up)
    const double deg = 3.14159265 / 180, maxRate = g_turn.rate, acc = 3.0 * g_turn.rate;
    // (a pod is held dead ahead -- the tractor beam reaches only along the nose: let 1.7 degrees off, it missed until
    // the ship ran into the pod -- and it does not move, so there is nothing to shake)
    const double letGo = g_turn.pod ? 0.3 : kSteadyLetGoDeg, takeHold = g_turn.pod ? 1.0 : kSteadyTakeHoldDeg, easeTo = g_turn.pod ? 0.0 : 1.0;
    if (g_steady.holding ? ang > takeHold * deg : ang < letGo * deg) g_steady.holding = !g_steady.holding;
    double want = 0;
    if (!g_steady.holding) {
        const double x = ang - easeTo * deg;    // (eased toward a degree off, a pod's dead ahead: let go on the way)
        if (x > 0) want = std::min(maxRate, std::min(kSteadyGain * x, sqrt(2.0 * acc * x)));
    }
    double *w = g_steady.w;
    const double wf = w[0] * f[0] + w[1] * f[1] + w[2] * f[2];      // (no roll)
    for (int k = 0; k < 3; k++) w[k] -= wf * f[k];
    double dw[3], dl = 0;
    for (int k = 0; k < 3; k++) { dw[k] = e[k] * want - w[k]; dl += dw[k] * dw[k]; }
    dl = sqrt(dl);
    const double most = acc * dt;
    for (int k = 0; k < 3; k++) w[k] += dl > most ? dw[k] * most / dl : dw[k];
    const double wl = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    turn_stat(w, dt, ang, now);
    if (wl * dt > 1e-7) {
        const double axis[3] = { w[0] / wl, w[1] / wl, w[2] / wl }, th = wl * dt, c = cos(th), sn = sin(th);
        for (int i = 0; i < 3; i++) {
            double *v = M + 3 * i;
            const double ad = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
            const double cr[3] = { axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2], axis[0] * v[1] - axis[1] * v[0] };
            double o[3];
            for (int k = 0; k < 3; k++) o[k] = v[k] * c + cr[k] * sn + axis[k] * ad * (1 - c);
            for (int k = 0; k < 3; k++) v[k] = o[k];
        }
    }
    for (int k = 0; k < 9; k++) m[k] = (Bit32s)(M[k] * 256.0 + (M[k] < 0 ? -0.5 : 0.5));
    for (int k = 0; k < 9; k++) g_steady.wrote[k] = m[k];
    g_steady.matOk = true;
    priv_ship_set(own, pos, m);
    return ang;
}

// (a test aid: "!privfollow=<cast>:<metres>:<seconds>[:<sphere>]" keeps our ship that far beside the ship of that cast --
// an escort flown at its charge's side, at its pace -- every frame, until the time is up, a hostile ship comes within
// 6 km, or the charge comes within 3 km of the sphere's edge... of its centre plus our distance)
struct { std::string cast; double metres, until; int sphere; } g_follow = { "", 0, -1e9, -1 };
// !privtail=<metres>:<seconds>: the last ship a spawn of ours made kept that far straight behind our ship, its AI held (a
// rig's target for a tail turret)
struct { double metres, until; } g_tail = { 0, -1e9 };
static void tail_step() {
    if (PIC_FullIndex() > g_tail.until || !priv_in_flight()) return;
    const Bit16u ship = priv_r16(kPlayerShip), target = priv_last_spawned();
    if (!ship || !target || !priv_ship_is_alive(target)) return;
    Bit32s pos[3], m[9];
    priv_player_pos(pos);
    priv_player_matrix(m);
    Bit32s at[3];
    for (int k = 0; k < 3; k++) at[k] = pos[k] - (Bit32s)(g_tail.metres * m[3 + k]);     // (the second row is forward, 1.0 = 256: metres x 256)
    priv_ship_set(target, at, m);
    priv_hold_ai(priv_ship_controller(target), true);
}
static void follow_step() {
    const double now = PIC_FullIndex();
    if (now > g_follow.until) return;
    const Bit16u own = priv_player_ship();
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    Bit16u charge = 0;
    Bit32s me[3], at[3];
    priv_player_pos(me);
    for (int i = 0; i < n; i++) {
        if (ships[i] == own || !priv_ship_is_alive(ships[i])) continue;
        const std::string c = priv_ship_cast_name(ships[i]);
        if (hostile_cast_name(c)) {
            Bit32s p[3];
            priv_ship_pos(ships[i], p);
            const double dx = (double)p[0] - me[0], dy = (double)p[1] - me[1], dz = (double)p[2] - me[2];
            if (sqrt(dx * dx + dy * dy + dz * dz) < 6000.0 * 256) {
                wclog(1, "Privateer: follow: a hostile ship (%s) within 6 km: following ends", c.c_str());
                g_follow.until = -1e9;
                return;
            }
        }
        if (strcasecmp(c.c_str(), g_follow.cast.c_str()) == 0) charge = ships[i];
    }
    if (!own || !charge) return;
    priv_ship_pos(charge, at);
    double ux = 1, uy = 0, uz = 0;          // (beside it along x, or on its side toward a nav sphere: it keeps station on
    PrivSphere sp[16];                      // us, so it is drawn that way at its own pace)
    const int ns = g_follow.sphere >= 0 ? priv_spheres(sp, 16) : 0;
    for (int i = 0; i < ns; i++) {
        if (sp[i].id != g_follow.sphere) continue;
        const double dx = (double)sp[i].x - at[0], dy = (double)sp[i].y - at[1], dz = (double)sp[i].z - at[2];
        const double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d < (g_follow.metres + 3000) * 256) {
            wclog(1, "Privateer: follow: %s within %.0f m of nav sphere %d: following ends", g_follow.cast.c_str(), d / 256, g_follow.sphere);
            g_follow.until = -1e9;
            return;
        }
        ux = dx / d; uy = dy / d; uz = dz / d;
    }
    at[0] += (Bit32s)(g_follow.metres * 256 * ux);
    at[1] += (Bit32s)(g_follow.metres * 256 * uy);
    at[2] += (Bit32s)(g_follow.metres * 256 * uz);
    for (int k = 0; k < 3; k++) mem_writed(ds_at((Bit16u)(own + kShipPos + 4 * k)), (Bit32u)at[k]);
}

static void hunt_trigger(bool on) {
    if (on != g_hunt.firing) {
        KEYBOARD_AddKey(KBD_space, on);
        g_hunt.firing = on;
    }
}
static void hunt_burner(bool on) {         // (Tab held: the afterburner, to close on a faster ship)
    if (on != g_hunt.burning) {
        KEYBOARD_AddKey(KBD_tab, on);
        g_hunt.burning = on;
    }
}

static void turn_step() {
    const double now = PIC_FullIndex();
    if (now > g_turn.until || !priv_in_flight()) {
        if (g_hunt.firing) hunt_trigger(false);
        if (g_hunt.burning) hunt_burner(false);
        return;
    }
    Bit16u objs[48];
    const int n = g_turn.pod ? priv_scene_pods(objs, 48) : priv_scene_ships(objs, 48);
    const Bit16u own = priv_player_ship();
    Bit32s pos[3];
    priv_player_pos(pos);
    double best = 1e18, tgt[3] = { 0, 0, 0 };
    Bit16u bestObj = 0;
    Bit32s bestP[3] = { 0, 0, 0 };
    double keptD = 1e18, keptTgt[3] = { 0, 0, 0 };      // (the steady pilot's target so far, if still there)
    Bit32s keptP[3] = { 0, 0, 0 };
    // (the steady pilot's hunt takes the pirate it is the nearest pilot to, before any other: the hunters all after the
    // one nearest pirate flew in a line, each one's screen filled by the ship ahead; so a pirate another pilot is nearer
    // to scores as if 100 km further off)
    const bool claim = g_turn.steady && g_turn.hunt;
    Bit32s others[32][3];
    int nOthers = 0;
    for (int seat = 0; claim && seat < 32; seat++) {
        const Bit16u o = priv_session_pilot_ship(seat);
        if (o && o != own) priv_ship_pos(o, others[nOthers++]);
    }
    double bestScore = 1e18, keptScore = 1e18;
    for (int i = 0; i < n; i++) {
        if (objs[i] == own || (g_turn.pirate && !hostile_cast_name(priv_ship_cast_name(objs[i])))) continue;
        if (g_turn.pirate && !priv_ship_is_alive(objs[i])) continue;
        if (priv_session_puppet_parked(objs[i])) continue;      // (parked far off: not where its ship is)
        Bit32s p[3];
        priv_ship_pos(objs[i], p);
        const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1]) + (double)(p[2] - pos[2]) * (p[2] - pos[2]));
        if (d > 256.0 * 100000) continue;       // (a parked one, far off)
        double score = d;
        for (int k = 0; k < nOthers; k++) {
            const double ox = (double)p[0] - others[k][0], oy = (double)p[1] - others[k][1], oz = (double)p[2] - others[k][2];
            if (sqrt(ox * ox + oy * oy + oz * oz) < d) { score = d + 256.0 * 100000; break; }
        }
        if (score < bestScore) { bestScore = score; best = d; bestObj = objs[i]; for (int k = 0; k < 3; k++) { tgt[k] = (p[k] - pos[k]) / d; bestP[k] = p[k]; } }
        if (objs[i] == g_hunt.obj && d > 1) { keptD = d; keptScore = score; for (int k = 0; k < 3; k++) { keptTgt[k] = (p[k] - pos[k]) / d; keptP[k] = p[k]; } }
    }
    bool wing = false;
    if (g_wing.seat >= 0 && g_turn.hunt && g_turn.steady) {
        const Bit16u lead = priv_session_pilot_ship(g_wing.seat);
        if (lead && lead != own) {
            wing = true;
            Bit32s lp[3], lm[9];
            priv_ship_pos(lead, lp);
            priv_ship_matrix(lead, lm);
            double rows[3][3];
            for (int i = 0; i < 3; i++) {
                double l = 0;
                for (int k = 0; k < 3; k++) { rows[i][k] = lm[3 * i + k]; l += rows[i][k] * rows[i][k]; }
                l = sqrt(l);
                for (int k = 0; k < 3; k++) rows[i][k] /= l > 0 ? l : 1;
            }
            double want[3];
            for (int k = 0; k < 3; k++) want[k] = 256.0 * (-g_wing.behind * rows[1][k] + g_wing.right * rows[0][k] + g_wing.up * rows[2][k]);
            const double dt = (now - g_wing.at) / 1000.0;
            const double a = g_wing.have && dt > 0 && dt < 0.25 ? 1 - exp(-dt / 0.3) : 1.0;
            double fl = 0;
            for (int k = 0; k < 3; k++) {
                g_wing.off[k] += (want[k] - g_wing.off[k]) * a;
                g_wing.fwd[k] += (rows[1][k] - g_wing.fwd[k]) * a;
                fl += g_wing.fwd[k] * g_wing.fwd[k];
            }
            fl = sqrt(fl);
            for (int k = 0; k < 3; k++) g_wing.fwd[k] /= fl > 0 ? fl : 1;
            g_wing.have = true;
            g_wing.at = now;
            for (int k = 0; k < 3; k++) pos[k] = lp[k] + (Bit32s)g_wing.off[k];
            // (its target: the hostile within 4 km of it nearest its nose, within 40 degrees; the one we have kept unless
            // another is nearer the nose by half)
            Bit16u pilots[32];
            int np = 0;
            for (int seat = 0; seat < 32; seat++) { const Bit16u o = priv_session_pilot_ship(seat); if (o) pilots[np++] = o; }
            double pickOff = 1e9;
            bestObj = 0;
            best = 1e18;
            for (int i = 0; i < n; i++) {
                const Bit16u o = objs[i];
                if (o == own || !priv_ship_is_alive(o) || priv_session_puppet_parked(o) || !hostile_cast_name(priv_ship_cast_name(o))) continue;
                bool pilot = false;
                for (int k = 0; k < np; k++) pilot = pilot || pilots[k] == o;
                if (pilot) continue;
                Bit32s p[3];
                priv_ship_pos(o, p);
                const double dx = (double)p[0] - lp[0], dy = (double)p[1] - lp[1], dz = (double)p[2] - lp[2];
                const double dl = sqrt(dx * dx + dy * dy + dz * dz);
                if (dl < 1 || dl > 4000.0 * 256) continue;
                const double c = (dx * g_wing.fwd[0] + dy * g_wing.fwd[1] + dz * g_wing.fwd[2]) / dl;
                const double off = acos(c > 1 ? 1 : c < -1 ? -1 : c) * (o == g_hunt.obj ? 0.5 : 1.0);
                if (off > 0.70 || off >= pickOff) continue;
                const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1]) + (double)(p[2] - pos[2]) * (p[2] - pos[2]));
                if (d < 1) continue;
                pickOff = off;
                bestObj = o;
                best = d;
                for (int k = 0; k < 3; k++) { bestP[k] = p[k]; tgt[k] = (p[k] - pos[k]) / d; }
            }
            if (!bestObj) {
                // (no target: along its nose)
                if (g_hunt.firing) hunt_trigger(false);
                if (g_hunt.burning) hunt_burner(false);
                g_hunt.obj = 0;
                steady_turn(own, pos, g_wing.fwd, now);
                return;
            }
        } else {
            g_wing.have = false;
        }
    }
    if (best > 1e17) {
        if (g_hunt.firing) hunt_trigger(false);
        if (g_hunt.burning) hunt_burner(false);
        g_steady.have = false;
        return;
    }
    if (!wing && g_turn.steady && keptD < 1e17 && keptScore < bestScore * 1.5) {
        // (the steady pilot stays on its target until another is half as near again: the nearest of two at much the
        // same range changed from frame to frame, and the nose with it)
        best = keptD;
        bestObj = g_hunt.obj;
        for (int k = 0; k < 3; k++) { tgt[k] = keptTgt[k]; bestP[k] = keptP[k]; }
    }
    if (g_turn.ram) {
        // ram (a test of a ram's damage): once in 2 s our ship put 40 m ahead of the nearest hostile, nose to nose
        static double placedAt = -1e9;
        if (now - placedAt < 2000) return;
        placedAt = now;
        Bit32s tm[9];
        priv_ship_matrix(bestObj, tm);
        const double fw[3] = { tm[3] / 256.0, tm[4] / 256.0, tm[5] / 256.0 };
        const double fl = sqrt(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
        if (fl > 0.1) {
            Bit32s at[3], m[9];
            for (int k = 0; k < 3; k++) at[k] = bestP[k] + (Bit32s)(fw[k] / fl * 40.0 * 256);
            for (int k = 0; k < 9; k++) m[k] = (k / 3 == 1 || k / 3 == 0) ? -tm[k] : tm[k];   // (turned about: right and forward reversed)
            priv_ship_set(own, at, m);
            wclog(1, "Privateer: ram: put 40 m ahead of ds:%04X, nose to nose", bestObj);
        }
        return;
    }
    if (g_turn.stalk) {
        // stalk: our ship put 350 m behind the nearest hostile, facing as it faces, the guns held, a missile every 4 s
        // -- a test of what a hit does (sent to the ship's owner, its death the owner's), not of piloting
        Bit32s tm[9];
        priv_ship_matrix(bestObj, tm);
        double fw[3] = { tm[3] / 256.0, tm[4] / 256.0, tm[5] / 256.0 };
        const double fl = sqrt(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
        if (fl > 0.1) {
            Bit32s at[3];
            for (int k = 0; k < 3; k++) at[k] = bestP[k] - (Bit32s)(fw[k] / fl * 350.0 * 256);
            priv_ship_set(own, at, tm);
            hunt_trigger(true);
            if (now - g_hunt.missileAt > 4000) {
                KEYBOARD_AddKey(KBD_enter, true);
                KEYBOARD_AddKey(KBD_enter, false);
                g_hunt.missileAt = now;
            }
        }
        return;
    }
    if (g_turn.hunt) {
        // the lead: the target's velocity from its last place, the bolt's flight at some 1,500 m/s
        double aim[3] = { (double)bestP[0], (double)bestP[1], (double)bestP[2] };
        if (bestObj == g_hunt.obj && now > g_hunt.at && now - g_hunt.at < 500) {
            const double dt = (now - g_hunt.at) / 1000.0, tof = best / (1500.0 * 256);
            const double v[3] = { (bestP[0] - g_hunt.x) / dt, (bestP[1] - g_hunt.y) / dt, (bestP[2] - g_hunt.z) / dt };
            if (g_turn.steady) {
                const double a = 1 - exp(-dt / kSteadySpeedS);
                for (int k = 0; k < 3; k++) { g_steady.v[k] += (v[k] - g_steady.v[k]) * a; aim[k] += g_steady.v[k] * tof; }
            } else {
                for (int k = 0; k < 3; k++) aim[k] += v[k] * tof;
            }
        } else {
            for (int k = 0; k < 3; k++) g_steady.v[k] = 0;
        }
        g_hunt.obj = bestObj; g_hunt.x = bestP[0]; g_hunt.y = bestP[1]; g_hunt.z = bestP[2]; g_hunt.at = now;
        const double ax = aim[0] - pos[0], ay = aim[1] - pos[1], az = aim[2] - pos[2], ad = sqrt(ax * ax + ay * ay + az * az);
        if (ad > 1) { tgt[0] = ax / ad; tgt[1] = ay / ad; tgt[2] = az / ad; }
    }
    Bit32s m[9];
    priv_player_matrix(m);
    double r[3], f[3], u[3];
    for (int k = 0; k < 3; k++) { r[k] = m[k] / 256.0; f[k] = m[3 + k] / 256.0; u[k] = m[6 + k] / 256.0; }
    const double dot = f[0] * tgt[0] + f[1] * tgt[1] + f[2] * tgt[2];
    const double ang = acos(dot > 1 ? 1 : dot < -1 ? -1 : dot);
    const double step = g_turn.rate / 20.0;         // (a frame of the page's 20)
    if (g_turn.hunt) {
        // the trigger held only when the lead is within 3 degrees and 2 km, and no ship that is not hostile lies nearer
        // in the line of fire (a pilot, a puppet, an escort's charge); a missile (W selects one, Enter fires) every 4 s
        // within 6 degrees and 4 km
        bool clear = true;
        Bit16u all[48];
        const int na = priv_scene_ships(all, 48);
        for (int i = 0; i < na && clear; i++) {
            if (all[i] == own || !priv_ship_is_alive(all[i]) || hostile_cast_name(priv_ship_cast_name(all[i]))) continue;
            Bit32s p[3];
            priv_ship_pos(all[i], p);
            const double dx = (double)p[0] - pos[0], dy = (double)p[1] - pos[1], dz = (double)p[2] - pos[2];
            const double d = sqrt(dx * dx + dy * dy + dz * dz);
            if (d < 1 || d > best + 256 * 200) continue;
            const double c = (f[0] * dx + f[1] * dy + f[2] * dz) / d;
            if (c > cos(8.0 * 3.14159265 / 180)) clear = false;
        }
        // (the steady pilot lets go within kSteadyLetGoDeg of its smoothed aim: the trigger's cone is as much wider)
        // (and fires from a little further off, 2.5 km: a picture's pilot shows its bolts)
        const double cone = (g_turn.steady ? 3.0 + kSteadyLetGoDeg : 3.0) * 3.14159265 / 180;
        hunt_trigger(clear && ang < cone && best < (g_turn.steady ? 2500.0 : 2000.0) * 256);
        hunt_burner(!wing && best > 1500.0 * 256 && ang < 30.0 * 3.14159265 / 180);
        if (clear && ang < 6.0 * 3.14159265 / 180 && best < 4000.0 * 256 && now - g_hunt.missileAt > 4000) {
            KEYBOARD_AddKey(KBD_enter, true);
            KEYBOARD_AddKey(KBD_enter, false);
            g_hunt.missileAt = now;
        }
    }
    if (g_turn.steady) {
        if (!g_turn.hunt) g_hunt.obj = bestObj;         // (kept, as a hunt's is)
        // (on a wing with :chase, our nose is kept along the leader's -- a chase camera: the leader held still in the
        // picture, beside the middle, the pirate it chases near the middle; our guns fire when that comes into their cone)
        steady_turn(own, pos, wing && g_wing.chase ? g_wing.fwd : tgt, now);
        return;
    }
    if (ang < 0.002) return;
    double axis[3] = { f[1] * tgt[2] - f[2] * tgt[1], f[2] * tgt[0] - f[0] * tgt[2], f[0] * tgt[1] - f[1] * tgt[0] };
    const double al = sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (al < 1e-6) { axis[0] = u[0]; axis[1] = u[1]; axis[2] = u[2]; } else { for (int k = 0; k < 3; k++) axis[k] /= al; }
    const double th = ang < step ? ang : step, c = cos(th), sn = sin(th);
    double *rows[3] = { r, f, u };
    for (int i = 0; i < 3; i++) {
        double *v = rows[i];
        const double ad = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
        const double cr[3] = { axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2], axis[0] * v[1] - axis[1] * v[0] };
        double o[3];
        for (int k = 0; k < 3; k++) o[k] = v[k] * c + cr[k] * sn + axis[k] * ad * (1 - c);
        for (int k = 0; k < 3; k++) m[3 * i + k] = (Bit32s)(o[k] * 256.0 + (o[k] < 0 ? -0.5 : 0.5));
    }
    priv_ship_set(own, pos, m);
}

double g_flightFrameAt = -1e9;

bool priv_flight_frame_recent() {
    return g_found && priv_in_flight() && PIC_FullIndex() - g_flightFrameAt < 250.0;
}

// The game's own pointer (a cross with serifs, drawn by its shape blitter, seg191) is palette index 0x0F on an outline of
// 0: white on the bases' screens (58, 58, 59), but the options screen over a flight (Alt+O) has 0x0F at 7, 6, 6 -- a
// black pointer on dark buttons (the user, 2026-11-20: "the mouse cursor was black when I selected mouse play from the
// alt-o options menu").  Its pixels there (0x0F in the 7 x 7 round the cross's middle at the mouse) are what the
// emulator draws white over the picture (sdlmain.cpp); the screen's own 0x0F pixels (46 on the options screen: its
// buttons' lettering) stay as they are, being nowhere near the pointer's middle.
bool priv_pointer_pixels(int *x0, int *y0, Bit16u rows[16]) {
    if (!g_found || !priv_in_flight() || priv_flight_frame_recent() || vga.mode != M_VGA || !priv_pointer_shown()) return false;
    const RGBEntry &c = vga.dac.rgb[0x0F];
    if (c.red + c.green + c.blue >= 90) return false;           // (bright enough as it is)
    const int px = (Bit16s)priv_r16(0x6A7E) / 2, py = (Bit16s)priv_r16(0x6A80);   // (the game's mouse: 640 across)
    auto vram = [](int x, int y) -> int {
        if (x < 0 || y < 0 || x >= 320 || y >= 200) return -1;
        const Bitu a = (Bitu)(y * 320 + x);
        return vga.mem.linear[((a & ~3u) << 2) + (a & 3)];
    };
    // the pointer's middle (at the game's mouse, or 1 off: its bars cross there), then its 7 x 7 round it
    int cx = 0, cy = 0;
    bool there = false;
    for (int dy = -1; dy <= 1 && !there; dy++) {
        for (int dx = -1; dx <= 1 && !there; dx++) {
            cx = px + dx;
            cy = py + dy;
            there = vram(cx, cy) == 0x0F && vram(cx - 1, cy) == 0x0F && vram(cx + 1, cy) == 0x0F && vram(cx, cy - 1) == 0x0F && vram(cx, cy + 1) == 0x0F;
        }
    }
    if (!there) return false;                                   // (no pointer of the game's there)
    *x0 = cx - 3;
    *y0 = cy - 3;
    int n = 0;
    for (int r = 0; r < 16; r++) {
        rows[r] = 0;
        for (int k = 0; r < 7 && k < 7; k++) {
            if (vram(*x0 + k, *y0 + r) == 0x0F) { rows[r] |= (Bit16u)(0x8000 >> k); n++; }
        }
    }
    return n >= 5;
}

// The ship behind a hit (seg053's hit routine's [bp+0xE], the thing that hit): a ship itself in a bump (its vtable's
// "kind" 0x0B), else the ship that fired it -- the game's own "who fired" (the vtable's +0x14) reads a laser bolt's
// (vtable 0x2DE8, kind 0x12) +0x25, the other bolt's (0x2F22, kind 0x14) and a missile's (0x3160, kind 0x16) +0x4C:
// the only three projectile classes in the program (a scan of its vtables).  0: none known.
enum { kBoltVtable = 0x2DE8, kBolt2Vtable = 0x2F22, kMissileVtable = 0x3160, kBoltShooter = 0x25, kBolt2Shooter = 0x4C };
// ---- The Bolt Reflector in flight (docs/privateer.md section 49) ----------------------------------------------------
// The user, 2026-12-20: "When shield 5 has more than half life it recreates incoming bolts with the reverse vector as
// if they were fired"; "Hopefully this mechanism will be client side so the game logic need not change".  It is: all
// of it happens in the reflector's owner's game, to the bolt that struck its ship.  The hit lands as it would (the
// shields pay for it: under fire they fall to half and the reflecting stops until they are back); the bolt, which
// the game would now end (its own handler, the laser's seg090:00E3 and the other kind's seg091:01C8, clears its
// alive byte last), is kept instead: its velocity turned about, its age 0, its shooter our ship -- the same object,
// so its type, picture and damage are the bolt's own and nothing is taken from the game's memory.  From then on it
// is a shot of ours as any other (the game leaves a bolt's own shooter alone; whose hit it is the room's rules
// decide by the shooter, as for our guns).
enum {
    kSeg090 = 0x3727, kBoltEnds = 0x01D2,       // seg090:01D2: mov al,0 / mov [di+0x20],al -- the bolt (DI) ended by what it hit
    kSeg091 = 0x3771, kBolt2Ends = 0x02B7,      // seg091:02B7: the same, the other kind's
    kBoltAge = 0x27, kBolt2Age = 0x48,          // a bolt's age (int32, against its type's life: seg090:02EC, seg091:0C27)
    kModelShieldSize = 0x10,                    // the damage model's shield a quadrant, in points (a word each)
    kReflectShield = 400                        // shield generator 4's (TYPES\SHIELDS.IFF: 400 a quadrant; 5's 500, Righteous Fire's 6 and 7 575 and 650)
};
static PhysPt ship_model(Bit16u obj);
static Bit16u g_reflectPending[16], g_reflectPendingShip[16];
static int g_reflectPendingN = 0;
static unsigned g_reflected = 0;

// Our ship's shield of that quadrant is generator 5's (or better: 500 points a quadrant) and above half of that --
// half of the cockpit's bar.  (What a shield holds is another matter: it is fed from the ship's energy, and an Orion
// with generator 5 and too small an engine for it was measured holding 202 points a quadrant: under half, and it
// reflects nothing, as its bars say.)
static bool reflector_ready(Bit16u ship, int quadrant) {
    if (quadrant < 0 || quadrant > 3 || !priv_reflector_fitted() || priv_crew_gunner()) return false;
    const PhysPt model = ship_model(ship);
    if (!model) return false;
    const Bit32s size = (Bit32s)mem_readw(model + kModelShieldSize + 2 * quadrant);
    const Bit32s now = (Bit32s)mem_readd(model + kModelShield + 6 * quadrant);
    return size >= kReflectShield && now > (size << 8) / 2;
}

// (ship: whose shot it becomes -- our own ship's, or in another pilot's game its copy of the owner's ship, where the
// turned bolt is a picture: a copy's bolt, harmless, the owner's game deciding what it hits)
static bool reflect_bolt(Bit16u bolt, Bit16u ship) {
    const Bit16u vt = priv_r16(bolt);
    const bool own = ship == priv_r16(kPlayerShip);
    if (!ship || (vt != kBoltVtable && vt != kBolt2Vtable)) return false;
    const Bit16u field = (Bit16u)(bolt + (vt == kBoltVtable ? 0x25 : 0x4C));
    if (!priv_r16(field)) {
        // (its shooter died: the field is in the game's list of kept pointers no longer -- put back, as the game's
        // setter seg083:01AF would, while the list has room: 200 is the game's error 6281)
        const int n = priv_r16(kKeptPointers);
        const Bit16u off = priv_r16((Bit16u)(kKeptPointers + 2)), seg = priv_r16((Bit16u)(kKeptPointers + 4));
        if (n < 0 || n >= 180 || !seg) return false;
        const PhysPt e = ((PhysPt)seg << 4) + (Bit16u)(off + 4 * n);
        mem_writew(e, field);
        mem_writew(e + 2, SegValue(ds));
        priv_w16(kKeptPointers, (Bit16u)(n + 1));
    }
    priv_w16(field, ship);
    Bit32s pos[3], vel[3];
    priv_bolt_motion(bolt, pos, vel);
    for (int i = 0; i < 3; i++) vel[i] = -vel[i];
    priv_bolt_set(bolt, pos, vel);
    mem_writed(SegPhys(ds) + (Bit16u)(bolt + (vt == kBoltVtable ? kBoltAge : kBolt2Age)), 0);
    priv_w8((Bit16u)(bolt + kShipAlive), 1);
    priv_copy_bolt_forget(bolt);
    if (!own) return true;          // (a copy's shot from here on: the session keeps nothing of its hits)
    priv_session_reflected();
    g_reflected++;
    if (g_reflected <= 5 || g_reflected % 50 == 0 || wclog_level() >= 3) {
        wclog(1, "Privateer: bolt reflector: a bolt (vtable %04X) sent back, %.0f m/s (%u so far)", vt,
              sqrt((double)vel[0] * vel[0] + (double)vel[1] * vel[1] + (double)vel[2] * vel[2]) / 256.0, g_reflected);
    }
    return true;
}

// !privshields (a rig's): our shields filled to their size -- the Bolt Reflector's tests want them above half (they
// fall back to what the ship's energy feeds).
static bool g_shieldsFill = false;
static void shields_fill_frame() {
    if (!g_shieldsFill) return;
    g_shieldsFill = false;
    const Bit16u ship = priv_r16(kPlayerShip);
    const PhysPt model = ship ? ship_model(ship) : 0;
    Bit32s size[4] = { 0, 0, 0, 0 }, was[4] = { 0, 0, 0, 0 };
    for (int q = 0; model && q < 4; q++) {
        size[q] = (Bit32s)mem_readw(model + kModelShieldSize + 2 * q);
        was[q] = (Bit32s)mem_readd(model + kModelShield + 6 * q);
        mem_writed(model + kModelShield + 6 * q, (Bit32u)(size[q] << 8));
    }
    wclog(1, "Privateer: our shields filled: sizes %d %d %d %d points (were %d %d %d %d of 256ths); the Bolt Reflector %s", size[0], size[1], size[2], size[3],
          was[0], was[1], was[2], was[3], priv_reflector_fitted() ? "is fitted" : "is not fitted");
}

static Bit16u hit_source(Bit16u hitter, bool *bump) {
    *bump = false;
    if (!hitter) return 0;
    switch (priv_r16(hitter)) {
    case kShipVtable: *bump = true; return hitter;
    case kBoltVtable: return priv_r16((Bit16u)(hitter + kBoltShooter));
    case kBolt2Vtable:
    case kMissileVtable: return priv_r16((Bit16u)(hitter + kBolt2Shooter));
    }
    return 0;
}

// A test's setting (WCPRIVGUNSTRESS=<n>, scripts/privtests/bolts.sh; the user, 2026-11-21: "can you change refire rate
// and energy usage of laser for this test so we artificially get there"): every ship's guns refire n times as fast and
// cost no energy.  A ship's guns are a list at its weapons record's +0xE (seg122:0877 counts it: the first node far at
// the list's +2, a node its next far at +0 and its gun far at +4); a gun's refire delay is its +0x2B (int32; its time
// since the last shot at +0x2F must reach it: seg120:00F5) and a shot's energy its +0x33 (int16: seg120:0117).  Each
// gun's delay divided once (remembered by its address), its energy zeroed; at the frame.
static void gun_stress_frame() {
    static int n = -1;
    static std::map<PhysPt, Bit32u> was;
    static Bit16u flight;
    if (n < 0) {
        const char *env = getenv("WCPRIVGUNSTRESS");
        n = env ? atoi(env) : 0;
        if (n > 0) wclog(1, "Privateer: guns refire %d times as fast and cost no energy (a test's setting)", n);
    }
    if (n <= 0) return;
    if (priv_r16(kPlayerShip) != flight) { flight = priv_r16(kPlayerShip); was.clear(); }
    Bit16u ships[48];
    const int ns = priv_scene_ships(ships, 48);
    for (int i = 0; i < ns; i++) {
        const Bit16u woff = priv_r16((Bit16u)(ships[i] + kShipWeapons)), wseg = priv_r16((Bit16u)(ships[i] + kShipWeapons + 2));
        if (!wseg || !priv_ship_is_alive(ships[i])) continue;
        Bit16u noff = 0, nseg = 0;
        const PhysPt list = ((PhysPt)wseg << 4) + (Bit16u)(woff + 0xE);
        if (mem_readw_checked(list + 2, &noff) || mem_readw_checked(list + 4, &nseg)) continue;
        for (int k = 0; nseg && k < 16; k++) {
            const PhysPt node = ((PhysPt)nseg << 4) + noff;
            Bit16u goff = 0, gseg = 0;
            if (mem_readw_checked(node + 4, &goff) || mem_readw_checked(node + 6, &gseg)) break;
            if (gseg) {
                const PhysPt gun = ((PhysPt)gseg << 4) + goff;
                Bit32u delay = 0;
                if (!mem_readd_checked(gun + 0x2B, &delay) && !was.count(gun) && was.size() < 512 && delay > 0 && delay < 0x100000) {
                    was[gun] = delay;
                    mem_writed(gun + 0x2B, delay / n ? delay / n : 1);
                    wclog(2, "Privateer: gun stress: ds:%04X's gun %d: refire %u -> %u, energy %d -> 0", ships[i], k, delay, delay / n, (Bit16s)mem_readw(gun + 0x33));
                }
                if (was.count(gun)) mem_writew(gun + 0x33, 0);
            }
            if (mem_readw_checked(node, &noff) || mem_readw_checked(node + 2, &nseg)) break;
        }
    }
}

// A ship's guns (the weapons record's list at +0xE: gun_stress_frame's walk), as linear addresses; and the weapons
// record itself (0: none).  A gun: +0x20 its group, +0x22 its station (0 the pilot's, 1 and 2 the turrets': seg120:00E5
// fires a gun only when its station is the weapons record's +0x3F, the seat the ship is flown from), +0x35 switched on.
static PhysPt ship_weapons(Bit16u ship) {
    const Bit16u woff = priv_r16((Bit16u)(ship + kShipWeapons)), wseg = priv_r16((Bit16u)(ship + kShipWeapons + 2));
    return wseg ? ((PhysPt)wseg << 4) + woff : 0;
}
static int weapons_list(Bit16u ship, int list, PhysPt out[], int cap) {
    const PhysPt w = ship_weapons(ship);
    if (!w) return 0;
    Bit16u noff = 0, nseg = 0;
    if (mem_readw_checked(w + list + 2, &noff) || mem_readw_checked(w + list + 4, &nseg)) return 0;
    int n = 0;
    for (int k = 0; nseg && k < 16 && n < cap; k++) {
        const PhysPt node = ((PhysPt)nseg << 4) + noff;
        Bit16u goff = 0, gseg = 0;
        if (mem_readw_checked(node + 4, &goff) || mem_readw_checked(node + 6, &gseg)) break;
        if (gseg) out[n++] = ((PhysPt)gseg << 4) + goff;
        if (mem_readw_checked(node, &noff) || mem_readw_checked(node + 2, &nseg)) break;
    }
    return n;
}
static int ship_guns(Bit16u ship, PhysPt out[], int cap) { return weapons_list(ship, 0xE, out, cap); }
// A ship's launchers (the weapons record's list at +0x18, seg120:05F5's walk): +6 the kind (0x32 a missile launcher,
// 0x33 a torpedo's, 0x34 the tractor beam), +8 the station it is worked from (seg120:061F: a turret's seat finds the
// tractor of its own station).  The record's +0x2C is the pilot's chosen launcher's node (W), +0x30 the missile's.
enum { kLauncherTractor = 0x34 };
static int ship_launchers(Bit16u ship, PhysPt out[], int cap) { return weapons_list(ship, 0x18, out, cap); }
// A gun's description (measured 2026-11-27, !privguns=all: the new pilot's Tarsus has one LASER at mount 2, the
// others' copy of it -- the stock TARSTYPE -- two MASS at mounts 2 and 3, the user's "2 mass drivers"): +0 its bolt's
// speed (int32, the world's units: a laser's 1,400 m/s), +4 870 in every gun, +8 its name (8), +0x11 its bolt's
// appearance ("Lasr"), +0x16 its bolt's type ("LASRTYPE", 9), +0x1F the gun's type (GUNS.IFF's: 3 mass, 5 laser),
// +0x20 its group, +0x21 its mount, +0x22 its station, +0x25 its refire in ms (int32), +0x29 its damage (int16), +0x2B
// its refire delay (int32), +0x2F the time since its shot (int32, its state), +0x33 a shot's energy (int16), +0x35 on.
// Nothing in it points anywhere: a gun fires a bolt of the type its name says.
int priv_ship_gun_list(Bit16u ship, std::vector<std::string> &out) {
    out.clear();
    PhysPt guns[16];
    const int n = ship ? ship_guns(ship, guns, 16) : 0;
    for (int i = 0; i < n; i++) {
        std::string g(kGunBytes, '\0');
        for (int k = 0; k < kGunBytes; k++) g[k] = (char)mem_readb(guns[i] + k);
        out.push_back(g);
    }
    return n;
}
int priv_ship_set_guns(Bit16u ship, const std::vector<std::string> &want) {
    // the pilot's forward guns (station 0: what the pilot's seat fires) onto the copy's forward guns, in order; the
    // copy's mounts kept (its type's own hardpoints: the pilot's numbers may be past its table), a turret's gun left
    std::vector<const std::string *> front;
    bool anyOn = false;
    for (size_t i = 0; i < want.size(); i++) {
        if (want[i].size() != kGunBytes || want[i][0x22] != 0) continue;
        front.push_back(&want[i]);
        anyOn = anyOn || want[i][0x35];
    }
    PhysPt guns[16];
    const int n = ship ? ship_guns(ship, guns, 16) : 0;
    int set = 0;
    size_t next = 0;
    for (int i = 0; i < n; i++) {
        if (mem_readb(guns[i] + 0x22) != 0) continue;       // (a turret's)
        if (next < front.size()) {
            const std::string &g = *front[next++];
            for (int k = 0; k < 0x20; k++) mem_writeb(guns[i] + k, (Bit8u)g[k]);            // speed, name, bolt type, gun type
            for (int k = 0x23; k < 0x2F; k++) mem_writeb(guns[i] + k, (Bit8u)g[k]);         // refire, damage, delay
            for (int k = 0x33; k < 0x35; k++) mem_writeb(guns[i] + k, (Bit8u)g[k]);         // energy
            mem_writeb(guns[i] + 0x20, (Bit8u)(!anyOn || g[0x35] ? 0 : 3));                   // (fired: group 0)
            set++;
        } else {
            mem_writeb(guns[i] + 0x22, 3);      // (no seat fires from station 3: a stock gun the pilot has not)
            mem_writeb(guns[i] + 0x20, 3);
        }
    }
    return set;
}

int g_targetPodTaps;                // (!privtargetpod: T pressed until the target is a pod, so many times at most)
double g_targetPodAt;
static void target_pod_frame() {
    if (!g_targetPodTaps) return;
    Bit16u pods[16];
    const int n = priv_scene_pods(pods, 16);
    const Bit16u t = priv_player_target();
    if (std::find(pods, pods + n, t) != pods + n) {
        wclog(1, "Privateer: !privtargetpod: the target is pod ds:%04X", t);
        g_targetPodTaps = 0;
        return;
    }
    if (PIC_FullIndex() - g_targetPodAt < 300 || priv_tapping()) return;
    g_targetPodAt = PIC_FullIndex();
    g_targetPodTaps--;
    priv_tap_key(KBD_t);
}
bool g_gunsDump, g_gunsAll;
bool g_shipDump;
// !privshipdump: our ship's object (0x90 bytes) and what each far pointer in it points at (0x80 bytes), a rig's diff
// of the ship as it changes (the afterburner's flame: section 39)
static void ship_dump_frame() {
    if (!g_shipDump) return;
    g_shipDump = false;
    const double t = PIC_FullIndex() / 1000.0;
    const Bit16u ship = priv_r16(kPlayerShip);
    if (!ship) return;
    char hex[3 * 0x90 + 1];
    for (int j = 0; j < 0x90; j++) snprintf(hex + 3 * j, 4, "%02X ", priv_r8((Bit16u)(ship + j)));
    wclog(1, "Privateer: ship %.1f ds:%04X: %s", t, ship, hex);
    for (int k = 0; k < 0x90; k += 2) {
        const Bit16u off = priv_r16((Bit16u)(ship + k)), seg = priv_r16((Bit16u)(ship + k + 2));
        if (seg < 0x1000 || seg > 0xF000) continue;
        char h2[3 * 0x80 + 1];
        for (int j = 0; j < 0x80; j++) snprintf(h2 + 3 * j, 4, "%02X ", mem_readb(((PhysPt)seg << 4) + off + j));
        wclog(1, "Privateer: ship %.1f +%02X -> %04X:%04X: %s", t, k, seg, off, h2);
    }
    // its controller (near) and the controller's control record (far at +2: the fire bits at +0x1E)
    const Bit16u ctl = priv_r16((Bit16u)(ship + kShipController));
    if (ctl) {
        for (int j = 0; j < 0x60; j++) snprintf(hex + 3 * j, 4, "%02X ", priv_r8((Bit16u)(ctl + j)));
        hex[3 * 0x60] = 0;
        wclog(1, "Privateer: ship %.1f ctl ds:%04X: %s", t, ctl, hex);
        const Bit16u off = priv_r16((Bit16u)(ctl + 2)), seg = priv_r16((Bit16u)(ctl + 4));
        if (seg) {
            char h2[3 * 0x80 + 1];
            for (int j = 0; j < 0x80; j++) snprintf(h2 + 3 * j, 4, "%02X ", mem_readb(((PhysPt)seg << 4) + off + j));
            wclog(1, "Privateer: ship %.1f rec %04X:%04X: %s", t, seg, off, h2);
        }
    }
}
// !privguns: our ship's guns (group, station, switched on, the time since its shot, its delay, its energy), the seat the
// weapons are fired from, the view, and the turrets
static void copy_bolts_frame();
static void guns_dump_frame() {
    target_pod_frame();
    copy_bolts_frame();
    shields_fill_frame();
    g_reflectPendingN = 0;          // (a hit's bolt is ended in the hit's own pass: nothing waits a frame)
    if (!g_gunsDump) return;
    g_gunsDump = false;
    const double t = PIC_FullIndex() / 1000.0;
    const Bit16u ship = priv_r16(kPlayerShip);
    PhysPt guns[16];
    const int n = ship ? ship_guns(ship, guns, 16) : 0;
    const PhysPt w = ship ? ship_weapons(ship) : 0;
    wclog(1, "Privateer: guns %.1f: ship ds:%04X, %d guns, the weapons' seat %d, view %d, turrets ds:%04X ds:%04X", t, ship, n,
          w ? mem_readb(w + 0x3F) : -1, priv_r8(0x143C), priv_r16(0x143D), priv_r16(0x143F));
    for (int i = 0; i < n; i++) {
        char name[9] = "";
        for (int k = 0; k < 8; k++) { const Bit8u c = mem_readb(guns[i] + 8 + k); name[k] = (c >= 32 && c < 127) ? c : 0; name[k + 1] = 0; if (!c) break; }
        wclog(1, "Privateer: guns %.1f:   gun %d %s: mount %d, group %d, station %d, on %d, since %d of %d, energy %d", t, i, name, mem_readb(guns[i] + 0x21),
              mem_readb(guns[i] + 0x20), mem_readb(guns[i] + 0x22), mem_readb(guns[i] + 0x35), (int)mem_readd(guns[i] + 0x2F), (int)mem_readd(guns[i] + 0x2B),
              (Bit16s)mem_readw(guns[i] + 0x33));
    }
    if (ship && priv_r16((Bit16u)(ship + 0x5C))) {
        const PhysPt ts = ((PhysPt)priv_r16((Bit16u)(ship + 0x5C)) << 4) + priv_r16((Bit16u)(ship + 0x5A));
        char hex[3 * 0x30 + 1];
        for (int j = 0; j < 0x30; j++) snprintf(hex + 3 * j, 4, "%02X ", mem_readb(ts + j));
        wclog(1, "Privateer: guns %.1f:   targeting at %05X: %s", t, ts, hex);
    }
    PhysPt ln[8];
    const int nl = ship ? ship_launchers(ship, ln, 8) : 0;
    for (int i = 0; i < nl; i++) {
        char hex[3 * 0x40 + 1];
        for (int j = 0; j < 0x40; j++) snprintf(hex + 3 * j, 4, "%02X ", mem_readb(ln[i] + j));
        wclog(1, "Privateer: guns %.1f:   launcher %d kind %02X station %d at %05X: %s", t, i, mem_readb(ln[i] + 6), mem_readb(ln[i] + 8), ln[i], hex);
    }
    for (int k = 0; k < 2; k++) {
        const Bit16u tu = priv_r16((Bit16u)(0x143D + 2 * k));
        if (!tu) continue;
        char hex[3 * 0x50 + 1];
        for (int j = 0; j < 0x50; j++) snprintf(hex + 3 * j, 4, "%02X ", priv_r8((Bit16u)(tu + j)));
        wclog(1, "Privateer: guns %.1f:   turret %d ds:%04X: %s", t, k + 1, tu, hex);
    }
    Bit16u bolts[64], pods[16];
    Bit32s emax = 0;
    const Bit32s energy = priv_ship_energy(&emax);
    const int np = priv_scene_pods(pods, 16);
    int used = -1, room = -1;
    priv_ship_hold(&used, &room);
    wclog(1, "Privateer: guns %.1f:   %d bolts in the scene; target ds:%04X; energy %d of %d (x 256); hold %d of %d units; %d pods%s", t,
          priv_scene_bolt_shooters(bolts, 64), priv_player_target(), energy, emax, used, room, np,
          np ? (" (the first ds:" + std::to_string(pods[0]) + ")").c_str() : "");
    if (g_gunsAll) {
        // (!privguns=all: every ship's in the scene, each gun's name, mount, group and its first 0x40 bytes)
        g_gunsAll = false;
        Bit16u ships[48];
        const int ns = priv_scene_ships(ships, 48);
        for (int s = 0; s < ns; s++) {
            PhysPt sg[16];
            const int m = ship_guns(ships[s], sg, 16);
            wclog(1, "Privateer: guns %.1f: ds:%04X %s (%s)%s: %d guns", t, ships[s], priv_ship_type_name(ships[s]).c_str(),
                  priv_ship_appearance_name(ships[s]).c_str(), ships[s] == ship ? " ours" : "", m);
            for (int i = 0; i < m; i++) {
                char name[9] = "";
                for (int k = 0; k < 8; k++) { const Bit8u c = mem_readb(sg[i] + 8 + k); name[k] = (c >= 32 && c < 127) ? c : 0; name[k + 1] = 0; if (!c) break; }
                char hex[3 * 0x40 + 1];
                for (int j = 0; j < 0x40; j++) snprintf(hex + 3 * j, 4, "%02X ", mem_readb(sg[i] + j));
                wclog(1, "Privateer: guns %.1f:   gun %d %s mount %d group %d at %05X: %s", t, i, name, mem_readb(sg[i] + 0x21), mem_readb(sg[i] + 0x20), sg[i], hex);
            }
        }
    }
    if (getenv("PRIVENERGYSCAN")) {     // (a rig's: far pointers in the ship object and what they point at)
        for (int k = 0x40; ship && k < 0x90; k++) {
            const Bit16u off = priv_r16((Bit16u)(ship + k)), seg = priv_r16((Bit16u)(ship + k + 2));
            if (seg < 0x1000 || seg > 0xF000 || off > 0x100) continue;
            char hex[3 * 0x20 + 1];
            for (int j = 0; j < 0x20; j++) snprintf(hex + 3 * j, 4, "%02X ", mem_readb(((PhysPt)seg << 4) + off + j));
            wclog(1, "Privateer: guns %.1f:   ship +%02X -> %04X:%04X: %s", t, k, seg, off, hex);
        }
    }
}

static bool fire_record(Bit16u obj, PhysPt *rec);
enum { kFireGroupBits = 0x78 };     // (the record's +0x1E bits 3-6: gun groups 0-3)
// The flight reads every input device once a frame (seg108:0028 -> seg133:008E), and the game port's turn
// (seg133:0081) is the one reader that does not first ask whether a stick is there, as all the others do
// (seg235:035C).  With none the count of reads is never calibrated either (JOYA.DAT is loaded only for a stick that
// is there): 16,383 timed reads of an empty port every frame, 704,000 of a frame's 1,051,000 cycles at 30,000 a
// millisecond, in GOG's own setup as in ours.  So the game's own question is asked for it here: with no stick found
// at the start the call returns at once.  What it would have stored is what the start's detection read (an empty
// port always reads the same) and its copy of that, made here.  WCPRIVEMPTYPORT=game: the game's own poll (docs/privateer.md section 19).
static bool empty_port_poll() {
    static int keep = -1;
    if (keep < 0) {
        const char *env = getenv("WCPRIVEMPTYPORT");
        keep = (env && !strcmp(env, "game")) || priv_classic() ? 1 : 0;
    }
    if (keep) return false;
    static const Bit8u kCode[] = { 0x55, 0x8B, 0xEC, 0x6A, 0x00, 0x9A };    // push bp; mov bp,sp; push 0; call far
    const PhysPt at = SegPhys(cs) + kStickPoll;
    for (size_t i = 0; i < sizeof(kCode); i++) {
        if (mem_readb(at + i) != kCode[i]) return false;
    }
    if (mem_readw(PhysMake(g_ds, kStickPresent))) return false;     // (either stick's byte: the game reads it)
    if (mem_readb(at + (kStickPollDone - kStickPoll)) != 0xCB) return false;
    for (int i = 0; i < 2; i++) {       // (seg235:00EA's copy of the reading)
        mem_writew(PhysMake(g_ds, kStickReadX + 2 * i), mem_readw(PhysMake(g_ds, kStickRead + 6 * i)));
        mem_writew(PhysMake(g_ds, kStickReadY + 2 * i), mem_readw(PhysMake(g_ds, kStickRead + 6 * i + 2)));
    }
    reg_eip = kStickPollDone;
    static bool said = false;
    if (!said) wclog(1, "Privateer: no stick at the start, so the empty game port is not timed every frame");
    said = true;
    return true;
}

bool priv_classic() {
    static int on = -1;
    if (on < 0) {
        const char *env = getenv("WCPRIVCLASSIC");
        on = env && env[0] && env[0] != '0' ? 1 : 0;
        if (on) wclog(1, "Privateer: the game as it was (WCPRIVCLASSIC): no high-resolution picture, no twins, the game's own poll and wait");
    }
    return on != 0;
}

bool priv_core_hook(Bit32u ip) {
    const bool drawn = priv_hires_hook(ip);     // (first: a twin returns to the caller, the arguments gone with it)
    const bool made = priv_native_hook(ip);
    return drawn || made;
}

bool priv_check_hooks(Bit32u ip) {
    if (!g_found) {
        return false;
    }
    const Bit16u codeSeg = (Bit16u)SegValue(cs);
#if !(defined(EMSCRIPTEN) && defined(EM_ASYNCIFY))
    if (GCC_UNLIKELY(wc_fprof_hooks)) {
        WcFprof prof(wc_fprof_hooks > 1 ? FP_COREHOOK : -1);
        const bool handled = priv_core_hook(ip);
        wc_fprof_hook(ip, handled);
        if (handled) return true;
    } else if (priv_core_hook(ip)) {        // (in the browser wc_net_hook_exit has made it, in the core)
        return true;
    }
#endif
    if (ip == kStickPoll && codeSeg == (Bit16u)(g_privLoadSeg + kSeg133)) {
        empty_port_poll();
        return true;
    }
    if (ip == kAfterKeyboard && codeSeg == (Bit16u)(g_privLoadSeg + kSeg088)) {
        priv_controls_frame();
        return true;
    }
    if (ip == kControlsJoin && codeSeg == (Bit16u)(g_privLoadSeg + kSeg088)) {
        priv_controls_join();
        return true;
    }
    if (ip == kControlsEntry && codeSeg == (Bit16u)(g_privLoadSeg + kSeg088)) {
        g_frameSp = reg_sp;
        g_flightFrameAt = PIC_FullIndex();
        WcFprof frameHook(FP_FRAMEHOOK);
        if (!g_saved.active) {
            fprof_frame();
            pilot_dump_frame();
            comm_log_frame();
            armor_dump_frame();
            missile_test_frame();
            wing_arrays_frame();
            anger_frame();
            target_scan_frame();
            brain_dump_frame();
            plan_dump_frame();
            dmg_dump_frame();
            guns_dump_frame();
            ship_dump_frame();
            stack_paint_frame();
            gun_stress_frame();
            turn_step();
            follow_step();
            tail_step();
            priv_spheres_refresh();
            priv_crew_frame();          // (a crew's gunner: its ship put where the pilot's is, before anything looks at it)
            priv_session_frame();       // (once a frame in flight: the puppets placed, our state sent)
        }
        run_calls();
        return true;
    }
    if ((ip == kKeptRelease || ip == kKeptForget || ip == kPointerSet) && codeSeg == (Bit16u)(g_privLoadSeg + kSeg083) && g_commMenus[0]) {
        const PhysPt sp = SegPhys(ss) + reg_sp;
        if (ip == kKeptRelease) {
            comm_menu_contact_goes(0, mem_readw(sp + 6), "goes (its death: the game zeroes its kept pointers)");
        } else if (ip == kKeptForget) {
            // (the setter's own forgetting of a slot it sets again is not a contact's going: measured, the slot of the
            // menu's one contact set again and again to the same ship dropped its list 30-50 times in 15 jumps)
            const Bit16u field = mem_readw(sp + 6);
            if (mem_readw(sp + 8) == g_ds) {
                if (field == g_commSlotResetting) g_commSlotResetting = 0;
                else comm_menu_contact_goes(field, 0, "is forgotten (its slot zeroed)");
            }
        } else {
            const Bit16u field = mem_readw(sp + 4), obj = mem_readw(sp + 6);
            comm_menu_contact_goes(field, obj, "is replaced (its slot set to another object)");
            if (comm_menu_slot(field) && priv_r16(field)) g_commSlotResetting = field;     // (0194 forgets it next)
        }
        return true;
    }
    if ((ip == kCommMenuUpdate || ip == kCommMenuDraw) && codeSeg == (Bit16u)(g_privLoadSeg + kStub360)) {
        comm_menu_check(ip == kCommMenuDraw);
        return true;
    }
    if (ip == kShipLoad && codeSeg == (Bit16u)(g_privLoadSeg + kStub273)) {
        priv_crew_ship_load();
        return true;
    }
    if (ip == kTableSeek && codeSeg == (Bit16u)(g_privLoadSeg + kSeg214)) {
        priv_ships_table_seek();
        return true;
    }
    if (priv_ships_hook((Bit16u)ip, codeSeg, g_privLoadSeg)) {
        return true;
    }
    if (ip == kDeathEject && codeSeg == (Bit16u)(g_privLoadSeg + kSeg053)) {
        const Bit16u ship = (Bit16u)(reg_di + 2);       // (DI is the ship's allocation; our pointers are 2 bytes in)
        if (priv_session_is_puppet(ship, 0)) {
            reg_eip = kDeathEjectAfter;     // (its add sp,8 cleans the call's arguments)
            static unsigned skipped;
            if (++skipped % 10 == 1) {
                wclog(2, "Privateer: a puppet's death (ds:%04X) drops no cargo here: its owner's game shares the real pods (%u so far)", ship, skipped);
            }
        }
        return true;
    }
    if (ip == kBrainThreat && codeSeg == (Bit16u)(g_privLoadSeg + kSeg014)) {
        // The brain choosing its target (seg014:0531, SI the brain, its +0 its ship), at its test for a hostile ship
        // bearing on it (ds:0E3E, found by its scan of the scene, seg014:0191): a ship held on another pilot (the
        // session's, provoked by that pilot there) has that pilot's ship here taken for it -- AX, and on at the
        // game's own next instruction, which stores it by its own setter of kept pointers as it would the scan's.
        // Registers alone: nothing of the game's memory is written by us.
        const Bit16u held = kept_pointers() < kKeptPointersHold ? priv_session_held_target(priv_r16(reg_si)) : 0;
        if (!held) return false;
        reg_ax = held;
        reg_eip = kBrainThreatTake;
        return true;
    }
    if (ip == kBrainPlayer && codeSeg == (Bit16u)(g_privLoadSeg + kSeg014)) {
        // The same choice, where a brain with no target (a missile on it kept it from the case above, or its target
        // was let go) is about to take the player's ship, in AX: a held ship takes its pilot's instead
        const Bit16u held = kept_pointers() < kKeptPointersHold ? priv_session_held_target(priv_r16(reg_si)) : 0;
        if (held) reg_ax = held;
        return false;
    }
    if (ip == kDeadShip && codeSeg == (Bit16u)(g_privLoadSeg + kSeg053)) {
        priv_session_ship_died(mem_readw(SegPhys(ss) + reg_sp + 8));    // (the far return, this, the scene, the ship)
        return true;
    }
    if (ip == kDeathSound && codeSeg == (Bit16u)(g_privLoadSeg + kSeg053)) {
        if (priv_session_silent_death((Bit16u)(reg_di + 2))) {         // (DI is the ship's allocation, 2 below our pointer)
            reg_eip = kDeathSoundAfter;
        }
        return true;
    }
    if (ip == kNearMalloc && codeSeg == (Bit16u)(g_privLoadSeg + kSeg142)) {
        const int size = mem_readw(SegPhys(ss) + reg_sp + 4);
        const int headroom = (int)reg_sp - (int)priv_r16(kNearHeapTop);
        if (size > g_alloc.largest) g_alloc.largest = size;
        if (size > g_alloc.largestSecond) g_alloc.largestSecond = size;
        g_alloc.count++;
        int &low = g_saved.active ? g_alloc.headroomOurs : g_alloc.headroomGame;
        if (headroom < low) low = headroom;
        return true;
    }
    if (ip == kGameError && codeSeg == (Bit16u)(g_privLoadSeg + kSeg050)) {
        const Bit16u code = mem_readw(SegPhys(ss) + reg_sp + 4);
        int total, largest, blocks;
        priv_near_heap(total, largest, blocks);
        // (who reported it: the far return addresses, the call's own then up the frames by BP, as paragraphs from the
        // program's load -- scripts/wcexe.py names them; error 0404, a memory handler asked for that is not there, came
        // after six jumps of a crew's pilot, 2026-11-30)
        char chain[200];
        int at = 0;
        const PhysPt stack = SegPhys(ss);
        at += snprintf(chain + at, sizeof(chain) - at, " %04X:%04X", (Bit16u)(mem_readw(stack + reg_sp + 2) - g_privLoadSeg), mem_readw(stack + reg_sp));
        Bit16u bp = reg_bp;
        for (int i = 0; i < 8 && at < (int)sizeof(chain) - 12; i++) {
            const Bit16u rip = mem_readw(stack + (Bit16u)(bp + 2)), rcs = mem_readw(stack + (Bit16u)(bp + 4));
            at += snprintf(chain + at, sizeof(chain) - at, " %04X:%04X", (Bit16u)(rcs - g_privLoadSeg), rip);
            const Bit16u next = mem_readw(stack + bp);
            if (next <= bp) break;
            bp = next;
        }
        // (each code's first 20 reports, then one in 1,000 with the count: after a crash the game reported 1307 over and
        // over, and a native run's log grew to 14 GB)
        static std::map<Bit16u, unsigned> reported;
        const unsigned n = ++reported[code];
        if (n <= 20 || n % 1000 == 0) {
            wclog(1, "Privateer: the game reports error %04X%s (near heap free %d, largest block %d; from%s)%s", code,
                  code == 0x1303 ? ": its near heap has no block big enough (out of memory: the program ends)" : "", total, largest, chain,
                  n == 20 ? " (its next reports: one in 1,000)" : n > 20 ? (" (report " + std::to_string(n) + ")").c_str() : "");
        }
        return true;
    }
    if (ip == kWingSpawn && codeSeg == (Bit16u)(g_privLoadSeg + kSeg077)) {
        const PhysPt sp = SegPhys(ss) + reg_sp;
        const Bit16u off = mem_readw(sp + 4), seg = mem_readw(sp + 6);
        const int sphere = mem_readb(((PhysPt)seg << 4) + (Bit16u)(off + kWingSphere));
        static unsigned wingCalls;
        const bool allowed = priv_session_allow_wing(sphere);
        wclog(2, "Privateer: the game's wing spawn at nav %d (call %u, flags %02X): %s", sphere, ++wingCalls,
              mem_readb(((PhysPt)seg << 4) + (Bit16u)(off + 0x2A)), allowed ? "allowed" : "refused");
        if (!allowed) {
            // (the wing stays armed: it spawns when this machine owns the nav point)
            reg_eip = mem_readw(sp);
            SegSet16(cs, mem_readw(sp + 2));
            reg_sp += 4;
        } else {
            wing_extend((((PhysPt)seg << 4) + off), sphere);
        }
        return true;
    }
    if ((ip == kBoltEnds && codeSeg == (Bit16u)(g_privLoadSeg + kSeg090)) || (ip == kBolt2Ends && codeSeg == (Bit16u)(g_privLoadSeg + kSeg091))) {
        static const Bit8u code[] = { 0xB0, 0x00, 0x88, 0x45, 0x20 };
        for (size_t i = 0; i < sizeof(code); i++) if (mem_readb(SegPhys(cs) + reg_ip + i) != code[i]) return true;
        for (int i = 0; i < g_reflectPendingN; i++) {
            if (g_reflectPending[i] != reg_di) continue;
            const Bit16u ship = g_reflectPendingShip[i];
            g_reflectPending[i] = g_reflectPending[--g_reflectPendingN];
            g_reflectPendingShip[i] = g_reflectPendingShip[g_reflectPendingN];
            if (reflect_bolt(reg_di, ship)) reg_eip = reg_ip + sizeof(code);       // (kept: its alive byte left set)
            break;
        }
        return true;
    }
    if (ip == kHitPlace && codeSeg == (Bit16u)(g_privLoadSeg + kSeg053)) {
        const PhysPt bp = SegPhys(ss) + reg_bp;
        const Bit16u target = mem_readw(bp + 0xA), hitter = mem_readw(bp + 0xE);
        bool bump = false;
        const Bit16u source = hit_source(hitter, &bump);
        const int damage = (Bit16s)mem_readw(bp - 6);
        if (hitter && priv_r16(hitter) == kMissileVtable) priv_session_missile_hit(hitter, target);
        // what of the hit our game keeps (the session decides: the shooter's game decides a hit, a copy's shot is
        // harmless, a hit on another machine's ship goes to it and does nothing here)
        const int keep = priv_copy_bolt(hitter) ? 0 : priv_crew_hit(target, source) ? 0 : priv_session_hit(target, source, bump, (Bit16s)mem_readw(bp + 0xC), damage);
        if (keep != damage) {
            mem_writew(bp - 6, (Bit16u)keep);
        }
        // the Bolt Reflector: a bolt (not a missile, not our own) that struck our ship's shield goes back
        // (and in the others' games: a bolt that strikes their copy of a ship whose reflector sent one back, section 50)
        if (hitter && source != target && (priv_r16(hitter) == kBoltVtable || priv_r16(hitter) == kBolt2Vtable) &&
            (target == priv_r16(kPlayerShip) ? reflector_ready(target, (Bit16s)mem_readw(bp + 0xC)) : priv_session_reflect_take(target))) {
            if (!priv_r8((Bit16u)(hitter + kShipAlive))) reflect_bolt(hitter, target);     // (its own handler ended it already)
            else if (g_reflectPendingN < 16) {                                              // (... or will: kBoltEnds)
                g_reflectPendingShip[g_reflectPendingN] = target;
                g_reflectPending[g_reflectPendingN++] = hitter;
            }
        }
        if (wclog_level() >= 3) {
            wclog(3, "Privateer: hit on ds:%04X (%s) by ds:%04X (vtable %04X, %s ds:%04X %s): quadrant %d, %d, kept %d", target,
                  priv_ship_cast_name(target).c_str(), hitter, hitter ? priv_r16(hitter) : 0, bump ? "a bump of" : "shot by", source,
                  source ? priv_ship_cast_name(source).c_str() : "?", (Bit16s)mem_readw(bp + 0xC), damage, keep);
        }
        return true;
    }
    if (ip == kArchiveOpen && codeSeg == (Bit16u)(g_privLoadSeg + kSeg239)) {
        stall_open_seen();
        return true;
    }
    if (ip == kFireGuns && codeSeg == (Bit16u)(g_privLoadSeg + kSeg120)) {
        const PhysPt sp = SegPhys(ss) + reg_sp;
        const Bit16u off = mem_readw(sp + 4), seg = mem_readw(sp + 6);
        if (wclog_level() >= 3) {
            const Bit16u ship = mem_readw(((PhysPt)seg << 4) + (Bit16u)(off + 0xA));
            int at = -1;
            for (int k = 0; k < 0x90 && at < 0; k += 1) {
                if (priv_r16((Bit16u)(ship + k)) == off && priv_r16((Bit16u)(ship + k + 2)) == seg) at = k;
            }
            PhysPt rec = 0;
            Bit8u bits = 0;
            if (fire_record(ship, &rec)) mem_readb_checked(rec, &bits);
            wclog(3, "Privateer: guns fired: weapons %04X:%04X (the ship's +%02X), n %04X, ship ds:%04X (%s), its record's +1E %02X, seat %d, from %04X:%04X", seg,
                  off, at, mem_readw(sp + 8), ship, priv_ship_cast_name(ship).c_str(), bits, mem_readb(((PhysPt)seg << 4) + (Bit16u)(off + kWeaponsSeat)),
                  (Bit16u)(mem_readw(sp + 2) - g_privLoadSeg), mem_readw(sp));
        }
        {
            // the shot as its owner's game sends it: the groups it fired (an AI ship's record says), its target
            const Bit16u ship = mem_readw(((PhysPt)seg << 4) + (Bit16u)(off + 0xA));
            PhysPt rec = 0;
            Bit8u bits = 0;
            if (ship != priv_r16(kPlayerShip) && fire_record(ship, &rec)) mem_readb_checked(rec, &bits);
            // (an AI ship's target is its brain's, the field the game itself keeps: read only.  It was plan_target, a walk
            // of the far heap's blocks after the control record for every gun fired -- up to a million reads a shot, and
            // a target found only sometimes)
            // The routine is called every frame the fire bit is held, a gun ready or not: told every time, a copy fired a
            // volley at every message (the user, 2026-11-27: the others saw "2 mass drivers firing at rapid speed";
            // measured, a pilot whose guns were all off fired nothing while its copy fired 8 volleys a second).  So a
            // shot is told only when a gun of the ship fires now: switched on, of the station the ship is fired from,
            // its refire done (seg120:00F5: the time since its shot at +0x2F reaches its delay at +0x2B).
            PhysPt guns[16];
            const int ng = ship_guns(ship, guns, 16);
            const PhysPt w = ship_weapons(ship);
            const Bit8u seat = w ? mem_readb(w + 0x3F) : 0;
            bool ready = false;
            for (int i = 0; i < ng && !ready; i++) {
                ready = mem_readb(guns[i] + 0x35) && mem_readb(guns[i] + 0x22) == seat && (Bit32s)mem_readd(guns[i] + 0x2F) >= (Bit32s)mem_readd(guns[i] + 0x2B);
            }
            if (ready) priv_session_fired(ship, bits & kFireGroupBits, ship == priv_r16(kPlayerShip) ? priv_player_target() : ai_target_of(ship));
        }
        return true;
    }
    if (ip == kBaseZone && codeSeg == (Bit16u)(g_privLoadSeg + kSeg106)) {
        // a crew member's base: no landing while the pilot flies (its zone as if we were far)
        if (priv_crew_hold_landing()) {
            const Bit32s d = (Bit32s)mem_readd(SegPhys(ss) + (Bit16u)(reg_bp - 4));
            static double toldAt = -1e9;
            if (d < 0x138800 && PIC_FullIndex() - toldAt > 5000) {
                toldAt = PIC_FullIndex();
                wclog(1, "Privateer: crew: a base %d m from us: its landing held (the pilot flies)", d / 256);
            }
            reg_eip = kBaseZoneFar;
        }
        return true;
    }
    if (ip == kNpcThink && codeSeg == (Bit16u)(g_privLoadSeg + kSeg042) && !g_heldAi.empty()) {
        const PhysPt sp = SegPhys(ss) + reg_sp;
        const Bit16u self = mem_readw(sp + 4);
        if (std::find(g_heldAi.begin(), g_heldAi.end(), self) != g_heldAi.end()) {
            for (size_t i = 0; i < g_thinkFrames.size(); i++) {
                if (g_thinkFrames[i].first == self) {
                    if (--g_thinkFrames[i].second <= 0) g_thinkFrames.erase(g_thinkFrames.begin() + i);
                    return false;           // (let think this frame)
                }
            }
            // a puppet's AI: its think returns at once, as it would (AL 1), and the ship flies as its reports say
            reg_al = 1;
            reg_eip = mem_readw(sp);
            SegSet16(cs, mem_readw(sp + 2));
            reg_sp += 4;
            return true;
        }
        return false;
    }
    const std::vector<WatchPlace> &w = watch_places();
    for (size_t i = 0; i < w.size(); i++) {
        if (ip == w[i].off && codeSeg == (Bit16u)(g_privLoadSeg + w[i].para)) {
            log_watched(w[i]);
            return true;
        }
    }
    return false;
}

void priv_watch_list(void (*watch)(Bit16u ip)) {
    watch(kStickPoll);
    watch(kAfterKeyboard);
    watch(kControlsJoin);
    watch(kControlsEntry);
    watch(kNpcThink);
    watch(kBaseZone);
    watch(kWingSpawn);
    watch(kGameError);
    watch(kNearMalloc);
    watch(kDeathEject);
    watch(kDeadShip);
    // (the brain's two places in their own segment alone: other segments' code passes these offsets some 2,200 times
    // a second in a fight, measured)
    watch_at((Bit16u)(g_privLoadSeg + kSeg014), kBrainThreat);
    watch_at((Bit16u)(g_privLoadSeg + kSeg014), kBrainPlayer);
    watch(kDeathSound);
    watch(kHitPlace);
    watch(kBoltEnds); watch(kBolt2Ends);
    watch(kFireGuns);
    watch(kArchiveOpen);
    watch(kShipLoad);
    watch(kCommMenuUpdate);
    watch(kCommMenuDraw);
    watch(kKeptRelease);
    watch(kKeptForget);
    watch(kPointerSet);
    watch(kTableSeek);
    watch(kShipsRecordLoad); watch(kShipsRecordStored); watch(kShipsHoldSet);
    watch(kShipsHoldPlain); watch(kShipsHoldMore); watch(kShipsHoldRead); watch(kShipsHoldSize); watch(kShipsHoldPlainEnd); watch(kShipsHoldMoreEnd);
    watch(kShipsSaleEntry); watch(kShipsSaleSame); watch(kShipsSalePrice); watch(kShipsSaleAccept); watch(kShipsSaleEnd);
    watch(kShipsBayPlace); watch(kShipsBayCount); watch(kShipsBayDone); watch(kShipsBayBuy);
    const std::vector<WatchPlace> &w = watch_places();
    for (size_t i = 0; i < w.size(); i++) {
        watch(w[i].off);
    }
    priv_hires_watch(watch);        // (last, these two: they note which of their places nothing else watches)
    priv_native_watch(watch);
}

static std::string ds_name(Bit16u at, int max);
static bool far_of(Bit16u at, PhysPt *out);
static bool far_at(PhysPt at, PhysPt *out);

bool priv_script_item(const std::string &item, double t) {
    if (priv_crew_script_item(item, t)) return true;
    if (item.compare(0, 8, "!privds=") == 0 && g_found) {
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(8) + ".ds";
        FILE *f = fopen(path.c_str(), "wb");
        if (f) {
            for (Bit32u off = 0; off < 0x10000; off++) {
                fputc(priv_r8((Bit16u)off), f);
            }
            fclose(f);
        }
        wclog(1, "key script %.1fs: Privateer's data segment (%04X) to %s%s", t, g_ds, path.c_str(), f ? "" : " failed");
        return true;
    }
    if (item.compare(0, 14, "!privwatchctl=") == 0 && g_found) {
        unsigned off = 0;
        double secs = 1;
        sscanf(item.c_str() + 14, "%x:%lf", &off, &secs);
        const Bit16u ctl = priv_ship_controller(priv_last_spawned());
        g_watch = ctl ? (Bit16u)(ctl + off) : 0;
        g_watchLast = g_watch ? priv_r16(g_watch) : 0;
        g_traceName = "watch";
        g_traceEndMs = PIC_FullIndex() + 1000.0 * secs;
        g_tracing = g_watch != 0;
        g_trace.clear();
        wc_net_countdown = 0;
        wclog(1, "key script %.1fs: watching ds:%04X (%04X) for %.1f s", t, g_watch, g_watchLast, secs);
        return true;
    }
    if (item.compare(0, 11, "!privtrace=") == 0 && g_found) {
        // !privtrace=<name>:<seconds>
        std::string spec = item.substr(11);
        g_traceToFlightEnd = !spec.empty() && spec[0] == '^';
        if (g_traceToFlightEnd) spec = spec.substr(1);
        size_t colon = spec.find(':');
        g_traceName = spec.substr(0, colon);
        g_traceEndMs = PIC_FullIndex() + 1000.0 * (colon == std::string::npos ? 1.0 : atof(spec.c_str() + colon + 1));
        g_tracing = true;
        g_trace.clear();
        wc_net_countdown = 0;
        wclog(1, "key script %.1fs: Privateer's code traced to %s.trace", t, g_traceName.c_str());
        return true;
    }
    if (item.compare(0, 11, "!privspawn=") == 0 && g_found) {
        // !privspawn=<type>:<appearance>:<cast>:<dx>:<dy>:<dz>: a ship of that type placed that far from ours (world
        // units), our attitude, by the game's own seg099:0074 (TARSTYPE:CLUNKER:MER_DP: a merchant's Tarsus)
        char type[16] = "", app[16] = "", cast[16] = "";
        int dx = 0, dy = 0, dz = 0;
        sscanf(item.c_str() + 11, "%15[^:]:%15[^:]:%15[^:]:%d:%d:%d", type, app, cast, &dx, &dy, &dz);
        const Bit16u ship = priv_r16(kPlayerShip);
        if (!ship) {
            wclog(1, "key script %.1fs: !privspawn: not in flight", t);
            return true;
        }
        Bit32s pos[3], m[9];
        priv_player_pos(pos);
        pos[0] += dx;
        pos[1] += dy;
        pos[2] += dz;
        priv_player_matrix(m);
        static int spawns;
        const bool ok = priv_spawn_ship(type, app, cast, pos, m, NULL, ++spawns);
        wclog(1, "key script %.1fs: spawn %d %s: %s (%s, cast %s) at %d, %d, %d from us", t, spawns, ok ? "queued" : "refused", type, app, cast, dx, dy, dz);
        return true;
    }
    if (item.compare(0, 8, "!privdel") == 0 && g_found) {
        // !privdel=mode: the last ship a spawn of ours made is deleted (0: the destructor alone; 1: out of the scene,
        // then the destructor; 2: out of the scene, its owner word cleared, the destructor)
        const Bit16u ship = priv_last_spawned();
        const int mode = item.size() > 9 ? atoi(item.c_str() + 9) : 1;
        wclog(1, "key script %.1fs: ds:%04X deleted, mode %d (near heap free %d)", t, ship, mode, priv_near_free());
        if (priv_ship_is_alive(ship)) priv_ship_delete(ship, mode);     // (every mode has crashed the game so far: section 12)
        return true;
    }
    if (item.compare(0, 10, "!privscene") == 0 && g_found) {
        // !privscene: every object of the scene list (ds:66CE): a ship with its names, place and life; anything else
        // with its first 48 bytes
        Bit16u node = priv_r16((Bit16u)(kSceneList + 2));
        int n = 0;
        for (int guard = 0; node && guard < 256; guard++, n++) {
            const Bit16u obj = priv_r16((Bit16u)(node + 2));
            if (obj && priv_r16(obj) == kShipVtable) {
                Bit32s p[3];
                priv_ship_pos(obj, p);
                wclog(1, "key script %.1fs: scene ds:%04X ship %s (%s, %s) at %d, %d, %d m, alive %d%s", t, obj, priv_ship_type_name(obj).c_str(),
                      priv_ship_appearance_name(obj).c_str(), priv_ship_cast_name(obj).c_str(), p[0] / 256, p[1] / 256, p[2] / 256,
                      priv_ship_is_alive(obj), obj == priv_player_ship() ? " (ours)" : priv_session_is_puppet(obj, obj) ? " (a puppet)" : "");
            } else if (priv_pod_is(obj)) {
                std::vector<std::vector<Bit8u> > records;
                int units = 0;
                Bit32s p[3];
                priv_ship_pos(obj, p);
                std::string hex;
                if (priv_pod_cargo(obj, records, units)) {
                    for (size_t r = 0; r < records.size(); r++) {
                        std::string name;
                        for (int i = 0; i < 12 && records[r][i]; i++) name += (char)records[r][i];
                        hex += "\"" + name + "\" ";
                        for (size_t i = kCargoRecordAt; i < records[r].size(); i++) {
                            char b[4];
                            snprintf(b, sizeof b, "%02X", records[r][i]);
                            hex += b;
                            if (i % 2 == 1) hex += ' ';
                        }
                        hex += "| ";
                    }
                }
                wclog(1, "key script %.1fs: scene ds:%04X pod %s (%s) at %d, %d, %d m, %d units, record %s", t, obj, priv_ship_type_name(obj).c_str(),
                      priv_ship_appearance_name(obj).c_str(), p[0] / 256, p[1] / 256, p[2] / 256, units, hex.empty() ? "(none)" : hex.c_str());
                // the record's first far pointer: what it points at (0x40 bytes)
                PhysPt node, rec, target;
                std::string hex2;
                if (far_of((Bit16u)(obj + kPodList + 2), &node) && far_at(node + 4, &rec) && far_at(rec, &target)) {
                    for (int i = 0; i < 0x40; i++) {
                        Bit8u b = 0;
                        char bb[4];
                        if (mem_readb_checked(target + i, &b)) break;
                        snprintf(bb, sizeof bb, "%02X", b);
                        hex2 += bb;
                        if (i % 2 == 1) hex2 += ' ';
                    }
                    wclog(1, "key script %.1fs:   its record's +0 -> %05X: %s", t, (unsigned)target, hex2.c_str());
                }
            } else if (obj) {
                std::string hex, rec;
                for (int i = 0; i < 0x70; i++) {
                    char b[4];
                    snprintf(b, sizeof b, "%02X", priv_r8((Bit16u)(obj + i)));
                    hex += b;
                    if (i % 2 == 1) hex += ' ';
                }
                const Bit16u type = priv_r16((Bit16u)(obj + kShipType));
                for (int i = 0; type && i < 64; i++) {
                    char b[4];
                    snprintf(b, sizeof b, "%02X", priv_r8((Bit16u)(type + i)));
                    rec += b;
                    if (i % 2 == 1) rec += ' ';
                }
                Bit32s p[3];
                priv_ship_pos(obj, p);
                wclog(1, "key script %.1fs: scene ds:%04X vtable %04X: %s", t, obj, priv_r16(obj), hex.c_str());
                wclog(1, "key script %.1fs:   as a ship: type %s, appearance %s, name at +0xE \"%s\", at %d, %d, %d m; its +6 record ds:%04X: %s", t,
                      priv_ship_type_name(obj).c_str(), priv_ship_appearance_name(obj).c_str(), ds_name(priv_r16((Bit16u)(obj + 0xE)), 16).c_str(),
                      p[0] / 256, p[1] / 256, p[2] / 256, type, rec.c_str());
            }
            node = priv_r16(node);
        }
        wclog(1, "key script %.1fs: %d objects in the scene", t, n);
        return true;
    }
    if (item.compare(0, 10, "!privtail=") == 0 && g_found) {
        double secs = 30;
        sscanf(item.c_str() + 10, "%lf:%lf", &g_tail.metres, &secs);
        g_tail.until = PIC_FullIndex() + secs * 1000;
        wclog(1, "key script %.1fs: the last spawned ship kept %.0f m behind ours for %.0f s", t, g_tail.metres, secs);
        return true;
    }
    if (item.compare(0, 9, "!privhold") == 0 && g_found) {
        // !privhold: the last ship a spawn of ours made has its AI held, as a puppet's is
        const Bit16u ship = priv_last_spawned();
        wclog(1, "key script %.1fs: ds:%04X's AI (controller ds:%04X) held", t, ship, priv_ship_controller(ship));
        if (priv_ship_is_alive(ship)) priv_hold_ai(priv_ship_controller(ship), true);
        return true;
    }
    if (item == "!privtargetpod" && g_found) {
        // !privtargetpod: the nearest cargo pod targeted (a rig's stand-in for T pressed until the target is the pod)
        Bit16u pods[16];
        const int n = priv_scene_pods(pods, 16);
        Bit32s pos[3];
        priv_player_pos(pos);
        Bit16u best = 0;
        double bestD = 1e18;
        for (int i = 0; i < n; i++) {
            Bit32s p[3];
            priv_ship_pos(pods[i], p);
            const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1]) + (double)(p[2] - pos[2]) * (p[2] - pos[2]));
            if (d < bestD && d < 60000.0 * 256) { bestD = d; best = pods[i]; }
        }
        // (the target written, and T pressed at the frames after until it is a pod: a turret's view keeps its own choice)
        if (best) priv_player_set_target(best);
        g_targetPodTaps = best ? 16 : 0;
        wclog(1, "key script %.1fs: !privtargetpod: %s", t, best ? ("pod ds:" + std::to_string(best) + " at " + std::to_string((int)(bestD / 256)) + " m targeted").c_str() : "no pod near");
        return true;
    }
    if (item.compare(0, 9, "!privaim=") == 0 && g_found) {
        // !privaim=<metres>:<variant>: our ship put that far from the nearest cargo pod, turned to face it (a test aid:
        // the variant says which of the matrix's rows or columns is "forward", 0..5, until the convention is known)
        int metres = 150, variant = 0;
        sscanf(item.c_str() + 9, "%d:%d", &metres, &variant);
        Bit16u pods[16];
        const int n = priv_scene_pods(pods, 16);
        Bit32s pos[3];
        priv_player_pos(pos);
        Bit16u best = 0;
        double bestD = 1e18;
        for (int i = 0; i < n; i++) {
            Bit32s p[3];
            priv_ship_pos(pods[i], p);
            const double d = sqrt((double)(p[0] - pos[0]) * (p[0] - pos[0]) + (double)(p[1] - pos[1]) * (p[1] - pos[1]) + (double)(p[2] - pos[2]) * (p[2] - pos[2]));
            if (d < bestD) { bestD = d; best = pods[i]; }
        }
        if (!best) {
            wclog(1, "key script %.1fs: !privaim: no pod in the scene", t);
            return true;
        }
        const size_t ifAt = item.find(":if");      // (!privaim=...:if<m>: only when the pod is farther than that)
        if (ifAt != std::string::npos && bestD / 256 < atof(item.c_str() + ifAt + 3)) return true;
        Bit32s p[3];
        priv_ship_pos(best, p);
        double f[3] = { (double)(p[0] - pos[0]), (double)(p[1] - pos[1]), (double)(p[2] - pos[2]) };
        const double len = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        if (len < 1) return true;
        for (int i = 0; i < 3; i++) f[i] /= len;
        // an "up" not along f, the right-hand side from it
        double u[3] = { 0, 0, 1 };
        if (fabs(f[2]) > 0.9) { u[0] = 0; u[1] = 1; u[2] = 0; }
        double r[3] = { u[1] * f[2] - u[2] * f[1], u[2] * f[0] - u[0] * f[2], u[0] * f[1] - u[1] * f[0] };
        const double rl = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        for (int i = 0; i < 3; i++) r[i] /= rl;
        u[0] = f[1] * r[2] - f[2] * r[1]; u[1] = f[2] * r[0] - f[0] * r[2]; u[2] = f[0] * r[1] - f[1] * r[0];
        // (!privaim=<m>:<variant>:b -- the ship placed as before, the pod behind it: turned about, for a tail turret)
        Bit32s at[3];
        for (int i = 0; i < 3; i++) at[i] = (Bit32s)(p[i] - f[i] * metres * 256.0);
        if (item.find(":b") != std::string::npos) {
            for (int i = 0; i < 3; i++) { f[i] = -f[i]; r[i] = -r[i]; }
        }
        // the three axes in the order the variant says, as rows (variants 0-2) or columns (3-5)
        const double *axes[3];
        switch (variant % 3) {
            case 0: axes[0] = r; axes[1] = u; axes[2] = f; break;
            case 1: axes[0] = r; axes[1] = f; axes[2] = u; break;
            default: axes[0] = f; axes[1] = r; axes[2] = u; break;
        }
        Bit32s m[9];
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) {
                const double v = axes[i][j];
                if (variant < 3) m[3 * i + j] = (Bit32s)(v * 256); else m[3 * j + i] = (Bit32s)(v * 256);
            }
        }
        priv_ship_set(priv_player_ship(), at, m);
        const bool target = item.find(":t") != std::string::npos;      // (!privaim=<m>:<variant>:t: the pod targeted too)
        if (target) priv_player_set_target(best);
        wclog(1, "key script %.1fs: !privaim: at %d m from pod ds:%04X (was %d m), variant %d%s", t, metres, best, (int)(bestD / 256), variant,
              target ? ", targeted" : "");
        return true;
    }
    if (item == "!privstalltest" && g_found) {
        // !privstalltest: the stall watcher's report made once, in a flight whose frames go on (a rig's: what it says)
        g_stallTestUntil = PIC_FullIndex() + 4000;
        return true;
    }
    if (item.compare(0, 12, "!privspheres") == 0 && g_found) {
        // !privspheres: every record of the system's sphere list (ds:66C2; far), 32 bytes each: the nav spheres
        // (kind 0xFF at +16), jump points, bases
        const int n = priv_r16(kSphereList);
        const Bit16u arr = priv_r16((Bit16u)(kSphereList + 2));
        for (int i = 0; i < n && i < 32; i++) {
            const Bit16u off = priv_r16((Bit16u)(arr + 4 * i)), seg = priv_r16((Bit16u)(arr + 4 * i + 2));
            std::string hex;
            for (int j = 0; seg && j < 32; j++) {
                Bit8u b = 0;
                char bb[4];
                if (mem_readb_checked(((PhysPt)seg << 4) + off + j, &b)) break;
                snprintf(bb, sizeof bb, "%02X", b);
                hex += bb;
                if (j % 2 == 1) hex += ' ';
            }
            wclog(1, "key script %.1fs: sphere %d at %04X:%04X: %s", t, i, seg, off, hex.c_str());
        }
        return true;
    }
    if (item.compare(0, 11, "!privstick=") == 0 && g_found) {
        // !privstick=<x>:<y> (-1..1, right and climbing positive): a pad that is not built in, as the page says its stick
        // (wc_web_stick) every tick until !privstick=off
        g_scriptStickOn = item.compare(11, 3, "off") != 0;
        if (g_scriptStickOn && sscanf(item.c_str() + 11, "%lf:%lf", &g_scriptStickX, &g_scriptStickY) != 2) {
            g_scriptStickOn = false;
        }
        wclog(1, "key script %.1fs: the page's stick %s %.2f, %.2f (the game's mode: %s)", t, g_scriptStickOn ? "at" : "let go,",
              g_scriptStickX, g_scriptStickY, priv_control_mode());
        return true;
    }
    if (item.compare(0, 10, "!privmode=") == 0 && g_found) {
        // !privmode=<keyboard|mouse|joystick>: the options' control mode, its three flags written as its buttons do
        // (seg037:0004, 0018, 002C write them and nothing else)
        const std::string m = item.substr(10);
        priv_w8(0x13EF, m == "joystick");
        priv_w8(0x13F0, m == "mouse");
        priv_w8(0x13F1, m == "keyboard");
        wclog(1, "key script %.1fs: the options' control mode %s", t, priv_control_mode());
        return true;
    }
    if (item.compare(0, 10, "!privturn=") == 0 && g_found) {
        // !privturn=<pod|ship|pirate|hunt>:<degrees a second>:<seconds>[:steady]: our ship turned steadily toward the nearest pod
        // (or other ship, or hostile ship) for that long, a video aid (the matrix's second row is "forward"); hunt: the
        // nearest hostile led by its speed, the guns held and missiles fired when lined up (a rig's fighter pilot)
        char what[12] = "pod";
        int degs = 30, secs = 4;
        sscanf(item.c_str() + 10, "%11[a-z]:%d:%d", what, &degs, &secs);
        g_turn.pod = strcmp(what, "ship") != 0 && strcmp(what, "pirate") != 0 && strcmp(what, "hunt") != 0 && strcmp(what, "stalk") != 0;
        g_turn.hunt = strcmp(what, "hunt") == 0;
        g_turn.stalk = strcmp(what, "stalk") == 0 || strcmp(what, "stalkship") == 0;      // (stalkship: any ship, a pilot's too)
        g_turn.ram = strcmp(what, "ram") == 0;
        if (g_turn.ram || g_turn.stalk) g_turn.pod = false;
        g_turn.pirate = strcmp(what, "pirate") == 0 || g_turn.hunt || (g_turn.stalk && strcmp(what, "stalkship") != 0) || g_turn.ram;   // (hunt: the nearest hostile, led,
                                                                                       // fired at; stalk: behind it)
        g_turn.rate = degs * 3.14159265 / 180.0;
        g_turn.until = PIC_FullIndex() + 1000.0 * secs;
        g_turn.steady = item.find(":steady") != std::string::npos;    // (...:steady: the steady pilot, for pictures)
        g_steady.have = false;
        wclog(1, "key script %.1fs: turning toward the nearest %s at %d degrees a second for %d s%s", t, g_turn.pod ? "pod" : "ship", degs, secs,
              g_turn.steady ? ", the steady pilot" : "");
        return true;
    }
    if (item.compare(0, 10, "!privwing=") == 0 && g_found) {
        // !privwing=<seat>:<behind m>:<right m>:<up m>[:chase], or =off: a steady hunt flown on that pilot's wing (see g_wing)
        g_wing.seat = -1;
        g_wing.have = false;
        if (item.compare(10, 3, "off") != 0 && sscanf(item.c_str() + 10, "%d:%lf:%lf:%lf", &g_wing.seat, &g_wing.behind, &g_wing.right, &g_wing.up) != 4) g_wing.seat = -1;
        g_wing.chase = item.find(":chase") != std::string::npos;
        wclog(1, "key script %.1fs: %s", t, g_wing.seat < 0 ? "no wing flown" :
              ("a steady hunt flies seat " + std::to_string(g_wing.seat) + "'s wing, " + std::to_string((int)g_wing.behind) + " m behind, " +
               std::to_string((int)g_wing.right) + " m right, " + std::to_string((int)g_wing.up) + " m up" + (g_wing.chase ? ", its nose along its" : "")).c_str());
        return true;
    }
    if (item.compare(0, 12, "!privrelease") == 0 && g_found) {
        wclog(1, "key script %.1fs: one puppet to be given back (near heap free %d)", t, priv_near_free());
        priv_session_force_release();
        return true;
    }
    if (item.compare(0, 14, "!privpilotdump") == 0 && g_found) {
        g_pilotDump = true;         // (at the next frame: the plan is far data)
        return true;
    }
    if (item.compare(0, 10, "!privanger") == 0 && g_found) {
        priv_ship_anger(g_lastSpawned);
        return true;
    }
    if (item.compare(0, 9, "!privvga=") == 0) {
        // !privvga=<name>: video memory (the first 256 KB, planes interleaved) and the DAC's palette to <name>.vga (a test aid)
        const char *dir = getenv("WCNET_DUMP_DIR");
        const std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(9) + ".vga";
        FILE *f = fopen(path.c_str(), "wb");
        if (f) {
            fwrite(vga.mem.linear, 1, 0x40000, f);
            for (int i = 0; i < 256; i++) { fputc(vga.dac.rgb[i].red, f); fputc(vga.dac.rgb[i].green, f); fputc(vga.dac.rgb[i].blue, f); }
            fclose(f);
        }
        wclog(1, "key script %.1fs: video memory to %s (mode %d, start %u, address_add %u, width %u, height %u)", t, path.c_str(), (int)vga.mode,
              (unsigned)vga.config.real_start, (unsigned)vga.draw.address_add, (unsigned)vga.draw.width, (unsigned)vga.draw.height);
        return true;
    }
    if (item.compare(0, 12, "!privunscene") == 0 && g_found) {
        // !privunscene: the last ship a spawn of ours made taken out of the scene's list without a death, as the game
        // leaves ships behind (seg081:00AD(ds:66CE, ship), the dead-ship handler's removal; the object is not freed): a
        // test of a ship gone from its owner's game, not dead (section 18)
        const Bit16u ship = priv_last_spawned();
        PrivCall c;
        c.para = 0x332F;            // seg081
        c.off = 0x00AD;
        c.args.push_back(kSceneList);
        c.args.push_back(ship);
        c.guardObj = ship;
        c.guardVtable = kShipVtable;
        const bool queued = priv_ship_is_alive(ship) && queue_call(c);
        wclog(1, "key script %.1fs: ds:%04X out of the scene%s", t, ship, queued ? "" : ": not queued");
        return true;
    }
    if (item.compare(0, 10, "!privfire=") == 0 && g_found) {
        // !privfire=<1|0>: the last ship a spawn of ours made fires its guns once, as a copy's shot does (1), or has its
        // fire bit let go (0)
        const Bit16u ship = priv_last_spawned();
        const bool queued = item[10] == '1' && priv_ship_fire_guns(ship, 0x18);
        if (item[10] != '1') priv_ship_fire(ship, false);
        wclog(1, "key script %.1fs: ds:%04X %s", t, ship, item[10] == '1' ? (queued ? "fires" : "cannot fire") : "fire bit let go");
        return true;
    }
    if (item.compare(0, 14, "!privshipdump") == 0 && g_found) {
        g_shipDump = true;      // (at the next frame: far data)
        return true;
    }
    if (item.compare(0, 9, "!privguns") == 0 && g_found) {
        g_gunsDump = true;      // (at the next frame: the weapons are far data)
        g_gunsAll = item == "!privguns=all";
        return true;
    }
    if (item.compare(0, 12, "!privprovoke") == 0 && g_found) {
        priv_session_test_provoke();
        return true;
    }
    if (item.compare(0, 11, "!privbrains") == 0 && g_found) {
        g_brainDump = true;
        return true;
    }
    if (item.compare(0, 9, "!privplan") == 0 && g_found) {
        g_planDump = true;
        return true;
    }
    if (item.compare(0, 8, "!privdmg") == 0 && g_found) {
        g_dmgDump = true;       // (at the next frame: the damage models are far data)
        return true;
    }
    if (item.compare(0, 15, "!privtargetscan") == 0 && g_found) {
        g_targetScan = item.compare(15, 5, "=prev") == 0 ? 1 : 0;
        return true;
    }
    if (item.compare(0, 12, "!privfollow=") == 0 && g_found) {
        char cast[16] = "";
        double metres = 400, secs = 60;
        int sphere = -1;
        sscanf(item.c_str() + 12, "%15[^:]:%lf:%lf:%d", cast, &metres, &secs, &sphere);
        g_follow.sphere = sphere;
        g_follow.cast = cast;
        g_follow.metres = metres;
        g_follow.until = PIC_FullIndex() + secs * 1000;
        wclog(1, "key script %.1fs: following the ship of cast %s at %.0f m for %.0f s", t, cast, metres, secs);
        return true;
    }
    if (item.compare(0, 13, "!privgopilot=") == 0 && g_found) {
        // !privgopilot=<seat>:<metres>: our ship put that far (along x) from another pilot's latest reported place
        int seat = 0, off = 2000;
        sscanf(item.c_str() + 13, "%d:%d", &seat, &off);
        const Bit16u ship = priv_r16(kPlayerShip);
        Bit32s p[3];
        if (!ship || !priv_session_pilot_pos(seat, p)) {
            wclog(1, "key script %.1fs: !privgopilot: no fresh report of pilot %d", t, seat + 1);
            return true;
        }
        p[0] += off * 256;
        for (int k = 0; k < 3; k++) mem_writed(ds_at((Bit16u)(ship + kShipPos + 4 * k)), (Bit32u)p[k]);
        wclog(1, "key script %.1fs: put %d m from pilot %d's ship", t, off, seat + 1);
        return true;
    }
    if (item.compare(0, 11, "!privgonav=") == 0 && g_found) {
        // !privgonav=<sphere>[:<metres>]: our ship put in that nav sphere (its centre, offset along x); m<seat> for the
        // sphere: the first of that pilot's mission nav points as we know them (seat 0 = the host), m alone ours
        int id = 0, off = 0;
        if (item[11] == 'm') {
            int seat = -1;
            const char *rest = item.c_str() + 12;
            if (isdigit((unsigned char)*rest)) seat = (int)strtol(rest, (char **)&rest, 10);
            if (*rest == ':') off = atoi(rest + 1);
            const unsigned navs = priv_session_pilot_missions(seat);
            id = -1;
            for (int b = 0; b < 32 && id < 0; b++) if (navs & (1u << b)) id = b;
            wclog(1, "key script %.1fs: pilot %d's mission nav points %08X: sphere %d", t, seat + 1, navs, id);
        } else {
            sscanf(item.c_str() + 11, "%d:%d", &id, &off);
        }
        PrivSphere sp[16];
        const int n = priv_spheres(sp, 16);
        for (int i = 0; i < n; i++) {
            if (sp[i].id != id) continue;
            const Bit16u ship = priv_r16(kPlayerShip);
            const Bit32s v[3] = { sp[i].x + off * 256, sp[i].y, sp[i].z };
            for (int k = 0; ship && k < 3; k++) mem_writed(ds_at((Bit16u)(ship + kShipPos + 4 * k)), (Bit32u)v[k]);
            wclog(1, "key script %.1fs: put in nav sphere %d (%d m off)", t, id, off);
            return true;
        }
        wclog(1, "key script %.1fs: !privgonav: no sphere %d", t, id);
        return true;
    }
    if (item.compare(0, 13, "!privcredits=") == 0 && g_found) {
        // !privcredits=<n>: the player's credits set (a test rig's aid only: the 32-bit global ds:655A the commodity
        // exchange adds to and takes from, ovr286:103C)
        const Bit32u v = (Bit32u)strtoul(item.c_str() + 13, NULL, 0);
        wclog(1, "key script %.1fs: credits %u -> %u", t, priv_r32(kCredits), v);
        mem_writed(ds_at(kCredits), v);
        return true;
    }
    if (item.compare(0, 10, "!privfind=") == 0 && g_found) {
        // !privfind=<value>: every place in the data segment holding that value as a 32-bit word (a test aid), and the
        // player record's offset (ds:66B2) for reference
        const Bit32u v = (Bit32u)strtoul(item.c_str() + 10, NULL, 0);
        std::string at;
        int n = 0;
        for (Bit32u a = 0; a + 3 < 0x10000 && n < 40; a++) {
            if (priv_r32((Bit16u)a) == v) {
                char b[8];
                snprintf(b, sizeof b, "%04X ", a);
                at += b;
                n++;
            }
        }
        wclog(1, "key script %.1fs: %u found at %s(the player record at %04X)", t, v, at.c_str(), priv_r16(kPlayerRecord));
        return true;
    }
    if (item.compare(0, 14, "!privwingtest=") == 0 && g_found) {
        // !privwingtest=<n>: as if the game spawned a wing of n pirates here (a test aid for the co-op extras: the
        // scene noted, n pirates spawned 2.5 km ahead, the extras' reckoning a second later)
        const int n = atoi(item.c_str() + 14);
        Bit32s pos[3], m[9];
        priv_player_pos(pos);
        priv_player_matrix(m);
        for (int i = 0; i < n && i < 8; i++) {
            Bit32s at[3] = { pos[0] + (i - n / 2) * 60000, pos[1] + 640000, pos[2] + (i % 2) * 40000 };
            priv_spawn_ship("TALNWIMP", "TALPIR", "PIR_DA", at, m, NULL, 100 + i);
        }
        wclog(1, "key script %.1fs: a wing of %d pirates as if the game's", t, n);
        return true;
    }
    if (item.compare(0, 10, "!privpeace") == 0 && g_found) {
        // !privpeace: every ship of the scene but ours and the puppets dies (a test aid: the launch point's encounter out
        // of the way of the autopilot)
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        int killed = 0;
        for (int i = 0; i < n; i++) {
            if (ships[i] == priv_player_ship() || priv_session_is_puppet(ships[i], 0)) continue;
            priv_ship_kill(ships[i]);
            killed++;
        }
        wclog(1, "key script %.1fs: !privpeace: %d ships of the scene killed", t, killed);
        return true;
    }
    if (item == "!privcredits" && g_found) {
        wclog(1, "key script %.1fs: our credits %u", t, (unsigned)mem_readd(ds_at(kCredits)));
        return true;
    }
    if (item.compare(0, 13, "!privmisstest") == 0 && g_found) {
        g_missTestAsk = true;
        g_missTestUntil = PIC_FullIndex() + 1000.0 * (item.size() > 14 ? atoi(item.c_str() + 14) : 15);
        return true;
    }
    if (item.compare(0, 12, "!privshields") == 0 && g_found) {
        g_shieldsFill = true;           // (at the frame: the damage model is far data)
        return true;
    }
    if (item.compare(0, 10, "!privarmor") == 0 && g_found) {
        g_armorDump = true;             // (at the frame: the damage model is far data)
        return true;
    }
    if (item.compare(0, 9, "!privhit=") == 0 && g_found) {
        // !privhit=<quadrant>:<damage>: a hit on our own ship as another machine's hit is applied (a test aid)
        int loc = 0, dmg = 0;
        sscanf(item.c_str() + 9, "%d:%d", &loc, &dmg);
        wclog(1, "key script %.1fs: a hit on our ship, quadrant %d, %d", t, loc, dmg);
        priv_hit_apply(priv_player_ship(), loc, dmg);
        return true;
    }
    if (item == "!privkillhostile" && g_found) {
        // !privkillhostile: every hostile ship of our own game (pirates, Kilrathi, Retros, hunters; not the puppets of
        // others' games) dies the game's own death -- a won fight's stand-in, for a test of what comes after it
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        int k = 0;
        for (int i = 0; i < n; i++) {
            if (ships[i] == priv_player_ship() || !priv_ship_is_alive(ships[i]) || priv_session_is_puppet(ships[i], ships[i])) continue;
            if (!hostile_cast_name(priv_ship_cast_name(ships[i]))) continue;
            priv_ship_kill(ships[i]);
            k++;
        }
        wclog(1, "key script %.1fs: !privkillhostile: %d hostile ships of ours killed", t, k);
        return true;
    }
    if (item.compare(0, 9, "!privkill") == 0 && g_found) {
        // !privkill: the last ship a spawn of ours made dies (the game's own death: explosion, pods, the reaping)
        const Bit16u ship = priv_last_spawned();
        wclog(1, "key script %.1fs: ds:%04X killed", t, ship);
        if (priv_ship_is_alive(ship)) priv_ship_kill(ship);
        return true;
    }
    if (item.compare(0, 10, "!privface=") == 0 && g_found) {
        // !privface=<n>: the first ship of the scene that is not ours gets face n in its cast copy (+0xE)
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        for (int i = 0; i < n; i++) {
            if (ships[i] == priv_player_ship()) continue;
            const Bit16u ctl = priv_ship_controller(ships[i]);
            const Bit16u off = ctl ? priv_r16((Bit16u)(ctl + kCtlCast)) : 0, seg = ctl ? priv_r16((Bit16u)(ctl + kCtlCast + 2)) : 0;
            if (seg) {
                const PhysPt cast = ((PhysPt)seg << 4) + off;
                wclog(1, "key script %.1fs: ds:%04X's cast byte +0xE %d -> %d", t, ships[i], mem_readb(cast + 0x0E), atoi(item.c_str() + 10));
                mem_writeb(cast + 0x0E, (Bit8u)atoi(item.c_str() + 10));
            }
            break;
        }
        return true;
    }
    if (item.compare(0, 9, "!privsay=") == 0 && g_found) {
        // !privsay=<name>:<text with _ for spaces>: the last ship a spawn of ours made (else the first of the scene that
        // is not ours) says it
        std::string spec = item.substr(9);
        const size_t c1 = spec.find(':');
        std::string name = spec.substr(0, c1), text = c1 == std::string::npos ? "" : spec.substr(c1 + 1);
        for (size_t i = 0; i < text.size(); i++) if (text[i] == '_') text[i] = ' ';
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        bool said = false;
        for (int i = -1; i < n && !said; i++) {
            const Bit16u ship = i < 0 ? priv_last_spawned() : ships[i];
            if (!ship || ship == priv_player_ship() || !priv_ship_is_alive(ship)) continue;
            said = priv_ship_say(ship, name.c_str(), text.c_str(), getenv("PRIVSAYFACE") ? atoi(getenv("PRIVSAYFACE")) : -1);
            if (said) priv_let_think(priv_ship_controller(ship), getenv("PRIVTHINK") ? atoi(getenv("PRIVTHINK")) : 60);
            wclog(1, "key script %.1fs: ds:%04X (%s, face %d) says \"%s\" as %s: %s", t, ship, priv_ship_cast_name(ship).c_str(),
                  priv_ship_face(ship), text.c_str(), name.c_str(), said ? "told" : "no cast");
        }
        return true;
    }
    if (item.compare(0, 9, "!privpos=") == 0 && g_found) {
        // !privpos=<x>:<y>:<z>: the player's ship put there (the world's units; a nav sphere's place from SECTORS.IFF)
        const Bit16u ship = priv_r16(kPlayerShip);
        Bit32s v[3] = { 0, 0, 0 };
        sscanf(item.c_str() + 9, "%d:%d:%d", &v[0], &v[1], &v[2]);
        for (int i = 0; ship && i < 3; i++) {
            mem_writed(ds_at((Bit16u)(ship + kShipPos + 4 * i)), (Bit32u)v[i]);
        }
        wclog(1, "key script %.1fs: the player's ship (ds:%04X) put at %d, %d, %d", t, ship, v[0], v[1], v[2]);
        return true;
    }
    return false;
}

bool priv_spawn_ship(const char *type, const char *appearance, const char *cast, const Bit32s pos[3], const Bit32s m[9],
                     void (*done)(int tag, Bit16u obj), int tag) {
    if (!priv_in_flight() || strlen(type) > 8 || strlen(appearance) > 8 || strlen(cast) > 8) {
        return false;
    }
    cast_block_ask();
    PrivCall c;
    c.para = kSeg099;
    c.off = kPlace;
    c.done = done ? (void (*)(int, Bit16u, Bit16u))NULL : spawn_done;
    c.doneObj = done;
    c.tag = tag;
    // the data on the stack: the place (3 int32), the attitude (9 int32), the type's name, the appearance's
    for (int i = 0; i < 3; i++) {
        for (int b = 0; b < 4; b++) c.data.push_back((Bit8u)(pos[i] >> (8 * b)));
    }
    for (int i = 0; i < 9; i++) {
        for (int b = 0; b < 4; b++) c.data.push_back((Bit8u)(m[i] >> (8 * b)));
    }
    const size_t typeAt = c.data.size();
    for (size_t i = 0; i <= strlen(type); i++) c.data.push_back((Bit8u)type[i]);
    const size_t appAt = c.data.size();
    for (size_t i = 0; i <= strlen(appearance); i++) c.data.push_back((Bit8u)appearance[i]);
    if (c.data.size() & 1) c.data.push_back(0);
    const Bit16u rec = priv_r16(kPlayerRecord);
    c.args.push_back(rec ? (Bit16u)(rec + 0x2C) : 0);   // this (the game's own callers pass the player record's +0x2C)
    c.args.push_back(kStackArg + (Bit32u)typeAt);
    c.args.push_back(g_ds);                             // (SS is DGROUP where the call is made)
    c.castSlot = cast_slot(cast);
    if (c.castSlot < 0) {
        // (every slot names the cast of a ship still about: this one is not made now -- a list has a cap)
        static double saidAt = -1e9;
        if (PIC_FullIndex() - saidAt > 10000) {
            saidAt = PIC_FullIndex();
            wclog(1, "Privateer: no cast name slot free for %s (all %d name ships still about): not made", cast, (int)kCastSlots);
        }
        return false;
    }
    c.args.push_back(kCastArg);
    c.args.push_back(kStackArg + (Bit32u)appAt);
    c.args.push_back(g_ds);
    c.args.push_back(kStackArg + 0);                    // the place
    c.args.push_back(kStackArg + 12);                   // the attitude
    return queue_call(c);
}

bool priv_hold_ai(Bit16u controller, bool hold) {
    std::vector<Bit16u>::iterator it = std::find(g_heldAi.begin(), g_heldAi.end(), controller);
    if (hold && it == g_heldAi.end() && controller && g_heldAi.size() < kHeldCap) {
        g_heldAi.push_back(controller);
        return true;
    } else if (!hold && it != g_heldAi.end()) {
        g_heldAi.erase(it);
    }
    return !hold || it != g_heldAi.end();
}

void priv_hold_ai_none() {
    g_heldAi.clear();
    g_thinkFrames.clear();
}

void priv_let_think(Bit16u controller, int frames) {
    for (size_t i = 0; i < g_thinkFrames.size(); i++) {
        if (g_thinkFrames[i].first == controller) {
            g_thinkFrames[i].second = frames;
            return;
        }
    }
    if (controller && g_thinkFrames.size() < kHeldCap) g_thinkFrames.push_back(std::make_pair(controller, frames));
}

bool priv_thinking(Bit16u controller) {
    for (size_t i = 0; i < g_thinkFrames.size(); i++) {
        if (g_thinkFrames[i].first == controller) return true;
    }
    return false;
}

Bit16u priv_ship_controller(Bit16u obj) {
    return priv_r16((Bit16u)(obj + kShipController));
}

bool priv_ship_alive(Bit16u obj, Bit16u type) {
    return obj && priv_r16(obj) == kShipVtable && priv_r16((Bit16u)(obj + kShipType)) == type;
}

Bit16u priv_ship_type(Bit16u obj) {
    return priv_r16((Bit16u)(obj + kShipType));
}

void priv_ship_set(Bit16u obj, const Bit32s pos[3], const Bit32s m[9]) {
    for (int i = 0; i < 3; i++) {
        mem_writed(ds_at((Bit16u)(obj + kShipPos + 4 * i)), (Bit32u)pos[i]);
    }
    for (int i = 0; m && i < 9; i++) {
        mem_writed(ds_at((Bit16u)(obj + kShipMatrix + 4 * i)), (Bit32u)m[i]);
    }
}

void priv_player_matrix(Bit32s m[9]) {
    const Bit16u ship = priv_in_flight() ? priv_r16(kPlayerShip) : 0;
    for (int i = 0; i < 9; i++) {
        m[i] = ship ? (Bit32s)priv_r32((Bit16u)(ship + kShipMatrix + 4 * i)) : (i % 4 == 0 ? 256 : 0);
    }
}

std::string priv_player_appearance() {
    const Bit16u rec = priv_in_flight() ? priv_r16(kPlayerRecord) : 0;
    std::string out;
    for (int i = 0; rec && i < 8; i++) {
        const Bit8u c = priv_r8((Bit16u)(rec + kRecordAppearance + i));
        if (!c) break;
        if (c < 32 || c >= 127) return "";
        out += (char)c;
    }
    return out;
}

// (The records are in the game's far heap, in the EMS window at D000: read at the frame's top, where the game itself
// reads them, and kept for the flight; a read at another moment can see another page there.)
static PrivSphere g_spheres[16];
static int g_nSpheres;
static Bit16u g_spheresShip;

static int read_spheres(PrivSphere out[], int cap) {
    const int n = priv_r16(kSphereList);
    const Bit16u arr = priv_r16((Bit16u)(kSphereList + 2));
    int k = 0;
    for (int i = 0; i < n && i < 32 && k < cap; i++) {
        const Bit16u off = priv_r16((Bit16u)(arr + 4 * i)), seg = priv_r16((Bit16u)(arr + 4 * i + 2));
        if (!seg) continue;
        const PhysPt rec = ((PhysPt)seg << 4) + off;
        Bit8u b[19];
        bool ok = true;
        for (int j = 0; j < 19 && ok; j++) {
            ok = !mem_readb_checked(rec + j, &b[j]);
        }
        if (!ok || b[16] != 0xFF) {
            continue;       // (a jump point or a base in the sphere: not the sphere itself)
        }
        PrivSphere &s = out[k++];
        s.id = b[0];
        s.x = (Bit32s)(b[2] | (b[3] << 8) | (b[4] << 16) | ((Bit32u)b[5] << 24));
        s.y = (Bit32s)(b[6] | (b[7] << 8) | (b[8] << 16) | ((Bit32u)b[9] << 24));
        s.z = (Bit32s)(b[10] | (b[11] << 8) | (b[12] << 16) | ((Bit32u)b[13] << 24));
        s.radius = b[14] | (b[15] << 8);
    }
    return k;
}

// The player's accepted missions' nav points (the nav map's NAV/MIS page, ovr375:1782..: ovr371:054F gives the
// index-th of 4 near mission pointers at the player record's +0x5D; a mission's objectives are 5-byte entries -- a far
// pointer and a byte -- at its +0x2C, their count at +0x2E (seg078:0117); an objective's byte 0 its kind (0xD0-0xE2),
// byte 1 the same for a mission's objectives in Troy (0x58: its system's number, as far as is known), byte 2 9 for a
// nav point and byte 3 then its "Nav N").  Read at the frame (the objectives are far data), cached.  Measured: a
// scout mission "Nav 3 in Troy" D0/58/09/03, a base defence D6/58/09/04 and E2/01/00/00; the map rang Nav 3 and Nav 4.
enum { kRecordMissions = 0x5D, kMissionObjectives = 0x2C, kMissionSlots = 4 };
unsigned g_missionNavs;
std::string g_missionText;

static void missions_refresh() {
    const Bit16u rec = priv_r16(kPlayerRecord);
    unsigned navs = 0;
    std::string text;
    for (int m = 0; rec && m < kMissionSlots; m++) {
        const Bit16u mission = priv_r16((Bit16u)(rec + kRecordMissions + 2 * m));
        if (!mission) continue;
        const Bit16u arr = priv_r16((Bit16u)(mission + kMissionObjectives));
        const int count = (Bit16s)priv_r16((Bit16u)(mission + kMissionObjectives + 2));
        char b[32];
        snprintf(b, sizeof b, "%smission %d:", text.empty() ? "" : "; ", m);
        text += b;
        for (int i = 0; arr && i < count && i < 24; i++) {
            const Bit16u off = priv_r16((Bit16u)(arr + 5 * i)), seg = priv_r16((Bit16u)(arr + 5 * i + 2));
            if (!seg) continue;
            const PhysPt o = ((PhysPt)seg << 4) + off;
            Bit8u kind = 0, nav = 0xFF, k2 = 0, k3 = 0;
            if (mem_readb_checked(o, &kind) || mem_readb_checked(o + 1, &nav)) continue;
            mem_readb_checked(o + 2, &k2);
            mem_readb_checked(o + 3, &k3);
            const Bit8u state = priv_r8((Bit16u)(arr + 5 * i + 4));      // (the entry's own byte: the objective's state?)
            snprintf(b, sizeof b, " %02X/%02X/%02X/%02X:%02X", kind, nav, k2, k3, state);
            text += b;
            // a nav point's objective: byte 2 is 9 and byte 3 the map's "Nav N" (the nav map tests the same,
            // seg078:0153), the sphere N - 1 (Troy's Nav 1, the jump point, is sphere 0; Achilles, Nav 2, sphere 1)
            if (k2 == 9 && k3 >= 1 && k3 <= 32) navs |= 1u << (k3 - 1);
        }
    }
    if (navs != g_missionNavs || text != g_missionText) {
        wclog(2, "Privateer: our missions: %s (their nav points %08X)", text.empty() ? "none" : text.c_str(), navs);
    }
    g_missionNavs = navs;
    g_missionText = text;
}

unsigned priv_mission_navs() {
    // (PRIVMISSIONS=<sphere,...>: a test rig's missions, added to the real ones)
    unsigned extra = 0;
    if (const char *e = getenv("PRIVMISSIONS")) {
        for (const char *q = e; *q; ) {
            const int n = atoi(q);
            if (n >= 0 && n < 32) extra |= 1u << n;
            while (*q && *q != ',') q++;
            if (*q == ',') q++;
        }
    }
    return g_missionNavs | extra;
}

void priv_spheres_refresh() {
    missions_refresh();
    const Bit16u ship = priv_player_ship();
    if (ship && (ship != g_spheresShip || g_nSpheres == 0)) {
        g_nSpheres = read_spheres(g_spheres, 16);
        g_spheresShip = ship;
        if (g_nSpheres) {
            std::string radii;
            for (int i = 0; i < g_nSpheres; i++) {
                char b[24];
                snprintf(b, sizeof b, " %d:%dm", g_spheres[i].id, g_spheres[i].radius);
                radii += b;
            }
            wclog(2, "Privateer: %d nav spheres read (ids %d..%d; radii%s)", g_nSpheres, g_spheres[0].id, g_spheres[g_nSpheres - 1].id, radii.c_str());
        }
    } else if (!ship) {
        g_nSpheres = 0;
        g_spheresShip = 0;
    }
}

int priv_spheres(PrivSphere out[], int cap) {
    if (!priv_in_flight()) {
        return 0;
    }
    const int n = g_nSpheres < cap ? g_nSpheres : cap;
    for (int i = 0; i < n; i++) {
        out[i] = g_spheres[i];
    }
    return n;
}

int priv_nav_at(const Bit32s pos[3]) {
    PrivSphere sp[16];
    const int n = priv_spheres(sp, 16);
    int best = -1;
    double bestD = 0;
    for (int i = 0; i < n; i++) {
        const double dx = (double)pos[0] - sp[i].x, dy = (double)pos[1] - sp[i].y, dz = (double)pos[2] - sp[i].z;
        const double d = sqrt(dx * dx + dy * dy + dz * dz) / 256.0;
        if (d < sp[i].radius && (best < 0 || d < bestD)) {
            best = sp[i].id;
            bestD = d;
        }
    }
    return best;
}

Bit16u priv_last_spawned() { return g_lastSpawned; }

int priv_scene_ships(Bit16u out[], int cap) {
    if (!priv_in_flight()) {
        return 0;
    }
    int k = 0;
    Bit16u node = priv_r16((Bit16u)(kSceneList + 2));
    for (int guard = 0; node && guard < 256 && k < cap; guard++) {
        const Bit16u obj = priv_r16((Bit16u)(node + 2));
        if (obj && priv_r16(obj) == kShipVtable) {
            out[k++] = obj;
        }
        node = priv_r16(node);
    }
    return k;
}

static int scene_objects(Bit16u out[], int cap, Bit16u vtable) {
    if (!priv_in_flight()) {
        return 0;
    }
    int k = 0;
    Bit16u node = priv_r16((Bit16u)(kSceneList + 2));
    for (int guard = 0; node && guard < 1024 && k < cap; guard++) {
        const Bit16u obj = priv_r16((Bit16u)(node + 2));
        if (obj && priv_r16(obj) == vtable) {
            out[k++] = obj;
        }
        node = priv_r16(node);
    }
    return k;
}

int priv_scene_pods(Bit16u out[], int cap) { return scene_objects(out, cap, kPodVtable); }

// The ships that fired the bolts now in our scene (a laser bolt's shooter at its +0x25, the other bolt's at +0x4C:
// hit_source), one a bolt; missiles not counted.  A bolt is some 82 (0x2DE8) and 116 (0x2F22) bytes of the game's near
// heap (measured by their places), alive a second or two.
int priv_scene_bolt_shooters(Bit16u out[], int cap) {
    Bit16u a[64];
    int k = 0;
    const int n1 = scene_objects(a, 64, 0x2DE8);
    for (int i = 0; i < n1 && k < cap; i++) out[k++] = priv_r16((Bit16u)(a[i] + 0x25));
    const int n2 = scene_objects(a, 64, 0x2F22);
    for (int i = 0; i < n2 && k < cap; i++) out[k++] = priv_r16((Bit16u)(a[i] + 0x4C));
    return k;
}

// Our bolts (a shooter's): its id in each bolt, the laser's +0x25, the other kind's +0x4C.
int priv_scene_bolts_by(Bit16u shooter, Bit16u out[], int cap) {
    Bit16u a[64];
    int k = 0;
    const int n1 = scene_objects(a, 64, 0x2DE8);
    for (int i = 0; i < n1 && k < cap; i++) if (priv_r16((Bit16u)(a[i] + 0x25)) == shooter) out[k++] = a[i];
    const int n2 = scene_objects(a, 64, 0x2F22);
    for (int i = 0; i < n2 && k < cap; i++) if (priv_r16((Bit16u)(a[i] + 0x4C)) == shooter) out[k++] = a[i];
    return k;
}

// A bolt's place (+0x14, as a ship's) and velocity: its motion record (the near pointer just before its vtable: the
// vtable's +0xA0 -> seg029:01C1 writes it) +4, three int32 in world units a second (measured: a neutron bolt 181,760,
// 710 m/s, its place moving as much).
void priv_bolt_motion(Bit16u bolt, Bit32s pos[3], Bit32s vel[3]) {
    const Bit16u mo = priv_r16((Bit16u)(bolt - 2));
    for (int i = 0; i < 3; i++) {
        pos[i] = (Bit32s)priv_r32((Bit16u)(bolt + kShipPos + 4 * i));
        vel[i] = mo ? (Bit32s)priv_r32((Bit16u)(mo + 4 + 4 * i)) : 0;
    }
}

void priv_bolt_set(Bit16u bolt, const Bit32s pos[3], const Bit32s vel[3]) {
    const Bit16u mo = priv_r16((Bit16u)(bolt - 2));
    for (int i = 0; i < 3; i++) {
        mem_writed(ds_at((Bit16u)(bolt + kShipPos + 4 * i)), (Bit32u)pos[i]);
        if (mo) mem_writed(ds_at((Bit16u)(mo + 4 + 4 * i)), (Bit32u)vel[i]);
    }
}

// Bolts retired, the game's own way.  A bolt's update (the laser's seg090:02EC, the other's seg091:0C27; the vtable's
// +0x24) adds the frame's time to its age and keeps it while the age is within its type's life AND its alive byte (the
// allocation's +0x22: our pointer's +0x20, where a ship has its own) is set; the game clears that byte itself when the
// bolt hits something (seg090:01D2), and the scene then takes it out and destroys it -- its shooter let go of the kept
// pointers (seg090:035A -> seg083:0194), its memory freed.  So a bolt is retired by clearing the byte: nothing of ours
// frees or unlinks anything.  Up to n live bolts, by rank(shooter) -- every bolt of rank 0 before any of rank 1, those
// before rank 2 -- and at random within a rank; returns how many, by[r] how many of each rank.
int priv_bolts_retire(int n, int (*rank)(Bit16u shooter), int by[3]) {
    enum { kCap = 256 };
    Bit16u bolts[3][kCap];
    int count[3] = { 0, 0, 0 };
    const Bit16u vt[2] = { 0x2DE8, 0x2F22 };
    const Bit16u shooterAt[2] = { 0x25, 0x4C };
    for (int v = 0; v < 2; v++) {
        Bit16u got[kCap];
        const int g = scene_objects(got, kCap, vt[v]);
        for (int i = 0; i < g; i++) {
            if (!priv_r8((Bit16u)(got[i] + kShipAlive))) continue;         // (on its way out already)
            int r = rank ? rank(priv_r16((Bit16u)(got[i] + shooterAt[v]))) : 0;
            r = r < 0 ? 0 : r > 2 ? 2 : r;
            if (count[r] < kCap) bolts[r][count[r]++] = got[i];
        }
    }
    int done = 0;
    for (int r = 0; r < 3; r++) {
        if (by) by[r] = 0;
        while (done < n && count[r]) {
            const int k = rand() % count[r];
            priv_w8((Bit16u)(bolts[r][k] + kShipAlive), 0);
            bolts[r][k] = bolts[r][--count[r]];
            done++;
            if (by) by[r]++;
        }
    }
    return done;
}

bool priv_scene_has(Bit16u obj) {
    if (!obj || !priv_in_flight()) {
        return false;
    }
    Bit16u node = priv_r16((Bit16u)(kSceneList + 2));
    for (int guard = 0; node && guard < 256; guard++) {
        if (priv_r16((Bit16u)(node + 2)) == obj) return true;
        node = priv_r16(node);
    }
    return false;
}

bool priv_pod_is(Bit16u obj) { return obj && priv_r16(obj) == kPodVtable; }

bool priv_pod_cargo(Bit16u obj, std::vector<std::vector<Bit8u> > &records, int &units) {
    records.clear();
    units = 0;
    PhysPt node;
    if (!priv_pod_is(obj) || !far_of((Bit16u)(obj + kPodList + 2), &node)) {
        return false;
    }
    for (int n = 0; node && n < 8; n++) {
        PhysPt rec, block;
        if (!far_at(node + 4, &rec)) break;
        // the block from its name; a record not at +0x10 of what it points at: the record alone after 16 zero bytes
        const bool whole = far_at(rec, &block) && block + kCargoRecordAt == rec;
        std::vector<Bit8u> record;
        for (int i = 0; i < kCargoBlockBytes; i++) {
            Bit8u b = 0;
            if (whole) {
                if (mem_readb_checked(block + i, &b)) return false;
            } else if (i >= kCargoRecordAt) {
                if (mem_readb_checked(rec + i - kCargoRecordAt, &b)) return false;
            }
            record.push_back(b);
        }
        records.push_back(record);
        if (!far_at(node, &node)) break;        // the next node (none: the end)
    }
    units = (Bit16s)priv_r16((Bit16u)(obj + kPodUnits));
    return !records.empty();
}

void priv_pod_set(Bit16u obj, const Bit32s pos[3]) {
    for (int i = 0; i < 3; i++) {
        mem_writed(ds_at((Bit16u)(obj + kShipPos + 4 * i)), (Bit32u)pos[i]);
    }
}

// A pod of ours given its cargo: a record already there (a pod reused) is written over; else the game's far heap
// gives a record and a node (two calls, one after the other), and the list is made of them.
struct PodFill {
    Bit16u obj;
    std::vector<std::vector<Bit8u> > records;
    size_t next;                // the record being made
    int units;
    Bit16u recOff, recSeg;      // the record's far address once given
    int step;
};
std::vector<PodFill> g_podFills;

static void pod_fill_cancel(int tag) {
    if (tag >= 0 && tag < (int)g_podFills.size()) g_podFills[tag].obj = 0;
}

static void pod_fill_step(int tag, Bit16u ax, Bit16u dx) {
    if (tag < 0 || tag >= (int)g_podFills.size() || !g_podFills[tag].obj) {
        return;
    }
    PodFill &f = g_podFills[tag];
    if (!ax && !dx) {
        wclog(1, "Privateer: the game's far heap gave nothing for a pod's cargo (ds:%04X)", f.obj);
        f.obj = 0;
        return;
    }
    if (f.step == 1) {
        f.recOff = ax;
        f.recSeg = dx;
        f.step = 2;
        PrivCall c;
        c.para = 0;
        c.off = kFarMalloc;
        c.args.push_back(8);
        c.args.push_back(0);
        c.done = pod_fill_step;
        c.cancel = pod_fill_cancel;
        c.guardObj = f.obj;
        c.guardVtable = kPodVtable;
        c.tag = tag;
        if (!queue_call(c)) f.obj = 0;
        return;
    }
    if (!priv_pod_is(f.obj) || !priv_scene_has(f.obj)) {
        f.obj = 0;          // (the pod gone while its blocks were given: they stay the game's far heap's, unused)
        return;
    }
    // the node given: the block written (its own address in it: the record's +0 and the word before the record),
    // the node appended to the list (its tail's next, or the head when empty)
    const PhysPt node = ((PhysPt)dx << 4) + ax, block = ((PhysPt)f.recSeg << 4) + f.recOff;
    const std::vector<Bit8u> &record = f.records[f.next];
    for (size_t i = 0; i < record.size() && i < (size_t)kCargoBlockBytes; i++) {
        mem_writeb(block + i, record[i]);
    }
    mem_writew(block + kCargoRecordAt - 2, f.recSeg);
    mem_writew(block + kCargoRecordAt, f.recOff);
    mem_writew(block + kCargoRecordAt + 2, f.recSeg);
    mem_writed(node, 0);
    mem_writew(node + 4, (Bit16u)(f.recOff + kCargoRecordAt));
    mem_writew(node + 6, f.recSeg);
    PhysPt last;
    if (far_of((Bit16u)(f.obj + kPodList + 6), &last)) {
        mem_writew(last, ax);
        mem_writew(last + 2, dx);
    } else {
        priv_w16((Bit16u)(f.obj + kPodList + 2), ax);
        priv_w16((Bit16u)(f.obj + kPodList + 4), dx);
    }
    priv_w16((Bit16u)(f.obj + kPodList + 6), ax);
    priv_w16((Bit16u)(f.obj + kPodList + 8), dx);
    if (++f.next < f.records.size()) {
        f.step = 1;
        PrivCall c;
        c.para = 0;
        c.off = kFarMalloc;
        c.args.push_back(kCargoBlockBytes);
        c.args.push_back(0);
        c.done = pod_fill_step;
        c.cancel = pod_fill_cancel;
        c.guardObj = f.obj;
        c.guardVtable = kPodVtable;
        c.tag = tag;
        if (!queue_call(c)) f.obj = 0;
        return;
    }
    priv_w16((Bit16u)(f.obj + kPodUnits), (Bit16u)f.units);
    wclog(2, "Privateer: pod ds:%04X given its cargo (%d units in %d records)", f.obj, f.units, (int)f.records.size());
    f.obj = 0;
}

void priv_pod_fill(Bit16u obj, const std::vector<std::vector<Bit8u> > &records, int units) {
    if (!priv_pod_is(obj) || records.empty()) {
        return;
    }
    PhysPt node, rec;
    if (far_of((Bit16u)(obj + kPodList + 2), &node) && far_at(node + 4, &rec)) {
        // records there already (the pod reused): the first written over (its name and its record's fields, not its
        // pointers), the units set (more than one record of a reused pod: only the first kept; the rest's units go to it)
        const std::vector<Bit8u> &record = records[0];
        for (size_t i = 0; i < record.size() && i < (size_t)kCargoBlockBytes; i++) {
            if (i < 12) mem_writeb(rec - kCargoRecordAt + i, record[i]);
            else if (i >= (size_t)kCargoRecordAt + 4) mem_writeb(rec - kCargoRecordAt + i, record[i]);
        }
        PhysPt next;
        if (far_at(node, &next) && next) {
            mem_writed(node, 0);
            priv_w16((Bit16u)(obj + kPodList + 6), priv_r16((Bit16u)(obj + kPodList + 2)));
            priv_w16((Bit16u)(obj + kPodList + 8), priv_r16((Bit16u)(obj + kPodList + 4)));
        }
        if (records.size() > 1) mem_writew(rec + 0x18, (Bit16u)units);
        priv_w16((Bit16u)(obj + kPodUnits), (Bit16u)units);
        return;
    }
    size_t tag = 0;
    while (tag < g_podFills.size() && g_podFills[tag].obj) tag++;
    if (tag == g_podFills.size()) {
        if (tag >= 16) return;      // (a list has a cap)
        g_podFills.push_back(PodFill());
    }
    PodFill &f = g_podFills[tag];
    f.obj = obj;
    f.records = records;
    f.next = 0;
    f.units = units;
    f.recOff = f.recSeg = 0;
    f.step = 1;
    PrivCall c;
    c.para = 0;
    c.off = kFarMalloc;
    c.args.push_back(kCargoBlockBytes);
    c.args.push_back(0);
    c.done = pod_fill_step;
    c.cancel = pod_fill_cancel;
    c.guardObj = f.obj;
    c.guardVtable = kPodVtable;
    c.tag = (int)tag;
    if (!queue_call(c)) f.obj = 0;
}

static std::string ds_name(Bit16u at, int max) {
    std::string out;
    for (int i = 0; at && i < max; i++) {
        const Bit8u c = priv_r8((Bit16u)(at + i));
        if (!c) break;
        if (c < 32 || c >= 127) return "";
        out += (char)c;
    }
    return out;
}

std::string priv_ship_type_name(Bit16u obj) {
    const Bit16u type = priv_r16((Bit16u)(obj + kShipType));
    return type ? ds_name((Bit16u)(type + 2), 8) : "";
}

std::string priv_ship_appearance_name(Bit16u obj) {
    const Bit16u off = priv_r16((Bit16u)(obj + kShipAppearance)), seg = priv_r16((Bit16u)(obj + kShipAppearance + 2));
    std::string out;
    for (int i = 0; seg && i < 8; i++) {
        Bit8u c = 0;
        if (mem_readb_checked(((PhysPt)seg << 4) + (Bit16u)(off + 0x18 + i), &c) || c < 32 || c >= 127) {
            return c ? "" : out;
        }
        out += (char)c;
    }
    return out;
}

std::string priv_ship_cast_name(Bit16u obj) {
    return ds_name(priv_r16((Bit16u)(obj + 0x0E)), 8);
}

void priv_ship_pos(Bit16u obj, Bit32s pos[3]) {
    for (int i = 0; i < 3; i++) {
        pos[i] = (Bit32s)priv_r32((Bit16u)(obj + kShipPos + 4 * i));
    }
}

void priv_ship_matrix(Bit16u obj, Bit32s m[9]) {
    for (int i = 0; i < 9; i++) {
        m[i] = (Bit32s)priv_r32((Bit16u)(obj + kShipMatrix + 4 * i));
    }
}

bool priv_ship_is_alive(Bit16u obj) {
    return obj && priv_r16(obj) == kShipVtable && priv_r8((Bit16u)(obj + kShipAlive)) != 0;
}

static PhysPt ship_model(Bit16u obj) {
    const Bit16u off = priv_r16((Bit16u)(obj + kShipModel)), seg = priv_r16((Bit16u)(obj + kShipModel + 2));
    return seg ? ((PhysPt)seg << 4) + off : 0;
}

void priv_ship_armor(Bit16u obj, Bit32s a[4]) {
    const PhysPt model = ship_model(obj);
    for (int q = 0; q < 4; q++) {
        Bit16u v = 0;
        if (!model || mem_readw_checked(model + kModelArmor + 6 * q, &v)) {
            v = 0;
        }
        a[q] = (Bit16s)v;
    }
}

void priv_ship_set_armor(Bit16u obj, const Bit32s a[4]) {
    const PhysPt model = ship_model(obj);
    for (int q = 0; model && q < 4; q++) {
        mem_writew(model + kModelArmor + 6 * q, (Bit16u)a[q]);
    }
}

// The shields: an int32 a quadrant at the model's +0x31 + 6q, the armour's int16 just after it (seg101:0CF0 takes a hit
// off them: the damage times the model's +0xA)
void priv_ship_shields(Bit16u obj, Bit32s s[4]) {
    const PhysPt model = ship_model(obj);
    for (int q = 0; q < 4; q++) {
        Bit32u v = 0;
        if (!model || mem_readd_checked(model + kModelShield + 6 * q, &v)) {
            v = 0;
        }
        s[q] = (Bit32s)v;
    }
}

void priv_ship_set_shields(Bit16u obj, const Bit32s s[4]) {
    const PhysPt model = ship_model(obj);
    for (int q = 0; model && q < 4; q++) {
        mem_writed(model + kModelShield + 6 * q, (Bit32u)s[q]);
    }
}

void priv_ship_kill(Bit16u obj) {
    if (priv_ship_is_alive(obj)) {
        priv_w8((Bit16u)(obj + kShipAlive), 0);
    }
}

void priv_ship_fire(Bit16u obj, bool on) {
    const Bit16u ctl = priv_ship_controller(obj);
    const Bit16u off = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, seg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    if (!seg) {
        return;
    }
    const PhysPt rec = ((PhysPt)seg << 4) + off;
    Bit8u b = 0;
    if (mem_readb_checked(rec + kControlFire, &b)) {
        return;
    }
    mem_writeb(rec + kControlFire, on ? (Bit8u)(b | 4) : (Bit8u)(b & ~4));
}

// A ship's guns fired by the game's own weapons update, seg125:0158(weapons far, scene, control record far): it marks the
// guns of the groups its record's +0x1E bits 3-6 name active (each gun's +0x35) and, with bit 2 (4) set, fires them
// (seg120:0004, per gun: active, its group, its refire time, its energy).  An AI ship's think fills its control record
// (the controller's +2, far: the plan's head) and calls the update; a puppet's think is held, so it never fires by the
// bit alone (measured: a held pirate with the bit set 3 s made no bolt, and seg120:0004 called directly fired nothing:
// no gun active).  So a copy's shot is this call, the bit set for it and let go after.  The weapons record is the
// ship's +0x4E (far: measured, the first argument of seg120:0004 for the player's and a pirate's), the scene ds:66C6.
// Queued for the frame's call place, guarded by the ship.  False: not queued.
// The record's +0x1E for an AI ship (the update's second branch, seg125:038A): bits 3-6 make gun groups 0-3 active (each
// gun's +0x20 its group), bit 2 fires the active ones.  A copy fires every group the ship has.
enum { kFireAllGroups = 0x04 | 0x08 | 0x10 | 0x20 | 0x40 };
enum { kFireLauncher = 0x02 };
static bool fire_record(Bit16u obj, PhysPt *rec) {
    const Bit16u ctl = priv_r16((Bit16u)(obj + kShipController));
    const Bit16u off = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, seg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    if (!seg) return false;
    *rec = ((PhysPt)seg << 4) + off + kControlFire;
    return true;
}
// The afterburner (section 39): the control record's +0x1E bit 0, set by the player's Tab (measured: !privshipdump with
// Tab held and let go, the only byte of the ship's objects that follows it, the energy aside); a held copy's never set:
// its flames never lit on the others' screens (the user, 2026-11-27).  Read and set at the frame (far data).
bool priv_ship_afterburner(Bit16u obj) {
    PhysPt rec;
    Bit8u b = 0;
    return obj && fire_record(obj, &rec) && !mem_readb_checked(rec, &b) && (b & 1);
}
void priv_ship_set_afterburner(Bit16u obj, bool on) {
    PhysPt rec;
    Bit8u b = 0;
    if (!obj || !priv_ship_is_alive(obj) || !fire_record(obj, &rec) || mem_readb_checked(rec, &b)) return;
    if (((b & 1) != 0) != on) mem_writeb(rec, (Bit8u)(on ? (b | 1) : (b & ~1)));
}
static void fire_guns_off(Bit16u obj) {
    PhysPt rec;
    Bit8u b = 0;
    if (priv_ship_is_alive(obj) && fire_record(obj, &rec) && !mem_readb_checked(rec, &b)) mem_writeb(rec, (Bit8u)(b & ~(kFireAllGroups | kFireLauncher)));
}
static void fire_guns_done(int tag, Bit16u ax, Bit16u dx) {
    (void)ax; (void)dx;
    fire_guns_off((Bit16u)tag);
}
static void fire_guns_cancel(int tag) {
    fire_guns_off((Bit16u)tag);
}
bool priv_ship_fire_guns(Bit16u obj, int groups) {
    if (!priv_ship_is_alive(obj)) return false;
    const Bit16u off = priv_r16((Bit16u)(obj + kShipWeapons)), seg = priv_r16((Bit16u)(obj + kShipWeapons + 2));
    const Bit16u ctl = priv_r16((Bit16u)(obj + kShipController));
    const Bit16u roff = ctl ? priv_r16((Bit16u)(ctl + 2)) : 0, rseg = ctl ? priv_r16((Bit16u)(ctl + 4)) : 0;
    if (!seg || !rseg) return false;
    PrivCall c;
    c.para = kSeg125;
    c.off = kWeaponsUpdate;
    c.args.push_back(off);
    c.args.push_back(seg);
    c.args.push_back(kScene);
    c.args.push_back(roff);
    c.args.push_back(rseg);
    c.guardObj = obj;
    c.guardVtable = kShipVtable;
    c.done = fire_guns_done;
    c.cancel = fire_guns_cancel;
    c.tag = obj;
    if (!queue_call(c)) return false;
    PhysPt rec;
    Bit8u b = 0;
    if (fire_record(obj, &rec) && !mem_readb_checked(rec, &b)) {
        // (the record read by the update when it runs, at the next frame): the groups the original fired, groups 0
        // and 1 when not known (a pilot's ship: the player's record keeps no groups; pirates fire 0 and 1, measured
        // +0x1E 1C)
        // The launcher's bit (2) is taken off: the update launches a missile on it (seg125:048C -> seg120:03E5, by the
        // weapons' lock state, which a held puppet does not keep), and a puppet let think for a comm line may have
        // left it set.  A copy fires guns alone.
        const Bit8u g = (Bit8u)((groups & 0x78) ? (groups & 0x78) : 0x18);
        mem_writeb(rec, (Bit8u)((b & ~(kFireAllGroups | kFireLauncher)) | 0x04 | g));
    }
    return true;
}

static bool far_of(Bit16u at, PhysPt *out) {
    const Bit16u off = priv_r16(at), seg = priv_r16((Bit16u)(at + 2));
    if (!seg) {
        return false;
    }
    *out = ((PhysPt)seg << 4) + off;
    return true;
}

static bool far_at(PhysPt at, PhysPt *out) {
    Bit16u off = 0, seg = 0;
    if (mem_readw_checked(at, &off) || mem_readw_checked(at + 2, &seg) || !seg) {
        return false;
    }
    *out = ((PhysPt)seg << 4) + off;
    return true;
}

static int g_sayMask = 7;       // (a test aid: PRIVSAY=<mask> leaves out the name (1), the lines (2), the pilot (4))

int priv_ship_face(Bit16u obj) {
    const Bit16u ctl = priv_ship_controller(obj);
    PhysPt cast;
    Bit8u b = 0;
    if (!ctl || !far_of((Bit16u)(ctl + kCtlCast), &cast) || mem_readb_checked(cast + kCastFace, &b)) {
        return -1;
    }
    return b;
}

void priv_ship_delete(Bit16u obj, int mode) {
    if (mode != 0) {
        PrivCall c;
        c.para = kSeg081;
        c.off = kSceneRemove;
        c.args.push_back(kSceneList);
        c.args.push_back(obj);
        queue_call(c);
    }
    if (mode == 2) {
        priv_w16((Bit16u)(obj - 2), 0);
    }
    PrivCall d;
    d.para = kSeg053;
    d.off = kShipDelete;
    d.args.push_back(obj);
    d.args.push_back(1);
    queue_call(d);
}

bool priv_ship_say(Bit16u obj, const char *name, const char *text, int face) {
    const Bit16u ctl = priv_ship_controller(obj);
    PhysPt cast, plan, block;
    if (!ctl || !far_of((Bit16u)(ctl + kCtlCast), &cast) || !far_of((Bit16u)(ctl + kCtlPlan), &plan)) {
        return false;
    }
    // (the face: below, the comm record's frame; the cast's portrait id at +0xE is left as the game has it -- it is only
    // the speech's voice, and a foreign id there crashed the game)
    if (getenv("PRIVSAY")) g_sayMask = atoi(getenv("PRIVSAY"));
    Bit16u pilot = 0;
    if (mem_readw_checked(plan + kPlanPilot, &pilot) || !pilot) {
        return false;
    }
    // the name: the block's 12 bytes
    if ((g_sayMask & 1) && far_at(cast + kCastName, &block)) {
        for (int i = 0; i < 12; i++) {
            mem_writeb(block + i, (Bit8u)(i < 11 && i < (int)strlen(name) ? toupper((unsigned char)name[i]) : 0));
        }
    }
    // the first received line of each attitude's set (friendly, neutral, hostile: the sets' objects at the cast's
    // +0x1B, +0x1F, +0x23: a count, then a far pointer to the block of that many ids and the strings): the text
    // over the set's strings, the first id the line said
    int firstId = 1;
    for (int k = 0; k < 3 && (g_sayMask & 2); k++) {
        PhysPt setObj, blk;
        if (!far_at(cast + kCastRecv0 + 4 * k, &setObj)) {
            continue;
        }
        Bit16u count = 0;
        if (mem_readw_checked(setObj, &count) || count < 1 || count > 8 || !far_at(setObj + 2, &blk)) {
            continue;
        }
        const PhysPt strings = blk + 2 * count;
        Bit32u room = 0;
        for (int n = 0; n < count && room < 400; n++) {
            Bit8u c = 1;
            while (c && room < 400) {
                if (mem_readb_checked(strings + room, &c)) { c = 0; break; }
                room++;
            }
        }
        if (room < 8) {
            continue;
        }
        if (k == 1) {
            firstId = mem_readw(blk);
        }
        std::string ids;
        for (int n = 0; n < count; n++) {
            char b[8];
            snprintf(b, sizeof b, " %02X", mem_readw(blk + 2 * n));
            ids += b;
        }
        wclog(2, "Privateer: say: set %d at %05x: %u ids (%s), strings at %05x, room %u", k, (unsigned)setObj, count, ids.c_str(), (unsigned)strings,
              (unsigned)room);
        // the text as the first string; the set's size kept for the next line (the strings are measured again then):
        // the rest of the room spaces, as the second string (or the first's tail when there is one), the others empty
        const Bit32u len = (Bit32u)std::min(strlen(text), (size_t)(room - count));
        for (Bit32u i = 0; i < room; i++) {
            Bit8u b;
            if (i < len) b = (Bit8u)text[i];
            else if (count == 1) b = i + 1 < room ? ' ' : 0;
            else if (i == len) b = 0;
            else b = i < room - (count - 1) ? ' ' : 0;
            mem_writeb(strings + i, b);
        }
    }
    if (!(g_sayMask & 4)) {
        return true;
    }
    if (const char *e = getenv("PRIVSAYID")) firstId = (int)strtoul(e, NULL, 0);     // (a test's: another line id)
    // The text on the cockpit's message bar, the face on the comm screen (the user: "the lines of written text should go
    // as text in the hud not in the vdu itself").  The speaker's comm record is its controller + 8 (seg042:0AA0): +2 the
    // cast (far), +8 the face picture's frame, +0xA its voice.  The game picks the frame once, the first time the face
    // is drawn (seg096:0168 -> seg097:007F: a random frame of the cast's +2 first, +4 count, the last +6 of them the
    // other head; the voice then the cast's portrait id, +0x21 for the other head), and with a voice and speech.pak a
    // line is played as the recorded speech of its kind (another sentence: ours not shown, measured) and the bar's text
    // dropped as the speech ends (seg098:03A0).  So the frame is ours, the head the pilot chose, and the voice none
    // (0xFF: the text on the bar for the line's time, measured from the first line on, the face beside it).
    {
        const Bit16u rec = (Bit16u)(ctl + kCtlComm);
        const Bit16u first = mem_readw(cast + 2), count = mem_readw(cast + 4), other = mem_readw(cast + 6);
        Bit16u frame = first;
        if (face >= 0x21 && other > 0 && other < count) frame = (Bit16u)(first + count - other);    // (a woman in each of
                                                                        // MER_DP, MIL_AA, CON_SA, BOU_AA; the first a man)
        const Bit16u had = priv_r16((Bit16u)(rec + 8));
        if (face >= 0 || had < first || had >= first + count) priv_w16((Bit16u)(rec + 8), frame);
        wclog(2, "Privateer: say: ds:%04X's face frames %u+%u (other head %u): frame %u -> %u, voice %04X -> none", obj, first, count, other, had,
              priv_r16((Bit16u)(rec + 8)), priv_r16((Bit16u)(rec + 0xA)));
        priv_w16((Bit16u)(rec + 0xA), 0xFF);
    }
    priv_w16((Bit16u)(pilot + kPilotLine), (Bit16u)firstId);
    priv_w16((Bit16u)(pilot + kPilotTimer), 0);
    priv_w8((Bit16u)(pilot + kPilotFlags), (Bit8u)(priv_r8((Bit16u)(pilot + kPilotFlags)) | 1));
    // as the game's own hail does (seg013:0AA0): its second flag byte's bit 4, and the comm's pending byte
    priv_w8((Bit16u)(pilot + kPilotFlags2), (Bit8u)(priv_r8((Bit16u)(pilot + kPilotFlags2)) | 0x10));
    if (priv_r8(kCommPending) == 0) priv_w8(kCommPending, 1);
    return true;
}

void priv_calls_flush(const char *why) {
    calls_flush(why);
}


void priv_wings_flight_changed() {
    wings_flight_changed();
}

void priv_ship_anger(Bit16u ship) {
    if (g_angers.size() < 16) g_angers.push_back(ship);
}

void priv_hit_apply(Bit16u obj, int loc, int damage) {
    if (!priv_ship_is_alive(obj) || loc < 0 || loc > 3 || damage <= 0) {
        return;
    }
    const Bit16u off = priv_r16((Bit16u)(obj + kShipModel)), seg = priv_r16((Bit16u)(obj + kShipModel + 2));
    if (!seg) {
        return;
    }
    int tag = -1;
    for (size_t i = 0; i < g_hits.size() && tag < 0; i++) {
        if (!g_hits[i].obj) tag = (int)i;
    }
    if (tag < 0) {
        if (g_hits.size() >= 32) {
            return;         // (a list has a cap: a hit beyond 32 in flight is dropped)
        }
        g_hits.push_back(HitJob());
        tag = (int)g_hits.size() - 1;
    }
    HitJob &h = g_hits[tag];
    h.obj = obj;
    h.modelOff = off;
    h.modelSeg = seg;
    h.loc = loc;
    h.damage = damage;
    h.left = -1;
    h.ours = obj == priv_player_ship();
    std::vector<Bit32u> a;
    a.push_back(off); a.push_back(seg); a.push_back((Bit16u)loc); a.push_back((Bit16u)damage);
    hit_call(tag, kSeg101, kModelShields, a);
}

bool priv_near_heap_read(int &total, int &largest, int &blocks) {
    // The game's near heap (seg142:012B, its own allocator, not Borland's): a ring of free blocks from ds:3FF8, each
    // its size at +0 and the next at +6; a request walks the ring for the first block big enough (error 1303 when
    // there is none).  Nothing grows it: what the ring holds is all there is.  False: not to be trusted (the
    // allocator at work, or a ring that does not close)
    total = largest = blocks = 0;
    if (!g_found || priv_r8(kNearHeapLock)) {
        return false;
    }
    const Bit16u head = priv_r16(kNearFreeList);
    if (!head) {
        return true;        // (nothing free at all)
    }
    Bit16u b = head;
    for (int i = 0; i < 1000; i++) {
        const int size = priv_r16(b) & ~1;
        if (size <= 0 || size >= 0x8000) return false;
        total += size;
        blocks++;
        if (size > largest) largest = size;
        b = priv_r16((Bit16u)(b + 6));
        if (b == head) return true;
        if (!b) return false;
    }
    return false;
}

void priv_near_heap(int &total, int &largest, int &blocks) {
    priv_near_heap_read(total, largest, blocks);
}

// The low-water mark of the near heap, sampled every tick (the allocator's lock respected), and our ship's death
int g_heapLowSecond = 1 << 30, g_heapLowEver = 1 << 30, g_heapLowTake = 1 << 30;
Bit16u g_watchShip;
bool g_watchAlive;

static void watch_tick() {
    int total, largest, blocks;
    if (priv_in_flight() && priv_near_heap_read(total, largest, blocks)) {
        if (total < g_heapLowSecond) g_heapLowSecond = total;
        if (total < g_heapLowEver) g_heapLowEver = total;
        if (total < g_heapLowTake) g_heapLowTake = total;
    }
    const Bit16u ship = priv_r16(kPlayerShip);
    if (ship != g_watchShip) {
        g_watchShip = ship;
        g_watchAlive = ship && priv_r8((Bit16u)(ship + kShipAlive)) != 0;
    } else if (ship) {
        const bool alive = priv_r8((Bit16u)(ship + kShipAlive)) != 0;
        if (g_watchAlive && !alive) {
            priv_session_our_death();
            int pilots, npcs, pods;
            priv_session_counts(pilots, npcs, pods);
            wclog(1, "Privateer: our ship was destroyed (near heap free %d, its lowest %d; ships of others here: %d pilots, %d encounter ships, %d pods)",
                  priv_near_free(), g_heapLowEver, pilots, npcs, pods);
        }
        g_watchAlive = alive;
    }
}

int priv_near_heap_lowest() { return g_heapLowEver < (1 << 30) ? g_heapLowEver : -1; }

int priv_near_heap_low_take() {
    // the lowest free since the last call (every tick's sample), or now's when none was taken; -1 unknown
    int low = g_heapLowTake;
    g_heapLowTake = 1 << 30;
    if (low >= (1 << 30)) {
        int total, largest, blocks;
        low = priv_near_heap_read(total, largest, blocks) ? total : -1;
    }
    return low;
}

int priv_near_free() {
    int total, largest, blocks;
    priv_near_heap(total, largest, blocks);
    return g_found ? total : -1;
}

bool priv_in_flight() {
    return g_found && priv_r16(kPlayerShip) != 0 && priv_r16(kPlayerRecord) != 0;
}

// The player's target: its ship's targeting system (a far object at the ship's +0x5A; its key handler, seg109:0A60, takes
// T, L, I) keeps the ship targeted at its +0xC (near; its cheat key kills [+0xC]): measured, the host's Tarsus there
// while the target display showed it.  0: none.
Bit16u priv_player_target() {
    const Bit16u own = priv_r16(kPlayerShip);
    if (!g_found || !own) return 0;
    const Bit16u off = priv_r16((Bit16u)(own + 0x5A)), seg = priv_r16((Bit16u)(own + 0x5C));
    Bit16u t = 0;
    if (!seg || mem_readw_checked(((PhysPt)seg << 4) + (Bit16u)(off + 0xC), &t)) return 0;
    return t;
}

bool priv_player_set_target(Bit16u target) {
    const Bit16u own = priv_r16(kPlayerShip);
    if (!g_found || !own) return false;
    const Bit16u off = priv_r16((Bit16u)(own + 0x5A)), seg = priv_r16((Bit16u)(own + 0x5C));
    if (!seg) return false;
    mem_writew(((PhysPt)seg << 4) + (Bit16u)(off + 0xC), target);
    return true;
}

Bit16u priv_player_ship() {
    return priv_in_flight() ? priv_r16(kPlayerShip) : 0;
}

void priv_player_pos(Bit32s pos[3]) {
    const Bit16u ship = priv_in_flight() ? priv_r16(kPlayerShip) : 0;
    for (int i = 0; i < 3; i++) {
        pos[i] = ship ? (Bit32s)priv_r32((Bit16u)(ship + kShipPos + 4 * i)) : 0;
    }
}

std::string priv_system_name() {
    const Bit16u rec = priv_in_flight() ? priv_r16(kPlayerRecord) : 0;
    const Bit16u name = rec ? priv_r16((Bit16u)(rec + kRecordSystemName)) : 0;
    std::string out;
    for (int i = 0; name && i < 32; i++) {
        const Bit8u c = priv_r8((Bit16u)(name + i));
        if (!c) {
            return out;
        }
        if (c < 32 || c >= 127) {
            return "";      // (not a name: a pointer the game has not set yet)
        }
        out += (char)c;
    }
    return "";
}

int priv_places(PrivPlace out[], int cap) {
    if (!priv_in_flight()) return 0;
    const int n = priv_r16(kSphereList);
    const Bit16u arr = priv_r16((Bit16u)(kSphereList + 2));
    int k = 0;
    for (int i = 0; i < n && i < 48 && k < cap; i++) {
        const Bit16u off = priv_r16((Bit16u)(arr + 4 * i)), seg = priv_r16((Bit16u)(arr + 4 * i + 2));
        if (!seg) continue;
        const PhysPt rec = ((PhysPt)seg << 4) + off;
        Bit8u b[19];
        bool ok = true;
        for (int j = 0; j < 19 && ok; j++) ok = !mem_readb_checked(rec + j, &b[j]);
        if (!ok) continue;
        PrivPlace &s = out[k++];
        s.id = b[0];
        s.system = b[1];
        s.x = (Bit32s)(b[2] | (b[3] << 8) | (b[4] << 16) | ((Bit32u)b[5] << 24));
        s.y = (Bit32s)(b[6] | (b[7] << 8) | (b[8] << 16) | ((Bit32u)b[9] << 24));
        s.z = (Bit32s)(b[10] | (b[11] << 8) | (b[12] << 16) | ((Bit32u)b[13] << 24));
        s.radius = b[14] | (b[15] << 8);
        s.kind = b[16];
        s.what = b[17];
        s.nav = b[18];
        s.rec = rec;
    }
    return k;
}

void priv_place_set_what(const PrivPlace &p, int what) {
    if (p.rec) mem_writeb(p.rec + 17, (Bit8u)what);
}

int priv_view() { return priv_r8(kView); }

bool priv_turret(int k, Bit32s *yaw, Bit32s *pitch, Bit32s m[9]) {
    const Bit16u tu = (k == 1 || k == 2) && priv_in_flight() ? priv_r16((Bit16u)(kTurrets + 2 * (k - 1))) : 0;
    if (!tu || !priv_r8((Bit16u)(tu + kTurretThere))) return false;
    if (yaw) *yaw = (Bit32s)priv_r32((Bit16u)(tu + kTurretYaw));
    if (pitch) *pitch = (Bit32s)priv_r32((Bit16u)(tu + kTurretPitch));
    for (int i = 0; m && i < 9; i++) m[i] = (Bit32s)priv_r32((Bit16u)(tu + kTurretMatrix + 4 * i));
    return true;
}

void priv_turret_set(int k, Bit32s yaw, Bit32s pitch, const Bit32s m[9]) {
    const Bit16u tu = (k == 1 || k == 2) && priv_in_flight() ? priv_r16((Bit16u)(kTurrets + 2 * (k - 1))) : 0;
    if (!tu || !priv_r8((Bit16u)(tu + kTurretThere))) return;
    mem_writed(ds_at((Bit16u)(tu + kTurretYaw)), (Bit32u)yaw);
    mem_writed(ds_at((Bit16u)(tu + kTurretPitch)), (Bit32u)pitch);
    for (int i = 0; m && i < 9; i++) mem_writed(ds_at((Bit16u)(tu + kTurretMatrix + 4 * i)), (Bit32u)m[i]);
}

int priv_guns_seat(Bit16u ship, int station) {
    PhysPt guns[16];
    const int n = ship ? ship_guns(ship, guns, 16) : 0;
    int mine = 0;
    for (int i = 0; i < n; i++) {
        const bool on = station >= 0 && mem_readb(guns[i] + kGunStation) == station;
        mem_writeb(guns[i] + kGunOn, on ? 1 : 0);
        mine += on;
    }
    return mine;
}

// A gunner's shot in the pilot's game: the game's own gun routine (seg120:0004(weapons far, scene)) fires the guns that
// are switched on and whose station is the weapons record's seat (+0x3F: the seat the ship is flown from, set by the
// game every frame from the view).  For the call the seat is the turret's, that turret's guns are on and cost nothing
// (the gunner's own game has taken their energy from its copy of the ship); afterwards everything is as it was, and the
// bolts the call made are remembered: they are pictures here (the gunner's game decides what its shots hit).
// The bolt's way is not the seat's but the view's: the player's bolt (seg057:0318) asks the ship's controller for its
// seat (ship vtable +0x4C -> the controller's +0x18, seg038:0000: the view 4 seat 1, 5 seat 2, else 0) and flies along
// the ship (0) or that turret's attitude (0x143D / 0x143F +4).  So for the call the view is the turret's too (the user,
// 2026-11-27: "The guest sees it fire backwards host forward": the pilot's cockpit view had the tail turret's bolts
// leave along the nose); the view is back before the frame is drawn.
namespace {
struct StationShot {
    int station;
    PrivVolleyData given;           // the gunner's own bolts of this volley (n 0: none told -- ours fly as made)
    Bit8u seat, view;
    Bit8u on[16];
    Bit16u energy[16];
    Bit16u before[96];
    int nBefore;
} g_stationShot;
std::vector<Bit16u> g_copyBolts;            // (a list has a cap: 64)
// (a test's measure) a copied bolt's way, 3 frames on: its travel less the ship's, on the ship's three axes (the rows of
// its attitude; a tail turret's bolt runs against the ship's forward axis)
struct BoltWay { Bit16u bolt; int station, frames; Bit32s at[3], shipAt[3]; };
std::vector<BoltWay> g_boltWays;
int all_bolts(Bit16u out[], int cap) {
    int n = scene_objects(out, cap, kBoltVtable);
    n += scene_objects(out + n, cap - n, kBolt2Vtable);
    return n;
}
void station_shot_before(int tag) {
    StationShot &s = g_stationShot;
    const Bit16u ship = (Bit16u)tag;
    const PhysPt w = ship_weapons(ship);
    PhysPt guns[16];
    const int n = ship_guns(ship, guns, 16);
    s.seat = mem_readb(w + kWeaponsSeat);
    mem_writeb(w + kWeaponsSeat, (Bit8u)s.station);
    s.view = priv_r8(kView);
    mem_writeb(ds_at(kView), (Bit8u)(s.station ? 3 + s.station : 0));      // (the bolts' way: that turret's attitude, or the nose's)
    for (int i = 0; i < n; i++) {
        s.on[i] = mem_readb(guns[i] + kGunOn);
        s.energy[i] = mem_readw(guns[i] + kGunEnergy);
        if (mem_readb(guns[i] + kGunStation) == s.station) {
            mem_writeb(guns[i] + kGunOn, 1);
            mem_writew(guns[i] + kGunEnergy, 0);
            mem_writed(guns[i] + 0x2F, mem_readd(guns[i] + 0x2B));      // (ready: the gunner's game timed the shot)
        }
    }
    s.nBefore = all_bolts(s.before, 96);
}
void station_shot_done(int tag, Bit16u ax, Bit16u dx) {
    (void)ax; (void)dx;
    StationShot &s = g_stationShot;
    const Bit16u ship = (Bit16u)tag;
    mem_writeb(ds_at(kView), s.view);
    if (!priv_ship_is_alive(ship)) return;
    const PhysPt w = ship_weapons(ship);
    PhysPt guns[16];
    const int n = ship_guns(ship, guns, 16);
    mem_writeb(w + kWeaponsSeat, s.seat);
    int cost = 0, station = 0;
    for (int i = 0; i < n; i++) {
        mem_writeb(guns[i] + kGunOn, s.on[i]);
        mem_writew(guns[i] + kGunEnergy, s.energy[i]);
        if (mem_readb(guns[i] + kGunStation) == s.station) {
            cost += (Bit16s)s.energy[i];
            station++;
        }
    }
    Bit16u now[96];
    const int nn = all_bolts(now, 96);
    for (size_t i = 0; i < g_copyBolts.size();) {
        if (std::find(now, now + nn, g_copyBolts[i]) == now + nn) g_copyBolts.erase(g_copyBolts.begin() + i); else i++;
    }
    int made = 0;
    static double offSum;
    static unsigned offN;
    for (int i = 0; i < nn; i++) {
        if (std::find(s.before, s.before + s.nBefore, now[i]) == s.before + s.nBefore && g_copyBolts.size() < 64) {
            g_copyBolts.push_back(now[i]);
            if (made < s.given.n) {
                // put on the gunner's bolt where it is by now (its place then, flown on for the volley's age here)
                const double age = std::min(1.0, std::max(0.0, (PIC_FullIndex() - s.given.at) / 1000.0));
                const Bit32s *g = s.given.bolt[made];
                Bit32s at[3], vel[3] = { g[3], g[4], g[5] }, was[3], wasVel[3];
                for (int k = 0; k < 3; k++) at[k] = (Bit32s)(g[k] + g[3 + k] * age);
                priv_bolt_motion(now[i], was, wasVel);
                priv_bolt_set(now[i], at, vel);
                const double dx = was[0] - at[0], dy = was[1] - at[1], dz = was[2] - at[2];
                offSum += sqrt(dx * dx + dy * dy + dz * dz) / 256.0;
                if (++offN % 40 == 1) {
                    wclog(1, "Privateer: crew: turret %d's bolt put on the gunner's (its volley %u, %.0f ms old): %.0f m from where ours was made (%.0f m on average)",
                          s.station, s.given.seq, age * 1000.0, sqrt(dx * dx + dy * dy + dz * dz) / 256.0, offSum / offN);
                }
            }
            made++;
            if (g_boltWays.size() < 16) {
                BoltWay b;
                b.bolt = now[i];
                b.station = s.station;
                b.frames = 0;
                priv_ship_pos(now[i], b.at);
                priv_ship_pos(ship, b.shipAt);
                g_boltWays.push_back(b);
            }
        }
    }
    if (made && station && cost > 0 && s.station) {     // (the pilot's own guns in a gunner's game: the pilot's game paid)
        // The turret's guns draw on the ship's one pool, as the game's own turret does (seg120:0004: a gun's +0x33 x 256
        // from the energy object's +0xC): the call was free so that the bolts always show (the gunner's game, its copy
        // drawing on the pilot's pool as told, decided the shot), the volley's energy taken here after it, never below 0.
        const Bit32s want = (Bit32s)((Bit64s)cost * (made < station ? made : station) / station) << 8;
        const Bit32s e = priv_ship_energy(NULL);
        if (e >= 0) priv_ship_set_energy(e > want ? e - want : 0);
    }
    static unsigned shots, bolts;
    shots++;
    bolts += made;
    if (made && bolts % 20 < (unsigned)made) wclog(2, "Privateer: crew: a gunner's turret %d fired here: %u bolts shown so far (%u calls)", s.station, bolts, shots);
}
}  // namespace

static void copy_bolts_frame() {
    static unsigned told;
    const Bit16u ship = priv_r16(kPlayerShip);
    for (size_t i = 0; i < g_boltWays.size();) {
        BoltWay &b = g_boltWays[i];
        Bit16u now[96];
        const int nn = all_bolts(now, 96);
        if (!ship || std::find(now, now + nn, b.bolt) == now + nn) { g_boltWays.erase(g_boltWays.begin() + i); continue; }
        if (++b.frames < 3) { i++; continue; }
        Bit32s p[3], sp[3], m[9];
        priv_ship_pos(b.bolt, p);
        priv_ship_pos(ship, sp);
        priv_ship_matrix(ship, m);
        double d[3], len = 0;
        for (int k = 0; k < 3; k++) { d[k] = (double)(p[k] - b.at[k]) - (double)(sp[k] - b.shipAt[k]); len += d[k] * d[k]; }
        len = sqrt(len);
        if (len > 0 && (told < 4 || told % 25 == 0)) {
            double a[3];
            for (int r = 0; r < 3; r++) a[r] = (d[0] * m[3 * r] + d[1] * m[3 * r + 1] + d[2] * m[3 * r + 2]) / 256.0 / len;
            wclog(1, "Privateer: crew: turret %d's bolt here flies (%.2f, %.2f, %.2f) on the ship's axes (rows of its attitude)",
                  b.station, a[0], a[1], a[2]);
        }
        told++;
        g_boltWays.erase(g_boltWays.begin() + i);
    }
}

// (the ship's weapons record still the one the call was queued with)
static bool weapons_args_ok(const PrivCall &c) {
    return priv_r16((Bit16u)(c.guardObj + kShipWeapons)) == (Bit16u)c.args[0] && priv_r16((Bit16u)(c.guardObj + kShipWeapons + 2)) == (Bit16u)c.args[1];
}

bool priv_fire_station(int station, const PrivVolleyData *v) {
    const Bit16u ship = priv_r16(kPlayerShip);
    // (station 0, the pilot's seat: only in a crew gunner's game, its copy of the pilot's ship firing the pilot's forward
    // guns as the pilot's game says it fired -- the user, 2026-12-09: the turret's shots and the pilot's "should cross")
    if (!ship || !priv_ship_is_alive(ship) || station < (priv_crew_gunner() ? 0 : 1) || station > 2 || g_calls.size() >= 8) return false;
    const Bit16u off = priv_r16((Bit16u)(ship + kShipWeapons)), seg = priv_r16((Bit16u)(ship + kShipWeapons + 2));
    if (!seg) return false;
    for (size_t i = 0; i < g_calls.size(); i++) {
        if (g_calls[i].before == station_shot_before) return false;     // (one at a time: its state is one)
    }
    PrivCall c;
    c.para = kSeg120;
    c.off = kFireGuns;
    c.args.push_back(off);
    c.args.push_back(seg);
    c.args.push_back(kScene);
    c.guardObj = ship;
    c.guardVtable = kShipVtable;
    c.guardModelOff = priv_r16((Bit16u)(ship + 0x56));
    c.guardModelSeg = priv_r16((Bit16u)(ship + 0x58));
    c.guardArgs = weapons_args_ok;
    c.before = station_shot_before;
    c.done = station_shot_done;
    c.tag = ship;
    if (!queue_call(c)) return false;
    g_stationShot.station = station;
    if (v) g_stationShot.given = *v; else g_stationShot.given.n = 0;
    return true;
}

// A crew member's tractor beam in the pilot's game (the user, 2026-11-27: "ensure in privateer turret mode that tractor
// works with cargo adding it to main inventory and power use is linked").  The game's launcher routine (seg120:03E5,
// what the button does each frame it is held) fires, from a turret's seat, the tractor whose station is that seat
// (seg120:05F5..0669: the Centurion's sits in its tail turret, station 1), on the ship's target (ovr393:024C: the
// targeting system's, +0xC; a beam object, BEAMTYPE "TRACTOR", made every other frame, the launcher's +0x2E its
// toggle).  For the call the weapons' seat is the gunner's turret and the target the pod the gunner targeted in its own
// game; afterwards both are as they were.  So the beam is the game's own on the real ship: the pod drawn in where the
// pilot's game has it, its cargo into the pilot's hold by the game, the beam's energy from the pilot's pool (measured
// alone in the tail turret: 200 of 33,280 a pull, the 40-unit pod aboard within 2 s).
namespace {
struct TractorCall { int station; Bit16u target; Bit8u seat; Bit16u targetWas; } g_tractorCall;
PhysPt ship_targeting(Bit16u ship) {
    const Bit16u off = priv_r16((Bit16u)(ship + 0x5A)), seg = priv_r16((Bit16u)(ship + 0x5C));
    return seg ? ((PhysPt)seg << 4) + off : 0;
}
void tractor_before(int tag) {
    TractorCall &c = g_tractorCall;
    const Bit16u ship = (Bit16u)tag;
    const PhysPt w = ship_weapons(ship), ts = ship_targeting(ship);
    c.seat = mem_readb(w + kWeaponsSeat);
    mem_writeb(w + kWeaponsSeat, (Bit8u)c.station);
    c.targetWas = ts ? mem_readw(ts + 0xC) : 0;
    if (ts) mem_writew(ts + 0xC, c.target);
}
void tractor_done(int tag, Bit16u ax, Bit16u dx) {
    (void)ax; (void)dx;
    TractorCall &c = g_tractorCall;
    const Bit16u ship = (Bit16u)tag;
    if (!priv_ship_is_alive(ship)) return;
    const PhysPt w = ship_weapons(ship), ts = ship_targeting(ship);
    mem_writeb(w + kWeaponsSeat, c.seat);
    if (ts && mem_readw(ts + 0xC) == c.target) mem_writew(ts + 0xC, c.targetWas);     // (the pilot's own target back)
}
}  // namespace

int priv_ship_tractor_station(Bit16u ship) {
    PhysPt ln[8];
    const int n = ship ? ship_launchers(ship, ln, 8) : 0;
    for (int i = 0; i < n; i++) {
        if (mem_readb(ln[i] + 6) == kLauncherTractor) return mem_readb(ln[i] + 8);
    }
    return -1;
}

// A copy's missile (the user, 2026-12-18: "take on missiles if possible.  It may be ok to draw them as dumbfires since
// for a lot of these scenarios they can simply proceed ahead as long as they explode at the right times"): another
// machine's ship launched one, and its copy here launches one too, by the game's launcher routine (seg120:03E5, what
// the launcher's button does from the pilot's seat: the chosen launcher's node at the weapons' +0x2C, the missile's at
// +0x30; the launcher whole, seg068:01E0, its refire done, +0x13 against +0xF, a missile left, the missile's +0x25 --
// or the game's own "missiles never run out", ds:13ED), on the ship's target (its targeting system's +0xC).  For the
// call the seat is the pilot's, the target ours here of the original's, the never-run-out byte set and the refire
// counted done; afterwards all as it was.  The missile is the game's own, its shooter the copy, so what it hits takes
// nothing (priv_session_hit: a copy's shot is harmless; the owner's game decided).
namespace {
struct MissileCall { Bit16u ship, target, targetWas; Bit8u seat, never; bool active; } g_missileCall;
enum { kNeverRunOut = 0x13ED };
bool launcher_and_missile(Bit16u ship, PhysPt *launcher, PhysPt *missile) {
    const PhysPt w = ship_weapons(ship);
    if (!w) return false;
    PhysPt ln = 0, ms = 0;
    for (int which = 0; which < 2; which++) {
        Bit16u off = 0, seg = 0;
        if (mem_readw_checked(w + 0x2C + 4 * which, &off) || mem_readw_checked(w + 0x2E + 4 * which, &seg) || !seg) return false;
        const PhysPt node = ((PhysPt)seg << 4) + off;
        if (mem_readw_checked(node + 4, &off) || mem_readw_checked(node + 6, &seg) || !seg) return false;
        (which ? ms : ln) = ((PhysPt)seg << 4) + off;
    }
    *launcher = ln;
    *missile = ms;
    return true;
}
void missile_before(int tag) {
    MissileCall &c = g_missileCall;
    const Bit16u ship = (Bit16u)tag;
    const PhysPt w = ship_weapons(ship), ts = ship_targeting(ship);
    c.seat = mem_readb(w + kWeaponsSeat);
    mem_writeb(w + kWeaponsSeat, 0);
    c.targetWas = ts ? mem_readw(ts + 0xC) : 0;
    if (ts) mem_writew(ts + 0xC, c.target);
    c.never = priv_r8(kNeverRunOut);
    priv_w8(kNeverRunOut, 1);
    PhysPt ln, ms;
    if (launcher_and_missile(ship, &ln, &ms) && (Bit32s)mem_readd(ln + 0x13) < (Bit32s)mem_readd(ln + 0xF)) mem_writed(ln + 0x13, mem_readd(ln + 0xF));
    c.active = true;
}
void missile_after(Bit16u ship) {
    MissileCall &c = g_missileCall;
    if (!c.active) return;
    c.active = false;
    priv_w8(kNeverRunOut, c.never);
    if (!priv_ship_is_alive(ship)) return;
    const PhysPt w = ship_weapons(ship), ts = ship_targeting(ship);
    if (w) mem_writeb(w + kWeaponsSeat, c.seat);
    if (ts && mem_readw(ts + 0xC) == c.target) mem_writew(ts + 0xC, c.targetWas);
}
void missile_done(int tag, Bit16u ax, Bit16u dx) {
    (void)ax; (void)dx;
    missile_after((Bit16u)tag);
}
void missile_cancel(int tag) {
    missile_after((Bit16u)tag);
}
}  // namespace

bool priv_ship_launch_missile(Bit16u ship, Bit16u target) {
    if (!ship || !priv_ship_is_alive(ship) || !ship_targeting(ship) || g_calls.size() >= 8) return false;
    PhysPt ln, ms;
    if (!launcher_and_missile(ship, &ln, &ms)) return false;
    if (mem_readb(ln + 6) != 0x32 && mem_readb(ln + 6) != 0x33) return false;     // (a missile's or a torpedo's launcher)
    const Bit16u off = priv_r16((Bit16u)(ship + kShipWeapons)), seg = priv_r16((Bit16u)(ship + kShipWeapons + 2));
    if (!seg) return false;
    for (size_t i = 0; i < g_calls.size(); i++) {
        if (g_calls[i].before == missile_before) return false;          // (one a frame: its state is one)
    }
    PrivCall c;
    c.para = kSeg120;
    c.off = kFireLaunchers;
    c.args.push_back(off);
    c.args.push_back(seg);
    c.args.push_back(kScene);
    c.guardObj = ship;
    c.guardVtable = kShipVtable;
    c.guardModelOff = priv_r16((Bit16u)(ship + 0x56));
    c.guardModelSeg = priv_r16((Bit16u)(ship + 0x58));
    c.guardArgs = weapons_args_ok;
    c.before = missile_before;
    c.done = missile_done;
    c.cancel = missile_cancel;
    c.tag = ship;
    g_missileCall.ship = ship;
    g_missileCall.target = target;
    g_missileCall.active = false;
    return queue_call(c);
}

int priv_scene_missiles(Bit16u out[], int cap) { return scene_objects(out, cap, kMissileVtable); }

// !privmisstest[=<seconds>]: the nearest copy of another machine's ship within 5 km launches a missile at our ship by
// priv_ship_launch_missile (a test aid: its launcher and missile records logged, then every missile of the scene for
// that long, each new one's bytes once, all of them each second)
namespace {
void missile_test_frame() {
    const double now = PIC_FullIndex();
    if (g_missTestAsk) {
        g_missTestAsk = false;
        Bit16u ships[48];
        const int n = priv_scene_ships(ships, 48);
        Bit32s own[3];
        priv_player_pos(own);
        Bit16u best = 0;
        double bd = 5000.0 * 5000.0;
        for (int i = 0; i < n; i++) {
            if (!priv_session_is_puppet(ships[i], 0) || !priv_ship_is_alive(ships[i])) continue;
            Bit32s p[3];
            priv_ship_pos(ships[i], p);
            double d2 = 0;
            for (int k = 0; k < 3; k++) { const double d = (p[k] - (double)own[k]) / 256.0; d2 += d * d; }
            if (d2 < bd) { bd = d2; best = ships[i]; }
        }
        if (!best) {
            wclog(1, "Privateer: misstest: no copy within 5 km");
        } else {
            const PhysPt w = ship_weapons(best);
            PhysPt ln = 0, ms = 0;
            const bool have = launcher_and_missile(best, &ln, &ms);
            std::string a, b;
            for (int j = 0; have && j < 0x40; j++) { char h[4]; snprintf(h, 4, "%02X ", mem_readb(ln + j)); a += h; snprintf(h, 4, "%02X ", mem_readb(ms + j)); b += h; }
            wclog(1, "Privateer: misstest: copy ds:%04X (%s) %.0f m off, weapons %05X seat %d, launcher %05X: %s; missile %05X: %s", best,
                  priv_ship_cast_name(best).c_str(), sqrt(bd), (unsigned)w, w ? mem_readb(w + 0x3F) : -1, (unsigned)ln, a.c_str(), (unsigned)ms, b.c_str());
            wclog(1, "Privateer: misstest: launch queued: %d", (int)priv_ship_launch_missile(best, priv_player_ship()));
        }
    }
    if (now > g_missTestUntil) return;
    {
        // (and the bolts of the scene's other ships: each new one's way against its shooter's nose -- a turret's leaves
        // off the nose)
        static std::vector<Bit16u> boltsSeen;
        Bit16u bl[96];
        const int nb = all_bolts(bl, 96);
        std::vector<Bit16u> now2;
        for (int i = 0; i < nb; i++) {
            now2.push_back(bl[i]);
            if (std::find(boltsSeen.begin(), boltsSeen.end(), bl[i]) != boltsSeen.end()) continue;
            const Bit16u vt = priv_r16(bl[i]);
            const Bit16u sh = priv_r16((Bit16u)(bl[i] + (vt == kBoltVtable ? kBoltShooter : kBolt2Shooter)));
            if (!sh || sh == priv_player_ship()) continue;
            Bit32s p[3], v[3], m[9];
            priv_bolt_motion(bl[i], p, v);
            priv_ship_matrix(sh, m);
            const double vl = sqrt((double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2]), fl = sqrt((double)m[3] * m[3] + (double)m[4] * m[4] + (double)m[5] * m[5]);
            const double c = vl > 0 && fl > 0 ? (v[0] * (double)m[3] + v[1] * (double)m[4] + v[2] * (double)m[5]) / (vl * fl) : 2;
            wclog(1, "Privateer: misstest: a bolt (vtable %04X) of ds:%04X (%s): %.0f m/s, its way against the nose %.2f", vt, sh, priv_ship_cast_name(sh).c_str(), vl / 256.0, c);
        }
        boltsSeen = now2;
    }
    static std::vector<Bit16u> seen;
    static double saidAt = -1e9;
    Bit16u m[16];
    const int nm = priv_scene_missiles(m, 16);
    const bool second = now - saidAt >= 1000;
    if (second) saidAt = now;
    for (int i = 0; i < nm; i++) {
        const bool known = std::find(seen.begin(), seen.end(), m[i]) != seen.end();
        Bit32s p[3];
        priv_ship_pos(m[i], p);
        if (!known) {
            if (seen.size() > 64) seen.clear();
            seen.push_back(m[i]);
            std::string h;
            for (int j = 0; j < 0x70; j += 2) { char x[6]; snprintf(x, 6, "%04X ", priv_r16((Bit16u)(m[i] + j))); h += x; }
            wclog(1, "Privateer: misstest: a new missile ds:%04X, shooter ds:%04X (%s): %s", m[i], priv_r16((Bit16u)(m[i] + kBolt2Shooter)),
                  priv_ship_cast_name(priv_r16((Bit16u)(m[i] + kBolt2Shooter))).c_str(), h.c_str());
        }
        if (second || !known) {
            Bit32s own[3];
            priv_player_pos(own);
            wclog(1, "Privateer: misstest: missile ds:%04X at %d, %d, %d m (ours %d, %d, %d)", m[i], p[0] / 256, p[1] / 256, p[2] / 256, own[0] / 256, own[1] / 256, own[2] / 256);
        }
    }
}
}  // namespace


bool priv_tractor_station(int station, Bit16u target) {
    const Bit16u ship = priv_r16(kPlayerShip);
    if (!ship || !priv_ship_is_alive(ship) || station < 1 || station > 2 || !target || g_calls.size() >= 8) return false;
    if (priv_ship_tractor_station(ship) != station || !ship_targeting(ship)) return false;
    const Bit16u off = priv_r16((Bit16u)(ship + kShipWeapons)), seg = priv_r16((Bit16u)(ship + kShipWeapons + 2));
    if (!seg) return false;
    for (size_t i = 0; i < g_calls.size(); i++) {
        if (g_calls[i].before == tractor_before) return false;          // (one a frame, as the button's)
    }
    PrivCall c;
    c.para = kSeg120;
    c.off = kFireLaunchers;
    c.args.push_back(off);
    c.args.push_back(seg);
    c.args.push_back(kScene);
    c.guardObj = ship;
    c.guardVtable = kShipVtable;
    c.guardModelOff = priv_r16((Bit16u)(ship + 0x56));
    c.guardModelSeg = priv_r16((Bit16u)(ship + 0x58));
    c.guardArgs = weapons_args_ok;
    c.before = tractor_before;
    c.done = tractor_done;
    c.tag = ship;
    g_tractorCall.station = station;
    g_tractorCall.target = target;
    return queue_call(c);
}

// The ship's energy object (far at the ship's +0x52, vtable 0x19FA: seg049:0198 reads its +0xC, the guns' pool now,
// 256 to a point; its +0xA the pool's size in points: 130 on the user's Centurion, measured full and firing) and the
// damage model's shields (+0x31 + 6q now, 256 to a point; +0x10 + 2q each quadrant's size in points).
int priv_ship_power(int kind, int points) {
    const Bit16u ship = priv_r16(kPlayerShip);
    if (!ship || !priv_ship_is_alive(ship)) return 0;
    const Bit16u eoff = priv_r16((Bit16u)(ship + kShipEnergy)), eseg = priv_r16((Bit16u)(ship + kShipEnergy + 2));
    const PhysPt model = ship_model(ship);
    if (!eseg || !model) return 0;
    const PhysPt e = ((PhysPt)eseg << 4) + eoff;
    Bit16u vt = 0, emax = 0;
    if (mem_readw_checked(e, &vt) || vt != kEnergyVtable || mem_readw_checked(e + 0xA, &emax)) return 0;
    Bit32s energy = (Bit32s)mem_readd(e + 0xC);
    const Bit32s energyMax = (Bit32s)emax << 8;
    Bit32s sh[4], cap[4];
    Bit64s total = 0;
    for (int q = 0; q < 4; q++) {
        sh[q] = (Bit32s)mem_readd(model + kModelShield + 6 * q);
        cap[q] = (Bit32s)mem_readw(model + 0x10 + 2 * q) << 8;
        if (sh[q] < 0) sh[q] = 0;
        total += sh[q];
    }
    Bit32s moved = 0;
    if (kind == 1) {
        // (every quadrant the same, the sum kept: the remainder of the division to the first quadrants, a unit each)
        const Bit32s each = (Bit32s)(total / 4);
        int rest = (int)(total % 4);
        for (int q = 0; q < 4; q++) {
            const Bit32s v = each + (rest-- > 0 ? 1 : 0);
            if (abs(v - sh[q]) > moved) moved = abs(v - sh[q]);
            sh[q] = v;
        }
    } else if (kind == 2) {
        Bit64s want = (Bit64s)points << 8;
        if (want > energyMax - energy) want = energyMax - energy;
        if (want > total) want = total;
        if (want <= 0) return 0;
        Bit64s left = want;
        for (int q = 0; q < 4; q++) {           // (each quadrant its share of what it holds; the rounding's rest below)
            const Bit32s take = (Bit32s)(want * sh[q] / total);
            sh[q] -= take;
            left -= take;
        }
        for (int q = 0; q < 4 && left > 0; q++) {
            const Bit32s take = (Bit32s)(left < sh[q] ? left : sh[q]);
            sh[q] -= take;
            left -= take;
        }
        moved = (Bit32s)(want - left);
        energy += moved;
    } else if (kind == 3) {
        Bit64s room = 0;
        for (int q = 0; q < 4; q++) room += cap[q] > sh[q] ? cap[q] - sh[q] : 0;
        Bit64s want = (Bit64s)points << 8;
        if (want > energy) want = energy;
        if (want > room) want = room;
        if (want <= 0) return 0;
        Bit64s left = want;
        while (left > 0) {                      // (the emptiest quadrant with room first, a point at a time)
            int low = -1;
            for (int q = 0; q < 4; q++) if (sh[q] < cap[q] && (low < 0 || sh[q] < sh[low])) low = q;
            if (low < 0) break;
            Bit32s give = (Bit32s)(left < 256 ? left : 256);
            if (give > cap[low] - sh[low]) give = cap[low] - sh[low];
            sh[low] += give;
            left -= give;
        }
        moved = (Bit32s)(want - left);
        energy -= moved;
    } else {
        return 0;
    }
    for (int q = 0; q < 4; q++) mem_writed(model + kModelShield + 6 * q, (Bit32u)sh[q]);
    if (kind != 1) mem_writed(e + 0xC, (Bit32u)energy);
    return moved >> 8;
}

// The ship's hold (the cargo system, far at the ship's +0x5E, "CARGO" at its +0x17; measured on the user's Centurion: its
// +0x20 the credits, +0x24 the hold's size in units, +0x28 the units in it -- 50 of 50, 0 after X; the records' list at +2)
bool priv_ship_hold(int *used, int *room) {
    const Bit16u ship = priv_r16(kPlayerShip);
    const Bit16u off = ship ? priv_r16((Bit16u)(ship + kShipCargo)) : 0, seg = ship ? priv_r16((Bit16u)(ship + kShipCargo + 2)) : 0;
    if (!seg) return false;
    const PhysPt c = ((PhysPt)seg << 4) + off;
    Bit8u name[5];
    for (int i = 0; i < 5; i++) if (mem_readb_checked(c + 0x17 + i, &name[i])) return false;
    if (memcmp(name, "CARGO", 5) != 0) return false;
    if (used) *used = mem_readw(c + 0x28);
    if (room) *room = mem_readw(c + 0x24);
    return true;
}

bool priv_ship_set_energy(Bit32s v) {
    const Bit16u ship = priv_r16(kPlayerShip);
    const Bit16u eoff = ship ? priv_r16((Bit16u)(ship + kShipEnergy)) : 0, eseg = ship ? priv_r16((Bit16u)(ship + kShipEnergy + 2)) : 0;
    if (!eseg) return false;
    const PhysPt e = ((PhysPt)eseg << 4) + eoff;
    Bit16u vt = 0, emax = 0;
    if (mem_readw_checked(e, &vt) || vt != kEnergyVtable || mem_readw_checked(e + 0xA, &emax)) return false;
    if (v < 0) v = 0;
    if (v > ((Bit32s)emax << 8)) v = (Bit32s)emax << 8;
    mem_writed(e + 0xC, (Bit32u)v);
    return true;
}

Bit32s priv_ship_energy(Bit32s *max) {
    const Bit16u ship = priv_r16(kPlayerShip);
    const Bit16u eoff = ship ? priv_r16((Bit16u)(ship + kShipEnergy)) : 0, eseg = ship ? priv_r16((Bit16u)(ship + kShipEnergy + 2)) : 0;
    if (!eseg) return -1;
    const PhysPt e = ((PhysPt)eseg << 4) + eoff;
    Bit16u vt = 0, emax = 0;
    if (mem_readw_checked(e, &vt) || vt != kEnergyVtable || mem_readw_checked(e + 0xA, &emax)) return -1;
    if (max) *max = (Bit32s)emax << 8;
    return (Bit32s)mem_readd(e + 0xC);
}

// The player's ship's jump drive (measured, 2026-11-30, !privjdrv: a far object of vtable 0x239D at the ship's +0x62, made
// from PLAYTYPE.IFF's FORM JDRV, its +0xC the jumps left -- 6 at a base, one less a jump).  At least `n` jumps left;
// the jumps left before, -1 no drive.
int priv_ship_jump_fuel_atleast(int n) {
    const Bit16u ship = priv_r16(kPlayerShip);
    const Bit16u off = ship ? priv_r16((Bit16u)(ship + 0x62)) : 0, seg = ship ? priv_r16((Bit16u)(ship + 0x64)) : 0;
    if (!seg) return -1;
    const PhysPt d = ((PhysPt)seg << 4) + off;
    Bit16u vt = 0, left = 0;
    if (mem_readw_checked(d, &vt) || vt != 0x239D || mem_readw_checked(d + 0xC, &left)) return -1;
    if ((Bit16s)left < n) mem_writew(d + 0xC, (Bit16u)n);
    return (Bit16s)left;
}

int priv_ship_comm_take(Bit16u ship) {
    const Bit16u ctl = ship ? priv_ship_controller(ship) : 0;
    if (!ctl) return -1;
    const Bit16u v = priv_r16((Bit16u)(ctl + kCtlComm + 6));
    if (v == 0xFFFF) return -1;
    priv_w16((Bit16u)(ctl + kCtlComm + 6), 0xFFFF);
    return v;
}

void priv_ship_comm_put(Bit16u ship, int msg) {
    const Bit16u ctl = ship ? priv_ship_controller(ship) : 0;
    if (ctl && msg >= 0 && msg < 0xFFFF) priv_w16((Bit16u)(ctl + kCtlComm + 6), (Bit16u)msg);
}

bool priv_comm_line(Bit16u *speaker, std::string *text) {
    const Bit16u str = priv_r16((Bit16u)(kComm + 0xC));
    text->clear();
    for (int i = 0; str && i < 120; i++) {
        const Bit8u c = priv_r8((Bit16u)(str + i));
        if (!c) break;
        if (c < 32 || c >= 127) { text->clear(); break; }
        *text += (char)c;
    }
    *speaker = priv_r16(kComm);
    return !text->empty();
}

void priv_copy_bolt_forget(Bit16u bolt) {
    g_copyBolts.erase(std::remove(g_copyBolts.begin(), g_copyBolts.end(), bolt), g_copyBolts.end());
}
bool priv_copy_bolt(Bit16u hitter) {
    return hitter && std::find(g_copyBolts.begin(), g_copyBolts.end(), hitter) != g_copyBolts.end();
}

namespace { int g_tapKey = -1; double g_tapAt; bool g_tapDown, g_tapNow; }
void priv_tap_key(int kbdKey) {
    if (g_tapKey >= 0) return;
    g_tapKey = kbdKey;
    g_tapDown = false;
}
bool priv_tapping() { return g_tapNow; }
// (from the tick: pressed, and let go 120 ms later)
static void tap_step() {
    if (g_tapKey < 0) return;
    const double now = PIC_FullIndex();
    g_tapNow = true;
    if (!g_tapDown) {
        KEYBOARD_AddKey((KBD_KEYS)g_tapKey, true);
        g_tapDown = true;
        g_tapAt = now;
    } else if (now - g_tapAt > 120 || now < g_tapAt) {
        KEYBOARD_AddKey((KBD_KEYS)g_tapKey, false);
        g_tapKey = -1;
    }
    g_tapNow = false;
}

}  // namespace wc

void wc_fprof_hook(Bit32u ip, bool handled) {
    auto &c = wc::g_fpHooks[((Bit32u)(Bit16u)SegValue(cs) << 16) | (ip & 0xffff)];
    c.first++;
    if (handled) c.second++;
}

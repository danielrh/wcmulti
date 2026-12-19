/*
 *  Privateer's crew (wcnet_priv.h, docs/privateer.md section 30): one ship flown by its pilot with the room's other
 *  players in its turrets.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <map>
#include "wcnet_priv.h"
#include "wcnet_log.h"
#include "pic.h"
#include "dos_inc.h"
#include "dos_system.h"
#include "regs.h"
#include "mem.h"
#include "keyboard.h"
#include "cpu.h"
#include <math.h>
#include <algorithm>
#include <vector>
#include <deque>

bool GFX_DumpLastFrame(const char *path);     // (src/gui/sdlmain.cpp: the window's last picture)

namespace wc {

namespace {

struct OpenFile { std::string name; bool created; unsigned read, written; };
std::map<Bit16u, OpenFile> g_files;         // the open files we follow, by handle entry
int g_fileLog = -1;                         // PRIVFILELOG=1: every file of the game's opened, read, written (a rig's aid)

bool file_log() {
    if (g_fileLog < 0) {
        const char *e = getenv("PRIVFILELOG");
        g_fileLog = e && atoi(e) ? 1 : 0;
    }
    return g_fileLog == 1;
}

// The ship a gunner's flight is flown in: the pilot's, not the gunner's own.  The game writes its ship to PLAYTYPE.IFF
// (an IFF FORM REAL: guns, launchers, shields, armour, the hold and the credits) at every launch, the flight reads the
// file back at once, and the landing reads it once more for the base (measured, PRIVFILELOG=1: created and written in
// pieces; opened and read whole; in flight nothing; at the landing opened and read whole).  The hull it is flown as is
// a byte of the game's data (ds:655E beside the credits at ds:655A: 0 Tarsus, 1 Orion, 2 Centurion, 3 Galaxy; another
// hull's file with the wrong byte is the game's error 6482).  So for a gunner's flight the pilot's file is written over
// the game's before the flight's read, with the pilot's hull byte, and the gunner's own file and byte are put back
// before the landing's read: its ship, hold and credits are its own again at the base.
enum { kHullByte = 0x655E, kCredits = 0x655A, kBaseByte = 0x6556, kBaseSystemByte = 0x6557 };
enum Phase { PHASE_BASE, PHASE_WRITTEN, PHASE_LAUNCH, PHASE_FLIGHT };
struct Ship {
    std::vector<Bit8u> file;
    int hull;
    Ship() : hull(-1) {}
};
Ship g_pilot;                               // the pilot's ship as last told (or a rig's: PRIVCREWTYPE=<file>:<hull>)
Ship g_own;                                 // ours, as the game wrote it at this launch
Phase g_phase = PHASE_BASE;
Bit8u g_drive = 2;                          // the drive PLAYTYPE.IFF is on (the game's own directory)
bool g_ownFlight;                           // this flight is flown in our own ship (no pilot's ship was known at its launch)
Bit32u g_farDump[2];
enum { kPowerStep = 10 };                   // points of power a press of Enter or Tab moves
int g_powerLocal;                           // (a crew member's) the move to make on our own copy at the next frame
std::vector<std::pair<int, int> > g_powerAsked;     // (the pilot's) seat, kind: the crew's moves to make at the next frame
int g_rigJump;
bool g_rigJumpAsked;
bool g_jdrvAsked;
int g_jdrvSet = -1;
double g_commKeyAt = -1e9;                  // (a crew member's) a digit pressed in flight, when
int g_role, g_turret;                       // the room's word: 1 the pilot, 2 a gunner in that turret
Ship g_mine;                                // (the pilot's side) our ship as the game wrote it at our last launch
unsigned g_mineSerial;
unsigned g_pilotSerial;
// The pilot as the room tells of it (a gunner's side).
struct PilotNow {
    bool known, flying;
    std::string system;
    int systemId;
    int base, baseSystem;       // the base it is at or launched from (the game's two bytes), -1 not told
    std::vector<int> path;      // the systems it has flown through since that launch, the launch's first
    bool state;
    double at;
    std::string stateSystem;
    double pos[3], vel[3];
    Bit32s m[9], armor[4], shield[4];
    bool damage, destroyed;
    Bit32s energy;              // the guns' pool as its last state said (x 256; -1 not told: an older pilot's build)
    Bit32u clockMs;             // the stamp of its last state (its clock), and when we had it (ours); 0 not told
    double clockAt;
    bool energyNew;             // ... not yet put in our copy
    double flyingSince;         // when we first heard it flying (this flight of its), -1 not flying
    PilotNow() : known(false), flying(false), systemId(0), base(-1), baseSystem(-1), state(false), at(-1e9), damage(false), destroyed(false),
                 energy(-1), energyNew(false), clockMs(0), clockAt(-1e9), flyingSince(-1) {}
} g_pilotNow;
// (the pilot's side) where we are: the base we are at or launched from, the systems flown through since.
struct OwnWay {
    int base, baseSystem;
    std::vector<int> path;
    OwnWay() : base(-1), baseSystem(-1) {}
} g_way;
int g_ownBase = -1, g_ownBaseSystem = -1;   // (a gunner's) our own base's two bytes, kept while a launch from the pilot's is tried
// A gunner's launch held at the pad until its pilot flies (the user, 2026-11-30: "when a player launched 2 seconds after
// the main hero hey "crashed into" the main hero and died ... could we prevent launch until the system is in a godo
// state"): the launch's first file call (PLAYTYPE.IFF created) is made again and again, the game waiting at the pad,
// until the pilot has flown kPilotSettledMs with its ship told -- then the launch goes on, into the pilot's ship.  Esc,
// or kLaunchWaitMs, lets it go on as it is: our own ship, put back at the pilot's base at once.
bool g_atBase;                              // the base's ship built since our last flight (stub273): a launch can be next
double g_launchWaitSince = -1, g_launchToldAt = -1e9;
bool g_launchWaitEsc;
enum { kPilotSettledMs = 3000, kLaunchWaitMs = 180000, kLaunchToldEveryMs = 5000 };
// A gunner's flight.
struct Flight {
    Bit16u ship;
    double since, viewAt, jumpAt, landAt, toldAt;
    bool joined, firing, killed;
    bool seated;                // our turret's view was taken once this flight
    int systemId;
    int seat;                   // the turret we man on this ship (1, 2), 0 none: a passenger
    int bolts;                  // our own bolts in the scene at the last frame
    unsigned shots;             // our turret's volleys this flight
    bool tractorKey;            // B held (the crew's tractor key: Enter is the crew's power key)
    bool tractorPressed;        // ... pressed since the last frame
    bool tractorButton;         // the launcher's button held (the control record's bit 2: a stick's or the mouse's)
    double tractorToldAt;       // (the notice of a turret without the tractor, once in a while)
    std::vector<Bit16u> ownBolts;   // our bolts at the last frame (a new one is a volley's)
    std::deque<PrivVolleyData> volleys; // our last volleys, as our game made them (told to the pilot's game)
    bool volleyNew;             // ... one since the last report: reported at once
} g_flight;
// The gunners' turrets as their games tell them (the pilot's side).
struct TurretNow {
    double at;
    Bit32s yaw, pitch, m[9];
    bool fire;
    unsigned shots, shown;      // its volleys as it counts them, and those shown here
    bool counted;
    bool tractor;               // its tractor beam held, on the pod of ours tractorId
    Bit32u tractorId;
    std::deque<PrivVolleyData> volleys; // its volleys as its game made them (by seq; at: by our clock)
} g_turrets[3];
// (the pilot's side) a crew member's beam on a pod of ours, and our pods as the last frame had them: one gone is told to
// the crew -- aboard (the hold's units up) or lost -- whoever's beam it was
struct Tractoring { Bit16u pod; double at; int seat; } g_tractoring = { 0, -1e9, 0 };
std::vector<Bit16u> g_podsWere;
int g_holdWas = -1;
int g_turretTurn;

bool read_whole(Bit8u drive, const char *fullname, std::vector<Bit8u> &out) {
    DOS_File *f = NULL;
    char name[DOS_PATHLENGTH];
    strcpy(name, fullname);
    out.clear();
    if (drive >= DOS_DRIVES || !Drives[drive] || !Drives[drive]->FileOpen(&f, name, OPEN_READ) || !f) return false;
    f->AddRef();                // (a local file is closed only by its last holder)
    Bit8u buf[4096];
    Bit16u n = sizeof(buf);
    if (f->Read(buf, &n)) out.assign(buf, buf + n);
    f->Close();
    delete f;
    return !out.empty();
}

bool write_whole(Bit8u drive, const char *fullname, const std::vector<Bit8u> &in) {
    DOS_File *f = NULL;
    char name[DOS_PATHLENGTH];
    strcpy(name, fullname);
    if (in.empty() || drive >= DOS_DRIVES || !Drives[drive] || !Drives[drive]->FileCreate(&f, name, 0) || !f) return false;
    f->AddRef();
    Bit16u n = (Bit16u)in.size();
    const bool ok = f->Write(const_cast<Bit8u *>(&in[0]), &n) && n == in.size();
    f->Close();
    delete f;
    return ok;
}

void rig_ship_file() {
    static bool looked;
    if (looked) return;
    looked = true;
    const char *e = getenv("PRIVCREWTYPE");
    if (!e || !*e) return;
    std::string path = e;
    const size_t c = path.rfind(':');
    if (c == std::string::npos) return;
    g_pilot.hull = atoi(path.c_str() + c + 1);
    path.resize(c);
    if (FILE *f = fopen(path.c_str(), "rb")) {
        Bit8u buf[4096];
        const size_t n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        g_pilot.file.assign(buf, buf + n);
        wclog(1, "Privateer: crew: a rig's pilot ship %s, %u bytes, hull %d", path.c_str(), (unsigned)n, g_pilot.hull);
    }
}

bool rig_gunner() {
    rig_ship_file();
    return getenv("PRIVCREWTYPE") != NULL;
}
// This launch is a gunner's into the pilot's ship: the pilot flies (its ship told at its launch), or a rig's file.
bool gunner() {
    if (rig_gunner()) return true;
    return g_role == 2 && g_pilotNow.known && g_pilotNow.flying;
}


// (a rig's: who opens or creates it -- the far return addresses up the frames, as paragraphs from the program's load)
void log_callers(const char *what, const char *fullname) {
    char line[400];
    int at = snprintf(line, sizeof(line), "Privateer: file %s %s from", fullname, what);
    Bit16u bp = reg_bp;
    const PhysPt stack = SegPhys(ss);
    for (int i = 0; i < 14 && at < (int)sizeof(line) - 12; i++) {
        const Bit16u ip = mem_readw(stack + (Bit16u)(bp + 2)), cs = mem_readw(stack + (Bit16u)(bp + 4));
        at += snprintf(line + at, sizeof(line) - at, " %04X:%04X", (Bit16u)(cs - priv_load_seg()), ip);
        const Bit16u next = mem_readw(stack + bp);
        if (next <= bp) break;
        bp = next;
    }
    wclog(1, "%s", line);
}

// The pilot's loop: !privsoakpilot=<jumps>:<most seconds of a wait>:<seed>[:tough][:to=<system>]
struct JumpLoop {
    bool on, tough;
    int want, maxWait, to;
    unsigned rng;
    int made, fails;
    enum State { LAUNCH, AUTO, ESCAPE, APPROACH, STOPPING, JUMPING, WAITING, DONE } state;
    int autoTries, escapes;
    bool fuel;                      // (:fuel -- the jump drive given a jump before each J: more jumps than its six a cycle)
    int minWait;                    // (:min=<s> -- the shortest wait)
    double fightSince, retryAt;     // (J kept from jumping by hostile ships: since when; the next J not before)
    double commAt;                  // (the next talk: C, a ship, message 4)
    Bit32s lastPos[3];              // (our place at the last frame, while stopping: its speed)
    int talks;
    bool burning;
    Bit32s autoFrom[3];
    int system;                 // the system J was pressed in
    double at, waitUntil, frameAt, toughAt;
    Bit32s hold[3];
    Bit32s armor0[4], shield0[4];
    bool haveArmor;
    int restores;
    Bit16u ship;
} g_jl;

unsigned jl_rand() {
    g_jl.rng = g_jl.rng * 1103515245u + 12345u;
    return (g_jl.rng >> 8) & 0xFFFFFF;
}

void jl_state(JumpLoop::State s, double now) { g_jl.state = s; g_jl.at = now; }
void jl_burner(bool on) {
    if (on == g_jl.burning) return;
    KEYBOARD_AddKey(KBD_tab, on);
    g_jl.burning = on;
}

// The soak's keys, pressed as the keyboard presses them (the crew's key filter sees them as a player's): each held
// 100 ms, one at a time, in order; at most 16 waiting (the list's cap)
struct SoakKey { int key; double at; };
std::deque<SoakKey> g_soakKeys;
int g_soakKeyDown = -1;
double g_soakKeyUpAt;
void soak_key(int key, double at) {
    if (g_soakKeys.size() < 16) g_soakKeys.push_back(SoakKey{ key, at });
}
bool soak_keys_busy() { return !g_soakKeys.empty() || g_soakKeyDown >= 0; }
void soak_keys_step() {
    const double now = PIC_FullIndex();
    if (g_soakKeyDown >= 0) {
        if (now >= g_soakKeyUpAt || now < g_soakKeyUpAt - 1000) {
            KEYBOARD_AddKey((KBD_KEYS)g_soakKeyDown, false);
            g_soakKeyDown = -1;
        }
        return;
    }
    if (g_soakKeys.empty() || now < g_soakKeys.front().at) return;
    g_soakKeyDown = g_soakKeys.front().key;
    g_soakKeys.pop_front();
    KEYBOARD_AddKey((KBD_KEYS)g_soakKeyDown, true);
    g_soakKeyUpAt = now + 100;
}

// (a Galaxy turret's pitch limits as the soak's log saw them: the sight stops there)
const Bit32s kTurretPitchMin = -2560, kTurretPitchMax = 12800;
// A gunner's bot: !privsoakgunner[=off] -- the turret turned by the stick (the page's, as a pad's) round and round until a
// ship (any but ours) within 10 km comes within 25 degrees of its sight, then held on it, led, the guns fired when it is
// within 3 degrees and 8 km (the ships about a jump point pass at 4-7 km: fired at only within 3 km, none was); another found when it dies, goes past 12 km or 90 degrees off, or the sight cannot be
// brought onto it (a turret's limits: 4 s at 20 degrees or more off -- then it is left alone for 15 s)
struct GunBot {
    bool on, firing;
    Bit16u target;
    Bit32s last[3];
    double lastAt, toldAt, spinSince;
    unsigned found, volleysAt;
    double sx, sy;
    double stuckSince;          // (the sight 20 degrees or more off it since then: out of the turret's reach)
    Bit16u skip[4];             // ... such ships left alone for a while
    double skipUntil[4];
    double burstUntil, nextBurst, nextT;  // (random bursts while searching; T pressed every 3-6 s)
    unsigned rng;
    // =steady, for pictures (as !privturn's steady pilot): the target's speed for the lead smoothed (0.3 s), the stick
    // let go within 1.5 degrees of the lead and eased (0.12 s) rather than set anew each frame
    bool steady;
    double vel[3], frameAt;
    // =assist (steady too, for the crew's picture -- the user, 2026-12-06: "the galaxy turret can tilt forward so the blasts
    // seek similarly to the main host's view ... both players collaborating on shooting the same target"): the target is
    // the hostile nearest the ship's nose (the pilot's), and with none the sight is held along the nose
    bool assist;
    // (assist: the sight pinned at a pitch limit, still off its aim -- the Galaxy's turret is mounted tilted, so a way it
    // cannot pitch to may be reached by turning: the sight turned one way while easing off the limit, the other way when
    // that made it worse)
    int escapeDir;
    double escapeAt, escapeOff;
} g_bot;
unsigned bot_rand() {
    g_bot.rng = g_bot.rng * 1103515245u + 12345u;
    return (g_bot.rng >> 8) & 0xFFFFFF;
}

void bot_trigger(bool on) {
    if (on == g_bot.firing) return;
    KEYBOARD_AddKey(KBD_space, on);
    g_bot.firing = on;
}

}  // namespace

// A saved game open (a load writes PLAYTYPE.IFF too, and reads it back)
bool loading_now() {
    for (std::map<Bit16u, OpenFile>::const_iterator k = g_files.begin(); k != g_files.end(); ++k) {
        const std::string &n = k->second.name;
        if (n.size() > 4 && (!strcasecmp(n.c_str() + n.size() - 4, ".SAV") || !strcasecmp(n.c_str() + n.size() - 4, ".PRS"))) return true;
    }
    return false;
}

bool priv_crew_launch_waits(const char *name) {
    if (g_role != 2 || !priv_found() || priv_in_flight() || !g_atBase || g_phase != PHASE_BASE) return false;
    const size_t len = strlen(name);
    if (len < 12 || strcasecmp(name + len - 12, "PLAYTYPE.IFF") != 0 || (len > 12 && name[len - 13] != '\\' && name[len - 13] != ':')) return false;
    if (loading_now()) return false;
    const double now = PIC_FullIndex();
    const PilotNow &p = g_pilotNow;
    const bool ready = p.known && p.flying && !p.destroyed && p.flyingSince >= 0 && now - p.flyingSince >= kPilotSettledMs &&
                       !g_pilot.file.empty() && g_pilot.hull >= 0 && g_pilot.hull <= 3;
    const bool first = g_launchWaitSince < 0;
    if (ready || g_launchWaitEsc || (!first && (now - g_launchWaitSince > kLaunchWaitMs || now < g_launchWaitSince))) {
        if (!first) {
            wclog(1, "Privateer: crew: our launch goes on after %.1f s at the pad (%s)", (now - g_launchWaitSince) / 1000.0,
                  ready ? "the pilot flies" : g_launchWaitEsc ? "Esc: in our own ship, back to the pilot's base" : "waited long enough: in our own ship, back to the pilot's base");
        }
        g_launchWaitSince = -1;
        g_launchWaitEsc = false;
        return false;
    }
    if (first) {
        g_launchWaitSince = now;
        g_launchToldAt = -1e9;
        wclog(1, "Privateer: crew: our launch held at the pad: the pilot %s", !p.known ? "not heard of yet" : !p.flying ? "is at a base" :
              p.destroyed ? "was destroyed" : g_pilot.file.empty() ? "flies, its ship not yet told" : "has only just launched");
    }
    if (now - g_launchToldAt >= kLaunchToldEveryMs) {
        g_launchToldAt = now;
        priv_session_notice("Waiting for your pilot to launch (Esc: stay at the base)");
    }
    // (the wait idles: the rest of the slice given back, as a base's wait for a key is)
    if (CPU_Cycles > 0) {
        CPU_IODelayRemoved += CPU_Cycles;
        CPU_Cycles = 0;
    }
    return true;
}

void priv_file_opening(const char *fullname, Bit8u drive, Bit8u flags) {
    if (!priv_found() || (flags & 3) != 0) return;
    if (file_log() && strcasecmp(fullname, "PLAYTYPE.IFF") == 0) log_callers("opening", fullname);
    if (strcasecmp(fullname, "PLAYSCOR.IFF") == 0 && g_phase == PHASE_WRITTEN) {
        // (a launch reads the pilot's score between writing the ship and reading it; a new pilot's registration and a
        // load write the ship and read it back with nothing between: no flight follows those)
        g_phase = PHASE_LAUNCH;
        return;
    }
    if (strcasecmp(fullname, "PLAYTYPE.IFF") != 0) return;
    g_drive = drive;
    if (g_phase == PHASE_WRITTEN) {
        g_phase = PHASE_BASE;
        if (!g_ownFlight) priv_w8(kHullByte, (Bit8u)g_own.hull);       // (no launch after all)
        if (g_ownBase >= 0) {
            priv_w8(kBaseByte, (Bit8u)g_ownBase);
            priv_w8(kBaseSystemByte, (Bit8u)g_ownBaseSystem);
            g_ownBase = -1;
        }
        g_ownFlight = true;
        return;
    }
    if (g_phase == PHASE_LAUNCH) {
        // the launch: the game has just written its own ship, the flight is about to read it
        g_phase = PHASE_FLIGHT;
        g_flight.ship = 0;
        g_flight.joined = false;
        g_flight.seated = false;
        g_flight.shots = 0;
        g_flight.bolts = 0;
        g_flight.ownBolts.clear();
        g_flight.volleys.clear();
        g_flight.volleyNew = false;
        for (int k = 0; k < 3; k++) g_turrets[k].volleys.clear();
        g_flight.tractorKey = g_flight.tractorButton = g_flight.tractorPressed = false;
        for (int k = 0; k < 3; k++) g_turrets[k].counted = false;
        if (g_role == 1) {
            // (the pilot's: our ship as the game has just written it, for the gunners' flights; our way begins anew)
            g_way.path.clear();
            if (read_whole(drive, fullname, g_mine.file)) {
                g_mine.hull = priv_r8(kHullByte);
                g_mineSerial++;
                wclog(1, "Privateer: crew: our ship for the gunners: hull %d, %u bytes (launch %u)", g_mine.hull, (unsigned)g_mine.file.size(), g_mineSerial);
            }
            return;
        }
        if (g_ownFlight) return;
        g_ownFlight = true;
        if (!read_whole(drive, fullname, g_own.file)) {
            priv_w8(kHullByte, (Bit8u)g_own.hull);
            wclog(1, "Privateer: crew: our own ship's file could not be read: flown as it is");
            return;
        }
        if (const char *dir = getenv("PRIVCREWDUMP")) {             // (a rig's: our own ship's file at each launch)
            static int n;
            char path[512];
            snprintf(path, sizeof(path), "%s/own-%d.iff", dir, ++n);
            if (FILE *o = fopen(path, "wb")) { fwrite(&g_own.file[0], 1, g_own.file.size(), o); fclose(o); }
        }
        if (!write_whole(drive, fullname, g_pilot.file)) {
            priv_w8(kHullByte, (Bit8u)g_own.hull);
            wclog(1, "Privateer: crew: the pilot's ship could not be written over %s: flown in our own", fullname);
            write_whole(drive, fullname, g_own.file);
            return;
        }
        g_ownFlight = false;
        wclog(1, "Privateer: crew: this flight is flown in the pilot's ship (hull %d, %u bytes; ours hull %d, %u bytes, kept)", g_pilot.hull,
              (unsigned)g_pilot.file.size(), g_own.hull, (unsigned)g_own.file.size());
        return;
    }
}

// The game builds the base's ship (ovr273:0000(base ship near, hull, the flight's records far), cdecl far, entered by
// its thunk stub273:0020): for a new pilot and a loaded game from PLAYTYPE.IFF (records 0: ovr269:4B05 reads the
// file), at a landing from the ship just flown (records: ovr269:49F0 takes the guns, the shields and armour, the hold
// and the credits from the flight's objects; it opens the file only to see that it is one).  A gunner's flight was
// flown in the pilot's ship: at its landing the call is turned into the file's kind -- our own ship's file written
// back over PLAYTYPE.IFF, the hull argument and the hull byte our own, the records 0 -- and the base has our own
// ship, hold and credits as they were at the launch (hull byte late or the records kept: the game's error 7022).
void priv_crew_ship_load() {
    g_atBase = true;            // (a new pilot's, a loaded game's, a landing's: a launch may follow)
    const PhysPt sp = SegPhys(ss) + reg_sp;
    const Bit16u self = mem_readw(sp + 4);
    const Bit8u hull = mem_readb(sp + 6);
    const Bit32u records = mem_readd(sp + 8);
    if (file_log()) {
        wclog(1, "Privateer: crew: the base's ship built: object ds:%04X, hull %u, flight records %04X:%04X, from %04X:%04X (%s)", self, hull,
              (Bit16u)(records >> 16), (Bit16u)records, (Bit16u)(mem_readw(sp + 2) - priv_load_seg()), mem_readw(sp), priv_in_flight() ? "in flight" : "not in flight");
    }
    if (g_phase != PHASE_FLIGHT) return;
    g_phase = PHASE_BASE;
    if (g_ownFlight || g_own.file.empty() || !records) return;
    g_ownFlight = true;
    const bool ok = write_whole(g_drive, "PLAYTYPE.IFF", g_own.file);
    if (!ok) {
        wclog(1, "Privateer: crew: landed: OUR OWN SHIP'S FILE COULD NOT BE WRITTEN: the base has the pilot's ship");
        return;
    }
    priv_w8(kHullByte, (Bit8u)g_own.hull);
    mem_writeb(sp + 6, (Bit8u)g_own.hull);
    mem_writed(sp + 8, 0);
    wclog(1, "Privateer: crew: landed: the base's ship is our own again (hull %d, %u bytes)", g_own.hull, (unsigned)g_own.file.size());
}

bool priv_crew_script_item(const std::string &item, double t) {
    if (item.compare(0, 8, "!privw8=") == 0 && priv_found()) {
        // !privw8=<offset>:<value> (hex): a byte of the game's data segment written (a rig's aid)
        unsigned off = 0, v = 0;
        if (sscanf(item.c_str() + 8, "%x:%x", &off, &v) == 2) {
            wclog(1, "key script %.1fs: ds:%04X %02X -> %02X", t, off, priv_r8((Bit16u)off), v);
            priv_w8((Bit16u)off, (Bit8u)v);
        }
        return true;
    }
    if (item == "!privkillme" && priv_found()) {
        // !privkillme: our own ship destroyed (the game's own death; a rig's aid)
        wclog(1, "key script %.1fs: our own ship killed", t);
        if (priv_in_flight()) priv_ship_kill(priv_player_ship());
        return true;
    }
    if (item.compare(0, 9, "!privjump") == 0 && priv_found()) {
        // !privjump[=<system id>]: our ship put at a jump point of the system (the one to that system; the first without)
        // and J pressed, at the next frame (a rig's aid)
        g_rigJump = item.size() > 10 ? atoi(item.c_str() + 10) : 0;
        g_rigJumpAsked = true;
        return true;
    }
    if (item.compare(0, 9, "!privfar=") == 0 && priv_found()) {
        // !privfar=<seg>:<off>:<count> (hex, hex, decimal): far bytes, read at the next frame (a rig's aid); seg "obj"
        // = the far pointer at that offset of the data segment
        unsigned seg = 0, off = 0, n = 32;
        if (item.compare(9, 4, "obj:") == 0) {
            sscanf(item.c_str() + 13, "%x:%u", &off, &n);
            g_farDump[0] = 0x10000 | off;
        } else {
            sscanf(item.c_str() + 9, "%x:%x:%u", &seg, &off, &n);
            g_farDump[0] = ((Bit32u)seg << 4) + off;
            g_farDump[0] |= 0x80000000u;
        }
        g_farDump[1] = n > 96 ? 96 : n;
        return true;
    }
    if (item.compare(0, 9, "!privjdrv") == 0 && priv_found()) {
        // !privjdrv[=<jumps>]: the player's ship's jump drive (a far object of vtable 0x239D) and its two words, at the
        // next frame; with a number its jumps left made that (a rig's: a crew member's empty drive)
        g_jdrvAsked = true;
        g_jdrvSet = item.size() > 10 ? atoi(item.c_str() + 10) : -1;
        return true;
    }
    if (item.compare(0, 15, "!privsoakpilot=") == 0 && priv_found()) {
        // !privsoakpilot=<jumps>:<most seconds of a wait>:<seed>[:tough][:to=<system>]: the soak's pilot (see soak_pilot_frame)
        JumpLoop &j = g_jl;
        j = JumpLoop();
        j.want = 6; j.maxWait = 90; j.rng = 1;
        unsigned seed = 1;
        sscanf(item.c_str() + 15, "%d:%d:%u", &j.want, &j.maxWait, &seed);
        j.rng = seed ? seed : 1;
        j.tough = item.find(":tough") != std::string::npos;
        j.fuel = item.find(":fuel") != std::string::npos;
        const size_t mn = item.find(":min=");
        j.minWait = mn != std::string::npos ? atoi(item.c_str() + mn + 5) : 0;
        if (j.minWait > j.maxWait) j.minWait = j.maxWait;
        const size_t to = item.find(":to=");
        j.to = to != std::string::npos ? atoi(item.c_str() + to + 4) : 0;
        j.on = true;
        j.fightSince = -1;
        j.retryAt = 0;
        j.commAt = 0;
        j.frameAt = PIC_FullIndex();
        jl_state(JumpLoop::LAUNCH, -1);
        wclog(1, "key script %.1fs: the soak's pilot: %d jumps, waits of %d to %d s (seed %u)%s%s%s", t, j.want, j.minWait, j.maxWait, seed,
              j.tough ? ", its armour kept" : "", j.fuel ? ", its jump drive kept from empty" : "",
              j.to ? (", first to system " + std::to_string(j.to)).c_str() : "");
        return true;
    }
    if (item.compare(0, 15, "!privsoakgunner") == 0 && priv_found()) {
        // !privsoakgunner[=off|=steady]: the soak's gunner (see soak_gunner_frame; =steady for pictures)
        const bool on = item.compare(15, 4, "=off") != 0;
        if (!on) bot_trigger(false);
        g_bot = GunBot();
        g_bot.on = on;
        g_bot.assist = item.compare(15, 7, "=assist") == 0;
        g_bot.steady = item.compare(15, 7, "=steady") == 0 || g_bot.assist;
        g_bot.stuckSince = -1;
        g_bot.rng = 0x5A17u ^ (unsigned)(PIC_FullIndex() * 1000.0);
        g_bot.spinSince = PIC_FullIndex();
        wclog(1, "key script %.1fs: the soak's gunner %s", t, on ? (g_bot.assist ? "on (the pilot's target, steady)" : g_bot.steady ? "on (steady)" : "on") : "off");
        return true;
    }
    if (item.compare(0, 12, "!privdsdump=") == 0 && priv_found()) {
        // !privdsdump=<name>: the game's data segment (64 KB) to WCNET_DUMP_DIR/<name>.ds (a rig's: a byte found by diffs)
        const char *dir = getenv("WCNET_DUMP_DIR");
        const std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(12) + ".ds";
        FILE *f = fopen(path.c_str(), "wb");
        for (Bit32u off = 0; f && off < 0x10000; off++) fputc(priv_r8((Bit16u)off), f);
        if (f) fclose(f);
        wclog(1, "key script %.1fs: the data segment to %s", t, path.c_str());
        return true;
    }
    if (item.compare(0, 8, "!privr8=") == 0 && priv_found()) {
        // !privr8=<offset>:<count> (hex, decimal): bytes of the game's data segment
        unsigned off = 0, n = 1;
        sscanf(item.c_str() + 8, "%x:%u", &off, &n);
        char hex[3 * 64 + 1] = "";
        for (unsigned i = 0; i < n && i < 64; i++) snprintf(hex + 3 * i, 4, "%02X ", priv_r8((Bit16u)(off + i)));
        wclog(1, "key script %.1fs: ds:%04X: %s", t, off, hex);
        return true;
    }
    return false;
}

// A base's landing zone held for a crew member while the pilot flies (the user, 2026-11-27: "When the host arrived at
// the pirate nav point with the pirate asteroid base out of auto there were asteroids and the gunner landed
// immediately" / "Could we disallow landing on the guest until the host is out of flight mode"): a base lands the
// player's ship that comes within 3,500 m of it (seg106:030F), and our ship goes where the pilot's state says, a link's
// delay ahead on its speed -- so a pilot just outside the zone could land its crew.  The crew lands when the pilot has.
// Not for a flight in our own ship (launched before the pilot flew: put at the base to land at once) -- held there, it sat
// inside the base while the pilot flew and died of the bump (the user, 2026-11-30: "when a player launched 2 seconds after
// the main hero hey "crashed into" the main hero and died which caused tons of damage": the pilot was still in its
// take-off, so the gunner's launch was its own, and its bounce back to the base was held).
bool priv_crew_hold_landing() {
    return g_role == 2 && !g_ownFlight && g_pilotNow.known && g_pilotNow.flying && !g_pilotNow.destroyed;
}

bool priv_crew_gunner() { return g_role == 2; }
bool priv_crew_pilot() { return g_role == 1; }

void priv_crew_role(int role, int turret) {
    if (role != g_role || turret != g_turret) {
        wclog(1, "Privateer: crew: %s", role == 1 ? "we are the pilot: the others man our turrets" :
              role == 2 ? (turret == 1 ? "we are the gunner of turret 1" : turret == 2 ? "we are the gunner of turret 2" : "we ride as a passenger") :
              "no crew: everybody flies their own ship");
    }
    g_role = role;
    g_turret = turret;
    if (role != 2) g_pilotNow = PilotNow();
}

unsigned priv_crew_own_ship(std::string *file, int *hull) {
    if (g_role != 1 || !g_mineSerial || g_mine.file.empty()) return 0;
    if (file) file->assign((const char *)&g_mine.file[0], g_mine.file.size());
    if (hull) *hull = g_mine.hull;
    return g_mineSerial;
}

// The pilot's ship file is another machine's bytes, and becomes the PLAYTYPE.IFF our game reads: an IFF, as the game
// writes it.  A FORM whose length is the file's (the game's own leaves the last chunk's pad byte unwritten: a FORM
// may end one byte past the file), and inside it chunk after chunk, each within the one that holds it and its bytes
// within the file (a FORM's own chunks likewise, FORMs within FORMs as the game nests them: REAL, FITE, WEAP...).
static Bit32u iff_be32(const std::string &f, size_t at) {
    return (Bit32u)(Bit8u)f[at] << 24 | (Bit32u)(Bit8u)f[at + 1] << 16 | (Bit32u)(Bit8u)f[at + 2] << 8 | (Bit32u)(Bit8u)f[at + 3];
}
static bool iff_chunks_ok(const std::string &f, size_t at, size_t end, int depth) {
    while (at < end && at < f.size()) {
        if (end - at < 8 || f.size() - at < 8) return false;
        const size_t len = iff_be32(f, at + 4);
        if (len > end - at - 8) return false;
        if (f.compare(at, 4, "FORM") == 0) {
            if (len < 4 || depth >= 8 || f.size() - at < 12 || !iff_chunks_ok(f, at + 12, at + 8 + len, depth + 1)) return false;
        } else if (len > f.size() - at - 8) {
            return false;
        }
        at += 8 + len + (len & 1);
    }
    return true;
}
static bool iff_file_ok(const std::string &f) {
    if (f.size() < 12 || f.compare(0, 4, "FORM") != 0) return false;
    const size_t len = iff_be32(f, 4);
    return len >= 4 && len <= f.size() + 1 - 8 && iff_chunks_ok(f, 12, 8 + len, 1);
}

void priv_crew_take_ship(const std::string &file, int hull, unsigned serial) {
    if (g_role != 2 || file.empty() || file.size() > 4096 || hull < 0 || hull > 3) return;
    if (!iff_file_ok(file)) {
        wclog(1, "Privateer: crew: the pilot's ship told is no ship file of the game's (%u bytes, no IFF whose chunks are all in it): left",
              (unsigned)file.size());
        return;
    }
    g_pilot.file.assign(file.begin(), file.end());
    g_pilot.hull = hull;
    g_pilotSerial = serial;
    wclog(1, "Privateer: crew: the pilot's ship told: hull %d, %u bytes (its launch %u)", hull, (unsigned)file.size(), serial);
}

void priv_crew_pilot_presence(bool flying, const std::string &system, int systemId, int base, int baseSystem, const std::vector<int> &path) {
    if (g_role != 2) return;
    PilotNow &p = g_pilotNow;
    if (!p.known || p.flying != flying || p.system != system || p.base != base || p.path.size() != path.size()) {
        std::string way;
        for (size_t i = 0; i < path.size(); i++) way += (i ? " > " : "") + std::to_string(path[i]);
        wclog(1, "Privateer: crew: the pilot %s%s (system id %d; its base %d of system %d; its way since: %s)", flying ? "flies in " : "is at a base",
              flying ? system.c_str() : "", systemId, base, baseSystem, way.empty() ? "-" : way.c_str());
    }
    p.known = true;
    if (!flying) {
        p.state = false;
        p.destroyed = false;
        p.flyingSince = -1;
    } else if (p.flyingSince < 0) {
        p.flyingSince = PIC_FullIndex();
    }
    p.flying = flying;
    p.system = system;
    p.systemId = systemId;
    p.base = base;
    p.baseSystem = baseSystem;
    p.path = path;
}

void priv_crew_own_way(int *base, int *baseSystem, std::vector<int> *path) {
    *base = g_way.base;
    *baseSystem = g_way.baseSystem;
    *path = g_way.path;
}

void priv_crew_pilot_state(const std::string &system, const double pos[3], const double vel[3], const Bit32s m[9], const Bit32s armor[4],
                           const Bit32s shield[4], bool damage, bool destroyed, Bit32s energy) {
    if (g_role != 2) return;
    PilotNow &p = g_pilotNow;
    if (energy >= 0) {
        p.energy = energy;
        p.energyNew = true;
    }
    if (destroyed) {
        p.destroyed = true;
        p.state = false;
        return;
    }
    p.state = true;
    p.at = PIC_FullIndex();
    p.stateSystem = system;
    for (int i = 0; i < 3; i++) { p.pos[i] = pos[i]; p.vel[i] = vel[i]; }
    for (int i = 0; i < 9; i++) p.m[i] = m[i];
    p.damage = damage;
    for (int i = 0; i < 4; i++) { p.armor[i] = armor[i]; p.shield[i] = shield[i]; }
    // (a state is a flying pilot's, whatever its last presence said: presences come every 15 s and on occasions)
    if (!p.known || !p.flying || p.system != system) {
        p.known = true;
        p.flying = true;
        p.system = system;
    }
    if (p.flyingSince < 0) p.flyingSince = p.at;
}

namespace {

double dist2(const PrivPlace &p, const Bit32s pos[3]) {
    const double dx = (double)p.x - pos[0], dy = (double)p.y - pos[1], dz = (double)p.z - pos[2];
    return dx * dx + dy * dy + dz * dz;
}

// Our ship put at the nearest base of the system: the game lands it there (its own landing, the base's screens after).
bool land_nearest(const PrivPlace pl[], int n, const Bit32s pos[3], const char *why) {
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (pl[i].kind == 1 && (best < 0 || dist2(pl[i], pos) < dist2(pl[best], pos))) best = i;
    }
    if (best < 0) return false;
    const Bit32s at[3] = { pl[best].x, pl[best].y, pl[best].z };
    priv_ship_set(priv_player_ship(), at, NULL);
    wclog(1, "Privateer: crew: put at the base of sphere %d to land (%s)", pl[best].id, why);
    return true;
}

// Our ship taken after the pilot: the next system of the pilot's way after ours, by our system's jump point that leads
// there -- our ship put at it and J pressed: the game's own jump (the destination is the jump point's own; a record's
// byte written did not change it, measured).  False: no such way from here.
bool jump_after(const PrivPlace pl[], int n, int ours, const std::vector<int> &path, int *nextOut) {
    int next = 0;
    for (size_t i = 0; i + 1 < path.size(); i++) {
        if (path[i] == ours) next = path[i + 1];        // (the last time the pilot left this system)
    }
    *nextOut = next;
    if (next <= 0) return false;
    for (int i = 0; i < n; i++) {
        if (pl[i].kind != 2 || pl[i].what != next) continue;
        const Bit32s at[3] = { pl[i].x, pl[i].y, pl[i].z };
        priv_ship_set(priv_player_ship(), at, NULL);
        // (the jump is the pilot's, made already: our copy's own jumps left are no reason to stay behind -- the user,
        // 2026-11-30: "the 2 turrets keep getting put into the jump point and j pushed but for some reason they had one
        // less fuel than the main guy ... the turrets need to elide the fuel check")
        const int left = priv_ship_jump_fuel_atleast(1);
        priv_tap_key(KBD_j);
        wclog(1, "Privateer: crew: put at the jump point to system %d (sphere %d) and J pressed: after the pilot%s", next, pl[i].id,
              left == 0 ? " (our copy's jump drive was empty: given a jump)" : "");
        return true;
    }
    return false;
}

void gunner_frame(double now) {
    const Bit16u ship = priv_player_ship();
    Flight &f = g_flight;
    if (ship != f.ship) {
        // (a new ship object: a launch -- joined cleared there -- or a jump's new scene)
        f.ship = ship;
        f.since = now;
        f.viewAt = f.jumpAt = f.landAt = f.toldAt = -1e9;
        f.killed = false;
    }
    Bit32s pos[3];
    priv_player_pos(pos);
    PrivPlace pl[48];
    const int n = priv_places(pl, 48);
    f.systemId = n ? pl[0].system : 0;
    const bool rig = rig_gunner() && g_role != 2;
    if (g_ownFlight && !rig) {
        // launched in our own ship (the pilot was not flying): no flight of a gunner's -- back to the base
        if (now - f.since > 2000 && now - f.landAt > 6000) {
            f.landAt = now;
            land_nearest(pl, n, pos, "the pilot has not launched");
            priv_session_notice("Your pilot has not launched: launch after the pilot does");
        }
        return;
    }
    // the seat: our turret's guns ours, every other gun off; the view our turret's
    // (the ship's turrets that are there, in order, to the gunners in order: a Galaxy with one turret bought gives it
    // to the first gunner, whichever of its two it is; a gunner with none left rides as a passenger)
    int seat = 0;
    {
        int have[2], n2 = 0;
        for (int k = 1; k <= 2; k++) if (priv_turret(k, NULL, NULL, NULL)) have[n2++] = k;
        const int mine = rig ? 0 : g_turret - 1;
        if (mine >= 0 && mine < n2) seat = have[mine];
    }
    f.seat = seat;
    priv_guns_seat(ship, seat ? seat : -1);
    // (the turret's view at first, and from any view but the cockpit's forward one: the gunner may step there, F1, to
    // work the comms -- the turret has no comm screen -- and back with its turret's key)
    if (seat && priv_view() != 3 + seat && (priv_view() != 0 || !f.seated) && now - f.viewAt > 800 && now - f.since > 500) {
        f.viewAt = now;
        priv_tap_key(seat == 1 ? KBD_f5 : KBD_f6);
    }
    if (seat && priv_view() == 3 + seat) f.seated = true;
    if (f.tractorPressed) {
        // (B pressed where the beam cannot work: why, once in a while)
        f.tractorPressed = false;
        const int st = priv_ship_tractor_station(ship);
        const char *why = st < 0 ? "This ship has no tractor beam" : !seat ? "A passenger has no tractor beam" :
                          st != seat ? (st == 0 ? "The tractor beam is the pilot's on this ship" : "The tractor beam is in the other turret") :
                          priv_view() != 3 + seat ? "The tractor beam works from your turret's view" :
                          !priv_session_pilot_pod_id(priv_player_target()) ? "Target a cargo pod (T) for the tractor beam" : NULL;
        if (why && f.joined && now - f.tractorToldAt > 4000) {
            f.tractorToldAt = now;
            priv_session_notice(why);
        }
        wclog(1, "Privateer: crew: B: the tractor beam %s (its station %d, our turret %d, view %d, target ds:%04X)", why ? why : "held",
              st, seat, priv_view(), priv_player_target());
    }
    {
        // our volleys, counted by our bolts appearing (the pilot's game shows one for each, put on these: the user,
        // 2026-11-27: "Can the firing command include xyz and facing from the guest otherwise the blasts might be lagged")
        // Not the pictures of the pilot's own shots (station 0 fired on our copy as the pilot's game says: they are our
        // ship's bolts too): counted, each went back as a volley of our turret, and the pilot's game fired the turret's
        // guns along the nose (the user, 2026-12-18: "Sometimes when the player fired the rear turret the meson would
        // come out the front").
        Bit16u mine[64];
        int nb = priv_scene_bolts_by(ship, mine, 64);
        {
            int kept = 0;
            for (int i = 0; i < nb; i++) if (!priv_copy_bolt(mine[i])) mine[kept++] = mine[i];
            nb = kept;
        }
        PrivVolleyData v;
        v.n = 0;
        for (int i = 0; i < nb; i++) {
            if (std::find(f.ownBolts.begin(), f.ownBolts.end(), mine[i]) != f.ownBolts.end() || v.n >= 4) continue;
            Bit32s pos[3], vel[3];
            priv_bolt_motion(mine[i], pos, vel);
            for (int k = 0; k < 3; k++) { v.bolt[v.n][k] = pos[k]; v.bolt[v.n][3 + k] = vel[k]; }
            v.n++;
        }
        if (v.n) {
            f.shots++;
            const PilotNow &pn = g_pilotNow;
            v.seq = f.shots;
            v.at = now;
            v.stateMs = pn.clockMs;
            v.heldMs = pn.clockMs ? (Bit32u)std::max(0.0, now - pn.clockAt) : 0;
            if (!pn.clockMs) v.n = 0;       // (an older pilot's build: no stamp to age them by -- its own way)
            f.volleys.push_back(v);
            while (f.volleys.size() > 4) f.volleys.pop_front();
            f.volleyNew = true;
        }
        f.ownBolts.assign(mine, mine + nb);
        f.bolts = nb;
    }
    PilotNow &p = g_pilotNow;
    if (rig || !p.known) return;
    if (p.destroyed) {
        if (!f.killed && priv_ship_is_alive(ship)) {
            f.killed = true;
            priv_ship_kill(ship);
            wclog(1, "Privateer: crew: the pilot's ship was destroyed: ours with it");
        }
        return;
    }
    if (!p.flying) {
        // the pilot landed: so do we, at the base we are at (its ship's place was ours)
        if (now - f.landAt > 6000) {
            f.landAt = now;
            land_nearest(pl, n, pos, "the pilot landed");
        }
        return;
    }
    const std::string system = priv_system_name();
    if (!p.system.empty() && !system.empty() && p.system != system) {
        if (now - f.jumpAt > 12000 && now - f.since > 1500) {
            int next = 0;
            if (jump_after(pl, n, f.systemId, p.path, &next)) {
                f.jumpAt = now;
            } else if (now - f.toldAt > 3000) {
                // (the pilot's way is told a moment after its new system's name: looked at again at the next frame)
                f.toldAt = now;
                wclog(1, "Privateer: crew: no way yet from %s (system %d) to the pilot's %s (the next system of its way: %d)", system.c_str(), f.systemId,
                      p.system.c_str(), next);
            }
        }
        return;
    }
    if (!p.state || p.stateSystem != system || now - p.at > 2000) return;
    const double t = (now - p.at < 250 ? now - p.at : 250) / 1000.0;
    const Bit32s at[3] = { (Bit32s)(p.pos[0] + p.vel[0] * t), (Bit32s)(p.pos[1] + p.vel[1] * t), (Bit32s)(p.pos[2] + p.vel[2] * t) };
    priv_ship_set(ship, at, p.m);
    if (p.damage) {
        priv_ship_set_armor(ship, p.armor);
        priv_ship_set_shields(ship, p.shield);
    }
    if (p.energyNew) {
        // the ship's one pool of energy is the pilot's: our copy's is what the pilot's game last said (our turret's
        // volleys and our beam are paid for there), set as each word comes -- between them our copy draws on it
        p.energyNew = false;
        priv_ship_set_energy(p.energy);
    }
    if (!f.joined) {
        f.joined = true;
        wclog(1, "Privateer: crew: aboard the pilot's ship in %s (%s)", system.c_str(), seat ? "in our turret" : "no turret of ours on it: a passenger");
    }
}

void pilot_frame(double now) {
    static Bit16u ship;
    if (priv_player_ship() != ship) {
        // (a new flight, or a jump's scene: its pods are new)
        ship = priv_player_ship();
        g_podsWere.clear();
        g_holdWas = -1;
        g_tractoring.pod = 0;
    }
    // (our way since the launch: the systems' ids as the sphere records have them, far data read here at the frame)
    PrivPlace one[2];
    const int id = priv_places(one, 2) ? one[0].system : 0;
    g_flight.systemId = id;
    if (id > 0 && (g_way.path.empty() || g_way.path.back() != id) && g_way.path.size() < 48) {
        g_way.path.push_back(id);
        priv_session_event(6);      // (told at once: the gunners follow)
    }
    for (int i = 0; i < 2; i++) {
        // (the two turrets in turn: one shot of ours is made a frame)
        const int k = 1 + (g_turretTurn + i) % 2;
        TurretNow &t = g_turrets[k];
        if (now - t.at > 400 || now < t.at) continue;
        if (priv_view() != 3 + k) priv_turret_set(k, t.yaw, t.pitch, t.m);      // (not while the pilot sits in it)
        if (t.shots - t.shown > 3) t.shown = t.shots - 3;                       // (a burst of reports lost: no catching up)
        const PrivVolleyData *v = NULL;
        for (size_t j = 0; j < t.volleys.size() && !v; j++) {
            if (t.volleys[j].seq == t.shown + 1) v = &t.volleys[j];
        }
        if (t.shots != t.shown && priv_fire_station(k, v)) {
            t.shown++;
            g_turretTurn = k % 2;
        }
    }
    for (int k = 1; k <= 2; k++) {
        // a crew member's tractor beam: the game's own, from that turret, on the pod it targeted (while held)
        const TurretNow &t = g_turrets[k];
        if (!t.tractor || !t.tractorId || now - t.at > 400 || now < t.at) continue;
        const Bit16u pod = (Bit16u)t.tractorId;
        if (!priv_pod_is(pod) || !priv_scene_has(pod)) continue;
        if (priv_tractor_station(k, pod)) {
            if (g_tractoring.pod != pod || now - g_tractoring.at > 2000) {
                wclog(1, "Privateer: crew: turret %d's tractor beam on our cargo pod ds:%04X", k, pod);
            }
            g_tractoring.pod = pod;
            g_tractoring.at = now;
            g_tractoring.seat = k;
        }
    }
    // our pods: one gone since the last frame is told to the crew (their copies of it put away at once)
    Bit16u pods[16];
    const int np = priv_scene_pods(pods, 16);
    int used = -1, room = -1;
    priv_ship_hold(&used, &room);
    int gained = g_holdWas >= 0 && used > g_holdWas ? used - g_holdWas : 0;
    std::vector<Bit16u> gone;
    for (size_t i = 0; i < g_podsWere.size(); i++) {
        if (std::find(pods, pods + np, g_podsWere[i]) == pods + np) gone.push_back(g_podsWere[i]);
    }
    // (the hold's gain is the beam's pod's when it is among them, else the first's)
    std::vector<Bit16u>::iterator beamed = std::find(gone.begin(), gone.end(), g_tractoring.pod);
    if (beamed != gone.end()) std::iter_swap(gone.begin(), beamed);
    for (size_t i = 0; i < gone.size(); i++) {
        const Bit16u was = gone[i];
        const int units = gained;
        gained = 0;
        priv_session_crew_pod_gone(was, units, used, room);
        wclog(1, "Privateer: crew: our cargo pod ds:%04X is gone%s: %s (the hold %d of %d)", was,
              g_tractoring.pod == was && now - g_tractoring.at < 3000 ? (" (turret " + std::to_string(g_tractoring.seat) + "'s beam on it)").c_str() : "",
              units ? (std::to_string(units) + " units aboard").c_str() : "nothing aboard", used, room);
        if (g_tractoring.pod == was) g_tractoring.pod = 0;
    }
    g_podsWere.assign(pods, pods + np);
    g_holdWas = used;
}

// ---- The crew's soak rig (scripts/web-priv-crewsoak.mjs, PRIVTESTRIG.md): the pilot jumps back and forth, the gunners
// shoot at whatever they find (the user, 2026-12-03: "The host should launch and fly inside a jump point then stop and
// hit j and then wait for 0 to 90 seconds randomly and then hit j again ... for a total of 6 jumps.  In the meanwhile
// each turret should spin until they find a target and aim at the target to try to hit.  and keep doing that, friend or
// foe" -- to bring out the crash players meet after jumps).  Key-script aids only: nothing runs without them.

// a matrix's rows (right, forward, up: the ship's) turned toward a direction by at most `step` radians
void turn_rows_toward(Bit32s m[9], const double tgt[3], double step) {
    double r[3], f[3], u[3];
    for (int k = 0; k < 3; k++) { r[k] = m[k] / 256.0; f[k] = m[3 + k] / 256.0; u[k] = m[6 + k] / 256.0; }
    const double dot = f[0] * tgt[0] + f[1] * tgt[1] + f[2] * tgt[2];
    const double ang = acos(dot > 1 ? 1 : dot < -1 ? -1 : dot);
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
        for (int k = 0; k < 3; k++) {
            const double o = v[k] * c + cr[k] * sn + axis[k] * ad * (1 - c);
            m[3 * i + k] = (Bit32s)(o * 256.0 + (o < 0 ? -0.5 : 0.5));
        }
    }
}

double angle_off(const Bit32s m[9], const double tgt[3]) {
    const double dot = (m[3] * tgt[0] + m[4] * tgt[1] + m[5] * tgt[2]) / 256.0;
    return acos(dot > 1 ? 1 : dot < -1 ? -1 : dot);
}


// The ships about us within 10 km (not ours, not another machine's): how many, how many hostile (by their cast, or angry
// at us), the way away from them, and a list for the log
struct ShipsNear { int all, hostile; double away[3]; std::string who; };
ShipsNear ships_near(Bit16u own, const Bit32s pos[3]) {
    ShipsNear r;
    r.all = r.hostile = 0;
    r.away[0] = r.away[1] = r.away[2] = 0;
    Bit16u ships[48];
    const int ns = priv_scene_ships(ships, 48);
    for (int i = 0; i < ns; i++) {
        if (ships[i] == own || !priv_ship_is_alive(ships[i]) || priv_session_is_puppet(ships[i], 0)) continue;
        const std::string c = priv_ship_cast_name(ships[i]);
        // (hostile: by its cast, angry at us, or its AI after our ship -- militia the gunners had shot fought back with
        // their anger read 0, and J did nothing: the soak's cycle 10, 2026-12-04)
        const bool hostile = c.compare(0, 3, "PIR") == 0 || c.compare(0, 3, "KIL") == 0 || c.compare(0, 3, "RET") == 0 ||
                             c.compare(0, 3, "BOU") == 0 || c.compare(0, 3, "COM") == 0 || priv_ship_pilot_anger(ships[i]) > 0 ||
                             priv_ship_target_now(ships[i]) == own || priv_ai_target(ships[i]) == own;
        Bit32s sp[3];
        priv_ship_pos(ships[i], sp);
        const double dx = (double)pos[0] - sp[0], dy = (double)pos[1] - sp[1], dz = (double)pos[2] - sp[2];
        const double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d > 256.0 * 10000 || d < 1) continue;
        r.all++;
        r.hostile += hostile;
        if (r.who.size() < 120) r.who += " " + c + (hostile ? "!" : "") + "@" + std::to_string((int)(d / 256));
        r.away[0] += dx / d; r.away[1] += dy / d; r.away[2] += dz / d;
    }
    return r;
}

// Why a J of the soak's did nothing, as far as can be told: the jump drive's two words (+0xA, +0xC the jumps left), every
// ship within 20 km, the comm's line, and the picture (WCNET_DUMP_DIR, natively)
void jl_why_no_jump(Bit16u own, const Bit32s pos[3], int sys) {
    const Bit16u off = priv_r16((Bit16u)(own + 0x62)), seg = priv_r16((Bit16u)(own + 0x64));
    int a = -1, c = -1;
    if (seg) {
        const PhysPt d = ((PhysPt)seg << 4) + off;
        if (mem_readw(d) == 0x239D) { a = (Bit16s)mem_readw(d + 0xA); c = (Bit16s)mem_readw(d + 0xC); }
    }
    std::string who;
    Bit16u ships[48];
    const int ns = priv_scene_ships(ships, 48);
    for (int i = 0; i < ns && who.size() < 200; i++) {
        if (ships[i] == own || !priv_ship_is_alive(ships[i])) continue;
        Bit32s sp[3];
        priv_ship_pos(ships[i], sp);
        const double dx = (double)pos[0] - sp[0], dy = (double)pos[1] - sp[1], dz = (double)pos[2] - sp[2];
        const double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d > 256.0 * 20000) continue;
        who += " " + priv_ship_cast_name(ships[i]) + "@" + std::to_string((int)(d / 256)) + "/anger" + std::to_string(priv_ship_pilot_anger(ships[i])) +
               (priv_ship_target_now(ships[i]) == own || priv_ai_target(ships[i]) == own ? "/after-us" : "");
    }
    Bit16u speaker = 0;
    std::string line;
    const bool said = priv_comm_line(&speaker, &line);
    Bit32s ar[4];
    priv_ship_armor(own, ar);
    static int n;
    std::string pic;
    const char *dir = getenv("WCNET_DUMP_DIR");
    if (dir && dir[0]) {
        pic = std::string(dir) + "/soak-nojump-" + std::to_string(++n) + ".ppm";
        if (!GFX_DumpLastFrame(pic.c_str())) pic += " (not written)";
    }
    wclog(1, "Privateer: soak: no jump in system %d: the jump drive +A %d +C %d; armour %d %d %d %d; ships within 20 km:%s; the comm: %s%s%s",
          sys, a, c, ar[0], ar[1], ar[2], ar[3], who.empty() ? " none" : who.c_str(), said ? line.c_str() : "-",
          pic.empty() ? "" : "; the picture ", pic.c_str());
}

void soak_pilot_frame(double now) {
    JumpLoop &j = g_jl;
    if (!j.on || j.state == JumpLoop::DONE) return;
    const Bit16u own = priv_player_ship();
    if (!own) return;
    const double dt = std::min(0.2, std::max(0.0, (now - j.frameAt) / 1000.0));
    j.frameAt = now;
    PrivPlace pl[48];
    const int n = priv_places(pl, 48);
    const int sys = n ? pl[0].system : 0;
    Bit32s pos[3], m[9];
    priv_player_pos(pos);
    priv_player_matrix(m);
    if (j.tough) {
        // (the armour and shields as the launch had them, put back twice a second when a quadrant's armour is under
        // three quarters of it or the shields under half: the Retros at Saxtogue's jump point took a Galaxy's quadrant
        // from 500 to 122 within 2 s)
        if (own != j.ship || !j.haveArmor) {
            j.ship = own;
            priv_ship_armor(own, j.armor0);
            priv_ship_shields(own, j.shield0);
            j.haveArmor = true;
        }
        if (now - j.toughAt > 500) {
            j.toughAt = now;
            Bit32s a[4], sh[4];
            priv_ship_armor(own, a);
            priv_ship_shields(own, sh);
            bool low = false;
            double s0 = 0, s1 = 0;
            for (int q = 0; q < 4; q++) {
                low = low || (j.armor0[q] > 0 && a[q] * 4 < j.armor0[q] * 3);
                s0 += j.shield0[q];
                s1 += sh[q];
            }
            if (low) priv_ship_set_armor(own, j.armor0);
            if (s1 * 2 < s0) priv_ship_set_shields(own, j.shield0);
            if ((low || s1 * 2 < s0) && j.restores++ % 20 == 0) {
                wclog(1, "Privateer: soak: our armour and shields put back (armour %d %d %d %d of %d %d %d %d, shields %.0f of %.0f; %d times)",
                      a[0], a[1], a[2], a[3], j.armor0[0], j.armor0[1], j.armor0[2], j.armor0[3], s1, s0, j.restores);
            }
        }
    }
    if (j.state == JumpLoop::JUMPING) {
        if (sys > 0 && sys != j.system) {
            j.made++;
            j.fails = 0;
            j.fightSince = -1;
            const int wait = j.maxWait > j.minWait ? j.minWait + (int)(jl_rand() % (unsigned)(j.maxWait - j.minWait + 1)) : j.minWait;
            j.waitUntil = now + wait * 1000.0;
            wclog(1, "Privateer: soak: jump %d of %d made: system %d -> %d, %.1f s after J; J again in %d s", j.made, j.want, j.system, sys,
                  (now - j.at) / 1000.0, wait);
            priv_tap_key(KBD_backspace);
            if (j.made >= j.want) {
                jl_state(JumpLoop::DONE, now);
                wclog(1, "Privateer: soak: all %d jumps made", j.want);
                return;
            }
            jl_state(JumpLoop::WAITING, now);
        } else if (now - j.at > 25000) {
            // (measured: J does nothing while hostile ships fight us -- the Retros at Saxtogue's jump point: the gunners
            // are left to it, J again every 10 s; two minutes of it and the cycle is given up)
            const int left = priv_ship_jump_fuel_atleast(0);
            soak_key(KBD_d, now);           // (the damage report shown: the jump drive destroyed? -- the user: "The d key would reveal that")
            jl_why_no_jump(own, pos, sys);
            const ShipsNear near = ships_near(own, pos);
            if (near.hostile) {
                if (j.fightSince < 0) j.fightSince = now;
                if (now - j.fightSince > 120000) {
                    wclog(1, "Privateer: soak: ABORT: hostile ships at the jump point kept J from jumping for two minutes:%s", near.who.c_str());
                    jl_state(JumpLoop::DONE, now);
                    return;
                }
                wclog(1, "Privateer: soak: J did not jump (system %d, jumps left %d): hostile ships near:%s: J again in 10 s", sys, left, near.who.c_str());
                jl_state(JumpLoop::APPROACH, now);
                j.retryAt = now + 10000;
                return;
            }
            wclog(1, "Privateer: soak: J did not jump in 25 s (system %d, jumps left %d; no hostile ship near): to the jump point again", sys, left);
            if (++j.fails >= 3 && j.restores) {
                // (a fight's damage this flight: the jump drive shot away, most likely -- D's damage report in the picture)
                wclog(1, "Privateer: soak: ABORT: three tries at a jump came to nothing after the armour had been hit (%d times put back): "
                      "the jump drive shot away? (D pressed: the damage report)", j.restores);
                jl_state(JumpLoop::DONE, now);
                return;
            }
            if (j.fails >= 3) {
                wclog(1, "Privateer: soak: STUCK: three tries at a jump came to nothing, no hostile ship near, the armour never hit");
                jl_state(JumpLoop::DONE, now);
                return;
            }
            jl_state(JumpLoop::APPROACH, now);
        }
        return;
    }
    if (j.state == JumpLoop::WAITING) {
        // (hostile ships closing in -- within 3 km, or after us -- end the wait: J at once, as a player gets away from
        // Retros by the jump; waited out under fire with the armour kept, the ship's systems were shot away, the jump
        // drive with them, and J did nothing -- the user, 2026-12-04: "when I fly and retros chase me I can get away
        // with j at the jump point....and that's exactly when the bug happened when retros were chasing"; "The jump
        // drive was destroyed")
        const ShipsNear near = ships_near(own, pos);
        bool closing = false;
        {
            Bit16u ships[48];
            const int ns = priv_scene_ships(ships, 48);
            for (int i = 0; i < ns && !closing; i++) {
                if (ships[i] == own || !priv_ship_is_alive(ships[i]) || priv_session_is_puppet(ships[i], 0)) continue;
                const bool after = priv_ship_target_now(ships[i]) == own || priv_ai_target(ships[i]) == own;
                Bit32s sp[3];
                priv_ship_pos(ships[i], sp);
                const double dx = (double)pos[0] - sp[0], dy = (double)pos[1] - sp[1], dz = (double)pos[2] - sp[2];
                closing = after && dx * dx + dy * dy + dz * dz < 256.0 * 256.0 * 3000.0 * 3000.0;
            }
        }
        if (near.hostile && closing && now < j.waitUntil) {
            wclog(1, "Privateer: soak: hostile ships closing in:%s: J now, %.0f s of the wait left", near.who.c_str(), (j.waitUntil - now) / 1000.0);
            j.waitUntil = now;
        }
        // (now and then a talk: C, a ship of the comm's list, message 4 -- the user, 2026-12-04: "Maybe the main
        // character should also communicate using c and selecting a ship and using option 4"; not within 4 s of J)
        if (now >= j.commAt && j.waitUntil - now > 4000 && near.all && !soak_keys_busy()) {
            static const int digits[5] = { KBD_2, KBD_2, KBD_2, KBD_1, KBD_3 };
            const int pickKey = digits[jl_rand() % 5];
            soak_key(KBD_c, now);
            soak_key(pickKey, now + 700);
            soak_key(KBD_4, now + 1400);
            j.talks++;
            j.commAt = now + 15000 + jl_rand() % 20000;
            wclog(1, "Privateer: soak: a talk (%d): C, %s, 4 (ships within 10 km:%s)", j.talks, pickKey == KBD_1 ? "1" : pickKey == KBD_2 ? "2" : "3",
                  near.who.c_str());
        }
        if (now >= j.waitUntil && !soak_keys_busy()) jl_state(JumpLoop::APPROACH, now);
        return;
    }
    // (the nearest jump point, for the autopilot's drop: "the jump area" within 25 km of it)
    double nearJump = 1e30;
    for (int i = 0; i < n; i++) {
        if (pl[i].kind != 2) continue;
        const double dx = (double)pl[i].x - pos[0], dy = (double)pl[i].y - pos[1], dz = (double)pl[i].z - pos[2];
        nearJump = std::min(nearJump, sqrt(dx * dx + dy * dy + dz * dz));
    }
    if (j.state == JumpLoop::LAUNCH) {
        // the launch: 4 s, then the game's autopilot (A) to the nav point chosen (Nav 1 unless the pilot chose another)
        if (own != j.ship || j.at < 0) { j.ship = own; j.at = now; }
        if (nearJump < 256.0 * 25000) { jl_state(JumpLoop::APPROACH, now); return; }
        if (now - j.at > 4000) {
            for (int k = 0; k < 3; k++) j.autoFrom[k] = pos[k];
            priv_tap_key(KBD_a);
            j.autoTries++;
            wclog(1, "Privateer: soak: A pressed (the autopilot; try %d), %.1f km from the nearest jump point", j.autoTries, nearJump / 256000.0);
            jl_state(JumpLoop::AUTO, now);
        }
        return;
    }
    if (j.state == JumpLoop::AUTO || j.state == JumpLoop::ESCAPE) {
        if (nearJump < 256.0 * 25000) {
            jl_burner(false);
            wclog(1, "Privateer: soak: in the jump area: %.1f km from a jump point (%.1f s after A)", nearJump / 256000.0, (now - j.at) / 1000.0);
            jl_state(JumpLoop::APPROACH, now);
            return;
        }
        // the ships that keep the autopilot from flying: an encounter's about (measured: the launch's wing at Oxford,
        // hostile or not -- docs/privateer.md section 14), so every other ship within 10 km
        const ShipsNear near = ships_near(own, pos);
        const int threats = near.all, hostiles = near.hostile;
        const std::string &who = near.who;
        const double *away = near.away;
        if (j.state == JumpLoop::ESCAPE) {
            // away from them on the afterburner (Tab held) for 15 s, then A again
            const double al = sqrt(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
            if (al > 0.01) {
                const double tgt[3] = { away[0] / al, away[1] / al, away[2] / al };
                turn_rows_toward(m, tgt, 1.5 * dt);
                priv_ship_set(own, pos, m);
            }
            jl_burner(true);
            if (now - j.at > 15000) {
                jl_burner(false);
                for (int k = 0; k < 3; k++) j.autoFrom[k] = pos[k];
                priv_tap_key(KBD_a);
                j.autoTries++;
                wclog(1, "Privateer: soak: A pressed after the afterburner (try %d; ships within 10 km:%s)", j.autoTries, who.empty() ? " none" : who.c_str());
                jl_state(JumpLoop::AUTO, now);
            }
            return;
        }
        const double mx = (double)pos[0] - j.autoFrom[0], my = (double)pos[1] - j.autoFrom[1], mz = (double)pos[2] - j.autoFrom[2];
        const double moved = sqrt(mx * mx + my * my + mz * mz);
        if (moved > 256.0 * 8000 && now - j.at > 3000) {
            // (the autopilot flew, to a nav point that is not a jump point, or stopped short at an encounter)
            wclog(1, "Privateer: soak: the autopilot flew %.1f km but not to a jump point (%.1f km off one; ships within 10 km:%s)",
                  moved / 256000.0, nearJump / 256000.0, who.empty() ? " none" : who.c_str());
            if (hostiles) {
                if (++j.escapes > 2) {
                    wclog(1, "Privateer: soak: ABORT: hostile ships kept us from the jump area (%d escapes;%s)", j.escapes - 1, who.c_str());
                    jl_state(JumpLoop::DONE, now);
                    return;
                }
                jl_state(JumpLoop::ESCAPE, now);
            } else {
                jl_state(JumpLoop::APPROACH, now);
            }
            return;
        }
        if (now - j.at > 12000) {
            // the autopilot would not fly
            if (threats) {
                if (++j.escapes > 2) {
                    wclog(1, "Privateer: soak: ABORT: ships kept the autopilot from flying (%d escapes; within 10 km:%s)",
                          j.escapes - 1, who.c_str());
                    jl_state(JumpLoop::DONE, now);
                    return;
                }
                wclog(1, "Privateer: soak: the autopilot would not fly; ships within 10 km:%s: the afterburner, away from them (escape %d)", who.c_str(), j.escapes);
                jl_state(JumpLoop::ESCAPE, now);
            } else if (j.autoTries >= 4) {
                wclog(1, "Privateer: soak: the autopilot would not fly (%d tries, no ship within 10 km): flown there ourselves", j.autoTries);
                jl_state(JumpLoop::APPROACH, now);
            } else {
                jl_state(JumpLoop::LAUNCH, now - 4000);
            }
        }
        return;
    }
    // the jump point: the one to `to` on the first leg (if there is one), else the nearest
    int pick = -1;
    double best = 1e30;
    for (int i = 0; i < n; i++) {
        if (pl[i].kind != 2) continue;
        const double dx = (double)pl[i].x - pos[0], dy = (double)pl[i].y - pos[1], dz = (double)pl[i].z - pos[2];
        double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (j.made == 0 && j.to && pl[i].what == j.to) d = -1;
        if (d < best) { best = d; pick = i; }
    }
    if (pick < 0) {
        if (now - j.at > 10000) { wclog(1, "Privateer: soak: no jump point in system %d", sys); j.at = now; }
        return;
    }
    const PrivPlace &p = pl[pick];
    double v[3] = { (double)p.x - pos[0], (double)p.y - pos[1], (double)p.z - pos[2] };
    double d = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (j.state == JumpLoop::APPROACH) {
        if (d > 256.0 * 25000) {
            // (a long way -- the autopilot went elsewhere or would not fly: put 10 km out on the line to it, as its drop
            // would have)
            const Bit32s c[3] = { p.x, p.y, p.z };
            wclog(1, "Privateer: soak: the jump point to system %d is %.1f km off: put 10 km from it", p.what, d / 256000.0);
            for (int k = 0; k < 3; k++) pos[k] = (Bit32s)(c[k] - v[k] / d * 256.0 * 10000);
            v[0] = (double)p.x - pos[0]; v[1] = (double)p.y - pos[1]; v[2] = (double)p.z - pos[2];
            d = 256.0 * 10000;
        }
        const double tgt[3] = { v[0] / d, v[1] / d, v[2] / d };
        turn_rows_toward(m, tgt, 1.5 * dt);         // (some 86 degrees a second)
        const double off = angle_off(m, tgt);
        // nose on: the afterburner (Tab held, the game's own speed) while more than 2.5 km off, then Backspace; and our
        // own 500 m/s on top, to the middle (the user, 2026-12-04: "Maybe tab should be held to go faster to the jump
        // point before stopping")
        const bool burn = off < 0.35 && d > 256.0 * 2500;
        if (!burn && j.burning) priv_tap_key(KBD_backspace);
        jl_burner(burn);
        if (off < 0.35 && d > 256.0 * 150) {
            const double step = std::min(d - 256.0 * 100, 256.0 * 500 * dt);
            for (int k = 0; k < 3; k++) pos[k] += (Bit32s)(tgt[k] * step);
        }
        priv_ship_set(own, pos, m);
        if (d <= 256.0 * 150) {
            jl_burner(false);
            priv_tap_key(KBD_backspace);
            for (int k = 0; k < 3; k++) j.hold[k] = j.lastPos[k] = pos[k];
            wclog(1, "Privateer: soak: inside the jump point to system %d (%.0f m from its middle, radius %d): stopped", p.what, d / 256, p.radius);
            jl_state(JumpLoop::STOPPING, now);
        } else if (now - j.at > 120000) {
            wclog(1, "Privateer: soak: STUCK: two minutes without reaching the jump point (%.0f m off, %.0f degrees)", d / 256, off * 57.3);
            jl_state(JumpLoop::DONE, now);
        }
        return;
    }
    if (j.state == JumpLoop::STOPPING) {
        // (held there while the ship comes to rest -- after the afterburner it still runs on; J once it moves under
        // 40 m/s between frames, after 1.5 s, or after 8 s whatever)
        const double mx = (double)pos[0] - j.lastPos[0], my = (double)pos[1] - j.lastPos[1], mz = (double)pos[2] - j.lastPos[2];
        const double speed = dt > 0 ? sqrt(mx * mx + my * my + mz * mz) / 256.0 / dt : 0;
        const double hx = (double)pos[0] - j.hold[0], hy = (double)pos[1] - j.hold[1], hz = (double)pos[2] - j.hold[2];
        if (hx * hx + hy * hy + hz * hz > 256.0 * 256.0 * 30 * 30) {
            priv_ship_set(own, j.hold, NULL);
            for (int k = 0; k < 3; k++) j.lastPos[k] = j.hold[k];
        } else {
            for (int k = 0; k < 3; k++) j.lastPos[k] = pos[k];
        }
        if (now - j.at > 1500 && now >= j.retryAt && (speed < 40 || now - j.at > 8000)) {
            j.system = sys;
            const int left = priv_ship_jump_fuel_atleast(j.fuel ? 1 : 0);
            priv_tap_key(KBD_j);
            wclog(1, "Privateer: soak: J pressed in system %d at the point to %d (jumps left %d)", sys, p.what, left);
            jl_state(JumpLoop::JUMPING, now);
        }
    }
}


// the turret's own axes in the world: its matrix's rows (in the ship's right, forward, up) through the ship's
void turret_axes(const Bit32s sm[9], const Bit32s tm[9], double out[3][3]) {
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            out[i][k] = (tm[3 * i] * (double)sm[k] + tm[3 * i + 1] * (double)sm[3 + k] + tm[3 * i + 2] * (double)sm[6 + k]) / 65536.0;
        }
    }
}

void soak_gunner_frame(double now) {
    GunBot &b = g_bot;
    if (!b.on) return;
    const int seat = g_flight.seat;
    Bit32s yaw = 0, pitch = 0, tm[9];
    if (!seat || !g_flight.joined || priv_view() != 3 + seat || !priv_turret(seat, &yaw, &pitch, tm)) {
        bot_trigger(false);
        return;
    }
    const Bit16u own = priv_player_ship();
    Bit32s sm[9], pos[3];
    priv_player_matrix(sm);
    priv_player_pos(pos);
    double ax[3][3];
    turret_axes(sm, tm, ax);
    // (no shot until the ship is in the jump area -- within 25 km of a jump point -- the autopilot's drop or a jump's
    // arrival: fired at the launch's ships, the crew made enemies before the autopilot could fly -- the user, 2026-12-03:
    // "gunners shouldn't start firing until after the player autos to the jump area to avoid making hostiles early")
    bool armed = false;
    {
        PrivPlace pl[48];
        const int np = priv_places(pl, 48);
        for (int i = 0; i < np && !armed; i++) {
            if (pl[i].kind != 2) continue;
            const double dx = (double)pl[i].x - pos[0], dy = (double)pl[i].y - pos[1], dz = (double)pl[i].z - pos[2];
            armed = dx * dx + dy * dy + dz * dz < 256.0 * 256.0 * 25000.0 * 25000.0;
        }
    }
    Bit16u ships[48];
    const int n = priv_scene_ships(ships, 48);
    // the target kept while it lives, is within 6 km and 90 degrees; else the ship nearest the sight within 25 and 5 km
    Bit16u pick = 0;
    double pickOff = 1e9, pickD = 0;
    Bit32s pickP[3] = { 0, 0, 0 };
    // (assist: the hostile within 4 km nearest the nose, within 30 degrees of it; the one kept unless another is nearer
    // the nose by half)
    double nose[3] = { sm[3] / 256.0, sm[4] / 256.0, sm[5] / 256.0 };
    {
        const double nl = sqrt(nose[0] * nose[0] + nose[1] * nose[1] + nose[2] * nose[2]);
        for (int k = 0; k < 3; k++) nose[k] /= nl > 0 ? nl : 1;
    }
    for (int i = 0; b.assist && i < n; i++) {
        const Bit16u s = ships[i];
        if (s == own || !priv_ship_is_alive(s) || priv_session_puppet_parked(s) || !priv_hostile_cast(priv_ship_cast_name(s))) continue;
        Bit32s p[3];
        priv_ship_pos(s, p);
        const double dx = (double)p[0] - pos[0], dy = (double)p[1] - pos[1], dz = (double)p[2] - pos[2];
        const double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d < 256.0 * 20 || d > 256.0 * 4000) continue;
        const double c = (dx * nose[0] + dy * nose[1] + dz * nose[2]) / d;
        const double offN = acos(c > 1 ? 1 : c < -1 ? -1 : c);
        if (offN > 0.524) continue;
        const double score = s == b.target ? offN * 0.5 : offN;
        if (score < pickOff) { pickOff = score; pick = s; pickD = d; for (int k = 0; k < 3; k++) pickP[k] = p[k]; }
    }
    for (int i = 0; !b.assist && i < n; i++) {
        const Bit16u s = ships[i];
        if (s == own || !priv_ship_is_alive(s) || priv_session_puppet_parked(s)) continue;
        bool skipped = false;
        for (int k = 0; k < 4; k++) skipped = skipped || (b.skip[k] == s && now < b.skipUntil[k]);
        if (skipped) continue;
        Bit32s p[3];
        priv_ship_pos(s, p);
        const double dx = (double)p[0] - pos[0], dy = (double)p[1] - pos[1], dz = (double)p[2] - pos[2];
        const double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d < 256.0 * 20) continue;
        const double c = (dx * ax[1][0] + dy * ax[1][1] + dz * ax[1][2]) / d;
        const double off = acos(c > 1 ? 1 : c < -1 ? -1 : c);
        const bool keep = s == b.target && d < 256.0 * 12000 && off < 1.571;
        const bool fresh = d < 256.0 * 10000 && off < 0.436;
        if (!keep && !fresh) continue;
        const double score = keep ? -1 : off;
        if (score < pickOff) { pickOff = score; pick = s; pickD = d; for (int k = 0; k < 3; k++) pickP[k] = p[k]; }
    }
    if (pick != b.target) {
        if (pick) {
            b.found++;
            wclog(1, "Privateer: soak: turret %d found %s (%s) ds:%04X at %.0f m", seat, priv_ship_type_name(pick).c_str(),
                  priv_ship_cast_name(pick).c_str(), pick, pickD / 256);
        }
        b.target = pick;
        b.lastAt = -1e9;
        b.stuckSince = -1;
        if (!pick) b.spinSince = now;
    }
    double sx, sy;
    double off = 0;
    // T every 3-6 s, as a player cycling targets (the user, 2026-12-04: "They should keep hitting t")
    if (now >= b.nextT && !b.assist) {
        b.nextT = now + 3000 + bot_rand() % 3000;
        soak_key(KBD_t, now);
    }
    if (!pick && b.assist) {
        // (the sight along the nose, as the pilot looks)
        const double fw = nose[0] * ax[1][0] + nose[1] * ax[1][1] + nose[2] * ax[1][2];
        const double rt = nose[0] * ax[0][0] + nose[1] * ax[0][1] + nose[2] * ax[0][2];
        const double up = nose[0] * ax[2][0] + nose[1] * ax[2][1] + nose[2] * ax[2][2];
        const double h = atan2(rt, fw), v = atan2(up, sqrt(fw * fw + rt * rt));
        off = sqrt(h * h + v * v);
        sx = off < 0.026 ? 0 : h / 0.17;
        sy = off < 0.026 ? 0 : v / 0.17;
        bot_trigger(false);
    } else if (!pick) {
        // round and round, the sight sweeping up and down as it goes, firing bursts at random once in the jump area
        // (the user, 2026-12-04: "The turrets should shoot randomly even if they don't identify targets")
        sx = 1.0;
        sy = 0.6 * sin((now - b.spinSince) / 2500.0);
        if (now >= b.nextBurst) {
            b.burstUntil = now + 500 + bot_rand() % 1500;
            b.nextBurst = b.burstUntil + 1000 + bot_rand() % 4000;
        }
        bot_trigger(armed && now < b.burstUntil);
    } else {
        double aim[3] = { (double)pickP[0], (double)pickP[1], (double)pickP[2] };
        if (now > b.lastAt && now - b.lastAt < 500) {
            const double tdt = (now - b.lastAt) / 1000.0, tof = pickD / (1400.0 * 256);
            const double a = b.steady ? 1 - exp(-tdt / 0.3) : 1.0;
            for (int k = 0; k < 3; k++) {
                b.vel[k] += ((pickP[k] - b.last[k]) / tdt - b.vel[k]) * a;
                aim[k] += b.vel[k] * tof;
            }
        } else {
            for (int k = 0; k < 3; k++) b.vel[k] = 0;
        }
        for (int k = 0; k < 3; k++) b.last[k] = pickP[k];
        b.lastAt = now;
        const double dx = aim[0] - pos[0], dy = aim[1] - pos[1], dz = aim[2] - pos[2];
        const double fw = dx * ax[1][0] + dy * ax[1][1] + dz * ax[1][2];
        const double rt = dx * ax[0][0] + dy * ax[0][1] + dz * ax[0][2];
        const double up = dx * ax[2][0] + dy * ax[2][1] + dz * ax[2][2];
        const double h = atan2(rt, fw), v = atan2(up, sqrt(fw * fw + rt * rt));
        off = sqrt(h * h + v * v);
        sx = h / 0.17;          // (full stick at 10 degrees off)
        sy = v / 0.17;
        if (b.steady && off < 0.026) sx = sy = 0;      // (let go within 1.5 degrees)
        bot_trigger(armed && off < 0.052 && pickD < 256.0 * 8000);
        if (off < 0.35) {
            b.stuckSince = -1;
        } else if (b.stuckSince < 0) {
            b.stuckSince = now;
        } else if (now - b.stuckSince > 4000) {
            int k = 0;
            for (int i = 1; i < 4; i++) if (b.skipUntil[i] < b.skipUntil[k]) k = i;
            b.skip[k] = pick;
            b.skipUntil[k] = now + 15000;
            wclog(1, "Privateer: soak: turret %d cannot bring its sight onto %s (%.0f degrees off): left alone for 15 s", seat,
                  priv_ship_type_name(pick).c_str(), off * 57.2958);
            b.target = 0;
            b.spinSince = now;
            bot_trigger(false);
        }
    }
    sx = sx < -1 ? -1 : sx > 1 ? 1 : sx;
    sy = sy < -1 ? -1 : sy > 1 ? 1 : sy;
    if (b.assist) {
        const bool pinned = (pitch <= kTurretPitchMin + 64 && sy < -0.2) || (pitch >= kTurretPitchMax - 64 && sy > 0.2);
        if (pinned && off > 0.05) {
            if (!b.escapeDir) { b.escapeDir = 1; b.escapeAt = now; b.escapeOff = off; }
            if (now - b.escapeAt > 600) {
                if (off > b.escapeOff - 0.005) b.escapeDir = -b.escapeDir;      // (no better in 0.6 s: the other way)
                b.escapeAt = now;
                b.escapeOff = off;
            }
            sx = b.escapeDir;
            sy = pitch <= kTurretPitchMin + 64 ? 0.4 : -0.4;
        } else if (off < 0.05) {
            b.escapeDir = 0;
        }
    }
    if (b.steady && now > b.frameAt && now - b.frameAt < 250) {
        const double a = 1 - exp(-(now - b.frameAt) / 120.0);
        sx = b.sx + (sx - b.sx) * a;
        sy = b.sy + (sy - b.sy) * a;
    }
    b.frameAt = now;
    b.sx = sx;
    b.sy = sy;
    priv_controls_stick(sx, sy);
    if (now - b.toldAt > 5000) {
        b.toldAt = now;
        wclog(1, "Privateer: soak: turret %d %s%s%s, %.1f degrees off, stick %+.2f %+.2f, yaw %d pitch %d, sight %.2f %.2f %.2f (in the ship's right, forward, up %.2f %.2f %.2f), %u found, volleys %u",
              seat, armed ? "" : "(holding fire: not in the jump area) ", pick ? "on " : "searching", pick ? (priv_ship_type_name(pick) + " at " + std::to_string((int)(pickD / 256)) + " m").c_str() : "",
              off * 57.2958, sx, sy, (int)yaw, (int)pitch, ax[1][0], ax[1][1], ax[1][2], tm[3] / 256.0, tm[4] / 256.0, tm[5] / 256.0, b.found, g_flight.shots);
    }
}

}  // namespace

void priv_crew_frame() {
    if (!priv_in_flight()) return;
    g_atBase = false;
    if (g_rigJumpAsked) {
        g_rigJumpAsked = false;
        PrivPlace pl[48];
        const int n = priv_places(pl, 48);
        std::string all;
        int pick = -1;
        for (int i = 0; i < n; i++) {
            if (pl[i].kind != 2) continue;
            all += " " + std::to_string(pl[i].what);
            if (pick < 0 || (g_rigJump && pl[i].what == g_rigJump && pl[pick].what != g_rigJump)) pick = i;
        }
        if (pick >= 0) {
            const Bit32s at[3] = { pl[pick].x, pl[pick].y, pl[pick].z };
            priv_ship_set(priv_player_ship(), at, NULL);
            priv_tap_key(KBD_j);
        }
        wclog(1, "Privateer: a rig's jump: system %d's jump points lead to%s: %s", n ? pl[0].system : 0, all.c_str(),
              pick >= 0 ? ("put at the one to " + std::to_string(pl[pick].what) + ", J pressed").c_str() : "none");
    }
    if (g_jdrvAsked) {
        g_jdrvAsked = false;
        const Bit16u ship = priv_player_ship();
        std::string found;
        for (int at = 0; ship && at < 0x100; at += 2) {
            const Bit16u off = priv_r16((Bit16u)(ship + at)), seg = priv_r16((Bit16u)(ship + at + 2));
            if (!seg || seg < 0x1000) continue;
            const PhysPt o = ((PhysPt)seg << 4) + off;
            if (mem_readw(o) != 0x239D) continue;
            if (g_jdrvSet >= 0) mem_writew(o + 0xC, (Bit16u)g_jdrvSet);
            char one[96];
            snprintf(one, sizeof(one), " ship+%02X -> %04X:%04X (+A %d, +C %d)", at, seg, off, (Bit16s)mem_readw(o + 0xA), (Bit16s)mem_readw(o + 0xC));
            found += one;
        }
        wclog(1, "Privateer: the jump drive of our ship ds:%04X:%s", ship, found.empty() ? " none found" : found.c_str());
    }
    if (g_farDump[1]) {
        PhysPt at = g_farDump[0] & 0x7fffffff;
        if (!(g_farDump[0] & 0x80000000u)) {
            const Bit16u o = (Bit16u)g_farDump[0];
            at = ((PhysPt)priv_r16((Bit16u)(o + 2)) << 4) + priv_r16(o);
        }
        char hex[3 * 96 + 1] = "";
        for (unsigned i = 0; i < g_farDump[1]; i++) snprintf(hex + 3 * i, 4, "%02X ", mem_readb(at + i));
        wclog(1, "Privateer: far %05X: %s", at, hex);
        g_farDump[1] = 0;
    }
    const double now = PIC_FullIndex();
    if (g_role == 0) soak_pilot_frame(now);     // (the soak's pilot alone: no crew's room)
    if (g_role == 1) {
        for (size_t i = 0; i < g_powerAsked.size(); i++) {
            const int kind = g_powerAsked[i].second;
            Bit32s s0[4], s1[4], emax = 0;
            priv_ship_shields(priv_player_ship(), s0);
            const Bit32s e0 = priv_ship_energy(&emax);
            const int moved = priv_ship_power(kind, kPowerStep);
            priv_ship_shields(priv_player_ship(), s1);
            const Bit32s e1 = priv_ship_energy(NULL);
            wclog(1, "Privateer: crew: seat %d %s: %d points; shields %d %d %d %d -> %d %d %d %d, guns %d -> %d of %d (x 256; the whole %lld -> %lld)",
                  g_powerAsked[i].first + 1, kind == 1 ? "evened the shields (the most a quadrant changed)" : kind == 2 ? "moved shields to the guns" :
                  "moved the guns' energy to the shields", moved, s0[0], s0[1], s0[2], s0[3], s1[0], s1[1], s1[2], s1[3], e0, e1, emax,
                  (long long)s0[0] + s0[1] + s0[2] + s0[3] + e0, (long long)s1[0] + s1[1] + s1[2] + s1[3] + e1);
        }
        g_powerAsked.clear();
        pilot_frame(now);
        soak_pilot_frame(now);
    } else if (g_role == 2 || rig_gunner()) {
        gunner_frame(now);
        soak_gunner_frame(now);
        if (g_powerLocal) {
            priv_ship_power(g_powerLocal, kPowerStep);
            g_powerLocal = 0;
        }
    }
}

void priv_crew_stall_release() {
    // (a test of the stall's cause: the soak's held keys let go -- the trigger, Tab, a key of its sequence)
    if (g_bot.firing) bot_trigger(false);
    if (g_jl.burning) jl_burner(false);
    if (g_soakKeyDown >= 0) { KEYBOARD_AddKey((KBD_KEYS)g_soakKeyDown, false); g_soakKeyDown = -1; }
}

std::string priv_crew_stall_state() {
    // (for the stall watcher: our role and turret, the files the game has open, the soak's keys and trigger)
    std::string out = "role " + std::to_string(g_role) + " turret " + std::to_string(g_flight.seat) + ", open files:";
    for (std::map<Bit16u, OpenFile>::const_iterator it = g_files.begin(); it != g_files.end(); ++it) out += " " + it->second.name;
    if (g_files.empty()) out += " none";
    out += ", soak keys waiting " + std::to_string(g_soakKeys.size()) + (g_soakKeyDown >= 0 ? " (one held)" : "");
    out += g_bot.firing ? ", the trigger held" : "";
    out += g_jl.burning ? ", Tab held" : "";
    if (g_jl.on) out += ", pilot's loop state " + std::to_string((int)g_jl.state);
    return out;
}

int priv_crew_system_id() {
    return priv_in_flight() ? g_flight.systemId : 0;        // (as the last frame read it)
}

bool priv_crew_turret_report(int *turret, Bit32s *yaw, Bit32s *pitch, Bit32s m[9], bool *fire, unsigned *shots, bool *tractor, Bit32u *tractorId) {
    if (g_role != 2 || !priv_in_flight() || g_ownFlight || !g_flight.joined) return false;
    if (g_flight.seat < 1 || !priv_turret(g_flight.seat, yaw, pitch, m)) return false;
    *turret = g_flight.seat;
    const bool seated = priv_view() == 3 + g_flight.seat;
    *fire = g_flight.firing && seated;
    *shots = g_flight.shots;
    // the beam held from our turret's seat, when the ship's tractor is that turret's (the game's own rule, seg120:061F),
    // on the pilot's pod we target (a copy of it here: its id in the pilot's game)
    *tractor = (g_flight.tractorKey || g_flight.tractorButton) && seated && priv_ship_tractor_station(priv_player_ship()) == g_flight.seat;
    *tractorId = *tractor ? priv_session_pilot_pod_id(priv_player_target()) : 0;
    if (*tractor && !*tractorId) *tractor = false;
    return true;
}

bool priv_crew_volley_new() {
    return g_role == 2 && g_flight.volleyNew;
}

int priv_crew_recent_volleys(PrivVolleyData out[], int cap, double maxAgeMs) {
    g_flight.volleyNew = false;
    int n = 0;
    const double now = PIC_FullIndex();
    for (size_t i = 0; i < g_flight.volleys.size() && n < cap; i++) {
        if (now - g_flight.volleys[i].at <= maxAgeMs && g_flight.volleys[i].n > 0) out[n++] = g_flight.volleys[i];
    }
    return n;
}

void priv_crew_pilot_clock(Bit32u ms) {
    if (g_role != 2) return;
    g_pilotNow.clockMs = ms;
    g_pilotNow.clockAt = PIC_FullIndex();
}

// (the pilot's side) a gunner's volley: kept by its number until shown; when it was made, by our clock, is our stamp
// it echoed and the time it held it, less half of what is left -- the way back (the way there taken as long)
void priv_crew_take_volley(int turret, const PrivVolleyData &v) {
    if (g_role != 1 || turret < 1 || turret > 2 || v.n <= 0) return;
    TurretNow &t = g_turrets[turret];
    for (size_t i = 0; i < t.volleys.size(); i++) {
        if (t.volleys[i].seq == v.seq) return;
    }
    const double now = PIC_FullIndex();
    const double trip = (double)(Bit32u)((Bit32u)now - v.stateMs - v.heldMs);     // (our clock's ms, wrapping)
    const double oneWay = trip < 0 || trip > 2000 ? 0 : trip / 2;
    PrivVolleyData k = v;
    k.at = now - oneWay;
    t.volleys.push_back(k);
    while (t.volleys.size() > 8) t.volleys.pop_front();
    static unsigned told;
    if (told++ % 60 == 0) wclog(1, "Privateer: crew: turret %d's volley %u: %d bolts, the link's way %.0f ms (the round trip %.0f)", turret, v.seq, v.n, oneWay, trip);
}

void priv_crew_take_turret(int turret, Bit32s yaw, Bit32s pitch, const Bit32s m[9], bool fire, unsigned shots, bool tractor, Bit32u tractorId) {
    if (g_role != 1 || turret < 1 || turret > 2) return;
    TurretNow &t = g_turrets[turret];
    t.tractor = tractor;
    t.tractorId = tractorId;
    t.at = PIC_FullIndex();
    t.yaw = yaw;
    t.pitch = pitch;
    for (int i = 0; i < 9; i++) t.m[i] = m[i];
    t.fire = fire;
    if (!t.counted || shots < t.shots) t.shown = shots;     // (the first word of a flight: nothing to show yet)
    t.counted = true;
    t.shots = shots;
}

bool priv_crew_key(int kbdKey, bool pressed) {
    if (kbdKey == KBD_esc && g_launchWaitSince >= 0 && !priv_in_flight()) {
        // (our launch held at the pad: Esc lets it go on in our own ship -- put back at the pilot's base at once)
        if (pressed) g_launchWaitEsc = true;
        return true;
    }
    if (kbdKey == KBD_b && g_role == 2 && priv_in_flight() && !g_ownFlight && !priv_tapping()) {
        // The crew's tractor beam, held (the game's own is the launcher's button, Enter, from the turret that has it --
        // Enter is the crew's power key): the pilot's game fires it on the pod we target (priv_crew_turret_report)
        g_flight.tractorKey = pressed;
        if (pressed) g_flight.tractorPressed = true;      // (looked at in the frame: the ship's weapons are far data)
        return true;
    }
    if (!pressed || priv_tapping() || !priv_in_flight() || g_ownFlight || (g_role != 2 && !rig_gunner())) return false;
    if ((kbdKey >= KBD_1 && kbdKey <= KBD_9) || kbdKey == KBD_0) g_commKeyAt = PIC_FullIndex();     // (a comm menu's choice, perhaps)
    if (g_role == 2 && g_flight.joined && (kbdKey == KBD_s || kbdKey == KBD_enter || kbdKey == KBD_tab)) {
        // The crew's hand on the ship's power (the user, 2026-11-25: the game's shield level from a crew seat "is too
        // destructive. Can we have toggle like s to rebalance shields to be more even and enter to draw shield energy
        // to guns if guns energy are not full and tab can move gun energy back to shields if shields are not full.
        // Energy should be conserved"): told to the pilot's game, where the ship is; done on our copy too (a gunner's
        // guns draw on its copy's pool; its shields are the pilot's reports again at the next one).  The game's own S,
        // Enter and Tab (the shield level, the missiles, the afterburner) are the pilot's.
        const int kind = kbdKey == KBD_s ? 1 : kbdKey == KBD_enter ? 2 : 3;
        priv_session_crew_key(kind);
        g_powerLocal = kind;        // (at the frame: the ship's far data)
        return true;
    }
    switch (kbdKey) {
    case KBD_a: case KBD_j: case KBD_x: case KBD_enter: case KBD_tab:
    case KBD_f1: case KBD_f2: case KBD_f3: case KBD_f4: case KBD_f5: case KBD_f6: case KBD_f7: case KBD_f8: case KBD_f9:
        // the autopilot, the jump, the hold's ejection, the missiles and the afterburner are the pilot's; the view is
        // our turret's (a passenger looks where it likes)
        if (kbdKey >= KBD_f1 && kbdKey <= KBD_f4 && !g_flight.seat) return false;
        if (kbdKey == KBD_f1 || (g_flight.seat && kbdKey == (g_flight.seat == 1 ? KBD_f5 : KBD_f6))) return false;   // (the comms' seat, and back)
        return true;
    default:
        return false;
    }
}

void priv_crew_controls(Bit32u rec) {
    if (g_ownFlight || (g_role != 2 && !rig_gunner())) return;
    const Bit8u b = mem_readb(rec + 0x1E);
    g_flight.firing = (b & 0x04) != 0;
    g_flight.tractorButton = (b & 0x02) != 0 && g_flight.seat && priv_view() == 3 + g_flight.seat;   // (a turret's: its beam alone)
    if (b & 0x02) mem_writeb(rec + 0x1E, (Bit8u)(b & ~0x02));       // (no missile is a gunner's to launch)
}

void priv_crew_take_key(int seat, int key) {
    if (g_role != 1 || !priv_in_flight() || key < 1 || key > 3 || g_powerAsked.size() >= 8) return;
    g_powerAsked.push_back(std::make_pair(seat, key));       // (at the frame: the ship's far data; a list has a cap)
}

bool priv_crew_no_wings() { return g_role == 2; }

// The comm menu's choice in a copy's record is ours only after a digit of ours: the copy of a ship that has just said a
// line thinks for a while (priv_let_think), and its own AI writes its record too -- forwarded, the pilot's real ship was
// sent "message 0" every frame for seconds (a militia's: "This is your last run!", the pilot destroyed later; the
// user's gunner's log, 2026-11-30)
bool priv_crew_comm_chosen() {
    const double now = PIC_FullIndex();
    return g_role == 2 && now - g_commKeyAt >= 0 && now - g_commKeyAt < 3000;
}

bool priv_crew_hit(Bit16u target, Bit16u source) {
    (void)source;
    // (a gunner's copy of the ship: the pilot's game decides what hits it; its shields and armour are told)
    return g_role == 2 && !g_ownFlight && target && target == priv_player_ship();
}

extern double g_flightFrameAt;
void priv_crew_tick() {
    soak_keys_step();
    // (the soak's gunner lets go of its trigger once its frames stop -- its jump: held through it, the game waited for
    // the release and stood on a dark picture; a player lets go -- PRIVSTALLRELEASE showed the frames come back at once)
    if (g_bot.firing && priv_in_flight() && PIC_FullIndex() - g_flightFrameAt > 500) bot_trigger(false);
    if (!priv_in_flight() && !g_soakKeys.empty() && g_soakKeyDown < 0) g_soakKeys.clear();
    if (g_bot.firing && !priv_in_flight()) bot_trigger(false);
    if (g_jl.burning && !priv_in_flight()) jl_burner(false);
    if (g_role == 1 && priv_found() && !priv_in_flight()) {
        // (the pilot's, at a base: the game's own two bytes of where it is -- a jump's moment without our ship too, when
        // they are still the launch's.  The way since the launch is cleared by the next launch, not here: the jump's
        // moment had cleared it, and the crew had no way after the pilot -- the user, 2026-11-30, the gunners launched
        // again "were put into turrets" in the system the pilot had left)
        if (priv_r8(kBaseByte) != 0xFF) {       // (0xFF: no base -- the title after a death, until a game is loaded)
            g_way.base = priv_r8(kBaseByte);
            g_way.baseSystem = priv_r8(kBaseSystemByte);
        } else {
            g_way.base = g_way.baseSystem = -1;
        }
    }
}

void priv_file_opened(const char *fullname, Bit16u entry, bool created) {
    if (!priv_found()) return;
    priv_ships_file_opened(fullname, entry);
    OpenFile f;
    f.name = fullname;
    f.created = created;
    f.read = f.written = 0;
    g_files[entry] = f;
    if (created && file_log() && strcasecmp(fullname, "PLAYTYPE.IFF") == 0) log_callers("created", fullname);
    if (created && strcasecmp(fullname, "PLAYTYPE.IFF") == 0 && !priv_in_flight() && g_phase == PHASE_BASE) {
        // the game begins to write its ship: a launch (or a registration, or a load: PHASE_WRITTEN's read tells).  The
        // hull byte is set now: the flight's set-up reads it before it reads the ship's file (set at that read, or at
        // the score's read before it, the game's error 6482)
        g_ownFlight = true;
        const bool loading = loading_now();
        if (!loading && gunner() && !g_pilot.file.empty() && g_pilot.hull >= 0 && g_pilot.hull <= 3) {
            g_own.hull = priv_r8(kHullByte);
            priv_w8(kHullByte, (Bit8u)g_pilot.hull);
            g_ownFlight = false;
        }
        g_ownBase = -1;
        if (!loading && g_role == 2 && g_pilotNow.known && g_pilotNow.base >= 0 && g_pilotNow.baseSystem > 0 &&
            (g_pilotNow.base != priv_r8(kBaseByte) || g_pilotNow.baseSystem != priv_r8(kBaseSystemByte))) {
            // The launch begins where the pilot is, or set out from: the game's own two bytes of where it is (the base,
            // its system: ds:6556, ds:6557 -- a new pilot's game at Achilles with Oxford's two launched over Oxford,
            // measured), which the landing writes again.
            g_ownBase = priv_r8(kBaseByte);
            g_ownBaseSystem = priv_r8(kBaseSystemByte);
            priv_w8(kBaseByte, (Bit8u)g_pilotNow.base);
            priv_w8(kBaseSystemByte, (Bit8u)g_pilotNow.baseSystem);
            wclog(1, "Privateer: crew: this launch is from the pilot's base (base %d of system %d; ours was base %d of system %d)", g_pilotNow.base,
                  g_pilotNow.baseSystem, g_ownBase, g_ownBaseSystem);
        }
    }
}

void priv_file_read(Bit16u entry, Bit8u *data, Bit16u amount) {
    (void)data;
    std::map<Bit16u, OpenFile>::iterator it = g_files.find(entry);
    if (it == g_files.end() || !priv_found()) return;
    it->second.read += amount;
}

void priv_file_written(Bit16u entry, const Bit8u *data, Bit16u amount) {
    (void)data;
    std::map<Bit16u, OpenFile>::iterator it = g_files.find(entry);
    if (it == g_files.end() || !priv_found()) return;
    it->second.written += amount;
}

void priv_file_closed(Bit16u entry) {
    priv_ships_file_closed(entry);
    std::map<Bit16u, OpenFile>::iterator it = g_files.find(entry);
    if (it == g_files.end()) return;
    const OpenFile &f = it->second;
    if (file_log() && priv_found() && f.name.find(".TRE") == std::string::npos && f.name.find("PRCD.EXE") == std::string::npos) {
        wclog(1, "Privateer: file %s %s, %u read, %u written, closed (%s)", f.name.c_str(), f.created ? "created" : "opened", f.read, f.written,
              priv_in_flight() ? "in flight" : "not in flight");
    }
    if (priv_found() && f.created && f.written && strcasecmp(f.name.c_str(), "PLAYTYPE.IFF") == 0 && !priv_in_flight()) {
        // (a load writes it too, from the saved game, and reads it back: that read finds no pilot's ship wanted --
        // told from a launch's by the saved game still being open)
        const bool loading = loading_now();
        g_phase = loading ? PHASE_BASE : PHASE_WRITTEN;
    }
    g_files.erase(it);
}

}  // namespace wc

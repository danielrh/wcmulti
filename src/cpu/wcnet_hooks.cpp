/*
 *  Per-instruction hook dispatcher.
 *
 *  wc_net_check_cpu_hooks() runs before every instruction of the normal CPU
 *  core.  A bitmap of interesting instruction pointers keeps the common case
 *  to a single table lookup; only when IP matches do we read the overlay
 *  stubs to confirm the segment.
 */
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include "wc_fprof.h"
#include <string.h>
#include <ctype.h>
#include <signal.h>
#include <time.h>
#include <math.h>
#include <deque>
#include <string>
#include <vector>
#include "wc_net.h"
#include "wcnet_session.h"
#include "wcnet_events.h"
#include "wcnet_vm.h"
#include "wcnet_memory.h"
#include "wcnet_code.h"
#include "wcnet_game.h"
#include "wcnet_perf.h"
#include "wcnet_log.h"
#include "wcnet_rv.h"
#include "wcnet_retrovega.h"
#include "wcnet_academy.h"
#include "wcnet_lab.h"
#include "wcnet_tie.h"
#include "wcnet_tie_session.h"
#include "wcnet_priv.h"
#include "wcnet_tv.h"
#include "wcnet_rap.h"
#include "wcnet_p2.h"
#include "wcnet_wc3.h"
#include "wcnet_priv_hires.h"
#include "wcnet_wch.h"
#include "wcnet_tiedemo.h"
#include "wcnet_xw.h"
#include "wcnet_xw640.h"
#include "wcnet_armada.h"
#include "wcnet_armada_hires.h"
#include "wcnet_ipx.h"
#include "wcnet_tie640.h"
#include "wcnet_doom.h"
#include "wcnet_wolf.h"
#include "paging.h"
#include "callback.h"
#include "cpu.h"
#include "regs.h"
#include "joystick.h"
#include "keyboard.h"
#include "mouse.h"
#include "pic.h"
#include "vga.h"
#include <time.h>

extern std::string incoming_text;

bool wc_net_watch[0x10000];   // IPs with a hook, whatever the segment (tested in line by the CPU cores)
Bit16u wc_net_watch_cs[0x10000];   // the segment a watched IP is watched in (0: any), wc::watch_at
Bit32u wc_net_exact32[1024];  // a 32-bit program's places themselves (wc_net.h)
int wc_net_exact32_n = 0;
bool wc_net_watch32[0x10000]; // ... and the low words of a 32-bit program's EIPs (TIE Fighter: wcnet_tie.cpp)
Bit32s wc_net_countdown = 0;  // instructions until the next periodic call

bool W32_Active();                                  // (the Win32 layer, src/w32)
bool W32_Screenshot(const std::string &path);
std::string W32_Backtrace(int max);

void GFX_DumpNextFrame(const char *path);     // (src/gui/sdlmain.cpp: the next picture, the overlay on it)
namespace wc {

#define g_watch wc_net_watch
static bool g_watchReady = false;
static int g_asyncCounter = 0;
static bool g_skipBarracks = false;

static void watch(Bit16u ip) { g_watch[ip] = true; wc_net_watch_cs[ip] = 0; }
// ... in one code segment only; a second segment asking for the same IP (or a plain watch) makes it any segment's
void watch_at(Bit16u seg, Bit16u ip) {
    if (!g_watch[ip]) {
        g_watch[ip] = true;
        wc_net_watch_cs[ip] = seg;
    } else if (wc_net_watch_cs[ip] != seg) {
        wc_net_watch_cs[ip] = 0;
    }
}

// Between "mission about to start" and "mission ended", and once the first
// in-flight frame has run: what the test aids mean by "in space".  It does
// not depend on a network session or on stale slot data from the last mission.
static bool g_inMission = false;
static bool g_briefed = false;
static int g_rockOnto = -1;      // test aid: the slot a rock is to be put onto when the next frame begins   // WC2: the session was told of the mission in the barracks, before the briefing
static bool g_frameSeen = false;
static int g_flightCount = 0;  // missions that reached their first frame
static bool in_flight() { return g_inMission && g_frameSeen; }
// ... for the key script's clock and its "wait" item: a game module's flight counts too (the TIE demo's)
static bool script_in_flight() { return in_flight() || (tdm_found() && tdm_in_flight()) || (xw_found() && xw_in_flight()) || (wc3_found() && wc3_flying()); }
// A key script's "!until=" condition: room=<n> (Wing Commander III's and IV's gameflow idle in that room), flight.
static bool script_condition(const std::string &cond) {
    if (cond.compare(0, 5, "room=") == 0) return wc3_found() && wc3_room_idle() && wc3_room() == atoi(cond.c_str() + 5);
    if (cond == "flight") return script_in_flight();
    return true;
}
// The page's stick steers in a flight and moves a pointer in a menu.  A simulator's flight is flown like any other but is no
// mission (the hooks stand aside for it: in_simulation, g_rvSimulator), and in_flight says no: so the stick drifted the
// pointer like a mouse's, a turn that never stopped (WC1's TrainSim, RetroVega's simulator).  WC1's simulator has screens
// of its own around its flight: it is flying while its loop keeps coming round.
static bool g_rvSimulator = false;   // between RV.EXE's simulatorStart and simulatorEnd: it has no screens of its own
static double g_simLoopMs = -1e9;    // PIC_FullIndex at WC1's simulator's last mainLoopTop
static bool stick_flying() {
    return in_flight() || g_rvSimulator || (in_simulation > 0 && PIC_FullIndex() - g_simLoopMs < 1000);
}
static void simulator_loop_came_round() {
    if (PIC_FullIndex() - g_simLoopMs >= 1000) {
        wclog(1, "simulator: its flight is running");
    }
    g_simLoopMs = PIC_FullIndex();
}
bool before_first_frame() { return g_inMission && !g_frameSeen; }

// The mission most recently started on this machine: after a death the game
// falls back to its title loop, and a forced-mission game flies it again.
static bool g_haveLastMission = false;
static int g_lastMission = 0;
static int g_lastSeries = 1;

// A campaign begun in the middle of a series (MIS > 0): the series' earlier
// missions were not flown, and the game adds up a series' victory points
// to choose between its winning and its losing path (compute_victory,
// ovr161:027D).  Unflown they count nothing -- Gimle 2 and 3 flown and won
// after starting at Gimle 2 led to the losing path's Scimitars.  They are
// credited as won when the first mission flown is scored.
static int g_creditSeries = 0, g_creditMissions = 0;

static void credit_skipped_missions() {
    if (!g_creditMissions || !ds::known(ds::campaignTable) || !ds::known(ds::victoryPoints)) {
        return;
    }
    int series = rd8(ds::currentSeries), missions = g_creditMissions;
    g_creditMissions = 0;
    if (series != g_creditSeries || series < 1) {
        return;
    }
    Bit16u record = (Bit16u)(rd16(ds::campaignTable) + 0x5a * (series - 1));
    int points = 0;
    for (int m = 0; m < missions && m < 4; m++) {
        for (int objective = 0; objective < 16; objective++) {
            points += (Bit8s)rd8((Bit16u)(record + 0xa + 0x14 * m + 4 + objective));
        }
    }
    wr16(ds::victoryPoints, (Bit16u)(rd16(ds::victoryPoints) + points));
    wclog(1, "series %d began at its mission %d: the %d before it count as won, %d victory points (%d now, %d win the series)",
          series, missions, missions, points, (int)rd16(ds::victoryPoints), (int)rd16((Bit16u)(record + 3)));
}

// One line of campaign state for the logs: mission, status, the pilot byte of
// each ship slot and the eight "killed in mission" words.
static std::string mission_state_line() {
    char buf[64];
    snprintf(buf, sizeof(buf), "mission %d/%d status %d pilots", rd8(ds::currentMission), rd8(ds::currentSeries),
             rd16(ds::missionStatus));
    std::string line = buf;
    for (int slot = 0; slot <= kMaxShipSlot; slot++) {
        snprintf(buf, sizeof(buf), " %02x", rd8((Bit16u)(ds::shipStateByte + slot)));
        line += buf;
    }
    line += " kia";
    for (int i = 0; i < 8; i++) {
        snprintf(buf, sizeof(buf), " %d", rd16((Bit16u)(ds::statusPilots + 2 * i)));
        line += buf;
    }
    return line;
}

// The asteroid or mine field around this machine's own ship, for the logs:
// how many fields the nav point has, whether we are inside one, and the
// slots of its rocks or mines.
static std::string field_state_line() {
    char buf[64];
    snprintf(buf, sizeof(buf), "fields %d %s rocks", rd16(ds::fieldCount), rd16(ds::currentField) ? "inside" : "outside");
    std::string line = buf;
    for (int i = 0; i < 0x14; i++) {
        int slot = rd8((Bit16u)(ds::entitiesToDespawn + i));
        if (slot != 0xff && (entity_type(slot) == ET_ASTEROID || entity_type(slot) == ET_MINE)) {
            snprintf(buf, sizeof(buf), " %d", slot);
            line += buf;
        }
    }
    return line;
}

// Test aids for the key script: a ship of the mission that no human flies,
// our own ship turned to face a slot, and one of our field's rocks (or mines)
// put on a ship so the game's own collision code finds them touching.
static int first_npc_ship() {
    for (int slot = kMinShipSlot; slot <= kMaxShipSlot; slot++) {
        if (entity_type(slot) == ET_SHIP && !(g_session && g_session->is_remote_player_slot(slot))) {
            return slot;
        }
    }
    return -1;
}

// the first ship of a side not ours (commAnimInfo: a word per slot, the side)
static int first_foe_ship() {
    Bit16u ours = rd16(ds::commAnimInfo);
    for (int slot = kMinShipSlot; slot <= kMaxShipSlot; slot++) {
        if (entity_type(slot) == ET_SHIP && rd16((Bit16u)(ds::commAnimInfo + 2 * slot)) != ours) {
            return slot;
        }
    }
    return -1;
}

static int first_rock() {
    for (int i = 0; i < 0x14; i++) {
        int slot = rd8((Bit16u)(ds::entitiesToDespawn + i));
        if (slot != 0xff && (entity_type(slot) == ET_ASTEROID || entity_type(slot) == ET_MINE)) {
            return slot;
        }
    }
    return -1;
}

static int script_slot(const char *arg) {
    if (strcmp(arg, "target") == 0) {
        // the ship our own targeting has picked (the missile lock's target byte; 0xff = none)
        Bit8u t = ds::known(ds::missileTarget) ? rd8((Bit16u)(ds::missileTarget + kPlayerSlot)) : 0xff;
        return t == 0xff ? -1 : (int)t;
    }
    return strcmp(arg, "npc") == 0 ? first_npc_ship() : strcmp(arg, "foe") == 0 ? first_foe_ship()
           : strcmp(arg, "rock") == 0 ? first_rock() : atoi(arg);
}

static void face_slot(int target) {
    double r[3], u[3], f[3], nf[3], nr[3], nu[3];
    Vec3 own = read_vec(vec_slot(ds::gPositionVector, kPlayerSlot));
    Vec3 pos = read_vec(vec_slot(ds::gPositionVector, target));
    Vec3 vr = read_vec(vec_slot(ds::gOrientationRightVector, kPlayerSlot));
    Vec3 vu = read_vec(vec_slot(ds::gOrientationUpVector, kPlayerSlot));
    Vec3 vf = read_vec(vec_slot(ds::gOrientationFrontVector, kPlayerSlot));
    r[0] = vr.x; r[1] = vr.y; r[2] = vr.z;
    u[0] = vu.x; u[1] = vu.y; u[2] = vu.z;
    f[0] = vf.x; f[1] = vf.y; f[2] = vf.z;
    nf[0] = (double)pos.x - own.x; nf[1] = (double)pos.y - own.y; nf[2] = (double)pos.z - own.z;
    double len = sqrt(nf[0] * nf[0] + nf[1] * nf[1] + nf[2] * nf[2]);
    if (len < 1) {
        return;
    }
    for (int i = 0; i < 3; i++) nf[i] /= len;
    // right = up x front, up = front x right, keeping the game's handedness
    #define WC_CROSS(o, a, b) do { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; } while (0)
    double c[3];
    WC_CROSS(c, r, u);
    double hand = (c[0] * f[0] + c[1] * f[1] + c[2] * f[2]) < 0 ? -1 : 1;
    WC_CROSS(nr, u, nf);
    len = sqrt(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]);
    if (len < 1) {
        WC_CROSS(nr, f, nf);
        len = sqrt(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]);
        if (len < 1) {
            return;
        }
    }
    for (int i = 0; i < 3; i++) nr[i] = nr[i] / len * hand;
    WC_CROSS(nu, nf, nr);
    for (int i = 0; i < 3; i++) nu[i] *= hand;
    #undef WC_CROSS
    Vec3 o;
    o.x = (Bit32s)lround(nr[0] * 256); o.y = (Bit32s)lround(nr[1] * 256); o.z = (Bit32s)lround(nr[2] * 256);
    write_vec(vec_slot(ds::gOrientationRightVector, kPlayerSlot), o);
    o.x = (Bit32s)lround(nu[0] * 256); o.y = (Bit32s)lround(nu[1] * 256); o.z = (Bit32s)lround(nu[2] * 256);
    write_vec(vec_slot(ds::gOrientationUpVector, kPlayerSlot), o);
    o.x = (Bit32s)lround(nf[0] * 256); o.y = (Bit32s)lround(nf[1] * 256); o.z = (Bit32s)lround(nf[2] * 256);
    write_vec(vec_slot(ds::gOrientationFrontVector, kPlayerSlot), o);
}

// Returns the rock's slot, or -1 when we have none.  With our own ship as
// the target the rock goes dead ahead of it instead, flying along, so our
// guns cannot miss it.
static int rock_onto(int target) {
    int rock = first_rock();
    if (rock != -1 && target == kPlayerSlot) {
        enum { kAhead = 2800 };  // in lengths of the front vector (256): where the two guns' bolts have converged
        Vec3 p = read_vec(vec_slot(ds::gPositionVector, kPlayerSlot));
        Vec3 f = read_vec(vec_slot(ds::gOrientationFrontVector, kPlayerSlot));
        p.x += f.x * kAhead; p.y += f.y * kAhead; p.z += f.z * kAhead;
        write_vec(vec_slot(ds::gPositionVector, rock), p);
        write_vec(vec_slot(ds::gVelocityVector, rock), read_vec(vec_slot(ds::gVelocityVector, kPlayerSlot)));
    } else if (rock != -1) {
        // Coming the other way, so the two meet at twice the ship's speed;
        // and they meet in the frame that begins now: the ship will have
        // moved by its velocity and the rock by the opposite, so the rock
        // starts two of those steps ahead of the ship.
        Vec3 p = read_vec(vec_slot(ds::gPositionVector, target));
        Vec3 v = read_vec(vec_slot(ds::gVelocityVector, target));
        p.x += 2 * v.x; p.y += 2 * v.y; p.z += 2 * v.z;
        write_vec(vec_slot(ds::gPositionVector, rock), p);
        v.x = -v.x; v.y = -v.y; v.z = -v.z;
        write_vec(vec_slot(ds::gVelocityVector, rock), v);
        // where the last frame drew the ship: the game lets a rock it did not
        // draw vanish instead of colliding (ovr141:2411)
        wr16((Bit16u)(ds::entityCullStatus + 2 * rock), rd16((Bit16u)(ds::entityCullStatus + 2 * target)));
        wr16((Bit16u)(ds::entityScreenY + 2 * rock), rd16((Bit16u)(ds::entityScreenY + 2 * target)));
    }
    return rock;
}

// Test aid: the game's screen as a PPM file, for runs with no display: VGA
// mode 13h (320x200 from A000:0) or a 256-colour VESA mode (what the CRTC
// shows of video memory: TIE Fighter's 640x480).  A text mode goes to the
// same name with .txt instead: its 80 x 25 characters.
static bool write_screenshot(const std::string &path) {
    if (::W32_Active()) return ::W32_Screenshot(path);           // (a Windows program's screen: src/w32)
    if (wc::xw640_on()) return wc::xw640_shot(path);       // (X-Wing's)
    if (wc::tie640_on()) return wc::tie640_shot(path);     // (the TIE demo's 640x400 picture; !low= the game's own)
    if (vga.mode == M_TEXT) {
        std::string txt = path.size() > 4 && path.compare(path.size() - 4, 4, ".ppm") == 0 ? path.substr(0, path.size() - 4) + ".txt" : path + ".txt";
        FILE *f = fopen(txt.c_str(), "wb");
        if (!f) {
            return false;
        }
        const Bitu cols = vga.draw.address_add / 2 ? vga.draw.address_add / 2 : 80, rows = 25;
        for (Bitu y = 0; y < rows; y++) {
            for (Bitu x = 0; x < cols && x < 132; x++) {
                Bit8u c = mem_readb(0xB8000 + (PhysPt)(vga.config.real_start * 2 + (y * cols + x) * 2));
                fputc(c >= 32 && c < 127 ? c : c == 0 ? ' ' : '.', f);
            }
            fputc('\n', f);
        }
        fclose(f);
        return true;
    }
    Bitu width = 320, height = 200;
    bool banked = vga.mode == M_VGA;
    if (vga.mode == M_LIN8) {
        width = vga.draw.width;
        height = vga.draw.height;
    } else if (!banked) {
        wclog(1, "screenshot: video mode %d is not one the test aid reads", (int)vga.mode);
        return false;
    }
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    fprintf(f, "P6\n%u %u\n255\n", (unsigned)width, (unsigned)height);
    for (Bitu y = 0; y < height; y++) {
        for (Bitu x = 0; x < width; x++) {
            Bit8u index = banked ? mem_readb(0xA0000 + (PhysPt)(y * 320 + x))
                                 : vga.draw.linear_base[(vga.config.real_start + y * vga.draw.address_add + x) & vga.draw.linear_mask];
            const RGBEntry &c = vga.dac.rgb[index];
            fputc((c.red << 2) | (c.red >> 4), f);
            fputc((c.green << 2) | (c.green >> 4), f);
            fputc((c.blue << 2) | (c.blue >> 4), f);
        }
    }
    fclose(f);
    return true;
}

bool hooks_screenshot(const std::string &path) { return write_screenshot(path); }

// Test aid: with WCNET_AUTOKEYS=1 press Enter every 1.5 s so a headless
// instance advances through the briefing on its own (scripts/wcnet-smoke.sh).
static void auto_keys() {
    static int enabled = -1;
    static double lastMs = 0;
    static bool pressed = false;
    if (enabled < 0) {
        const char *env = getenv("WCNET_AUTOKEYS");
        enabled = (env && env[0] && env[0] != '0') ? 1 : 0;
    }
    if (!enabled) {
        return;
    }
    static KBD_KEYS key = KBD_enter;
    static int autopilots = 0;
    double now = PIC_FullIndex();
    if (pressed && now - lastMs > 60) {
        KEYBOARD_AddKey(key, false);
        pressed = false;
    } else if (!pressed && now - lastMs > 1500) {
        bool flying = in_flight();
        if (flying && getenv("WCNET_KEYSCRIPT")) {
            return;  // the key script flies this instance
        }
        if (flying && autopilots < 3 && now - lastMs > 8000) {
            key = KBD_a;  // engage autopilot: the enemies come to us
            autopilots++;
        } else if (flying) {
            return;  // in space: leave the controls alone
        } else {
            key = KBD_enter;  // advance the briefing / menus
        }
        KEYBOARD_AddKey(key, true);
        pressed = true;
        lastMs = now;
    }
}

// Test aid: WCNET_KEYSCRIPT="<t>:<item>,<t>:<item>,..." runs a scripted
// flight once the player is in space: at <t> emulated seconds after that,
// <item> is a key to hold for 150 ms (one letter or digit, enter, esc) or
// "@<tag>", which writes the data segment to WCNET_DUMP_DIR/<tag>.bin and
// logs the comm line and the VDU text, so two instances' views of the same
// orders can be diffed, or "!status=<n>", which ends the mission the way the
// game would (1 landed, 2 ejected, 4 died, 5 quit), "!kill=<slot>", which on
// the server destroys that ship as a kill by the player would,
// "!poke=<hex offset>:<hex byte>", which writes the data segment,
// "!mouse=<x>:<y>", which puts the pointer there (fractions of the range),
// "!button=<n>:<1|0>", which presses or releases a mouse button,
// "!mickey=<dx>:<dy>", relative motion alone (the pointer stays put),
// "!pos=<x>:<y>:<z>", which moves our own ship, "!face=<slot|npc|rock>",
// which turns it towards that slot, "!rock=<slot|npc>", which puts one of our
// field's rocks or mines on that ship (0: dead ahead of our own),
// "!rocks=<1|0|2>", which switches the asteroid and mine fields (2: soft),
// "!shot=<name>", which writes the screen to WCNET_DUMP_DIR/<name>.ppm,
// "!frame=<name>", the picture as the window shows it, the emulator's lines over it (the overlay), the same way,
// "!hit=<qty>[:back]", which damages our own ship as a hit from ahead would,
// "!shoot=<slot|npc>:<qty>[:back]", which damages that ship the same way,
// "!tail=<slot|npc|foe>[:<km>]", which puts our ship that far behind that one, facing its way
// (a slot: a number, "npc" the first other ship, "foe" the first of another side),
// "!say=<text>", which sends a comms message or command ("_" for a space),
// "!where", which logs where the program is and who called it, "!quit", which ends the emulator (a rig's script done),
// "!steer", which logs how the game reads its steering pointer (WC2),
// "!mem", which logs how much of its heap the game has free (WC2),
// "!joystick=<1|0>", which puts stick A on the game port or takes it off,
// "!joy=<x>:<y>", which moves it (-1..1), "!joybutton=<1|2>:<1|0>",
// "+<key>" / "-<key>", which hold and release a key, or "wait", which holds
// the script until the next mission reaches its first frame and restarts
// the clock there ("skip" does the same and taps Esc every two seconds
// meanwhile, through the scenes on the way).  The clock starts at the first in-flight frame of the
// first mission and keeps running through debriefings and cutscenes.
struct ScriptStep {
    double at;
    std::string item;
};

static KBD_KEYS script_key(const std::string &name) {
    static const struct { const char *name; KBD_KEYS key; } kNamed[] = {
        { "enter", KBD_enter }, { "esc", KBD_esc }, { "space", KBD_space }, { "tab", KBD_tab },
        { "f1", KBD_f1 }, { "f2", KBD_f2 }, { "f3", KBD_f3 }, { "f4", KBD_f4 }, { "f12", KBD_f12 },
        { "f5", KBD_f5 }, { "f6", KBD_f6 }, { "f7", KBD_f7 }, { "f8", KBD_f8 }, { "f9", KBD_f9 }, { "f10", KBD_f10 },
        { "backspace", KBD_backspace }, { "up", KBD_up }, { "down", KBD_down }, { "left", KBD_left },
        { "right", KBD_right }, { "comma", KBD_comma }, { "period", KBD_period }, { "equals", KBD_equals },
        { "minus", KBD_minus }, { "backslash", KBD_backslash }, { "kp0", KBD_kp0 }, { "kpperiod", KBD_kpperiod },
        { "kpmultiply", KBD_kpmultiply }, { "bracketleft", KBD_leftbracket }, { "bracketright", KBD_rightbracket },
        { "grave", KBD_grave },         // (Privateer's high-resolution picture flipped)
        { "alt", KBD_leftalt },         // (+alt, a letter, -alt: RetroVega's Alt+C cloak)
        { "ctrl", KBD_leftctrl }, { "shift", KBD_rightshift },     // (Raptor's fire and mega bomb)
    };
    for (size_t i = 0; i < sizeof(kNamed) / sizeof(kNamed[0]); i++) {
        if (name == kNamed[i].name) return kNamed[i].key;
    }
    if (name.size() == 3 && name[0] == 'k' && name[1] == 'p' && name[2] >= '1' && name[2] <= '9') {
        static const KBD_KEYS kPad[9] = { KBD_kp1, KBD_kp2, KBD_kp3, KBD_kp4, KBD_kp5, KBD_kp6, KBD_kp7, KBD_kp8, KBD_kp9 };
        return kPad[name[2] - '1'];     // (kp1..kp9: TIE Fighter's views)
    }
    if (name.size() >= 2 && name[0] == 'f' && atoi(name.c_str() + 1) >= 1 && atoi(name.c_str() + 1) <= 12) {
        return (KBD_KEYS)(KBD_f1 + atoi(name.c_str() + 1) - 1);
    }
    if (name.size() == 1) {
        char c = name[0];
        static const char kLetters[] = "qwertyuiopasdfghjklzxcvbnm";  // the enum's order
        const char *p = (c >= 'a' && c <= 'z') ? strchr(kLetters, c) : NULL;
        if (p) return (KBD_KEYS)(KBD_q + (p - kLetters));
        if (c >= '1' && c <= '9') return (KBD_KEYS)(KBD_1 + (c - '1'));
        if (c == '0') return KBD_0;
    }
    return KBD_NONE;
}

// An absolute pointer position, 0..1 across the mouse driver's range (what a
// controller's stick asks for).  The matching relative motion is reported as
// well, for programs that read mickeys instead of the position.
static double g_pointerX = 0.5, g_pointerY = 0.5;
static void set_pointer(double fx, double fy) {
    Mouse_CursorMoved((float)((fx - g_pointerX) * 640.0), (float)((fy - g_pointerY) * 200.0), (float)fx, (float)fy, false);
    g_pointerX = fx;
    g_pointerY = fy;
}
// Relative motion alone (the pointer stays where it is): the mickeys a game
// that steers by the mouse's motion reads, with no edge to stop them
// (TIE Fighter's flight: each frame's mickeys are that frame's stick).
static void nudge_pointer(double dx, double dy) {
    Mouse_CursorMoved((float)dx, (float)dy, (float)g_pointerX, (float)g_pointerY, false);
}

// How the games read their steering pointer (WC.EXE seg001:0E52, WC2
// seg001:0C5A, the same code): the pointer is parked in the middle of the
// 3D view, which is the cockpit's window and so another rectangle in every
// ship and every turret, and the turn is a step 1..5 by the pointer's
// distance from that middle, or 8 within four pixels of the view's edge.
// For the page's controller support, which has to rest the stick's pointer
// exactly there:
//   what 0: the view's left, top, right, bottom (i = 0..3)
//   what 1, 2: where step i + 1 begins, across and up/down
//   what 3: how close to the edge the top step begins (i = 0 across, 1 up/down), and that step (i = 2)
//   what 4: what the game made of it: the turn asked for across (i = 0) and down (i = 1)
// All distances in units of the mouse's range (640 x 200).  -1: nothing of
// the kind (another game, past the last step).
//
// RV.EXE: its pointer is 640 x 400 and steers by flight.c's STEER_* (nine steps, a whole number of pixels from where each
// begins); the view's middle and reach are in its fixed block while a flight runs.
static double rv_steer_info(int what, int i) {
    static const short kX[9] = { 17, 27, 40, 54, 67, 80, 94, 107, 120 };   // ox * 9 / 120, past 16
    static const short kY[9] = { 13, 18, 27, 36, 45, 54, 63, 72, 80 };     // oy * 9 / 80, past 12
    if (DS == 0 || i < 0) {
        return -1;
    }
    int right = (Bit16s)rd16((Bit16u)(RV_DS_viewRect + 4)), left = (Bit16s)rd16(RV_DS_viewRect);
    if (right <= left) {
        return -1;                                    // (no flight)
    }
    if (what == 0 && i < 4) {
        int v = (Bit16s)rd16((Bit16u)(RV_DS_viewRect + 2 * i));
        double margin = i < 2 ? -2 : 2;               // (a little past the full turn: the logical rectangle's halves and
        return (i & 1) ? v + margin : (v + margin) * 2;   // the pointer's whole pixels fell short of it, step 8 of 9)
    }
    if (what == 1 && i < 9) {
        return kX[i];
    }
    if (what == 2 && i < 9) {
        return kY[i] / 2.0;                           // (the mouse's 400 rows in the units here, 200)
    }
    if (what == 3 && i < 3) {
        return i == 2 ? 9 : 0;                        // (the top step begins at the reach itself)
    }
    if (what == 4 && i < 2) {
        return (Bit16s)rd16((Bit16u)(RV_DS_steerInput + (i == 0 ? 2 : 0)));
    }
    return -1;
}

static double steer_info(int what, int i) {
    if (g_build == BUILD_RV) {
        return rv_steer_info(what, i);
    }
    if (!ds::known(ds::viewRect) || DS == 0 || i < 0) {
        return -1;
    }
    int shift = ds::known(ds::mouseShift) ? rd8(ds::mouseShift) & 3 : 1;  // (WC.EXE: `shr cx,1`)
    if (what == 0 && i < 4) {
        int v = (Bit16s)rd16((Bit16u)(ds::viewRect + 2 * i));
        return (i & 1) ? v : v << shift;
    }
    if ((what == 1 || what == 2) && i < 8) {
        int v = (Bit16s)rd16((Bit16u)((what == 1 ? ds::steerStepsX : ds::steerStepsY) + 2 * i));
        if (v <= 0 || v >= 1000) {
            return -1;  // (the table ends with a distance no pointer reaches)
        }
        return what == 1 ? v << shift : v;
    }
    if (what == 3 && i < 3) {
        return i == 0 ? 4 << shift : i == 1 ? 4 : 8;
    }
    if (what == 4 && i < 2) {
        return (Bit16s)rd16((Bit16u)(ds::steerInput + (i == 0 ? 2 : 0)));
    }
    return -1;
}

static std::string ds_text(Bit16u off, int max) {
    std::string s;
    int nuls = 0;
    for (int i = 0; i < max; i++) {
        Bit8u c = rd8((Bit16u)(off + i));
        nuls = c ? 0 : nuls + 1;
        if (nuls > 2) break;  // the VDU keeps several NUL-separated lines
        s += !c ? '~' : (c == '\n') ? '|' : (c < 32 || c > 126) ? '.' : (char)c;
    }
    return s;
}

// The pad as the game's own joystick (the page's "built in" choice; WCJOY=1
// natively): stick A of the emulated game port, which the game reads and
// makes sense of itself, double clicks and all.  Otherwise the port is
// empty, as it is for everyone else ([joystick] joysticktype=none in the
// browser).  The port has to count ([joystick] timed=false): a stick at rest
// then reads 64 and its ends 0 and 128 at any CPU speed, where the timed
// readings grow with the cycles, and a flight runs at several times the
// menus' (WCFLIGHTCYCLES) with the centre the game took at startup.
static bool g_joyOn = false;
static double g_scriptJoyX = 0, g_scriptJoyY = 0;   // the key script's stick (!joy, !joybutton)
static unsigned g_scriptJoyButtons = 0;
static void joystick_set(double x, double y, unsigned buttons) {
    JOYSTICK_Move_X(0, (float)(x < -1 ? -1 : x > 1 ? 1 : x));
    JOYSTICK_Move_Y(0, (float)(y < -1 ? -1 : y > 1 ? 1 : y));
    JOYSTICK_Button(0, 0, (buttons & 1) != 0);
    JOYSTICK_Button(0, 1, (buttons & 2) != 0);
}
static int joystick_state();
// Taken away, a stick the game reads is dropped for the game first: done
// the game's own way, by a reading that times out, the flight's poll that
// read it (WC.EXE seg001:087B, WC2.EXE seg001:065A) goes on to read "stick
// 0xffff", the words below stick A's (the y range and the raw counts), and
// flies a frame by them, a lurch of a quarter turn.  So it is dropped with
// those words zeroed where no poll is half done: in flight at the top of
// the frame loop (loopTop: code::mainLoopTop), elsewhere when the game's
// flags for a poll that is running are clear (WC1's; WC2 has none, and its
// other polls keep the stick they began with).  Then it leaves the port.
// The pointer, which the game has not parked while the stick flew (it
// rests at the middle of the mouse's range, a dive in every cockpit), goes
// to the middle of the view, where the game parks it.
static bool g_joyDropping = false;
static void joystick_drop(bool loopTop) {
    if (DS != 0 && ds::known(ds::joyStick) && rd16(ds::joyStick) != 0xFFFF) {
        bool busy = in_flight() ? !loopTop
                                : (ds::known(ds::joyPollBusy) && rd8(ds::joyPollBusy)) || (ds::known(ds::joyPointerBusy) && rd8(ds::joyPointerBusy));
        if (busy) {
            return;                                   // (later)
        }
        for (Bit16u off = (Bit16u)(ds::joyRange + 2); off < ds::joyReading + 6; off += 2) {
            wr16(off, 0);
        }
        wr16(ds::joyStick, 0xFFFF);
        if (in_flight() && steer_info(0, 0) >= 0) {
            set_pointer((steer_info(0, 0) + steer_info(0, 2)) / 2 / 640.0, (steer_info(0, 1) + steer_info(0, 3)) / 2 / 200.0);
        }
        wclog(1, "joystick: taken from the game");
    }
    g_joyDropping = false;
    JOYSTICK_Enable(0, false);
}
static void joystick_on(bool on) {
    if (!on && !g_joyOn) {
        return;                                       // (never on: nothing to touch)
    }
    if (on != g_joyOn) {
        wclog(1, "joystick: %s the game port", on ? "on" : "off");
    }
    g_joyOn = on;
    joystick_set(0, 0, 0);
    if (on) {
        g_joyDropping = false;
        JOYSTICK_Enable(0, true);
    } else {
        g_joyDropping = true;
        joystick_drop(false);
    }
}
// Wing Commander looks for a joystick once, at startup, and drops it for
// good when a reading times out (the stick taken away): a stick that comes
// later is given to the game as its joy_init takes one at rest, with the
// steps the game asked for when it took one (WC1 9 either way of the
// centre, WC2 8) and no dead zone (see joystick_tick).  (Given before the
// game looks, it is looked for and found all the same.)
static void arm_game_joystick() {
    if (DS == 0 || !ds::known(ds::joyStick) || rd16(ds::joyStick) != 0xFFFF) {
        return;
    }
    const int centre = 64;                        // (RANGE in src/hardware/joystick.cpp)
    int range = (Bit16s)rd16(ds::joyRange);
    const int dead = 0;
    if (range < 1 || range > 30) {
        range = is_wc2() ? 8 : 9;                 // (none taken yet: what joy_init is called with)
    }
    const int below = centre - 10, step = below / range;
    int loops = 0x40;                             // the first of 64, 128, ... a reading at rest stays under
    while (loops <= centre) loops += 0x40;
    for (int a = 0; a < 2; a++) {                 // x, then y
        wr16((Bit16u)(ds::joyEdges + 2 * a), (Bit16u)below);
        wr16((Bit16u)(ds::joyEdges + 4 + 2 * a), (Bit16u)(centre + 10));
        wr16((Bit16u)(ds::joyPerStep + 2 * a), (Bit16u)step);
        wr16((Bit16u)(ds::joyPerStep + 4 + 2 * a), (Bit16u)step);
        wr16((Bit16u)(ds::joyHigh + 2 * a), (Bit16u)(centre + step * range));
        wr16((Bit16u)(ds::joyHigh + 4 + 2 * a), (Bit16u)(centre - step * range));
        wr16((Bit16u)(ds::joyCentre + 2 * a), (Bit16u)centre);
        wr16((Bit16u)(ds::joyDead + 2 * a), (Bit16u)dead);
        wr16((Bit16u)(ds::joyRange + 2 * a), (Bit16u)range);
    }
    wr16(ds::joyLoops, (Bit16u)((loops + 0x100) * 2));
    wr16(ds::joyStick, 0);
    wclog(1, "joystick: the game had none, given stick A");
}
static void joystick_tick() {
    static int env = -1;
    if (env < 0) {
        const char *e = getenv("WCJOY");
        env = e && e[0] && e[0] != '0' ? 1 : 0;
        if (env) joystick_on(true);
    }
    if (g_joyOn) {
        arm_game_joystick();
        // The game's own dead zone (joy_init's 1: a reading of one step is
        // none) goes while the stick is ours: on top of the page's, it hid
        // another fifth of the travel, and the first turn was step 2 of 9.
        if (joystick_state() == 2 && ds::known(ds::joyDead) && (rd16(ds::joyDead) || rd16((Bit16u)(ds::joyDead + 2)))) {
            wr16(ds::joyDead, 0);
            wr16((Bit16u)(ds::joyDead + 2), 0);
            wclog(1, "joystick: the game's dead zone taken out");
        }
    } else if (g_joyDropping) {
        joystick_drop(false);
    }
}
// 0 off, 1 on the port, 2 read by the game.
static int joystick_state() {
    if (!g_joyOn) return 0;
    return DS != 0 && ds::known(ds::joyStick) && rd16(ds::joyStick) != 0xFFFF ? 2 : 1;
}
// The page's stick (-1..1 an axis, 0 x, 1 y; past the page's dead zone) as
// the game's steps: the game reads whole steps of joyPerStep counts from
// its centre, at most joyRange of them, so each step gets an equal share of
// the travel, step 1 from the first movement on, and the reading is put in
// the middle of its step (where it truncates to that step whatever the
// rounding).  Until the game reads the stick, as it is.
// Any other game reading the untimed port (Privateer, Terminal Velocity) counts its 64 + 64 x reads, truncated: a
// stick a little right of the centre read 64, as at rest, a little left 63.  So a stick off the centre is a read off it
// at least, each way the same: 64 + ceil(64 x) right, 64 - ceil(64 |x|) left (Privateer's JOYA.DAT as the page writes
// it then has step 1 from the first movement past the page's dead zone).  Armada reads the stick itself, exact
// (wcnet_armada.cpp joy_read): as it is.
static double port_off_centre(double v) {
    if (v == 0 || arm_found()) return v;
    const double k = ceil(fabs(v) * 64 - 1e-9);
    return (v > 0 ? k + 0.5 : 0.5 - k) / 64.0;
}
static double joystick_port_value(double v, int axis) {
    if (joystick_state() != 2 || !ds::known(ds::joyPerStep)) {
        return port_off_centre(v);
    }
    const int range = (Bit16s)rd16((Bit16u)(ds::joyRange + 2 * axis));
    const int centre = (Bit16s)rd16((Bit16u)(ds::joyCentre + 2 * axis));
    const int step = (Bit16s)rd16((Bit16u)(ds::joyPerStep + (v < 0 ? 0 : 4) + 2 * axis));   // (below the centre, above)
    if (range < 1 || range > 30 || step < 1 || centre < 1 || centre > 127) {
        return v;
    }
    const double m = v < 0 ? -v : v;
    int n = (int)ceil(m * range - 1e-6);
    n = n < 0 ? 0 : n > range ? range : n;
    const int count = centre + (v < 0 ? -1 : 1) * (n ? n * step + step / 2 : 0);
    return (count - 64) / 64.0;                   // (the port counts 64 + 64 x: RANGE in src/hardware/joystick.cpp)
}

static bool enemy_ship(int slot);
static bool human_slot(int slot);

// the key script's kills (!killfoes, !killship=, !kill=) go through the game calls queue: a shared flight's server's,
// or alone (no session: WCNET=0, WCSOLO=1) this machine's, whose frame hook runs the queue, but not RetroVega's alone
// (rv_check_hooks: only watched)
static bool kill_here() {
    return g_session ? g_session->is_server() : g_build != BUILD_RV;
}

static const char *kill_here_says() {
    return kill_here() ? (g_session ? "sent" : "alone") : g_session ? "ignored: not the server"
                                                                     : "ignored: RetroVega alone runs no game calls";
}

static void key_script() {
    static int parsed = 0;
    static std::vector<ScriptStep> steps;
    static size_t next = 0;
    static double startMs = -1;
    static KBD_KEYS held = KBD_NONE;
    static KBD_KEYS heldShift = KBD_NONE;  // ("shift+<key>", "alt+<key>", "ctrl+<key>": that held with it, let go after it)
    static double releaseAt = 0;
    if (!parsed) {
        parsed = 1;
        const char *env = getenv("WCNET_KEYSCRIPT");
        std::string all = env ? env : "";
        size_t pos = 0;
        while (pos < all.size()) {
            size_t comma = all.find(',', pos);
            if (comma == std::string::npos) comma = all.size();
            std::string tok = all.substr(pos, comma - pos);
            size_t colon = tok.find(':');
            if (colon != std::string::npos) {
                ScriptStep st;
                st.at = atof(tok.substr(0, colon).c_str());
                st.item = tok.substr(colon + 1);
                steps.push_back(st);
            }
            pos = comma + 1;
        }
        if (!steps.empty()) wclog(1, "key script: %d steps", (int)steps.size());
    }
    if (next >= steps.size() && held == KBD_NONE) {
        return;
    }
    double now = PIC_FullIndex();
    if (held != KBD_NONE) {
        if (now >= releaseAt) {
            KEYBOARD_AddKey(held, false);
            held = KBD_NONE;
            if (heldShift != KBD_NONE) {
                KEYBOARD_AddKey(heldShift, false);
                heldShift = KBD_NONE;
            }
        }
        return;
    }
    static int waitingSince = -1;  // flight count when a "wait" item ran
    static std::string untilCond;  // an "!until=<condition>" item's, until it holds (script_condition): the clock from 0 then
    static bool skipping = false;  // ... a "skip" item: Esc is tapped meanwhile (a "waitkey=<key>" item: that key)
    static KBD_KEYS skipKey = KBD_esc;
    static bool clicking = false;  // ... a "clickskip" item: the pointer is put on a spot and clicked meanwhile
    static double clickX = 0.48, clickY = 0.55;
    static double nextSkip = 0;
    static bool buttonDown = false;
    static double buttonUpAt = 0;
    if (buttonDown && now >= buttonUpAt) {
        Mouse_ButtonReleased(0);
        buttonDown = false;
    }
    if (waitingSince >= 0) {
        if (g_flightCount == waitingSince || !script_in_flight()) {
            if (skipping && now >= nextSkip) {
                nextSkip = now + 2000;
                KEYBOARD_AddKey(skipKey, true);
                held = skipKey;
                releaseAt = now + 150;
            }
            if (clicking && now >= nextSkip && !buttonDown) {
                // (a click advances a scene's line, and in the barracks the
                // spot is the "fly mission" button: the campaign plays on)
                nextSkip = now + 2500;
                set_pointer(clickX, clickY);
                Mouse_ButtonPressed(0);
                buttonDown = true;
                buttonUpAt = now + 150;
            }
            return;
        }
        waitingSince = -1;
        startMs = now;
        wclog(1, "key script: next mission in space, clock restarted (t=%.1f)", now / 1000.0);
    }
    if (!untilCond.empty()) {
        if (!script_condition(untilCond)) return;
        wclog(1, "key script: %s, clock restarted (t=%.1f)", untilCond.c_str(), now / 1000.0);
        untilCond.clear();
        startMs = now;
    }
    if (startMs < 0) {
        // WCNET_KEYSCRIPT_FROM=boot starts the clock with the program instead
        // of in space (for menus, cutscenes and games the hooks do not know).
        static int fromBoot = -1;
        if (fromBoot < 0) {
            const char *from = getenv("WCNET_KEYSCRIPT_FROM");
            fromBoot = from && !strcmp(from, "boot") ? 1 : 0;
        }
        if (fromBoot || script_in_flight()) {
            startMs = now;
            wclog(1, "key script: %s, clock started (t=%.1f)", fromBoot ? "from boot" : "in space", now / 1000.0);
        }
        return;
    }
    if ((now - startMs) / 1000.0 < steps[next].at) {
        return;
    }
    const std::string &item = steps[next].item;
    double t = (now - startMs) / 1000.0;
    if (!item.empty() && item[0] == '@') {
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(1) + ".bin";
        FILE *f = fopen(path.c_str(), "wb");
        if (f) {
            for (Bit32u off = 0; off < 0x10000; off++) fputc(rd8((Bit16u)off), f);
            fclose(f);
        }
        wclog(1, "key script %.1fs (t=%.1f): dump %s; comm \"%s\"; vdu \"%s\"; %s; %s", t, now / 1000.0, path.c_str(),
              ds_text(ds::commGlobalTxt, 80).c_str(), ds::known(ds::vduText) ? ds_text(ds::vduText, 160).c_str() : "", mission_state_line().c_str(),
              field_state_line().c_str());
    } else if (item == "wait" || item == "skip" || item.compare(0, 9, "clickskip") == 0 || item.compare(0, 8, "waitkey=") == 0) {
        // (waitkey=<key>: as skip, with that key instead of Esc: RetroVega's death screen's R or C)
        skipping = item == "skip" || item.compare(0, 8, "waitkey=") == 0;
        skipKey = item.compare(0, 8, "waitkey=") == 0 ? script_key(item.substr(8)) : KBD_esc;
        if (skipKey == KBD_NONE) {
            skipKey = KBD_esc;
        }
        clicking = item.compare(0, 9, "clickskip") == 0;
        if (clicking && item.size() > 10) {  // clickskip=<x>:<y>
            clickX = atof(item.c_str() + 10);
            size_t colon = item.find(':');
            if (colon != std::string::npos) clickY = atof(item.c_str() + colon + 1);
        }
        wclog(1, "key script %.1fs (t=%.1f): waiting for the next mission%s%s", t, now / 1000.0,
              skipping ? ", tapping " : clicking ? ", clicking through the scenes and the barracks" : "",
              skipping ? (skipKey == KBD_esc ? "Esc through the scenes" : item.c_str() + 8) : "");
        waitingSince = g_flightCount;
    } else if (item.compare(0, 7, "!until=") == 0) {
        // !until=<condition>: the script held until it holds, its clock from 0 then (a route that waits for the game,
        // not for a time: a loaded machine's game is late). room=<n>: WC3/WC4's gameflow idle in that room
        untilCond = item.substr(7);
        wclog(1, "key script %.1fs (t=%.1f): until %s", t, now / 1000.0, untilCond.c_str());
    } else if (item.compare(0, 7, "!mouse=") == 0) {
        // !mouse=<x>:<y>, fractions of the mouse range (0.5:0.5 is the centre)
        double fx = atof(item.c_str() + 7);
        size_t colon = item.find(':');
        double fy = colon == std::string::npos ? 0.5 : atof(item.c_str() + colon + 1);
        wclog(2, "key script %.1fs (t=%.1f): pointer to %.2f, %.2f", t, now / 1000.0, fx, fy);
        set_pointer(fx, fy);
    } else if (item == "!quit") {
        // the emulator ends here (a rig's script done: its timeout can be generous for a loaded machine)
        wclog(1, "key script %.1fs (t=%.1f): quit", t, now / 1000.0);
        fflush(stderr);
        _exit(0);
    } else if (item.compare(0, 8, "!cycles=") == 0) {
        // !cycles=<n>: the emulated CPU fixed at n cycles a millisecond from now (a test aid: a slow machine's game)
        ::CPU_CycleAutoAdjust = false;
        ::CPU_CycleMax = std::max(200, atoi(item.c_str() + 8));
        wclog(1, "key script %.1fs (t=%.1f): cycles set to %d", t, now / 1000.0, (int)::CPU_CycleMax);
    } else if (item == "!cycles") {
        // the emulated CPU's speed now (DOSBox's automatic cycles move it: where they settle) and the real time
        wclog(1, "key script %.1fs (t=%.1f): cycles %d (%s, limit %d, %d%%), real time %.0f ms", t, now / 1000.0, (int)::CPU_CycleMax,
              ::CPU_CycleAutoAdjust ? "automatic" : "fixed", (int)::CPU_CycleLimit, (int)::CPU_CyclePercUsed, perf_now_ms());
    } else if (item.compare(0, 8, "!button=") == 0) {
        // !button=<0 left, 1 right>:<1 down, 0 up>
        int button = atoi(item.c_str() + 8);
        size_t colon = item.find(':');
        bool down = colon != std::string::npos && atoi(item.c_str() + colon + 1) != 0;
        wclog(2, "key script %.1fs (t=%.1f): mouse button %d %s", t, now / 1000.0, button, down ? "down" : "up");
        if (down) Mouse_ButtonPressed((Bit8u)button); else Mouse_ButtonReleased((Bit8u)button);
    } else if (item.compare(0, 5, "!joy=") == 0) {
        // !joy=<x>:<y>, the game port's stick A, -1..1 each (0:0 at rest)
        double jx = atof(item.c_str() + 5);
        size_t colon = item.find(':');
        double jy = colon == std::string::npos ? 0 : atof(item.c_str() + colon + 1);
        wclog(2, "key script %.1fs (t=%.1f): joystick to %.2f, %.2f", t, now / 1000.0, jx, jy);
        g_scriptJoyX = jx; g_scriptJoyY = jy;
        joystick_set(g_scriptJoyX, g_scriptJoyY, g_scriptJoyButtons);
    } else if (item.compare(0, 11, "!joybutton=") == 0) {
        // !joybutton=<1|2>:<1 down, 0 up>
        int button = atoi(item.c_str() + 11);
        size_t colon = item.find(':');
        bool down = colon != std::string::npos && atoi(item.c_str() + colon + 1) != 0;
        wclog(2, "key script %.1fs (t=%.1f): joystick button %d %s", t, now / 1000.0, button, down ? "down" : "up");
        unsigned bit = button == 2 ? 2u : 1u;
        g_scriptJoyButtons = down ? (g_scriptJoyButtons | bit) : (g_scriptJoyButtons & ~bit);
        joystick_set(g_scriptJoyX, g_scriptJoyY, g_scriptJoyButtons);
    } else if (item.compare(0, 10, "!joystick=") == 0) {
        // !joystick=<1 on the game port, 0 off>
        joystick_on(atoi(item.c_str() + 10) != 0);
        wclog(1, "key script %.1fs (t=%.1f): joystick %s (state %d)", t, now / 1000.0, g_joyOn ? "on" : "off", joystick_state());
    } else if (item.size() > 1 && (item[0] == '+' || item[0] == '-') && script_key(item.substr(1)) != KBD_NONE) {
        // +<key> holds a key down, -<key> lets it go
        wclog(2, "key script %.1fs (t=%.1f): %s %s", t, now / 1000.0, item[0] == '+' ? "hold" : "release", item.c_str() + 1);
        KEYBOARD_AddKey(script_key(item.substr(1)), item[0] == '+');
    } else if (item.compare(0, 6, "!poke=") == 0) {
        // !poke=<hex offset>:<hex byte>
        Bit16u off = (Bit16u)strtol(item.c_str() + 6, NULL, 16);
        size_t colon = item.find(':');
        Bit8u val = colon == std::string::npos ? 0 : (Bit8u)strtol(item.c_str() + colon + 1, NULL, 16);
        wclog(2, "key script %.1fs (t=%.1f): dseg:%04X = %02x (was %02x)", t, now / 1000.0, off, val, rd8(off));
        wr8(off, val);
    } else if (item.compare(0, 6, "!face=") == 0 || item.compare(0, 6, "!rock=") == 0) {
        // !face=<slot|npc|rock|target> turns our ship towards that slot (target: what our targeting has picked);
        // !rock=<slot|npc> puts one of our field's rocks or mines on that
        // ship, !rock=0 dead ahead of our own
        int slot = script_slot(item.c_str() + 6);
        bool face = item[1] == 'f';
        if (slot >= 0 && slot < kNumSlots && slot_in_use(slot)) {
            // The rock goes on at the start of the next frame, when the ship
            // is where this frame will have it (a client has just taken the
            // server's positions): put there now, a frame's motion of the
            // ship could carry it clear before anything tests for a hit.
            if (face) face_slot(slot); else g_rockOnto = slot;
        }
        wclog(1, "key script %.1fs (t=%.1f): %s slot %d (%s, drawn at %04x); %s", t, now / 1000.0,
              face ? "face" : "rock onto", slot, slot >= 0 && slot_in_use(slot) ? "in use" : "empty",
              slot >= 0 ? rd16((Bit16u)(ds::entityCullStatus + 2 * slot)) : 0, field_state_line().c_str());
    } else if (item.compare(0, 5, "!ram=") == 0) {
        // !ram=<slot|npc>: our ship put 150 km off that ship's nose, facing it at our speed (test aid: a collision at
        // the next steps)
        int slot = script_slot(item.c_str() + 5);
        if (slot > kPlayerSlot && slot <= kMaxShipSlot && slot_in_use(slot)) {
            Vec3 p = read_vec(vec_slot(ds::gPositionVector, slot)), f = read_vec(vec_slot(ds::gOrientationFrontVector, slot));
            Vec3 r = read_vec(vec_slot(ds::gOrientationRightVector, slot));
            Vec3 at = { p.x + f.x * 150, p.y + f.y * 150, p.z + f.z * 150 };   // (a unit vector is 256: 150 km)
            Vec3 back = { -f.x, -f.y, -f.z }, left = { -r.x, -r.y, -r.z };    // (front and right both turned: the
            write_vec(vec_slot(ds::gPositionVector, kPlayerSlot), at);         // same handedness, up as it is)
            write_vec(vec_slot(ds::gOrientationFrontVector, kPlayerSlot), back);
            write_vec(vec_slot(ds::gOrientationRightVector, kPlayerSlot), left);
            write_vec(vec_slot(ds::gOrientationUpVector, kPlayerSlot), read_vec(vec_slot(ds::gOrientationUpVector, slot)));
        }
        wclog(1, "key script %.1fs (t=%.1f): ram slot %d (%s)", t, now / 1000.0, slot, slot > 0 && slot_in_use(slot) ? "in use" : "empty");
    } else if (item.compare(0, 6, "!tail=") == 0) {
        // !tail=<slot|npc>[:<km>]: our ship put km (default 1,500) behind that ship, facing its way (test aid: on its
        // six, its engines toward us, for a heat seeker's lock)
        std::string arg = item.substr(6);
        size_t colon = arg.find(':');
        int km = colon == std::string::npos ? 1500 : atoi(arg.c_str() + colon + 1);
        int slot = script_slot(arg.substr(0, colon).c_str());
        if (slot > kPlayerSlot && slot <= kMaxShipSlot && slot_in_use(slot)) {
            Vec3 p = read_vec(vec_slot(ds::gPositionVector, slot)), f = read_vec(vec_slot(ds::gOrientationFrontVector, slot));
            Vec3 at = { p.x - f.x * km, p.y - f.y * km, p.z - f.z * km };     // (a unit vector is 256: km km)
            write_vec(vec_slot(ds::gPositionVector, kPlayerSlot), at);
            write_vec(vec_slot(ds::gOrientationFrontVector, kPlayerSlot), f);
            write_vec(vec_slot(ds::gOrientationRightVector, kPlayerSlot), read_vec(vec_slot(ds::gOrientationRightVector, slot)));
            write_vec(vec_slot(ds::gOrientationUpVector, kPlayerSlot), read_vec(vec_slot(ds::gOrientationUpVector, slot)));
        }
        wclog(1, "key script %.1fs (t=%.1f): %d km behind slot %d (%s)", t, now / 1000.0, km, slot,
              slot > 0 && slot_in_use(slot) ? "in use" : "empty");
    } else if (item.compare(0, 7, "!shoot=") == 0) {
        // !shoot=<slot|npc>:<qty>[:back]: that ship hit from dead ahead (or behind), as !hit hits ours
        std::string arg = item.substr(7);
        size_t colon = arg.find(':');
        int slot = script_slot(arg.substr(0, colon).c_str());
        int qty = colon == std::string::npos ? 0 : atoi(arg.c_str() + colon + 1);
        bool back = arg.find(":back") != std::string::npos;
        if (slot > kPlayerSlot && slot <= kMaxShipSlot && slot_in_use(slot) && qty > 0) {
            ShipHealthState h = read_health(slot);
            wclog(1, "key script %.1fs (t=%.1f): hit slot %d with %d from %s; shield %d/%d armor %d/%d/%d/%d core %d; "
                  "ai state %d", t, now / 1000.0, slot, qty, back ? "behind" : "ahead", h.shield[0], h.shield[1],
                  h.armor[0], h.armor[1], h.armor[2], h.armor[3], h.coreHp,
                  (int)(Bit16s)rd16((Bit16u)(ds::shipAiState + 2 * slot)));
            enqueue_test_hit(qty, back, slot);
        } else {
            wclog(1, "key script %.1fs (t=%.1f): no ship to hit in slot %d", t, now / 1000.0, slot);
        }
    } else if (item.compare(0, 5, "!pos=") == 0) {
        // !pos=<x>:<y>:<z> moves our own ship there
        Vec3 v = read_vec(vec_slot(ds::gPositionVector, kPlayerSlot));
        size_t c1 = item.find(':'), c2 = c1 == std::string::npos ? c1 : item.find(':', c1 + 1);
        if (c2 != std::string::npos) {
            v.x = atoi(item.c_str() + 5);
            v.y = atoi(item.c_str() + c1 + 1);
            v.z = atoi(item.c_str() + c2 + 1);
            write_vec(vec_slot(ds::gPositionVector, kPlayerSlot), v);
        }
        wclog(1, "key script %.1fs (t=%.1f): own ship at %d, %d, %d", t, now / 1000.0, v.x, v.y, v.z);
    } else if (item.compare(0, 5, "!hit=") == 0) {
        // !hit=<qty>[:back] damages our own ship from dead ahead (or behind)
        int qty = atoi(item.c_str() + 5);
        bool back = item.find(":back") != std::string::npos;
        ShipHealthState h = read_health(kPlayerSlot);
        wclog(1, "key script %.1fs (t=%.1f): hit our ship with %d from %s; shield %d/%d armor %d/%d/%d/%d core %d; "
              "systems %d %d %d %d %d %d %d %d %d; cockpit %d %d %d %d", t, now / 1000.0, qty, back ? "behind" : "ahead",
              h.shield[0], h.shield[1], h.armor[0], h.armor[1], h.armor[2], h.armor[3], h.coreHp,
              rd8(ds::systemDamage), rd8(ds::systemDamage + 1), rd8(ds::systemDamage + 2), rd8(ds::systemDamage + 3),
              rd8(ds::systemDamage + 4), rd8(ds::systemDamage + 5), rd8(ds::systemDamage + 6), rd8(ds::systemDamage + 7),
              rd8(ds::systemDamage + 8), rd16(ds::cockpitDamage), rd16(ds::cockpitDamage + 2), rd16(ds::cockpitDamage + 4),
              rd16(ds::cockpitDamage + 6));
        enqueue_test_hit(qty, back);
    } else if (item == "!mem") {
        // !mem logs the game's free heap (WC2), with the next frame's jobs
        wclog(2, "key script %.1fs (t=%.1f): free memory asked for", t, now / 1000.0);
        enqueue_test_mem();
    } else if (item == "!steer") {
        // !steer logs how the game reads its steering pointer and what it
        // makes of where the pointer is (steer_info)
        std::string steps[2];
        for (int axis = 0; axis < 2; axis++) {
            for (int i = 0; steer_info(1 + axis, i) >= 0; i++) {
                steps[axis] += (i ? " " : "") + std::to_string((int)steer_info(1 + axis, i));
            }
        }
        wclog(1, "key script %.1fs (t=%.1f): view %d,%d..%d,%d steps across %s down %s; turn asked for: across %d down %d", t, now / 1000.0,
              (int)steer_info(0, 0), (int)steer_info(0, 1), (int)steer_info(0, 2), (int)steer_info(0, 3), steps[0].c_str(), steps[1].c_str(),
              (int)steer_info(4, 0), (int)steer_info(4, 1));
    } else if (item == "!where") {
        // !where logs where the program is: CS:IP with the bytes there (for
        // scripts/wcexe.py find) and the far return addresses up the stack
        char bytes[3 * 16 + 1];
        for (int i = 0; i < 16; i++) {
            snprintf(bytes + 3 * i, 4, "%02x ", mem_readb(SegPhys(cs) + ((reg_eip + i) & 0xffff)));
        }
        std::string chain;
        Bit16u bp = (Bit16u)reg_ebp;
        for (int i = 0; i < 10 && bp; i++) {
            char buf[32];
            snprintf(buf, sizeof(buf), " %04x:%04x", mem_readw(SegPhys(ss) + ((bp + 4) & 0xffff)), mem_readw(SegPhys(ss) + ((bp + 2) & 0xffff)));
            chain += buf;
            Bit16u next = mem_readw(SegPhys(ss) + bp);
            if (next <= bp) {
                break;
            }
            bp = next;
        }
        wclog(1, "key script %.1fs (t=%.1f): at %04x:%04x (load segment %04x) bytes %s callers%s", t, now / 1000.0,
              SegValue(cs), (unsigned)reg_eip, g_loadSeg, bytes, chain.c_str());
    } else if (item.compare(0, 5, "!say=") == 0) {
        // !say=<text> is a line typed at the comms prompt ("/chase", "/rocks_off")
        std::string text = item.substr(5);
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '_') {
                text[i] = ' ';
            }
        }
        wclog(1, "key script %.1fs (t=%.1f): say \"%s\"", t, now / 1000.0, text.c_str());
        wcnetSendChatMessage(text);
    } else if (item.compare(0, 6, "!shot=") == 0) {
        // !shot=<name> writes the screen to WCNET_DUMP_DIR/<name>.ppm
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(6) + ".ppm";
        wclog(1, "key script %.1fs (t=%.1f): screenshot %s%s", t, now / 1000.0, path.c_str(),
              write_screenshot(path) ? "" : " failed");
    } else if (item.compare(0, 7, "!frame=") == 0) {
        // !frame=<name> writes the last picture the window showed, the overlay's lines on it, to WCNET_DUMP_DIR/<name>.ppm
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(7) + ".ppm";
        wclog(1, "key script %.1fs (t=%.1f): the window's picture %s%s", t, now / 1000.0, path.c_str(),
              wc::p2_found() ? (GFX_DumpNextFrame(path.c_str()), "") : GFX_DumpLastFrame(path.c_str()) ? "" : " failed");
    } else if (item == "!ipx") {
        // !ipx: the room's IPX network as this machine sees it (wcnet_ipx.cpp)
        wclog(1, "key script %.1fs (t=%.1f): %s", t, now / 1000.0, ipx_room_line());
    } else if (item.compare(0, 8, "!mickey=") == 0) {
        // !mickey=<dx>:<dy> moves the mouse by that much (host pixels) without moving the pointer
        double dx = 0, dy = 0;
        if (sscanf(item.c_str() + 8, "%lf:%lf", &dx, &dy) == 2) {
            nudge_pointer(dx, dy);
        }
    } else if (item.compare(0, 11, "!tiecursor=") == 0) {
        // !tiecursor=<x>:<y> puts TIE Fighter's front-end pointer there (its 320x200 screen)
        int x = 0, y = 0;
        if (sscanf(item.c_str() + 11, "%d:%d", &x, &y) == 2) {
            tie_set_cursor(x, y);
            wclog(1, "key script %.1fs (t=%.1f): TIE Fighter's pointer to %d, %d", t, now / 1000.0, x, y);
        }
    } else if (item.compare(0, 11, "!tietarget=") == 0) {
        // !tietarget=<obj> makes that object our TIE Fighter craft's target; !tietarget=nearest:<ship index>[-<last>], the
        // nearest moving craft of those ship indexes on another side (5: a T/F, 5-9 the Empire's fighters; the game's R
        // takes craft yet to launch too)
        if (!item.compare(11, 8, "nearest:") || !item.compare(11, 4, "any:")) {
            // (any:<ship index>[-<last>]: the nearest of those, still or moving, on any side: a friendly reload craft)
            const bool any = !item.compare(11, 4, "any:");
            int first = 0, last = 0;
            const int n = sscanf(item.c_str() + (any ? 15 : 19), "%d-%d", &first, &last);
            const int o = tie_nearest(first, n == 2 ? last : first, any);
            if (o >= 0) {
                tie_target(o);
            }
            wclog(1, "key script %.1fs (t=%.1f): our target obj %d", t, now / 1000.0, o);
        } else {
            tie_target(atoi(item.c_str() + 11));
        }
    } else if (item.compare(0, 8, "!tiegod=") == 0) {
        // !tiegod=1 keeps our TIE Fighter craft's hull as it is now, every frame; !tiegod=0 stops (a rig's measurement)
        tie_controls_god(atoi(item.c_str() + 8) != 0);
    } else if (item.compare(0, 10, "!tiesteer=") == 0) {
        // !tiesteer=<ship index>[-<last>][:<km>][:any] flies our TIE Fighter craft by the game's own stick at the nearest
        // moving craft of those indexes on another side (any: still ones and ours too: mines), each frame, the fire
        // button held while the lead point is within 2 degrees and <km> (default 1.0); !tiesteer=off stops (the video
        // rig's pilot: turns as the craft turns, where !tieface snaps)
        tie_controls_steer(item.substr(10));
    } else if (item.compare(0, 9, "!tieammo=") == 0) {
        // !tieammo=<n>: our TIE Fighter craft's warheads, each slot holding any, set to n (a reload craft's rearming tested)
        const int n = atoi(item.c_str() + 9);
        wclog(1, "key script %.1fs (t=%.1f): our warheads set to %d in %d slots", t, now / 1000.0, n, tie_session_set_ammo(n));
    } else if (item == "!tiecraft") {
        // every craft of this TIE Fighter flight: slot, identity, group, type, place (two machines' tables compared)
        wclog(1, "key script %.1fs (t=%.1f): TIE craft:%s", t, now / 1000.0, tie_session_craft_list().c_str());
    } else if (item.compare(0, 9, "!tieface=") == 0) {
        // !tieface=<obj> turns our TIE Fighter craft to face that object; !tieface=target, where a laser fired now meets
        // our target; !tieface=target:<km>, and the fire button held while the target is that near, let go beyond (step
        // 15's aimed shots in bursts: held from afar, the lasers' bank runs dry before they reach)
        const bool target = !item.compare(9, 6, "target");
        const double km = tie_face(target ? tie_player_target() : atoi(item.c_str() + 9), target);
        const size_t colon = item.find(':');
        static bool held;
        if (target && colon != std::string::npos) {
            const bool fire = km >= 0 && km <= atof(item.c_str() + colon + 1);
            if (fire) {
                Mouse_ButtonPressed(0);
            } else if (held) {
                Mouse_ButtonReleased(0);
            }
            held = fire;
        }
    } else if (item == "!regs") {
        // !regs logs the CPU's registers and the segments' bases (a 32-bit program's: where its objects are, Terminal
        // Velocity's each with a base of its own)
        wclog(1, "key script %.1fs: %s CS %04x base %08x EIP %08x  DS %04x base %08x  ES %04x base %08x  SS %04x base %08x ESP %08x  "
                 "EAX %08x EBX %08x ECX %08x EDX %08x ESI %08x EDI %08x EBP %08x, paging %s", t, cpu.pmode ? "pmode" : "real mode",
              (unsigned)SegValue(cs), (unsigned)SegPhys(cs), (unsigned)reg_eip, (unsigned)SegValue(::ds), (unsigned)SegPhys(::ds),
              (unsigned)SegValue(es), (unsigned)SegPhys(es), (unsigned)SegValue(ss), (unsigned)SegPhys(ss), (unsigned)reg_esp,
              (unsigned)reg_eax, (unsigned)reg_ebx, (unsigned)reg_ecx, (unsigned)reg_edx, (unsigned)reg_esi, (unsigned)reg_edi,
              (unsigned)reg_ebp, PAGING_Enabled() ? "on" : "off");
    } else if (item.compare(0, 9, "!dumplin=") == 0) {
        // !dumplin=<name>:<hex linear address>:<hex length> writes that memory (a 32-bit program's, as the CPU sees
        // it; a page not there reads as zero) to WCNET_DUMP_DIR/<name>.bin
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string spec = item.substr(9);
        size_t c1 = spec.find(':'), c2 = c1 == std::string::npos ? c1 : spec.find(':', c1 + 1);
        if (c2 == std::string::npos) {
            wclog(1, "key script %.1fs: !dumplin wants name:start:length", t);
        } else {
            Bit32u start = (Bit32u)strtoul(spec.substr(c1 + 1, c2 - c1 - 1).c_str(), NULL, 16);
            Bit32u len = (Bit32u)strtoul(spec.substr(c2 + 1).c_str(), NULL, 16);
            std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + spec.substr(0, c1) + ".bin";
            FILE *f = fopen(path.c_str(), "wb");
            if (f) {
                for (Bit32u i = 0; i < len; i++) {
                    Bit8u b = 0;
                    if (mem_readb_checked(start + i, &b)) {
                        b = 0;
                    }
                    fputc(b, f);
                }
                fclose(f);
            }
            wclog(1, "key script %.1fs (t=%.1f): %u bytes from %08x to %s%s", t, now / 1000.0, (unsigned)len, (unsigned)start,
                  path.c_str(), f ? "" : " failed");
        }
    } else if (item.compare(0, 5, "!vga=") == 0) {
        // !vga=<name> writes the game's screen as it is in video memory
        // (320x200 palette indices) and the palette (768 bytes) to
        // WCNET_DUMP_DIR/<name>.vga
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(5) + ".vga";
        FILE *f = fopen(path.c_str(), "wb");
        if (f) {
            for (Bit32u i = 0; i < 320 * 200; i++) fputc(mem_readb(0xA0000 + i), f);
            for (int i = 0; i < 256; i++) { fputc(vga.dac.rgb[i].red, f); fputc(vga.dac.rgb[i].green, f); fputc(vga.dac.rgb[i].blue, f); }
            fclose(f);
        }
        wclog(1, "key script %.1fs (t=%.1f): video memory to %s", t, now / 1000.0, path.c_str());
    } else if (item.compare(0, 7, "!rocks=") == 0) {
        // !rocks=<1|0|2> switches the asteroid and mine fields on, off or
        // soft, as the host's lobby option or "/rocks ..." in the comms
        // prompt does
        int mode = atoi(item.c_str() + 7);
        wclog(1, "key script %.1fs (t=%.1f): rocks mode %d; %s", t, now / 1000.0, mode, field_state_line().c_str());
        wc_net_set_rocks(mode);
    } else if (item.compare(0, 9, "!killfoes") == 0) {
        // !killfoes[=<mission ship>,...]: the server destroys every ship on
        // the other side (a test aid for playing a campaign through), sparing
        // the mission ships listed (a surrendering freighter, a thing to pick up)
        std::vector<int> spare;
        if (item.size() > 10) {
            const char *p = item.c_str() + 10;
            while (*p) { spare.push_back(atoi(p)); const char *c = strchr(p, ','); if (!c) break; p = c + 1; }
        }
        bool server = kill_here();
        int killed = 0, spared = 0;
        for (int s = kPlayerSlot + 1; s <= kMaxShipSlot; s++) {
            if (!enemy_ship(s) || rd16((Bit16u)(ds::commAnimInfo + 2 * s)) != 1) continue;   // the Kilrathi side only: not the scenery (fields are side 2)
            int ms = ds::known(ds::slotMissionShip) ? (Bit16s)rd16((Bit16u)(ds::slotMissionShip + 2 * s)) : -1;
            if (std::find(spare.begin(), spare.end(), ms) != spare.end()) { spared++; continue; }
            if (server) enqueue_test_kill(s);
            killed++;
        }
        wclog(1, "key script %.1fs (t=%.1f): kill foes: %d ships, %d spared (%s); %s", t, now / 1000.0, killed, spared,
              kill_here_says(), mission_state_line().c_str());
    } else if (item.compare(0, 10, "!killship=") == 0) {
        // !killship=<mission ship>: the server destroys the slot flying that mission ship (a pod, a ship that
        // spawned late), whatever slot it took
        int ms = atoi(item.c_str() + 10), slot = -1;
        for (int s = kPlayerSlot + 1; s <= kMaxShipSlot && ds::known(ds::slotMissionShip); s++) {
            if (slot_in_use(s) && (Bit16s)rd16((Bit16u)(ds::slotMissionShip + 2 * s)) == ms) slot = s;
        }
        bool server = kill_here();
        wclog(1, "key script %.1fs (t=%.1f): kill mission ship %d (%s); %s", t, now / 1000.0, ms,
              slot < 0 ? "not in a slot" : kill_here_says(), mission_state_line().c_str());
        if (server && slot >= 0) enqueue_test_kill(slot);
    } else if (item.compare(0, 6, "!kill=") == 0) {
        int slot = atoi(item.c_str() + 6);
        bool server = kill_here();
        wclog(1, "key script %.1fs (t=%.1f): kill slot %d (%s); %s", t, now / 1000.0, slot,
              !server ? kill_here_says() : slot_in_use(slot) ? "in use" : "empty", mission_state_line().c_str());
        if (server && slot_in_use(slot)) {
            enqueue_test_kill(slot);
        }
    } else if (item.compare(0, 4, "!ds=") == 0) {
        // !ds=<name> writes the game's data segment (64 KB) to WCNET_DUMP_DIR/<name>.ds: what a rig compares between
        // machines (scripts/rvnet-check.py reads RetroVega's offsets from wcnet_rv.h)
        const char *dir = getenv("WCNET_DUMP_DIR");
        std::string path = std::string(dir && dir[0] ? dir : ".") + "/" + item.substr(4) + ".ds";
        FILE *f = DS ? fopen(path.c_str(), "wb") : NULL;
        if (f) {
            for (Bit32u off = 0; off < 0x10000; off++) {
                fputc(rd8((Bit16u)off), f);
            }
            fclose(f);
        }
        wclog(1, "key script %.1fs (t=%.1f): data segment to %s%s (frame %d)", t, now / 1000.0, path.c_str(),
              f ? "" : " failed", DS ? (int)rd16(ds::frameCounter) : -1);
    } else if (item.compare(0, 5, "!land") == 0) {
        // !land[=<slot>]: a landing the game took (test aid): on that ship, or the first capital ship of our side,
        // missionStatus 1 (the game's own landing check writes the same two words)
        int slot = item.size() > 6 ? atoi(item.c_str() + 6) : -1;
        for (int s = kMinShipSlot; slot < 0 && s <= kMaxShipSlot && ds::known(ds::commAnimInfo); s++) {
            if (entity_type(s) == ET_CAPSHIP && rd16((Bit16u)(ds::commAnimInfo + 2 * s)) == rd16(ds::commAnimInfo)) {
                slot = s;
            }
        }
        bool ok = ds::known(ds::landedOn) && is_ship_slot(slot) && slot > kPlayerSlot && entity_type(slot) == ET_CAPSHIP;
        wclog(1, "key script %.1fs (t=%.1f): land on slot %d%s", t, now / 1000.0, slot, ok ? "" : ": no capital ship there");
        if (ok) {
            wr16(ds::landedOn, (Bit16u)slot);
            wr16(ds::missionStatus, 1);
        }
    } else if (item.compare(0, 8, "!status=") == 0) {
        int status = atoi(item.c_str() + 8);
        wclog(1, "key script %.1fs (t=%.1f): mission status %d -> %d", t, now / 1000.0, rd16(ds::missionStatus), status);
        wr16(ds::missionStatus, (Bit16u)status);
    } else if (tv_script_item(item, t)) {
        // (Terminal Velocity's aids: wcnet_tv.cpp)
    } else if ((xw_found() && xw_script_item(item, t)) || rap_script_item(item, t) || p2_script_item(item, t) || tdm_script_item(item, t) || xw_script_item(item, t)
               || doom_script_item(item, t) || wolf_script_item(item, t)) {
        // (Raptor's aids: wcnet_rap.cpp; the TIE Fighter demo's: wcnet_tiedemo.cpp)
    } else if (priv_script_item(item, t)) {
        // (Privateer's aids: wcnet_priv.cpp)
    } else if (arm_script_item(item, t)) {
        // (Armada's: wcnet_armada.cpp)
    } else if (wc3_script_item(item, t)) {
        // (Wing Commander III's: wcnet_wc3.cpp)
    } else if (lab_script_item(item, t)) {
        // (the walkthrough recorder's items: wcnet_lab.cpp)
    } else {
        // (shift+s: TIE Fighter's reinforcements; alt+o: Privateer's options)
        const KBD_KEYS shift = item.compare(0, 6, "shift+") == 0 ? KBD_leftshift
                             : item.compare(0, 4, "alt+") == 0   ? KBD_leftalt
                             : item.compare(0, 5, "ctrl+") == 0  ? KBD_leftctrl : KBD_NONE;
        std::string name = shift == KBD_NONE ? item : item.substr(item.find('+') + 1);
        double holdMs = 150;                                        // (<key>*<seconds>: held that long)
        const size_t star = name.find('*');
        if (star != std::string::npos) {
            holdMs = atof(name.c_str() + star + 1) * 1000;
            name = name.substr(0, star);
        }
        KBD_KEYS k = script_key(name);
        if (k == KBD_NONE) {
            wclog(0, "key script: unknown key \"%s\"", item.c_str());
        } else {
            wclog(1, "key script %.1fs (t=%.1f): press %s", t, now / 1000.0, item.c_str());
            if (shift != KBD_NONE) {
                KEYBOARD_AddKey(shift, true);
                heldShift = shift;
            }
            KEYBOARD_AddKey(k, true);
            held = k;
            releaseAt = now + holdMs;
        }
    }
    next++;
}

// Every place the dispatcher looks at, as a bitmap over IP: built for the
// game that is running, empty while none is.
static void build_watch_list() {
    memset(g_watch, 0, sizeof(g_watch));
#define X(name) if (code::name.known()) watch(code::name.off);
    WC_CODE_LIST(X)
#undef X
    if (g_game != GAME_NONE) {
        watch(Trampoline::hook_ip());
    }
    if (priv_found()) {
        priv_watch_list(watch);
    }
    xw_watch_list(watch);       // (X-Wing Collector's CD's, wcnet_xw.cpp)
    tdm_watch_list(watch);      // (the TIE Fighter demo's, wcnet_tiedemo.cpp)
    arm_watch_list(watch);      // (Armada's arrows, wcnet_armada.cpp)
    wch_watch(watch);           // (Wing Commander 1 at 640 x 400 once the page's box allows it, wcnet_wch.cpp; else nothing)
    wolf_watch_list(watch);     // (Wolfenstein 3-D's, wcnet_wolf.cpp)
    g_watchReady = true;
}

void hooks_flight_began() { g_flightCount++; }

void hooks_game_changed() {
    g_watchReady = false;
    wc_net_countdown = 0;  // the table is rebuilt before the next instruction
}

bool g_pendingUninit = false;
// The server was lost in the middle of a flight (a client's drop()): the
// game flies on alone and no connection is sought until the flight is over.
static bool g_aloneThisFlight = false;

enum { kMinAttemptSpacingSeconds = 5, kRetryDelaySeconds = 10 };

// Debugging aid: writes the game's data segment to WCNET_DUMP_FILE (default
// wcnet-ds.bin, a counter is appended after the first dump) at the top of
// in-flight frame WCNET_DUMP_FRAME=<n>, and whenever SIGUSR1 arrives, so two
// machines' views of the same mission can be diffed.
static volatile sig_atomic_t g_dumpRequested = 0;

static void on_dump_signal(int) {
    g_dumpRequested = 1;
}

// WCNET_SHIPTRACE=path: the flight traced, for comparing the game's AI with
// RetroVega's (retrovega/tests/wc1): a line per ship slot per game frame,
//   S frame slot entity shiptype side pilot x y z fx fy fz ux uy uz vx vy vz speed setspeed aistate aitimer
//     missiletarget parent hulldamage shieldf shieldr armourf armourr armourl armourrt
// a line per gun fired ("F frame ship gun") and per hit ("D frame src dst qty").
static FILE *g_shipTrace = NULL;
static FILE *ship_trace() {
    static bool tried = false;
    if (!tried) {
        tried = true;
        const char *env = getenv("WCNET_SHIPTRACE");
        if (env && env[0]) {
            g_shipTrace = fopen(env, "w");
            if (g_shipTrace) {
                setvbuf(g_shipTrace, NULL, _IOFBF, 1 << 16);
            }
        }
    }
    return g_shipTrace;
}

static void ship_trace_frame() {
    FILE *f = ship_trace();
    static int last = -1;
    if (!f || !DS) {
        return;
    }
    int frame = rd16(ds::frameCounter);
    if (frame == last) {
        return;
    }
    last = frame;
    for (int slot = 0; slot < kNumSlots; slot++) {
        int et = entity_type(slot);
        if (et != ET_SHIP && et != ET_CAPSHIP && et != ET_MISSILE) {
            continue;
        }
        Vec3 p = read_vec(vec_slot(ds::gPositionVector, slot)), fr = read_vec(vec_slot(ds::gOrientationFrontVector, slot)),
             up = read_vec(vec_slot(ds::gOrientationUpVector, slot)), v = read_vec(vec_slot(ds::gVelocityVector, slot));
        fprintf(f, "S %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", frame, slot, et,
                (int)(Bit16s)rd16((Bit16u)(ds::gInstanceShipTypes + 2 * slot)), (int)(Bit16s)rd16((Bit16u)(ds::commAnimInfo + 2 * slot)),
                (int)rd8((Bit16u)(ds::shipStateByte + slot)), (int)p.x, (int)p.y, (int)p.z, (int)fr.x, (int)fr.y, (int)fr.z,
                (int)up.x, (int)up.y, (int)up.z, (int)v.x, (int)v.y, (int)v.z, (int)(Bit32s)rd32((Bit16u)(ds::speedLo + 4 * slot)),
                (int)(Bit32s)rd32((Bit16u)(ds::setSpeed + 4 * slot)), (int)(Bit16s)rd16((Bit16u)(ds::shipAiState + 2 * slot)),
                (int)(Bit16s)rd16((Bit16u)(ds::damageProperty + 2 * slot)), (int)rd8((Bit16u)(ds::missileTarget + slot)),
                (int)rd8((Bit16u)(ds::parentShipForShip + slot)), (int)(Bit16s)rd16((Bit16u)(ds::damagePoints + 2 * slot)),
                (int)(Bit16s)rd16((Bit16u)(ds::curShield + 4 * slot)), (int)(Bit16s)rd16((Bit16u)(ds::curShield + 4 * slot + 2)),
                (int)(Bit16s)rd16((Bit16u)(ds::armorState + 8 * slot)), (int)(Bit16s)rd16((Bit16u)(ds::armorState + 8 * slot + 2)),
                (int)(Bit16s)rd16((Bit16u)(ds::armorState + 8 * slot + 4)), (int)(Bit16s)rd16((Bit16u)(ds::armorState + 8 * slot + 6)));
    }
}

static void ship_trace_event(char kind, int a, int b, int c) {
    FILE *f = ship_trace();
    if (!f || !DS) {
        return;
    }
    fprintf(f, "%c %d %d %d %d\n", kind, (int)rd16(ds::frameCounter), a, b, c);
}

static void maybe_dump_data_segment() {
    static int frame = 0;
    static int wanted = -1;
    static int dumps = 0;
    if (wanted < 0) {
        const char *env = getenv("WCNET_DUMP_FRAME");
        wanted = env ? atoi(env) : 0;
        signal(SIGUSR1, on_dump_signal);
    }
    ++frame;
    if (frame != wanted && !g_dumpRequested) {
        return;
    }
    g_dumpRequested = 0;
    const char *env = getenv("WCNET_DUMP_FILE");
    std::string path = env && env[0] ? env : "wcnet-ds.bin";
    if (dumps++ > 0) {
        char suffix[16];
        snprintf(suffix, sizeof(suffix), ".%d", dumps);
        path += suffix;
    }
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        return;
    }
    for (Bit32u off = 0; off < 0x10000; off++) {
        fputc(rd8((Bit16u)off), f);
    }
    fclose(f);
    wclog(1, "data segment dumped to %s at frame %d", path.c_str(), frame);
}

// (Re)connect when there is no session: at most every few seconds, and not
// for a while after a failed attempt, longer after each in a row (up to
// five minutes: in the browser a page that has left its room fails every
// attempt).  A missing TCP server or a lobby join costs real time, and this
// runs at the top of every frame in space.  Not in a flight whose server
// was lost half-way: there is no mission to join half-way through, and the
// game flies on alone (its own AI has the other ships).
static void ensure_session() {
    static time_t nextAttempt = 0;
    static int failures = 0;
    if (g_session) {
        return;
    }
    if (g_aloneThisFlight) {
        if (in_flight()) {
            return;
        }
        g_aloneThisFlight = false;
    }
    time_t now = time(NULL);
    if (now < nextAttempt) {
        return;
    }
    nextAttempt = now + kMinAttemptSpacingSeconds;
    if (!init_network()) {
        nextAttempt = now + (kRetryDelaySeconds << failures);
        if (failures < 5) {
            failures++;
        }
    } else {
        failures = 0;
    }
}

static void on_after_startup() {
    has_started_up = true;
    // MIS / SERIES (the game's own indices: series 1.., mission 0.. within
    // the series) skip the barracks and fly that mission; setting either is
    // enough, so MIS=0 SERIES=1 (the first mission) can be asked for too.
    const char *misenv = getenv("MIS");
    const char *serenv = getenv("SERIES");
    // WCCALLSIGN / WCLASTNAME name the pilot even without a network session
    // (the briefing would otherwise address the save game's Bluehair).
    get_callsign();
    get_last_name();
    if ((misenv && misenv[0]) || (serenv && serenv[0])) {
        int mission = atoi(misenv ? misenv : "0");
        int series = atoi(serenv ? serenv : "1");
        if (g_haveLastMission) {
            // Not the start of the program: the game is back at its title
            // loop because the last mission ended in a death (or the carrier
            // was lost, or somebody quit).  Fly that mission again, wherever
            // the campaign had got to, instead of the one the lobby picked.
            mission = g_lastMission;
            series = g_lastSeries;
            wclog(1, "the last mission did not end with a landing: flying %d/%d again", mission, series);
        } else {
            g_creditSeries = series;
            g_creditMissions = mission;
        }
        // Which campaign's mission that is.  The program has one campaign's
        // table in memory when it starts (WC.EXE Vega's, SM2.EXE Crusade's)
        // and takes "the campaign to fly next" from its Z<digit> switch or a
        // saved game; SM2.EXE left alone would fly Vega's missions by
        // Crusade's table.  So the next campaign is the table's, unless
        // CAMPAIGN in the environment names another (whose table then has
        // to come from a saved game: nothing here loads it).
        if (ds::known(ds::pendingCampaign) && g_params.campaign >= 0) {
            const char *env = getenv("CAMPAIGN");
            int campaign = env && env[0] ? atoi(env) : g_params.campaign;
            if (campaign != g_params.campaign) {
                wclog(0, "CAMPAIGN=%d: this program starts with campaign %d's table, and the missions of another will not follow each other as they should", campaign, g_params.campaign);
            }
            wr16(ds::pendingCampaign, (Bit16u)campaign);
        }
        run_campaign(mission, series);
        g_skipBarracks = true;
    }
}

// Keys tapped on this machine's game by the hooks (a copilot's cruising
// speed is the leader's own + and - keys): pressed at once, released a
// little later from the periodic call, one at a time.
static std::deque<KBD_KEYS> g_taps;
static double g_tapReleaseAt = -1;
static KBD_KEYS g_tapHeld = KBD_NONE;

void tap_key(int kbdKey) {
    if (kbdKey > KBD_NONE && kbdKey < KBD_LAST) {
        g_taps.push_back((KBD_KEYS)kbdKey);
    }
}

static void tap_keys() {
    double now = PIC_FullIndex();
    if (g_tapHeld != KBD_NONE) {
        if (now < g_tapReleaseAt) {
            return;
        }
        KEYBOARD_AddKey(g_tapHeld, false);
        g_tapHeld = KBD_NONE;
        g_tapReleaseAt = now + 60;  // (a gap before the next, or the game sees one long press)
        return;
    }
    if (g_taps.empty() || now < g_tapReleaseAt) {
        return;
    }
    g_tapHeld = g_taps.front();
    g_taps.pop_front();
    KEYBOARD_AddKey(g_tapHeld, true);
    g_tapReleaseAt = now + 120;
}

// WCNET_SKIPBARRACKS=1 (test aid): never stop in the rec room or the
// barracks, so a scripted run goes from one debriefing to the next briefing.
static bool always_skip_barracks() {
    static int always = -1;
    if (always < 0) {
        const char *env = getenv("WCNET_SKIPBARRACKS");
        always = (env && env[0] && env[0] != '0') ? 1 : 0;
    }
    return always == 1;
}

static void on_barracks() {
    ensure_session();
    if (g_session) {
        g_session->on_barracks();
    }
    if (g_skipBarracks || always_skip_barracks()) {
        g_skipBarracks = false;
        reg_eax = 7;
        reg_eip = code::enterBarracksReturn.off;  // ovr150: return from enterBarracks
    }
}

// In flight the game steers by its mouse pointer, a crosshair that the
// cockpit code draws on every frame while the pointer is what steers
// (WC.EXE dseg:00C6, WC2.EXE dseg:00DC, is 1): the picture under it is put
// by, the pointer is drawn, and the next frame puts the picture back.  A
// pilot who steers with a controller has that crosshair wandering about
// the view for nothing -- the page moves the pointer for the stick -- so
// the page says when it is not wanted (wc_web_pointer_off; WCNOPOINTER=1
// natively), and the one call that draws it is stepped over: a `call far
// [driver]` of four bytes whose arguments the caller takes off the stack
// itself.  Putting the picture by and back goes on as ever, so nothing is
// left behind; in the barracks, the menus and the navigation map, where the
// pointer is what one clicks with, other code draws it, and does.
static int g_pointerOff = -1;
static bool pointer_off() {
    if (g_pointerOff < 0) {
        const char *env = getenv("WCNOPOINTER");
        g_pointerOff = env && env[0] && env[0] != '0' ? 1 : 0;
    }
    return g_pointerOff != 0;
}

// WCSOLO=1 (the page's room of one): the game flown alone, as it is.  The
// hooks keep only what a controller needs (the built-in joystick, the pad
// as mouse and keys, the crosshair a pad hides; they go by where a flight
// begins and ends) and the frame pacing, without which a WC1 flight would
// run at the menus' cycles.  No network, no mission picked for the game, no
// names written into it, no CHEAT hull, its intro played: the wingman is
// the game's own.
static bool solo() {
    static int on = -1;
    if (on < 0) {
        const char *env = getenv("WCSOLO");
        on = env && env[0] && env[0] != '0' ? 1 : 0;
        if (on) {
            wclog(1, "flying alone (WCSOLO=1): only the controller's hooks and the frame pacing");
        }
    }
    return on != 0;
}

// A callsign with CHEAT in it (any case) flies a ship that takes no damage
// on its own machine: the game's own developer switch, the word do_damage
// tests before touching slot 0 (WC.EXE dseg:00BA, ovr143:0ABD; WC2.EXE
// dseg:00C0, what "Origin -k" clears), held at zero every frame in flight.
// The user's way of flying a mission alone with an idle second player.
// Nobody else is affected: the other machines take this ship's health from
// its own reports, as always, and this machine's shots and the rocks it
// meets are what they were.
static bool cheat_hull() {
    static int on = -1;
    if (on < 0) {
        std::string callsign = get_callsign();
        for (size_t i = 0; i < callsign.size(); i++) {
            callsign[i] = (char)toupper((unsigned char)callsign[i]);
        }
        on = callsign.find("CHEAT") != std::string::npos ? 1 : 0;
    }
    return on == 1;
}

static void hold_cheat_hull() {
    if (!cheat_hull() || !ds::known(ds::playerCanBeDamaged) || rd16(ds::playerCanBeDamaged) == 0) {
        return;
    }
    wr16(ds::playerCanBeDamaged, 0);
    wclog(1, "the callsign has CHEAT in it: this ship takes no damage");
}

// Capital ships' hull times WCCAPHULL (the lobby's "Capship hull" box: 3;
// default 1, the game's).  WC.EXE destroys a capital ship when the damage
// points it has taken (ds::damagePoints) reach the hull figure of its ship
// type (ovr143:0F11), and lets its wreck burn for a quarter of that figure
// plus eight frames (ovr143:1CCF).  The figure is multiplied in the game's
// own table, for every type a capital ship of the mission has (re-written
// each frame: the game may load a type's figures again), so the game's
// half-hull smoke and anything else that reads it agree; the wreck burns as
// long as it always did (on_capship_death_timer).  Every machine does the
// same (the page gives them all the host's choice); the host's decides.
static int capship_hull_factor() {
    static int factor = -1;
    if (factor < 0) {
        const char *env = getenv("WCCAPHULL");
        factor = env && env[0] ? atoi(env) : 1;
        if (factor < 1 || factor > 10) {
            factor = 1;
        }
    }
    return factor;
}
enum { kShipTypes = 64 };
static Bit16s g_hullFigure[kShipTypes];  // the game's own figure, per ship type
static bool g_hullKnown[kShipTypes];

static void capship_hull_tick() {
    const int factor = capship_hull_factor();
    if (factor == 1 || !is_wc1() || !ds::known(ds::shipStatsHull) || !ds::known(ds::gInstanceShipTypes)) {
        return;
    }
    for (int slot = 0; slot <= kMaxShipSlot; slot++) {
        if (!slot_in_use(slot) || entity_type(slot) != ET_CAPSHIP) {
            continue;
        }
        int type = (Bit16s)rd16((Bit16u)(ds::gInstanceShipTypes + 2 * slot));
        if (type < 0 || type >= kShipTypes) {
            continue;
        }
        Bit16u at = (Bit16u)(ds::shipStatsHull + g_params.shipStatsSize * type);
        int now = (Bit16s)rd16(at);
        int want = g_hullKnown[type] ? g_hullFigure[type] * factor : -1;
        if (!g_hullKnown[type] || (now != want && now != g_hullFigure[type])) {
            g_hullFigure[type] = (Bit16s)now;  // (first seen, or loaded again with other figures)
            g_hullKnown[type] = true;
        }
        want = g_hullFigure[type] * factor;
        if (want > 0x7fff) {
            want = 0x7fff;
        }
        if (now != want) {
            wr16(at, (Bit16u)want);
            wclog(2, "capital ship type %d: hull %d instead of %d", type, want, (int)g_hullFigure[type]);
        }
    }
}

static void on_capship_death_timer(int slot) {
    if (capship_hull_factor() == 1 || !is_wc1() || slot < 0 || slot > kMaxShipSlot) {
        return;
    }
    int type = (Bit16s)rd16((Bit16u)(ds::gInstanceShipTypes + 2 * slot));
    if (type >= 0 && type < kShipTypes && g_hullKnown[type]) {
        wclog(2, "capital ship in slot %d burns %d frames (not %d)", slot, g_hullFigure[type] / 4 + 8, (int)rd16((Bit16u)(ds::damageProperty + 2 * slot)));
        wr16((Bit16u)(ds::damageProperty + 2 * slot), (Bit16u)(g_hullFigure[type] / 4 + 8));
    }
}

// The game removes a ship more than 16000 km from the player's own ship: a
// friendly that has fallen that far behind (WC.EXE ovr163:003D, WC2.EXE
// ovr129:004E) and a ship with no target that has wandered off (ovr163:0317,
// ovr129:036A), each a `cmp ax,3E80h / jng` on the distance the game has
// just measured (km: position units / 256).  On the host that distance is
// from the host's ship alone, so a unit fighting beside a wingman 20000 km
// away vanished from under the wingman's nose (the user's report,
// 2026-10-15).  One such ship stays, by the user's rule of the same day: an
// enemy within a laser blast and a half of a wingman's ship (4800 km x 1.5;
// WCKEEPNEAR=<km> changes it, 0 switches this off), and of the enemies the
// game would so remove, the one nearest to a wingman.  A wingman can chase
// one unit down far from the host; everything else goes by the host's
// distance as the game has it, so the ships about are the game's own
// number.  Friendlies and the humans' own ships are the game's business
// (a human's ship never leaves by the host's word: intercept_despawn).
// Ships that are leaving (a retreat, a jump) go by other code and still go.
static double nearest_human_km(int slot, int *who) {
    Vec3 pos = read_vec(vec_slot(ds::gPositionVector, slot));
    int nearest = -1;
    double nearestKm = 0;
    for (int s = kPlayerSlot; s <= kMaxShipSlot; s++) {
        if (s == slot || !human_slot(s) || !slot_in_use(s)) {
            continue;
        }
        Vec3 p = read_vec(vec_slot(ds::gPositionVector, s));
        double dx = (double)p.x - pos.x, dy = (double)p.y - pos.y, dz = (double)p.z - pos.z;
        double km = sqrt(dx * dx + dy * dy + dz * dz) / 256.0;
        if (nearest < 0 || km < nearestKm) {
            nearest = s;
            nearestKm = km;
        }
    }
    *who = nearest;
    return nearest < 0 ? -1 : nearestKm;
}

// a human's ship: the session's players, or alone (no session: WCNET=0, WCSOLO=1) our own.  (enemy_ship asked the
// session with none there: the key script's !killfoes crashed the emulator in a room of one, 2026-11-07)
static bool human_slot(int slot) {
    return g_session ? g_session->is_player_slot(slot) : slot == kPlayerSlot;
}

static bool enemy_ship(int slot) {
    return is_ship_slot(slot) && slot_in_use(slot) && !human_slot(slot) && ds::known(ds::commAnimInfo) &&
           rd16((Bit16u)(ds::commAnimInfo + 2 * slot)) != rd16(ds::commAnimInfo);  // the side word: not the player's side
}

static void keep_far_ship_near_humans() {
    enum { kFarKm = 0x3E80, kLaserRangeKm = 4800, kLogEvery = 300 };
    static int keepKm = -1;
    if (keepKm < 0) {
        const char *env = getenv("WCKEEPNEAR");
        keepKm = env && env[0] ? atoi(env) : kLaserRangeKm * 3 / 2;
    }
    int dist = (Bit16s)(reg_ax & 0xffff);
    int slot = (int)(reg_si & 0xffff);
    if (dist <= kFarKm || keepKm <= 0 || !enemy_ship(slot)) {
        return;  // the game keeps it anyway, or it is not an enemy's ship
    }
    PhysPt ip = SegPhys(cs) + (reg_eip & 0xffff);
    if (mem_readb(ip) != 0x3D || mem_readb(ip + 3) != 0x7E) {
        return;  // not `cmp ax,imm16` / `jng rel8`: not the code this was written for
    }
    int nearest;
    double nearestKm = nearest_human_km(slot, &nearest);
    if (nearest < 0 || nearestKm > keepKm) {
        return;
    }
    // One at a time: another far enemy nearer to a wingman is the one kept.
    Vec3 host = read_vec(vec_slot(ds::gPositionVector, kPlayerSlot));
    for (int other = kPlayerSlot; other <= kMaxShipSlot; other++) {
        if (other == slot || !enemy_ship(other)) {
            continue;
        }
        Vec3 p = read_vec(vec_slot(ds::gPositionVector, other));
        double dx = (double)p.x - host.x, dy = (double)p.y - host.y, dz = (double)p.z - host.z;
        if (sqrt(dx * dx + dy * dy + dz * dz) / 256.0 <= kFarKm) {
            continue;  // near the host: the game keeps it on its own
        }
        int otherNearest;
        double otherKm = nearest_human_km(other, &otherNearest);
        if (otherNearest >= 0 && otherKm <= keepKm && (otherKm < nearestKm || (otherKm == nearestKm && other < slot))) {
            wclog(2, "slot %d is %d km from our ship and %.0f km from player slot %d: goes, slot %d (%.0f km from player slot %d) is the one kept",
                  slot, dist, nearestKm, nearest, other, otherKm, otherNearest);
            return;
        }
    }
    enum { kSlotsMax = 128 };  // (more than either game has)
    static int lastLogged[kSlotsMax];
    static bool loggedOnce[kSlotsMax];
    int frame = rd16(ds::frameCounter);
    if (slot < kSlotsMax && (!loggedOnce[slot] || frame - lastLogged[slot] > kLogEvery || frame < lastLogged[slot])) {
        wclog(loggedOnce[slot] ? 2 : 1, "slot %d is %d km from our ship but %.0f km from player slot %d: kept (the one far enemy a wingman may keep)", slot,
              dist, nearestKm, nearest);
        loggedOnce[slot] = true;
        lastLogged[slot] = frame;
    }
    reg_eip += 5 + (Bit8s)mem_readb(ip + 4);  // the `jng`'s target: the ship is near
}

// RetroVega's part in the flight as the game sees it (rvNetRole,
// rvPlayerCount): the session's role, or alone.
static void rv_publish_role() {
    if (!is_rv()) {
        return;
    }
    if (!g_session) {
        rv_set_role(RV_ROLE_ALONE, 1);
    } else {
        rv_set_role(g_session->is_server() ? RV_ROLE_HOST : RV_ROLE_GUEST, room_seats());
    }
}

// WC1's arrows, a turn axis at a time (code::steerKeysHeld, once a frame).
// The game zeroes the turn the keys built up (steerInput: pitch, yaw, roll)
// only in a frame with no key down at all, so an arrow let go while Space,
// Tab or any other key was held kept the ship turning at its last step until
// that key came up too.  Here an axis none of whose keys is down is zeroed
// first, as RetroVega's and the other ports' ramps do; the game's own rules
// stand while the stick or the mouse steers (it zeroes nothing then either)
// and when no key is down (it zeroes all three itself).  The keys are the
// game's: its keyboard interrupt keeps a byte per scan code, the E0 prefix
// ignored (WC.EXE seg022:0356), and its ramp (seg001:0945) turns by 8/2 and
// the keypad's 7 9 1 3 (both axes), 4/6, Ins/Del and , . (roll).
// WCNET_TURNLATCH=1 at the launch, or wc_web_turn_latch(1) since (the page's
// Controller list, "Original keyboard"), keeps the game's own behaviour.
static int g_turnLatch = -1;

static bool turn_latch() {
    if (g_turnLatch < 0) {
        const char *env = getenv("WCNET_TURNLATCH");
        g_turnLatch = (env && env[0] == '1') ? 1 : 0;
    }
    return g_turnLatch != 0;
}

static void steer_keys_held() {
    if (turn_latch() || !ds::known(ds::steerKeyHeld) || DS == 0) {
        return;
    }
    Bit16u tablePara, tableOff;
    if (g_build == BUILD_WC1) {
        tablePara = 0x08EE, tableOff = 0x0122;   // (seg070:06C7 scans it: mov ax,8EEh / di = 1A1h down to 123h)
    } else if (g_build == BUILD_SM2) {
        tablePara = 0x08AC, tableOff = 0x011E;   // (SM2.EXE seg001:0911: the shifts at 148h and 154h)
    } else {
        return;
    }
    if (rd16(ds::steerKeyHeld) == 0 || rd16(ds::steerStickEvent) != 0 || rd16(ds::steerByPointer) != 0) {
        return;
    }
    const PhysPt table = PhysMake((Bit16u)(g_loadSeg + tablePara), tableOff);
    auto down = [table](Bit8u scan) { return mem_readb(table + scan) != 0; };
    const bool diagonal = down(0x47) || down(0x49) || down(0x4F) || down(0x51);
    const bool pitch = diagonal || down(0x48) || down(0x50);
    const bool yaw = diagonal || down(0x4B) || down(0x4D);
    const bool roll = down(0x52) || down(0x53) || down(0x33) || down(0x34);
    static const char *const kAxis[3] = { "pitch", "yaw", "roll" };
    const bool held[3] = { pitch, yaw, roll };
    for (int i = 0; i < 3; i++) {
        const Bit16u at = (Bit16u)(ds::steerInput + 2 * i);
        if (!held[i] && rd16(at) != 0) {
            wclog(2, "turn keys: %s step %d let go with another key down: stopped", kAxis[i], (Bit16s)rd16(at));
            wr16(at, 0);
        }
    }
}

// Wing Commander Academy's console came back with what the pilot chose
// (seg040:1C93, AX): 2 flies the mission built there, 0x50 the Gauntlet.  A
// guest flies what the host flies: it meets the host here, as Wing Commander
// II's guest does at "Fly mission", waits for the host's flight, and its
// choice becomes the host's -- its own built mission stays in its console.
// The host's records are put over the guest's when its game has compiled its
// own (code::missionStartingDirect).
static void on_academy_console() {
    enum { kFly = 2, kGauntlet = 0x50 };
    const Bit16u action = (Bit16u)(reg_eax & 0xffff);
    if (action != kFly && action != kGauntlet) {
        return;
    }
    ensure_session();
    if (!g_session || !g_session->is_client()) {
        return;
    }
    const unsigned before = academy_flights_taken();
    has_started_up = true;
    g_session->on_barracks();
    g_session->on_mission_starting(rd8(ds::currentMission), rd8(ds::currentSeries));
    if (academy_flights_taken() == before) {
        wclog(1, "Academy: no flight came from the host; flying our own choice");
        return;
    }
    g_briefed = true;
    const Bit16u want = academy_last_flight_gauntlet() ? kGauntlet : kFly;
    if (want == kGauntlet) {
        academy_follow_gauntlet();
    }
    if (want != action) {
        wclog(1, "Academy: the host flies %s; our console's choice (%s) follows it", want == kGauntlet ? "the Gauntlet" : "a mission it built",
              action == kGauntlet ? "the Gauntlet" : "our own mission");
        reg_eax = (reg_eax & ~0xffffu) | want;
    }
}

static void check_hooks_slow() {
    check_hit_return();
    if (at_location(code::cockpitPointer) && pointer_off()) {
        reg_eip += 4;
        return;
    }
    if (at_location(code::steerKeysHeld)) {
        steer_keys_held();
        return;
    }
    if (at_function(code::rvHello)) {
        // RetroVega's first call: a room's session is sought now, so that the
        // game knows its part from its first screen (rvNetRole) and can say
        // so before it waits at the meeting point (missionStarting).
        ensure_session();
        rv_publish_role();
    }
    if (at_function(code::restartChoice)) {
        // The death screen's R or C (0: no key yet): alone, the key decides;
        // the host's goes to everyone and decides; a guest's is the host's.
        if (g_session) {
            return_from_call(code::restartChoice, (Bit16u)g_session->restart_choice(call_arg16(code::restartChoice, 0)));
        }
        return;
    }
    if (at_location(code::briefingStarted)) {
        wclog(2, "briefing animation starting for mission %d/%d", rd8(ds::currentMission), rd8(ds::currentSeries));
    }
    if (at_location(code::flyMission)) {
        // WC2's barracks: "Fly mission" was chosen and the briefing scene
        // is next.  The client meets the server here, not when the mission
        // loads, so that it watches the briefing of the mission it is
        // going to fly: both come from the campaign record.
        ensure_session();
        PhysPt rec = PhysMake(rd16((Bit16u)(ds::campaignState + 2)), rd16(ds::campaignState));
        if (g_session && rec) {
            has_started_up = true;
            g_session->on_barracks();
            wr8(ds::currentSeries, (Bit8u)mem_readw(rec + 4));
            wr8(ds::currentMission, (Bit8u)mem_readw(rec + 6));
            g_session->on_mission_starting(rd8(ds::currentMission), rd8(ds::currentSeries));
            // (A client's record is the server's now: wcnet_session.cpp, load_campaign_state.)
            g_briefed = true;
        }
    }
    if (at_location(code::academyConsole)) {
        on_academy_console();
    }
    if (at_location(code::academyWave) && g_session && g_session->is_client()) {
        academy_take_host_wave();
    }
    bool direct = at_location(code::missionStartingDirect);
    if (at_location(code::missionStarting) || direct) {
        bool briefed = g_briefed;  // the session's part is done (flyMission above)
        g_briefed = false;
        if (!briefed) {
            ensure_session();
        }
        if (direct && !briefed && !(g_session && g_session->is_client())) {
            // WC2's mission test flies what the command line named
            // (ds::directMission and directSeries), and that is the mission
            // the clients are told.
            wr8(ds::currentMission, (Bit8u)rd16(ds::directMission));
            wr8(ds::currentSeries, (Bit8u)rd16(ds::directSeries));
        }
        if (g_traits.academy && g_session && g_session->is_server()) {
            // Academy, flown with others: LightSpeed in a ship with turrets is
            // the gunner's seat, not a ship on the wing (before the flight's
            // records go to the guests).
            academy_gunner_flight();
        }
        if (g_session && !briefed && !code::enterBarracks.known()) {
            // WC2's mission test has no barracks: this is where a client meets the server.
            has_started_up = true;
            g_session->on_barracks();
        }
        if (g_session && !briefed) {
            g_session->on_mission_starting(rd8(ds::currentMission), rd8(ds::currentSeries));
        }
        if (briefed && g_traits.academy && g_session && g_session->is_client()) {
            // Academy: the host's flight came at the console, before our
            // own compiler ran; its records go over ours now.
            academy_rewrite_flight();
        }
        rv_publish_role();
        // After the session: a client flies the mission the server names.
        g_inMission = true;
        g_frameSeen = false;
        g_haveLastMission = true;
        g_lastMission = rd8(ds::currentMission);
        g_lastSeries = rd8(ds::currentSeries);
        if (direct) {
            // A client flies the server's mission there too.
            wr16(ds::directMission, rd8(ds::currentMission));
            wr16(ds::directSeries, rd8(ds::currentSeries));
        }
        wclog(2, "starting: %s", mission_state_line().c_str());
    }
    if (at_location(code::missionVictoryCalc) && g_session) {
        g_session->on_mission_reset();
    }
    if (at_location(code::simulatorStart)) {
        in_simulation += 1;
        incoming_text = "";
        g_rvSimulator = is_rv();    // (RV's simulator has a loop of its own, no mainLoopTop: stick_flying)
    }
    if (in_simulation) {
        if (at_location(code::mainLoopTop)) {
            simulator_loop_came_round();
        }
        if (at_location(code::simulatorEnd)) {
            in_simulation -= 1;
            g_rvSimulator = false;
        }
        return;
    }

    if (at_function(code::cloak)) {
        on_cloak_entry(true);
    } else if (at_function(code::uncloak)) {
        on_cloak_entry(false);
    }
    if (at_function(code::showCommMessage)) {
        on_comm_message_entry();
    }
    if (at_function(code::playScene) && g_session && in_flight() && call_arg16(code::playScene, 1) == 1) {
        // WC2's scene player, called from the flight loop (its second
        // argument is 1 there): an in-flight scene starts on this machine.
        g_session->on_in_flight_scene(call_arg16(code::playScene, 0));
    }
    if (at_function(code::do_damage)) {
        ship_trace_event('D', call_arg16(code::do_damage, 0), call_arg16(code::do_damage, 1), call_arg16(code::do_damage, 2));
        on_do_damage_entry();
    } else if (at_function(code::fireGunFromShip)) {
        ship_trace_event('F', call_arg16(code::fireGunFromShip, 0), call_arg16(code::fireGunFromShip, 1), 0);
        on_fire_entry();
    } else if (at_function(code::delayedDespawn)) {
        on_delayed_despawn_entry();
    } else if (at_function(code::outerSpawnShipEntity)) {
        on_spawn_entry();
    } else if (code::loadNavTypes.known() && at_function(code::loadNavTypes)) {
        on_load_nav_types_entry();
    } else if (at_function(code::despawn)) {
        on_despawn_entry();
    } else if (at_function(code::aiShipThink)) {
        on_ai_think_entry(code::aiShipThink);
    } else if (code::aiFighterThink.known() && at_function(code::aiFighterThink)) {
        on_ai_think_entry(code::aiFighterThink);
    } else if (at_function(code::aiSetSpeed)) {
        on_ai_set_speed_entry();
    }

    if (at_location(code::missionVictoryCalc)) {
        credit_skipped_missions();  // (a client then takes the server's count)
    }
    if (at_location(code::missionVictoryCalc) && g_session) {
        g_session->on_mission_victory_calc();
    }
    if (at_function(code::enterBarracks)) {
        on_barracks();
    }
    if (at_location(code::skipOrchestra)) {
        has_started_up = true;
        reg_eip += 5;
    }
    if (g_session && (at_location(code::statusCheckAfterKeys) || at_location(code::statusCheckAfterFrame) ||
                      at_location(code::statusSetByExitKey))) {
        g_session->check_mission_status();
    }
    if (at_location(code::missionEnded) || at_location(code::missionEndedDirect)) {
        leader_name_restore();
        g_inMission = false;
        wclog(2, "ended: %s", mission_state_line().c_str());
        if (always_skip_barracks() && ds::known(ds::skipRecRoom)) {
            wr16(ds::skipRecRoom, 1);
        }
        if (g_session) {
            g_session->on_mission_ended();
        }
        if (g_session && !code::missionVictoryCalc.known()) {
            // WC2 has no score computation to hang the reset and the last
            // frame on: do both here.
            g_session->on_mission_reset();
            g_session->on_mission_victory_calc();
        }
    }
    if (at_location(code::turretFireShot)) {
        on_turret_fire_shot();
    }
    if (at_location(code::turretAutoNext)) {
        on_turret_auto_next();
    }
    if (at_location(code::autopilotKey) && g_session && g_session->is_client()) {
        reg_eip += 5;  // only the server may engage autopilot
    }
    if (at_location(code::capshipDeathTimer)) {
        on_capship_death_timer((int)(reg_si & 0xffff));
    }
    if (at_location(code::navStepAltIntel) && ds::known(ds::slotIntelRecord)) {
        // A WC2 nav point's step "the ship in slot N flies with the
        // intelligence of file M" (ovr116:1395, case 0) copies an 81-byte
        // packet of ALTINT.00M into the slot's intelligence record, 81 bytes
        // each from dseg:C9EE, taking the record's number from
        // [slotIntelRecord + 2*N] without looking at it.  An empty slot has
        // -1 there -- on a wingman's machine every slot but its own is empty
        // when the nav point is set up, the server's ships come with the
        // start state -- and the packet lands 81 bytes below the table, over
        // the game number at C9AE among other things: the next alternate ship
        // fails with "Error: altships.25855, packet 1" (series 1 mission 4,
        // "Origin s1 m3", the wingman every time).  Skip the step for an
        // empty slot.
        int slot = (Bit16s)mem_readw(SegPhys(ss) + ((reg_ebp - 4) & 0xffff));  // [bp-4]: the step's slot
        if (slot < 0 || slot >= 10 || (Bit16s)rd16((Bit16u)(ds::slotIntelRecord + 2 * slot)) < 0) {
            wclog(2, "nav point step: slot %d is empty here, its intelligence file is not loaded", slot);
            reg_eip += 0x22;  // the block's `jmp` to the next step (ovr116:144A)
        }
    }
    if (at_location(code::farShipTest1) || at_location(code::farShipTest2)) {
        wclog(3, "far-ship test: slot %d is %d km from our ship", (int)(reg_si & 0xffff), (int)(Bit16s)(reg_ax & 0xffff));
        if (g_session && g_session->is_server()) {
            keep_far_ship_near_humans();
        }
    }
    if (at_location(code::replayKey)) {
        // WC2's R shows the last in-flight scene again: the flight stands
        // still for it on this machine alone, and the key sits next to the
        // ones a pilot uses.  It does nothing here.
        wclog(2, "R (the game's replay of the last seconds) is switched off");
        reg_eip += 0x10;  // to the handler's `jmp` out (seg001:1046)
    }
    if (at_location(code::autopilotFinished) && g_session && g_session->is_server()) {
        g_session->on_autopilot_finished();
    }
    if (at_location(code::autoAnimationBody) && g_session && g_session->is_server()) {
        Bit16u camShipType = mem_readw(DS_OFF + (reg_ebp & 0xffff) + 0x6);
        Bit16u camMode = mem_readw(DS_OFF + (reg_ebp & 0xffff) + 0x8);
        Bit16u duration = mem_readw(DS_OFF + (reg_ebp & 0xffff) + 0xa);
        g_session->on_autopilot_begin(camShipType, camMode, duration);
    }
    if (at_location(code::afterStartup)) {
        on_after_startup();
    }
    if (Trampoline::at_hook()) {
        g_trampoline.on_bounce();
    }
    if (at_location(code::mainLoopTop)) {
        if (!g_frameSeen) {
            g_frameSeen = true;
            g_flightCount++;
        }
        if (g_joyDropping) {
            joystick_drop(true);
        }
        lab_game_frame();
        ship_trace_frame();
        maybe_dump_data_segment();
        hold_cheat_hull();
        capship_hull_tick();
        // The loop comes here once per game frame, and again whenever a
        // trampoline run started here is over: only the first is a frame.
        static int lastFrame = -1;
        if (rd16(ds::frameCounter) != lastFrame) {
            if (pace_frame(!g_session || g_session->paces())) {
                g_trampoline.run_before_current_instruction();
                return;  // early: back here when the frame is due
            }
            lastFrame = rd16(ds::frameCounter);
            perf_frame();
        }
        ensure_session();
        leader_name_tick();
        if (g_session && g_traits.puppets) {
            g_session->reconcile_puppets();
        }
        if (g_session) {
            g_session->on_frame_top();
        } else if (g_trampoline.has_pending()) {
            // Flying alone: nothing else runs the test aids' queued game calls.
            g_trampoline.run_before_current_instruction();
        }
        if (!g_trampoline.is_running() && g_rockOnto >= 0) {
            // The frame begins now (see "!rock=").
            int rock = slot_in_use(g_rockOnto) ? rock_onto(g_rockOnto) : -1;
            wclog(1, "key script: rock %d put onto slot %d", rock, g_rockOnto);
            g_rockOnto = -1;
        }
        lab_after_frame_hooks();
    }
}

// The hooks of a game flown alone (solo above): the same places as above
// for the flight's beginning, end and frames, and nothing else.
static void check_hooks_solo() {
    if (at_location(code::cockpitPointer) && pointer_off()) {
        reg_eip += 4;
        return;
    }
    if (at_location(code::steerKeysHeld)) {
        steer_keys_held();
        return;
    }
    if (at_location(code::missionStarting) || at_location(code::missionStartingDirect)) {
        g_inMission = true;
        g_frameSeen = false;
    }
    if (at_location(code::simulatorStart)) {
        in_simulation += 1;
    }
    if (in_simulation) {
        if (at_location(code::mainLoopTop)) {
            simulator_loop_came_round();
        }
        if (at_location(code::simulatorEnd)) {
            in_simulation -= 1;
        }
        return;
    }
    if (at_location(code::missionEnded) || at_location(code::missionEndedDirect)) {
        g_inMission = false;
    }
    if (Trampoline::at_hook()) {
        g_trampoline.on_bounce();
    }
    if (at_location(code::mainLoopTop)) {
        if (!g_frameSeen) {
            g_frameSeen = true;
            g_flightCount++;
        }
        if (g_joyDropping) {
            joystick_drop(true);
        }
        lab_game_frame();
        ship_trace_frame();
        static int lastFrame = -1;
        if (rd16(ds::frameCounter) != lastFrame) {
            if (pace_frame(true)) {
                g_trampoline.run_before_current_instruction();
                return;  // early: back here when the frame is due
            }
            lastFrame = rd16(ds::frameCounter);
            perf_frame();
        }
        if (g_trampoline.has_pending()) {
            g_trampoline.run_before_current_instruction();  // (the test aids' game calls)
        }
        lab_after_frame_hooks();
    }
}

}  // namespace wc

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// For the page (web/wc.js): emulated milliseconds so far, to compare the
// emulation speed with wall-clock time.
extern "C" EMSCRIPTEN_KEEPALIVE double wc_web_emulated_ms() {
    return PIC_FullIndex();
}
// The flight loop's performance over the last interval (wcnet_perf.h):
// 0 fps, 1 emulator speed against real time, 2 ms per frame waiting for the
// network, 3 cycles, 4 the longest frame in ms, 5 the share of the time the
// game was working; -1 before the first interval.  Running totals, at any
// time: 6 flight frames since the start, 7 wall ms spent drawing Wing
// Commander 1 at 640 x 400 (wcnet_wch.cpp).
extern "C" EMSCRIPTEN_KEEPALIVE double wc_web_perf(int what) {
    if (what == 6) return wc::perf_flight_frames();
    if (what == 7) return wc::wch_cost_ms();
    const wc::PerfSample &p = wc::perf_last();
    if (!p.valid) {
        return -1;
    }
    return what == 0 ? p.fps : what == 1 ? p.speed : what == 2 ? p.waitMs : what == 3 ? p.cycles : what == 4 ? p.worstFrameMs : p.load;
}
// How the game reads its steering pointer (steer_info above).
extern "C" EMSCRIPTEN_KEEPALIVE double wc_web_steer(int what, int i) {
    return wc::steer_info(what, i);
}
// The room's IPX network as this machine sees it (wcnet_ipx.cpp: Wing Commander Armada's NetBIOS rides it), for
// the page's line under the picture: "" when IPX is not on the room.
extern "C" EMSCRIPTEN_KEEPALIVE const char *wc_web_ipx_line() {
    return wc::ipx_room_line();
}
// One byte of the game's data segment, for checks from the page.
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_ds_byte(int off) {
    return (off < 0 || off > 0xffff) ? -1 : (int)wc::rd8((Bit16u)off);
}
// Input from the page's controller support (web/gamepad.js): a game pad is
// presented to the game as its mouse (the sticks) and its keyboard (the
// buttons).  The page calls these between slices of emulation, so they only
// record what is wanted; the async tick applies it from inside the emulator.
static_assert(KBD_q == 11 && KBD_a == 21 && KBD_x == 31 && KBD_esc == 49 && KBD_tab == 50 && KBD_enter == 52 &&
              KBD_space == 53 && KBD_minus == 64 && KBD_equals == 65 && KBD_period == 71 && KBD_comma == 72 &&
              KBD_right == 86, "web/gamepad.js numbers the keys in this order");
enum { kWebKeyQueue = 64 };
static struct { Bit8u key; Bit8u pressed; } g_webKeys[kWebKeyQueue];
static unsigned g_webKeyHead = 0, g_webKeyTail = 0;
static double g_webPointerX = 0.5, g_webPointerY = 0.5;
static bool g_webPointerWanted = false;
static unsigned g_webButtonsWanted = 0, g_webButtonsDown = 0;

extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_key(int kbd, int pressed) {
    unsigned next = (g_webKeyHead + 1) % kWebKeyQueue;
    if (kbd <= KBD_NONE || kbd >= KBD_LAST || next == g_webKeyTail) {
        return;
    }
    g_webKeys[g_webKeyHead].key = (Bit8u)kbd;
    g_webKeys[g_webKeyHead].pressed = pressed ? 1 : 0;
    g_webKeyHead = next;
    wc_net_countdown = 0;       // (taken at the next instruction: RetroVega's hooks have no periodic call)
}
// The pointer as fractions (0..1) of the mouse driver's range.
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_pointer(double fx, double fy) {
    g_webPointerX = fx < 0 ? 0 : fx > 1 ? 1 : fx;
    g_webPointerY = fy < 0 ? 0 : fy > 1 ? 1 : fy;
    g_webPointerWanted = true;
    wc_net_countdown = 0;       // (taken at the next instruction: RetroVega's hooks have no periodic call)
}
// The page's controller code: 1 while a controller steers and the cockpit's
// crosshair is not wanted, 0 when it is (a negative value only asks).
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_pointer_off(int off) {
    if (off >= 0) {
        wc::g_pointerOff = off ? 1 : 0;
    }
    return wc::pointer_off() ? 1 : 0;
}
// Every key and button the game holds let go, as when the window loses the focus (the page calls it when the window or
// the canvas loses the focus, the tab is hidden, or the pointer lock is lost): a key or button whose release never
// reached the game stays held for it -- Privateer's jump waits for the keys to be let go, and froze on a dark picture
// for as long as one was held (the user, 2026-12-04: "I think the key press problem was real--we should unpress keys
// when the window loses focus entirely")
void GFX_LosingFocus(void);     // (src/gui/sdlmain.cpp: the mapper's keys let go, as on a window's lost focus)
static bool g_webReleaseWanted = false;
static Bit8u g_webKeyHeld[KBD_LAST];
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_release_input() {
    g_webReleaseWanted = true;
    wc_net_countdown = 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_mouse_button(int button, int pressed) {
    if (button < 0 || button > 2) {
        return;
    }
    if (pressed) g_webButtonsWanted |= 1u << button; else g_webButtonsWanted &= ~(1u << button);
    wc_net_countdown = 0;
}
// The pad as the game's own joystick (web/gamepad.js, a "built in" choice):
// 1 puts stick A on the game port, 0 takes it off, a negative value only
// asks; the answer is 0 off, 1 on the port, 2 read by the game.  wc_web_joy moves it
// (-1..1 each way) and presses its buttons (bit 0 button 1, bit 1 button 2).
static int g_webJoyWanted = -1;
static double g_webJoyX = 0, g_webJoyY = 0;
static unsigned g_webJoyButtons = 0;
static bool g_webJoyMoved = false;
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_joystick(int on) {
    if (on >= 0) {
        g_webJoyWanted = on ? 1 : 0;
    }
    return wc::joystick_state();
}
// TIE Fighter's flight controls (wcnet_tie_controls.cpp): the page's choice (0 drag, 1 pointer, 2 keyboard, 3 joystick)
// and its pad's stick (-1..1, right and climbing positive), for the emulator to steer by.
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_tie_mouse(int mode) {
    wc::tie_controls_set_mouse(mode);
}
// Armada's right-button drag (wcnet_armada.cpp): -1..1 each way, right and down positive; on 0 when let go.
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_arm_steer(double x, double y, int on) {
    wc::arm_steer(x, y, on != 0);
}
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_stick(double x, double y) {
    wc::tie_controls_stick(x, y);
    wc::priv_controls_stick(x, y);      // (Privateer's: wcnet_priv_controls.cpp, priv_controls_join)
}
// Privateer's pointer (the page's "Kbd + mouse (shown)" or "Keyboard + mouse"): 1 a ring in flight and a white one on
// the options screen, 0 the game's own (none, black); a negative value only asks.
// Armada's 640x400 flight (the page's "High resolution (2x)" while flying; WCARMHIRES at the launch): 0 off, 1 on; a
// negative value only asks.  The level shown now (0: the game's own).
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_arm_hires(int level) {
    if (level >= 0) {
        wc::arm_hires_set(level);
    }
    return wc::arm_hires_level();
}
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_priv_hires(int on) {
    if (on >= 0) {
        wc::priv_hires_set(on);         // (the page's boxes' level, while flying: 0, 1 space alone, 2 all, 3 space and sights; WCPRIVHIRES at the launch)
    }
    return wc::priv_hires_on() ? 1 : 0;
}

// Wing Commander 1's keyboard: 1 the game's own (a turn goes on after its arrow is let go while another key is held),
// 0 an arrow let go stops its turn (steer_keys_held); a negative value only asks.
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_turn_latch(int original) {
    if (original >= 0) {
        wc::g_turnLatch = original ? 1 : 0;
    }
    return wc::turn_latch() ? 1 : 0;
}
// Wing Commander 1 at 640 x 400 (the page's box): 2 all, 1 the space alone, 0 off; -1 only asks; the page's test
// asks -2 how many times the gunsight and lock cross were drawn as line art, -3 how many of the cockpit's letters, -4
// how many of the VDUs' pictures and -5 how many of the KPS / SET labels the last picture drew in the finer way.
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_wc_hires(int on) {
    if (on == -2) {
        return wc::wch_marker_draws();
    }
    if (on == -3) {
        return wc::wch_letters_shown();
    }
    if (on == -4) {
        return wc::wch_arts_shown();
    }
    if (on == -5) {
        return wc::wch_labels_shown();
    }
    if (on >= 0) {
        wc::wch_set(on);
    }
    return wc::wch_level();
}
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_priv_pointer(int shown) {
    if (shown >= 0) {
        wc::priv_pointer_set(shown != 0);
    }
    return wc::priv_pointer_shown() ? 1 : 0;
}
// Privateer's "Invert mouse": 1 the game's own (the mouse pushed up dives), 0 pushed up climbs; a negative value only asks.
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_priv_mouse_invert(int inverted) {
    if (inverted >= 0) {
        wc::priv_mouse_invert_set(inverted != 0);
    }
    return wc::priv_mouse_inverted() ? 1 : 0;
}
// TIE Fighter's room mission (wcnet_tie_session.cpp, step 8): the page's pick, a mission file's name or "" for none.
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_tie_mission(const char *name) {
    wc::tie_session_set_mission(name);
}
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_joy(double x, double y, int buttons) {
    g_webJoyX = x;
    g_webJoyY = y;
    g_webJoyButtons = (unsigned)buttons & 3;
    g_webJoyMoved = true;
}
// The host's page switches the asteroid and mine fields (its lobby option).
static int g_webRocksWanted = -1;
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_set_rocks(int mode) {
    g_webRocksWanted = mode < 0 ? 0 : mode;
}
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_rocks() {
    return wc_net_rocks();
}
// The host's page switches collisions between the humans' ships (the same
// lobby menu; WingBumps: 1 harmless, 0 the game's).
static int g_webWingBumpsWanted = -1;
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_set_wing_bumps(int mode) {
    g_webWingBumpsWanted = mode < 0 ? 0 : mode;
}
// The host's page sets the exchange mode (its lobby option; ExchangeMode:
// 0 auto, 1 low latency, 2 high latency).
static int g_webLatencyWanted = -1;
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_set_latency(int setting) {
    g_webLatencyWanted = setting < 0 ? 0 : setting;
}
// 0: the mode in force (1 low, 2 high), 1: the setting (0 auto), 2: the
// round trip in ms (-1 before one is known).
extern "C" EMSCRIPTEN_KEEPALIVE double wc_web_link(int what) {
    return what == 0 ? wc_net_mode() : what == 1 ? wc_net_mode_setting() : wc_net_rtt_ms();
}
// Nonzero while a mission's frame loop runs (flying, autopilot included):
// the page steers with the stick then, and moves a menu pointer otherwise.
// TIE Fighter's and its demo's flights too (2026-11-15: until then the CD's never counted, so a pad there moved the
// pointer as in a menu and never reached wc_web_stick: in the joystick's mode it steered nothing).
// Privateer's too since 2026-11-21 (its frame running: not the options screen or the nav map over it), whose pad
// then steers by wc_web_stick; until then a pad there moved the mouse as in a menu (the user: "the joystick drove
// around the blue dot ... way too slow to steer").
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_in_flight() {
    return wc::stick_flying() || wc::rap_in_wave()          // (Raptor's: a wave under way, flown by the arrows)
           || (wc::tie_found() && wc::tie_in_flight()) || (wc::tdm_found() && wc::tdm_in_flight())
           || (wc::xw_found() && wc::xw_in_flight())
           || wc::doom_running()                           // (DOOM's: the game run, walked by the arrows)
           || wc::wolf_in_play()                           // (Wolfenstein 3-D's: a level's frames)
           || (wc::priv_found() && wc::priv_flight_frame_recent()) ? 1 : 0;
}
// Terminal Velocity's level under way, for the page's touch controls only (web/wc.js: its pad holds the arrow keys,
// its buttons TV's keys): not one of wc_web_in_flight's games, whose answer a controller's steering follows too
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_tv_in_flight() {
    return wc::tv_found() && wc::tv_in_flight() ? 1 : 0;
}
// the one-game page /tv's Low detail button (wcnet_tv.cpp's tv_set_low_detail): 1 on, 0 off
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_tv_low_detail(int on) {
    wc::tv_set_low_detail(on != 0);
}
// the next weapon with ammunition (the split screen's right pilot: its R key, its mouse's middle button)
// (a split screen's narrow view: the columns the page shows, first * 1000 + last; 0 = the whole picture)
extern "C" EMSCRIPTEN_KEEPALIVE int wc_web_tv_narrow() {
    return wc::tv_narrow_view();
}
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_tv_next_weapon() {
    wc::tv_next_weapon();
}
// the page's keys and mouse buttons, into DOSBox's keyboard and mouse driver: every game's (RetroVega's too)
static void web_keys_and_buttons() {
    while (g_webKeyTail != g_webKeyHead) {
        KEYBOARD_AddKey((KBD_KEYS)g_webKeys[g_webKeyTail].key, g_webKeys[g_webKeyTail].pressed != 0);
        g_webKeyHeld[g_webKeys[g_webKeyTail].key] = g_webKeys[g_webKeyTail].pressed;
        g_webKeyTail = (g_webKeyTail + 1) % kWebKeyQueue;
    }
    if (g_webReleaseWanted) {
        g_webReleaseWanted = false;
        // the keys the page itself pressed (its pad, its touch keys), the keyboard's (SDL's: the mapper's, as on a
        // window's lost focus), the mouse's buttons (the page's and SDL's), the built-in joystick's buttons
        int keys = 0;
        for (int k = 0; k < KBD_LAST; k++) {
            if (g_webKeyHeld[k]) { KEYBOARD_AddKey((KBD_KEYS)k, false); g_webKeyHeld[k] = 0; keys++; }
        }
        GFX_LosingFocus();
        const unsigned buttons = g_webButtonsDown;
        for (unsigned b = 0; b < 3; b++) Mouse_ButtonReleased((Bit8u)b);
        g_webButtonsWanted = g_webButtonsDown = 0;
        if (g_webJoyButtons) { g_webJoyButtons = 0; g_webJoyMoved = true; }
        wclog(1, "the page lost the focus: every key and button let go (%d of the page's keys, its mouse buttons %u)", keys, buttons);
    }
    for (unsigned b = 0; b < 3; b++) {
        unsigned bit = 1u << b;
        if ((g_webButtonsWanted & bit) && !(g_webButtonsDown & bit)) Mouse_ButtonPressed((Bit8u)b);
        if (!(g_webButtonsWanted & bit) && (g_webButtonsDown & bit)) Mouse_ButtonReleased((Bit8u)b);
    }
    g_webButtonsDown = g_webButtonsWanted;
}
static void web_input_tick() {
    web_keys_and_buttons();
    if (g_webPointerWanted) {
        g_webPointerWanted = false;
        wc::set_pointer(g_webPointerX, g_webPointerY);
    }
    if (g_webJoyWanted >= 0) {
        wc::joystick_on(g_webJoyWanted != 0);
        g_webJoyWanted = -1;
        g_webJoyMoved = true;            // (on at rest: then where the page has it)
    }
    if (g_webJoyMoved && wc::g_joyOn) {
        wc::joystick_set(wc::joystick_port_value(g_webJoyX, 0), wc::joystick_port_value(g_webJoyY, 1), g_webJoyButtons);
    }
    g_webJoyMoved = false;
    if (wc::solo()) {
        g_webRocksWanted = g_webWingBumpsWanted = g_webLatencyWanted = -1;  // (the room's, and there is none)
    }
    if (g_webRocksWanted >= 0) {
        wc_net_set_rocks(g_webRocksWanted);
        g_webRocksWanted = -1;
    }
    if (g_webWingBumpsWanted >= 0) {
        wc_net_set_wing_bumps(g_webWingBumpsWanted);
        g_webWingBumpsWanted = -1;
    }
    if (g_webLatencyWanted >= 0) {
        wc_net_set_mode(g_webLatencyWanted);
        g_webLatencyWanted = -1;
    }
}

// A short Esc press from the page (its Caps Lock handler): browsers keep the
// real Esc key for leaving full screen.  Released by the async tick.
static bool g_escTapWanted = false;
extern "C" EMSCRIPTEN_KEEPALIVE void wc_web_tap_escape() {
    g_escTapWanted = true;
    wc_net_countdown = 0;
}
static bool g_escHeld = false;
static void escape_tap() {
    bool &held = g_escHeld;
    static double releaseAt = 0;
    double now = PIC_FullIndex();
    if (held) {
        if (now >= releaseAt) {
            KEYBOARD_AddKey(KBD_esc, false);
            held = false;
        }
    } else if (g_escTapWanted) {
        g_escTapWanted = false;
        KEYBOARD_AddKey(KBD_esc, true);
        held = true;
        releaseAt = now + 150;
    }
}
#endif

// Debugging aid, on with WCNET_WATCH: every DOS file call of the game (int 21h
// open, create, close, read, write, seek) with its handle, length and buffer,
// so that a read that lands where it should not can be told from its file.
static void dos_call_trace() {
    PhysPt ip = SegPhys(cs) + (reg_eip & 0xffff);
    if (mem_readb(ip) != 0xCD || mem_readb(ip + 1) != 0x21) {
        return;
    }
    Bit8u ah = reg_ah;
    if (ah != 0x3C && ah != 0x3D && ah != 0x3E && ah != 0x3F && ah != 0x40 && ah != 0x42) {
        return;
    }
    char name[64] = "";
    if (ah == 0x3C || ah == 0x3D) {
        PhysPt p = SegPhys(::ds) + reg_dx;
        for (int i = 0; i < 63; i++) {
            Bit8u c = mem_readb(p + i);
            if (!c) break;
            name[i] = (char)c; name[i + 1] = 0;
        }
    }
    PhysPt buf = SegPhys(::ds) + reg_dx;
    ::wclog(0, "dos: int 21h ah=%02X al=%02X bx=%04X cx=%04X ds:dx=%04X:%04X phys %05X %s at %04X:%04X",
            ah, reg_al, reg_bx, reg_cx, (unsigned)SegValue(::ds), (unsigned)reg_dx, (unsigned)buf,
            name, (unsigned)SegValue(cs), (unsigned)(reg_eip & 0xffff));
}

// Debugging aid: WCNET_WATCH=<hex offset>:<length> logs every change of that
// part of the data segment with the instruction that follows the write.
static void memory_watch() {
    // W32WATCH=<hex linear address>[:<bytes>]: a Windows program's memory (src/w32), where the writer is (its EIP)
    static int wlen = -1;
    static Bit32u woff = 0;
    static Bit8u wseen[64];
    if (wlen < 0) {
        const char *env = getenv("W32WATCH");
        wlen = 0;
        if (env && env[0]) {
            woff = (Bit32u)strtoul(env, NULL, 16);
            const char *colon = strchr(env, ':');
            wlen = colon ? atoi(colon + 1) : 4;
            if (wlen > (int)sizeof(wseen)) wlen = sizeof(wseen);
            for (int i = 0; i < wlen; i++) wseen[i] = mem_readb(woff + i);
        }
    }
    if (wlen > 0) {
        if (!::W32_Active()) return;
        for (int i = 0; i < wlen; i++) {
            Bit8u now = mem_readb(woff + i);
            if (now != wseen[i]) {
                static int shown = 0;
                if (shown++ < 400) ::wclog(0, "watch: %08X %02x -> %02x before %08X%s", woff + i, wseen[i], now, (unsigned)reg_eip, ::W32_Backtrace(6).c_str());
                wseen[i] = now;
            }
        }
        return;
    }
    dos_call_trace();
    static int len = -1;
    static Bit16u off = 0;
    static Bit8u seen[64];
    if (len < 0) {
        const char *env = getenv("WCNET_WATCH");
        len = 0;
        if (env && env[0]) {
            off = (Bit16u)strtol(env, NULL, 16);
            const char *colon = strchr(env, ':');
            len = colon ? atoi(colon + 1) : 2;
            if (len > (int)sizeof(seen)) len = sizeof(seen);
            for (int i = 0; i < len; i++) seen[i] = wc::rd8((Bit16u)(off + i));
        }
    }
    for (int i = 0; i < len; i++) {
        Bit8u now = wc::rd8((Bit16u)(off + i));
        if (now != seen[i]) {
            ::wclog(0, "watch: dseg:%04X %02x -> %02x before %04X:%04X", off + i, seen[i], now,
                      (unsigned)SegValue(cs), (unsigned)(reg_eip & 0xffff));
            seen[i] = now;
        }
    }
}

// While the comm display shows a line from the leader's ship on a wingman's
// machine: where that display's picture begins on the game's screen, for the
// renderer to paint the name off the pilot's helmet (WCHELMETNAME=1 leaves
// it).  See "The leader on a wingman's machine" in wcnet_events.cpp.
bool wc_net_helmet_name(int *vduOrigin) {
    using namespace wc;
    static int keep = -1;
    if (keep < 0) {
        const char *env = getenv("WCHELMETNAME");
        keep = env && env[0] && env[0] != '0';
    }
    if (keep || !g_session || !g_session->is_client() || !in_flight() || !ds::known(ds::commSpeaker) ||
        !ds::known(ds::commVdu) || !ds::known(ds::commTextTimer) || (Bit16s)rd16(ds::commTextTimer) <= 0) {
        return false;
    }
    int speaker = rd16(ds::commSpeaker);
    if (speaker <= 0 || speaker > kMaxShipSlot || !g_session->is_remote_player_slot(speaker)) {
        return false;
    }
    vduOrigin[0] = (Bit16s)rd16((Bit16u)(ds::commVdu + 4));
    vduOrigin[1] = (Bit16s)rd16((Bit16u)(ds::commVdu + 6));
    // (BlankHelmetName reads and paints the picture's columns 22..52 and rows
    // 16..21: all of them are to be on the game's screen)
    return vduOrigin[0] >= 0 && vduOrigin[0] + 53 <= 320 && vduOrigin[1] >= 0 && vduOrigin[1] + 22 <= 200;
}

// The hint about the comms key (sdlmain.cpp) is for the Wing Commanders
// flown together: RetroVega has no comms, and a game flown alone (WCSOLO)
// nobody to call.
bool wc_net_comms_hint() {
    // The 0 key's comms line is Wing Commander's (the first and the second) and Terminal Velocity's, so the hint is
    // theirs alone: RetroVega, TIE Fighter, Privateer, Raptor and the TIE Fighter demo have none, nor a program the
    // layer does not know (Wing Commander Armada, its own NetBIOS game on the room's IPX: it showed over its menus)
    // (not Academy's: out of flight its pilots are at the simulator's console, where the line lay over the button
    // that flies the Gauntlet -- the page's help says the key)
    return !wc::solo() && !wc::g_traits.academy && (wc::is_wc1() || wc::is_wc2() || wc::tv_found());
}

// A drone riding behind the leader looks at the leader's ship through its
// own cockpit: the dashboard goes dark so that only the gauges show
// (WCDRONE_COCKPIT=1 keeps the game's own picture).
bool wc_net_cockpit_dim(int *viewBottom) {
    using namespace wc;
    static int keep = -1;
    if (keep < 0) {
        const char *env = getenv("WCDRONE_COCKPIT");
        keep = env && env[0] && env[0] != '0';
    }
    if (keep || !g_session || !g_session->is_copilot() || !in_flight() || !is_wc2()) {
        return false;
    }
    // Where the dashboard begins is the cockpit's: the game's 3D view runs
    // on behind it (to line 135 in a Ferret and an Epee alike), and the
    // dashboard is drawn over it.  Measured from the video memory (the key
    // script's !vga) as the first line from which most pixels are the
    // dashboard's browns and greys, by the player's mission ship type
    // (byte +0x14 of its record: 0 Ferret, 3 Epee, the drone's two ships;
    // 2 Broadsword).  Any other cockpit is dimmed from the view's bottom.
    static const struct { int shipType, top; } kDashboardTop[] = { { 0, 95 }, { 3, 80 } };
    int top = -1;
    if (ds::known(ds::slotMissionShip) && ds::known(ds::missionShipTable)) {
        int ms = (Bit16s)rd16(ds::slotMissionShip);
        if (ms >= 0 && ms < 64) {
            int type = rd8((Bit16u)(ds::missionShipTable + g_params.missionShipSize * ms + 0x14));
            for (size_t i = 0; i < sizeof(kDashboardTop) / sizeof(kDashboardTop[0]); i++) {
                if (kDashboardTop[i].shipType == type) {
                    top = kDashboardTop[i].top;
                }
            }
        }
    }
    if (top < 0) {
        double bottom = steer_info(0, 3);
        if (bottom < 0 || bottom > 199) {
            return false;
        }
        top = (int)bottom + 1;
    }
    *viewBottom = top;
    return true;
}

// A drone riding behind the leader is the copilot: these keys are the
// leader's energy and cruising speed (Copilot in wc.proto) and never reach
// the drone's own game, which has no use for them while it rides.  Nothing
// else is touched: the gunner has a turret to work, and the chat prompt
// takes its keys before they get here.
bool wc_net_mouse_divert(float xrel, float yrel) {
    if (wc::tv_split_mouse_motion(xrel, yrel)) return true;    // (Terminal Velocity split screen: the middle button's drag)
    return wc::tie_controls_mouse(xrel, yrel);
}

bool wc_net_mouse_button(int button, bool pressed) {
    if (wc::tv_split_mouse_button(button, pressed)) return true;
    wc::tie_controls_button(button, pressed);
    return wc::tie_session_click(button, pressed);
}

// The mouse's wheel (up > 0): Armada's strategy map, the game's own or one level out (wcnet_armada_hires.cpp)
bool wc_net_mouse_wheel(int dy) {
    return wc::arm_found() && wc::arm_hires_wheel(dy);
}

bool wc_net_tie_running() {
    return wc::tie_found();
}

bool wc_net_partner_marker(int i, double *x, double *y, double *size, bool *onScreen, const char **label) {
    if (wc::wolf_found()) {     // (Wolfenstein 3-D's other players, wcnet_wolf.cpp)
        if (i < 0 || i >= wc::kWolfMaxPlayers - 1 || !wc::wolf_markers()[i].on) return false;
        const wc::WolfMarker &w = wc::wolf_markers()[i];
        *x = w.x;
        *y = w.y;
        *size = w.size;
        *onScreen = w.onScreen;
        *label = w.label;
        return true;
    }
    if (i < 0 || i >= wc::kTvMarkers || !wc::tv_found()) return false;
    const wc::TvMarker &m = wc::tv_markers()[i];
    if (!m.on) return false;
    *x = m.x;
    *y = m.y;
    *size = m.size;
    *onScreen = m.onScreen;
    *label = m.label;
    return true;
}

bool wc_net_radar_mark(double *x, double *y) { return wc::p2_radar_mark(x, y); }
bool wc_net_p2_cockpit(Bit8u *pixels, int pitch, int w, int h, int step, int ri, int gi, int bi) {
    return wc::p2_cockpit_draw(pixels, pitch, w, h, step, ri, gi, bi);
}

bool wc_net_steer_marker(double *x, double *y) {
    return wc::tie_controls_marker(x, y) || wc::priv_controls_marker(x, y);
}

bool wc_net_pointer_pixels(int *x0, int *y0, Bit16u rows[16]) {
    return wc::priv_pointer_pixels(x0, y0, rows);
}

void wc_net_key_scan(int scan, bool pressed) { wc::tv_split_key_scan(scan, pressed); }

bool wc_net_key_filter(int kbdKey, bool pressed) {
    using namespace wc;
    if (kbdKey == KBD_grave && priv_found()) {
        if (pressed) priv_hires_flip();     // (Privateer: ` flips the high-resolution picture; the game has no use for it)
        return true;
    }
    if (kbdKey == KBD_grave && (is_wc1() || is_wc2()) && wch_key(pressed)) {
        return true;    // (Wing Commander 1: ` flips the 640 x 400 picture once the page's box allows it, wcnet_wch.cpp; else the game's key)
    }
    if (p2_found() && p2_fly_key(kbdKey, pressed)) {
        return true;        // (Privateer 2 flown by the keys: an arrow in a flight is the stick, wcnet_p2.cpp)
    }
    if (kbdKey == KBD_v && p2_found()) {
        p2_cockpit_read(pressed);           // (Privateer 2: V held shows the cockpit's large screens at full size; the game has no V)
        return true;
    }
    if (kbdKey == KBD_grave && p2_found()) {
        if (pressed) p2_cockpit_flip();     // (Privateer 2: ` puts RetroVega's cockpits on and off, wcnet_p2_cockpit.cpp)
        return true;
    }
    if (kbdKey == KBD_grave && arm_found()) {
        if (pressed) arm_hires_flip();      // (Armada: the same, wcnet_armada_hires.cpp)
        return true;
    }
    if (kbdKey == KBD_grave && (tdm_found() || xw_found())) {
        if (pressed) { if (xw_found()) xw640_flip(); else tie640_flip(); }    // (the TIE demo's and X-Wing's 640x400: wcnet_tie640.cpp)
        return true;
    }
    if (arm_found() && arm_hires_key(kbdKey, pressed)) {
        return true;    // (Armada's Move Resources: + and - click a row's arrows and go on, wcnet_armada_hires.cpp)
    }
    if (tv_split_key_filter(kbdKey, pressed)) {
        return true;    // (Terminal Velocity split screen: pilot 2's keys, pilot 1's extra ones, wcnet_tv_split.cpp)
    }
    if (priv_controls_key(kbdKey, pressed)) {
        return true;    // (Privateer's flight: the arrows ramped, wcnet_priv_controls.cpp)
    }
    if (wolf_key(kbdKey, pressed)) {
        return true;    // (Wolfenstein 3-D: Esc while a guest's level waits for the host's, wcnet_wolf.cpp)
    }
    if (xw_key(kbdKey, pressed)) {
        return true;    // (X-Wing: Esc while a guest's launch waits for the host flies alone)
    }
    if (tdm_key(kbdKey, pressed)) {
        return true;    // (the TIE Fighter demo: Esc never takes it to DOS, wcnet_tiedemo.cpp)
    }
    if (tie_session_key(kbdKey, pressed)) {
        return true;    // (TIE Fighter: Esc while a guest's launch waits for the host flies alone)
    }
    if (tie_controls_key(kbdKey, pressed)) {
        return true;    // (TIE Fighter's flight: the arrows steer, Ins and Del roll, F12 the mouse's mode)
    }
    if (!g_session || !g_session->is_copilot() || !in_flight()) {
        return false;
    }
    Copilot::Action action;
    switch (kbdKey) {
    case KBD_up: action = Copilot::SHIELDS_TO_REAR; break;
    case KBD_down: action = Copilot::SHIELDS_TO_FRONT; break;
    case KBD_space: action = Copilot::SHIELDS_TO_GUNS; break;
    case KBD_enter: case KBD_kpenter: action = Copilot::GUNS_TO_WEAKEST; break;
    case KBD_equals: case KBD_kpplus: action = Copilot::SPEED_UP; break;
    case KBD_minus: case KBD_kpminus: action = Copilot::SPEED_DOWN; break;
    default: return false;
    }
    if (pressed) {
        g_session->copilot(action);
    }
    return true;
}

// RV.EXE (wcnet_rv.h): for now the layer only watches its RVHOOK thunks and
// logs every call with its arguments; none of WC.EXE's hooks or periodic work
// apply to it.  The thunks are entered by a far call, so the arguments sit
// above the return address (call_arg16).
static void rv_check_hooks() {
    using namespace wc;
    if (!g_watchReady) {        // a program change clears it (hooks_game_changed)
        memset(g_watch, 0, sizeof(g_watch));
        for (size_t i = 0; i < sizeof(kRvThunks) / sizeof(kRvThunks[0]); i++) {
            watch(kRvThunks[i].off);
        }
        g_watchReady = true;
        wclog(1, "RV.EXE: watching its %u thunks (DS %04X)", (unsigned)(sizeof(kRvThunks) / sizeof(kRvThunks[0])), DS);
    }
    // No periodic work, only the watched places call in; but a test's
    // WCNET_KEYSCRIPT (with WCNET_KEYSCRIPT_FROM=boot) presses its keys.
    static int scripted = -1;
    if (scripted < 0) {
        const char *env = getenv("WCNET_KEYSCRIPT");
        scripted = env && env[0] ? 1 : 0;
    }
    if (scripted) {
        key_script();
    }
#ifdef __EMSCRIPTEN__
    // the page's keys (a phone's keyboard, the touch controls, a gamepad's buttons), mouse buttons and Esc tap: the
    // page's calls ask for this check (wc_net_countdown 0), and a held Esc keeps it coming until its release
    web_keys_and_buttons();
    if (g_webPointerWanted) {           // (the page's stick; it had no way in here, in a flight or in the rooms)
        g_webPointerWanted = false;
        set_pointer(g_webPointerX, g_webPointerY);
    }
    escape_tap();
    wc_net_countdown = scripted || g_escHeld ? 999 : 0x7fffffff;
#else
    wc_net_countdown = scripted ? 999 : 0x7fffffff;
#endif
    if (SegValue(cs) != g_loadSeg) {
        return;
    }
    for (size_t i = 0; i < sizeof(kRvThunks) / sizeof(kRvThunks[0]); i++) {
        const RvThunk &t = kRvThunks[i];
        if (reg_eip != t.off) {
            continue;
        }
        // The flight as the layer's measuring sees it (wcnet_perf.h: WCNET_PERF natively, the page's
        // performance line): from missionStarting to missionEnded or uiMode(1), a frame at each
        // rvFrameDone (not logged: it comes thirty times a second).
        if (t.off == 0x0084) {              // simulatorStart: one player's, nothing for the layer until simulatorEnd
            g_rvSimulator = true;
        } else if (t.off == 0x0089) {       // simulatorEnd
            g_rvSimulator = false;
        }
        if (g_rvSimulator && t.off != 0x0084) {
            return;                         // (the logic's thunks, do_damage and the rest: ignored)
        }
        if (t.off == 0x00A7) {              // rvFrameDone
            g_frameSeen = true;
            if (g_inMission) {
                perf_frame();
            }
            return;
        }
        if (t.off == 0x0070) {              // missionStarting
            g_inMission = true;
            g_frameSeen = false;
        } else if (t.off == 0x007A || (t.off == 0x00CF && call_arg16(0) == 1)) {   // missionEnded, uiMode(1)
            g_inMission = false;
        }
        // A thunk's first call is logged at level 1 (the ABI is seen to be alive), the rest at 2 (the page's verbose
        // box), and the ones the game's logic makes every step for every AI ship (aiFighterThink, aiSetSpeed, ...)
        // at 3 only: the page writes every line to the browser's console, and in a fight with four AI ships that was
        // hundreds of console lines a second, which the browser could not absorb at any cycle count (the emulator
        // fell to a fifth of real time; the user's report of 2026-10-30).
        static unsigned calls[sizeof(kRvThunks) / sizeof(kRvThunks[0])];
        const bool everyStep = !strcmp(t.name, "aiFighterThink") || !strcmp(t.name, "aiShipThink")
                               || !strcmp(t.name, "aiSetSpeed") || !strcmp(t.name, "maybe_fire_all_guns");
        const int level = calls[i] == 0 ? 1 : everyStep ? 3 : 2;
        if (calls[i] < 0xFFFFFFFFu) {
            calls[i]++;
        }
        if (wclog_level() < level) {
            return;
        }
        char args[64] = "";
        for (int a = 0; a < t.nargs && a < 4; a++) {
            char one[12];
            snprintf(one, sizeof(one), "%s%u", a ? ", " : "", (unsigned)call_arg16(a));
            strncat(args, one, sizeof(args) - strlen(args) - 1);
        }
        wclog(level, "RV.EXE: %s(%s)", t.name, args);
        return;
    }
}

#if defined(EMSCRIPTEN) && defined(EM_ASYNCIFY)
// The hooks from the main loop (wc_net.h).  The core returns g_hookCb before
// the hooked instruction; the callback runs the hooks; the core comes back to
// that instruction and must not stop for its hooks again.  Between the two a
// hardware interrupt may run (and hit hooks of its own), so the instructions
// whose hooks have run are kept until each is reached (a few: interrupts
// nest shallowly); one whose hooks sent the CPU elsewhere is not kept, so
// coming back to it later stops for the hooks again, as the core's own call
// did.
static Bitu g_hookCb = 0;
enum { kHooksRan = 8 };
static PhysPt g_hooksRan[kHooksRan];
static int g_nHooksRan = 0;
static PhysPt g_hookAt;

static Bitu hook_callback() {
    wc_net_check_cpu_hooks();
    if (SegPhys(cs) + reg_eip == g_hookAt) {
        if (g_nHooksRan == kHooksRan) {
            memmove(g_hooksRan, g_hooksRan + 1, sizeof(g_hooksRan[0]) * (kHooksRan - 1));
            g_nHooksRan--;
        }
        g_hooksRan[g_nHooksRan++] = g_hookAt;
    }
    return CBRET_NONE;
}

Bitu wc_net_hook_exit(Bit32u ip) {
    // (Terminal Velocity's native drawing and frame cap: made here in the core, as natively -- they wait on nothing
    // -- not from the main loop: some thousands a frame)
    if (ip >= 0x10000 && wc_net_countdown >= 0 && (wc::tv_fast_hook(ip) || wc::rap_fast_hook(ip))) {
        return 0;
    }
    // (Privateer's drawing calls for its 640 x 480 picture, its native twins and its idled wait: some thousands a
    // frame, all made here in the core)
    if (ip < 0x10000 && wc_net_countdown >= 0 && wc_net_watch[ip]) {
        if (GCC_UNLIKELY(wc_fprof_hooks)) {
            WcFprof prof(wc_fprof_hooks > 1 ? FP_COREHOOK : -1);
            const bool handled = wc::priv_core_hook(ip);
            wc_fprof_hook(ip, handled);
            if (handled) return 0;
        } else if (wc::priv_core_hook(ip)) {
            return 0;
        }
    }
    // (a watched offset passed by another segment's code: not a hook's place)
    if (ip < 0x10000 && wc_net_countdown >= 0 && wc_net_watch_cs[ip] && wc_net_watch_cs[ip] != SegValue(cs)) {
        return 0;
    }
    PhysPt at = SegPhys(cs) + ip;
    for (int i = g_nHooksRan - 1; i >= 0; i--) {
        if (g_hooksRan[i] == at) {          // back at it, its hooks done: on with the instruction
            g_hooksRan[i] = g_hooksRan[--g_nHooksRan];
            return 0;
        }
    }
    // (the TIE demo's 640 picture in one pass: the renderer's calls are taken down some hundreds of times a frame,
    // waiting on nothing: made here in the core.  After the test above: an arrival the main loop has dealt with
    // -- the periodic call fell on it -- is not dealt with again)
    if (ip < 0x10000 && wc_net_countdown >= 0 && wc::tie640_fast_trip(ip)) {
        return 0;
    }
    if (!g_hookCb) {
        g_hookCb = CALLBACK_Allocate();
        CallBack_Handlers[g_hookCb] = &hook_callback;
    }
    g_hookAt = at;
    return g_hookCb;
}
#endif

void wc_net_check_cpu_hooks() {
    using namespace wc;
    if (wc_net_countdown >= 0 && reg_eip < 0x10000 && wc_net_watch_cs[reg_eip] && wc_net_watch_cs[reg_eip] != SegValue(cs)) {
        return;     // (a watched offset passed by another segment's code)
    }
    if (g_build == BUILD_RV && (!rv_shared() || solo())) {
        // RetroVega alone (a room of one), with shared flights switched off, or
        // of an interface this emulator was not built for: only watched.
        rv_check_hooks();
        return;
    }
    static int watching = -1;
    if (watching < 0) {
        const char *env = getenv("WCNET_WATCH");
        const char *w32 = getenv("W32WATCH");
        watching = ((env && env[0]) || (w32 && w32[0])) ? 1 : 0;
    }
    bool tick = false;
    if (lab_per_instruction()) {
        // (The walkthrough recorder's trace or watch: every instruction comes here.)
        lab_instruction();
        wc_net_countdown = 0;
        tick = ++g_asyncCounter >= 1000;
    } else if (arm_tracing()) {
        arm_trace_step();
        wc_net_countdown = 0;
        tick = ++g_asyncCounter >= 1000;
    } else if (wc3_tracing()) {
        wc3_trace_step();       // (Wing Commander III's research aids: every instruction)
        wc_net_countdown = 0;
        tick = ++g_asyncCounter >= 1000;
    } else if (watching) {
        // (Debugging: every instruction comes here.)
        memory_watch();
        wc_net_countdown = 0;
        tick = ++g_asyncCounter >= 1000;
    } else if (wc_net_countdown < 0) {
        wc_net_countdown = 999;
        tick = true;
    }
    if (tick) {
        g_asyncCounter = 0;
        wc::pace_tick();
        if (!solo()) {
            tap_keys();
            if (DS != 0) {
                apply_pilot_names();
            }
        }
        auto_keys();
        key_script();
        joystick_tick();
        tie_tick();
        priv_tick();
        tv_tick();
        rap_tick();
        p2_tick();      // (Privateer 2, wcnet_p2.cpp)
        tdm_tick();
        xw_tick();
        arm_tick();
        wc3_tick();
        wch_tick();
        wolf_tick();    // (Wolfenstein 3-D, wcnet_wolf.cpp)
        doom_tick();    // (DOOM's launcher and driver, wcnet_doom.cpp: nothing of the game is watched)
#ifdef __EMSCRIPTEN__
        escape_tap();
        web_input_tick();
#endif
        if (g_session) {
            g_session->on_async_tick();
        } else if (is_rv() && !solo() && !in_flight()) {
            // RetroVega in its rooms: the session sought now and then, not only at its start (rvHello) and its
            // briefing door (missionStarting): a guest whose host's link was not up yet at its start had none until it
            // clicked the door, so heard nothing of where the host was (presence), and its door could not stay shut
            ensure_session();
            rv_publish_role();
        }
    }
    if (!g_watchReady) {
        build_watch_list();
    }
    if (g_pendingUninit) {
        g_pendingUninit = false;
        uninit_network();
        if (in_flight()) {
            g_aloneThisFlight = true;
            wclog(0, "flying on alone for the rest of this mission");
        }
    }
    Bit32u ip = reg_eip;
    if (ip >= 0x10000) {
        // (a 32-bit program's: only TIE Fighter's places are watched there)
        if (wc_net_watch32[ip & 0xffff]) {
            tie_check_hooks(ip);
            tv_check_hooks(ip);     // (Terminal Velocity's, wcnet_tv.cpp: each looks only at its own places)
            rap_check_hooks(ip);    // (Raptor's, wcnet_rap.cpp)
            p2_check_hooks(ip);     // (Privateer 2's, wcnet_p2.cpp)
            if (wc3_found()) wc3_check_hooks(ip);   // (Wing Commander III's, wcnet_wc3.cpp)
        }
        return;
    }
    if (!g_watch[ip]) {
        return;
    }
    if (priv_found()) {
        priv_check_hooks(ip);   // (Privateer: its own places, wcnet_priv.cpp; nothing of Wing Commander's)
        return;
    }
    if (wolf_found()) {
        wolf_check_hooks(ip);   // (Wolfenstein 3-D: its own places, wcnet_wolf.cpp)
        return;
    }
    if (arm_found()) {
        arm_check_hooks(ip);    // (Armada and Proving Grounds: their arrows, wcnet_armada.cpp; nothing else of theirs)
        return;
    }
    if (xw_found()) {
        xw_check_hooks(ip);     // (X-Wing Collector's CD: its own places, wcnet_xw.cpp)
        return;
    }
    if (tdm_watching()) {
        tdm_check_hooks(ip);    // (the TIE Fighter demo: its own places, wcnet_tiedemo.cpp; its Neon showroom's too)
        return;
    }
    if (wch_hook(ip)) {
        return;                 // (Wing Commander 1 at 640 x 400: its drivers' places, wcnet_wch.cpp; nothing else of the game's there)
    }
    if (solo()) {
        check_hooks_solo();
        return;
    }
    check_hooks_slow();
}

/*
 *  Wing Commander Armada's flight at 640x400 (wcnet_armada_hires.h, docs/armada.md "Twice the resolution").
 *
 *  The flight draws into a 320x200 back buffer (a bitmap record: segment, row table, clip x0 y0 x1 y1), which JEMM's
 *  32-bit helper then copies to mode 13h.  Each frame the frame function (seg2B4B in ARMADA.EXE) runs a section:
 *
 *      top+00  mov al, [di + clear colour] ... lcall fill      the buffer cleared
 *      top+11  mov word [list + 2], 0                          the display list emptied
 *      top+25  lcall setup (push si: the view)                 every point projected through the view, the list built
 *      top+3B  lcall sort                                      by depth
 *      top+51  lcall draw                                      each entry's own draw
 *      top+57  ...                                             the optional overlay, then the cockpit
 *      top+81  (after the cockpit)                             then JEMM copies the buffer to the screen
 *
 *  The four extra passes draw just fighters, one quarter of a 640x400 view at a time. Each fighter pixel keeps
 *  the depth key of its primitive. The last pass uses the native view and draws the whole list, expanding scenery
 *  pixels to 2x2 blocks wherever the depth order puts them in front. This pass also keeps the native scene intact
 *  for the game's own VGA copy. Only this pass draws and advances stars and effects.
 *
 *  The cockpit draws over a marker. Its native pixels are doubled, with the reticle and target box drawn at 640x400.
 *  The draw range is extended in the extra passes so distant fighters can still appear (WCARMHIRESFAR, default x16).
 *
 *  The strategy map is drawn one level out the same way: its panel four times a frame, the scroll shifted to each
 *  quarter of a view twice the size, the game's own icons at their own pixel size ("the strategy map" below).
 *
 *  WCARMHIRES=1 at the launch, wc_web_arm_hires while flying, the ` key flips it.  Until it is first wanted none of
 *  this is watched.  The four programs (Armada and its Proving Grounds, floppy and CD builds) are each checked by
 *  their bytes at every place; one that differs keeps the game's own picture.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <math.h>
#include <set>
#include <map>
#include <algorithm>
#include <chrono>
#include <unordered_map>
#include "wcnet_armada_hires.h"
#include "wcnet_armada_art.h"
#include "wcnet_game.h"
#include "wcnet_log.h"
#include "mem.h"
#include "paging.h"
#include "regs.h"
#include "pic.h"
#include "vga.h"
#include "render.h"
#include "cpu.h"
#include "lazyflags.h"
#include "keyboard.h"

namespace wc {

namespace {

struct Build {
    const char *exe;
    Bit16u frameSeg, top;       // the scene section's first instruction (mov al, [di + clear colour])
    Bit16u rec;                 // DS: the near pointer to the back buffer's bitmap record
    Bit16u view;                // DS: the view every point is projected with (centre x, y words; scale x, y dwords)
    Bit16u farClip;             // DS: the draw range (dword)
    Bit16u starSeg;            // the star field
    Bit16u waitSeg[2], waitCall[2];     // the frame waits' loops: the timer's call at their heads (0: none)
    Bit16u turnSeg, turnEntry;  // the library's shape turned and scaled (x, y, shapes far, index, degrees, scale, flags)
    Bit16u listSeg, listCall;   // the display list's call of each entry's draw
    Bit16u lineSeg, lineEntry;  // the library's line (bitmap record, x0, y0, x1, y1, colour)
    Bit16u monoSeg, monoEntry;  // its shape in one colour (bitmap record, x, y, shapes far, index, colour): the reticle
    Bit16u texSeg, texJump;     // the texture mapper's span: its jmp word ss:[D] to one of its two loops (tex_span)
    Bit16u texEntry;            // (texSeg) the textured polygon's routine (bitmap record, count, corners far, texture...)
    Bit16u starSearch;          // (starSeg) a star's colour looked up by squared distance
    Bit16u netSeg, netWait;     // a room's wait for every player's packets: the round's end (0: none known)
    Bit16u shipSeg, shipEntry, modelDone, shipDone; // project a ship's model, then its attached effects
};
const Build kBuilds[] = {
    { "ARMADA.EXE",   0x2B4B, 0x061A, 0x621A, 0x83BA, 0x8646, 0x29CA,
      { 0x3FD8, 0 }, { 0x0443, 0 }, 0x6493, 0x0ECC, 0x36D4, 0x003F, 0x5F32, 0x0006, 0x5F69, 0x0008,
      0x30DD, 0x1387, 0x0EA2, 0x0B15, 0x23E6, 0x067A, 0x3900, 0x0001, 0x00D8, 0x012A },
    { "ARMADACD.EXE", 0x2B4E, 0x061A, 0x62A6, 0x843A, 0x86C6, 0x29CD,
      { 0x3FDB, 0 }, { 0x0443, 0 }, 0x6496, 0x0ECC, 0x36D7, 0x003F, 0x5F35, 0x0006, 0x5F6C, 0x0008,
      0x30E0, 0x1387, 0x0EA2, 0x0B15, 0x23E9, 0x067A, 0x3903, 0x0001, 0x00D8, 0x012A },
    { "PG.EXE",       0x205C, 0x0632, 0x4E78, 0x714E, 0x73DA, 0x1DDF,
      { 0x2C03, 0x3DA0 }, { 0x0CBE, 0x029D }, 0x6100, 0x0ECE, 0x2FC7, 0x0049, 0x5B9F, 0x0008, 0x5BD6, 0x000A,
      0x25A9, 0x138D, 0x0EA8, 0x0B0B, 0, 0, 0x3353, 0x000D, 0x00E4, 0x0136 },
    { "PGCD.EXE",     0x2060, 0x0632, 0x4F88, 0x725E, 0x74EA, 0x1DE3,
      { 0x2C23, 0x3DBF }, { 0x0CBC, 0x02AB }, 0x6120, 0x0ECC, 0x2FE7, 0x0047, 0x5BBF, 0x0006, 0x5BF6, 0x0008,
      0x25AD, 0x138D, 0x0EA8, 0x0B0B, 0, 0, 0x3373, 0x000B, 0x00E2, 0x0134 },
};
enum { kCleared = 0x11, kSetup = 0x25, kDrawStart = 0x51, kDrawn = 0x57, kCockpit = 0x81 };

const int W = 320, H = 200, FW = 640, FH = 400;
Bit8u kMarker = 0xFF;           // the fifth pass's clear: a colour the cockpit does not use (WCARMHIRESMARKER, a test aid)

const Build *g_b;
Bit16u g_load;
bool g_codeOk;

int g_level = -1;               // 0 off, 1 mixed resolution, -1 unread
bool g_never, g_used;
int g_farTimes = 16;

int g_pass = -1;                // 0..3 fighters, 4 native scene, 5 cockpit; -1 none
int g_flightHalf = -1;          // 0 left and 1 right in split screen, -1 full width
unsigned g_drawnHalves;
bool g_jumped;                  // (the browser's own call for a place a hook jumped to: not a new arrival)
bool g_set;                     // the view is a quarter's now
PhysPt g_master;                // DS:SI+8, the view the frame was given
Bit8u g_viewKeep[12], g_clipKeep[8];
Bit32u g_farKeep;
Bit16u g_listCount;              // DS offset of the display list's count word
int g_modelFirst = -1;          // first list slot a fighter's projection will append
std::vector<Bit32u> g_fighterEntries;

std::vector<Bit8u> g_fine(FW * FH), g_out(FW * FH), g_low(W * H);   // g_low: the last frame put on the screen
std::vector<Bit8u> g_own(W * H);       // the game's own pass's scene, kept for under the cockpit
std::vector<Bit8u> g_over(FW * FH), g_overSet(FW * FH);     // the cockpit's stage's fine drawing (level 1: the space's lines)
bool g_overAny;
double g_lastCompose = -1e9;
bool g_override;
unsigned g_frames;

// While the picture is 640x400 the emulated CPU is faster (the four quarters' work; the game holds its own frame time
// with its own wait), and that wait is skipped ahead a little at a time instead of spun: never past the game's own
// timer unit (1/6026 s), never past the next event
int g_cyclesWant = -1;          // WCARMHIRESCYCLES; default three times the launch's
bool g_hostOff;                 // !armhost=0: the texture spans, the stars and the room's wait the game's own (a test aid)
Bit32s g_cyclesBase, g_cyclesBoost;
const double kIdleStepMs = 0.05;

// !armside: what passes 1 and 2 changed differently from pass 0, the whole memory compared (a test aid)
int g_side;
std::vector<Bit8u> g_sideP, g_sideA[3];

inline PhysPt ds_at(Bit16u off) { return SegPhys(ds) + off; }
inline Bit16u rd16l(PhysPt a) { return mem_readw(a); }

int level() {
    if (g_level < 0) {
        // WCARMHIRES: 1 (or space, the page's): on; off: never (the key inert); else off
        const char *env = getenv("WCARMHIRES");
        g_never = env && !strcmp(env, "off");
        g_level = g_never || !env || !env[0] || env[0] == '0' ? 0 : 1;
        const char *marker = getenv("WCARMHIRESMARKER");
        if (marker && marker[0]) kMarker = (Bit8u)strtol(marker, NULL, 16);
        const char *far = getenv("WCARMHIRESFAR");
        if (far && far[0]) g_farTimes = atoi(far) < 1 ? 1 : atoi(far) > 64 ? 64 : atoi(far);
    }
    return g_never ? 0 : g_level;
}

bool wanted() { return level() > 0; }

void now_wanted() {
    if (!wanted() || g_used) return;
    g_used = true;
    hooks_game_changed();       // (our places watched from the next instruction)
}

// The game's linear memory, a page at a time through the TLB (the back buffer and the stars are JEMM's pages)
void lin_read(PhysPt lin, Bit8u *dst, Bitu n) {
    while (n) {
        const Bitu chunk = n < 4096 - (lin & 0xFFF) ? n : 4096 - (lin & 0xFFF);
        const HostPt t = get_tlb_read(lin);
        if (t) {
            memcpy(dst, t + lin, chunk);
        } else {
            for (Bitu k = 0; k < chunk; k++) if (mem_readb_checked((PhysPt)(lin + k), &dst[k])) dst[k] = 0;
        }
        lin += chunk; dst += chunk; n -= chunk;
    }
}

void lin_write(PhysPt lin, const Bit8u *src, Bitu n) {
    while (n) {
        const Bitu chunk = n < 4096 - (lin & 0xFFF) ? n : 4096 - (lin & 0xFFF);
        const HostPt t = get_tlb_write(lin);
        if (t) {
            memcpy(t + lin, src, chunk);
        } else {
            for (Bitu k = 0; k < chunk; k++) mem_writeb_checked((PhysPt)(lin + k), src[k]);
        }
        lin += chunk; src += chunk; n -= chunk;
    }
}

// The back buffer's bitmap record: its rows' linear addresses and its clip rectangle
struct Bitmap {
    PhysPt rec;
    PhysPt row[H];
    int x0, y0, x1, y1;
    bool ok;
};

Bitmap bitmap() {
    Bitmap b = {};
    b.ok = false;
    const Bit16u recOff = rd16l(ds_at(g_b->rec));
    b.rec = ds_at(recOff);
    const Bit16u seg = rd16l(b.rec), rows = rd16l(b.rec + 2);
    b.x0 = (Bit16s)rd16l(b.rec + 4); b.y0 = (Bit16s)rd16l(b.rec + 6);
    b.x1 = (Bit16s)rd16l(b.rec + 8); b.y1 = (Bit16s)rd16l(b.rec + 10);
    if (!seg) return b;
    for (int y = 0; y < H; y++) b.row[y] = ((PhysPt)seg << 4) + rd16l(ds_at((Bit16u)(rows + 2 * y)));
    b.ok = b.x0 >= 0 && b.y0 >= 0 && b.x1 < W && b.y1 < H && b.x0 <= b.x1 && b.y0 <= b.y1;
    return b;
}

PhysPt far_address(Bit32u ptr) { return ((ptr >> 16) << 4) + (Bit16u)ptr; }

void return_far() {
    const PhysPt sp = SegPhys(ss) + reg_sp;
    const Bit16u retIp = mem_readw(sp), retCs = mem_readw(sp + 2);
    reg_sp = (Bit16u)(reg_sp + 4);
    SegSet16(cs, retCs);
    reg_eip = retIp;
}

bool code_here() {
    const PhysPt f = ((PhysPt)(Bit16u)(g_load + g_b->frameSeg) << 4) + g_b->top;
    if (mem_readb(f) != 0x8A || mem_readb(f + 1) != 0x85 || mem_readb(f + 4) != 0x50 || mem_readw(f + 7) != g_b->rec ||
        mem_readb(f + 9) != 0x9A || mem_readw(f + kCleared) != 0x06C7 || mem_readb(f + kSetup) != 0x9A ||
        mem_readb(f + kDrawStart) != 0x9A || mem_readb(f + kDrawn) != 0x9A ||
        mem_readb(f + kCockpit) != 0x9A || mem_readb(f + kCockpit - 1) != 0x59) {
        return false;
    }
    // the turned-and-scaled shape: 55 8B EC 56 57 1E 81 7E 14 (the scale compared with 100h first)
    const PhysPt turn = ((PhysPt)(Bit16u)(g_load + g_b->turnSeg) << 4) + g_b->turnEntry;
    if (mem_readd(turn) != 0x56EC8B55 || mem_readw(turn + 6) != 0x7E81 || mem_readb(turn + 8) != 0x14) return false;
    // the display list's call of a draw: FF 1F (call far [bx])
    const PhysPt list = ((PhysPt)(Bit16u)(g_load + g_b->listSeg) << 4) + g_b->listCall;
    const PhysPt ship = (PhysPt)(Bit16u)(g_load + g_b->shipSeg) << 4;
    if (mem_readd(list) != 0xC4831FFF || mem_readb(list + 4) != 4 ||
        mem_readd(ship + g_b->shipEntry) != 0x83EC8B55 ||
        mem_readd(ship + g_b->shipEntry + 4) != 0x575614EC ||
        mem_readd(ship + g_b->modelDone - 5) != 0xC4831FFF ||
        mem_readb(ship + g_b->modelDone - 1) != 6 ||
        mem_readd(ship + g_b->shipDone) != 0xCBC95E5F) return false;
    g_listCount = mem_readw(f + kCleared + 2);
    return true;
}

// ----- the view, per quarter ---------------------------------------------------------------------------------------

void view_write(PhysPt at, int cx, int cy, Bit32s sx, Bit32s sy) {
    mem_writew(at, (Bit16u)cx);
    mem_writew(at + 2, (Bit16u)cy);
    mem_writed(at + 4, (Bit32u)sx);
    mem_writed(at + 8, (Bit32u)sy);
}

void view_back() {
    if (!g_set) return;
    g_set = false;
    for (int k = 0; k < 12; k++) {
        mem_writeb(g_master + k, g_viewKeep[k]);
        mem_writeb(ds_at(g_b->view) + k, g_viewKeep[k]);
    }
    const Bit16u recOff = rd16l(ds_at(g_b->rec));
    for (int k = 0; k < 8; k++) mem_writeb(ds_at(recOff) + 4 + k, g_clipKeep[k]);
    mem_writed(ds_at(g_b->farClip), g_farKeep);
}

// The quarter's view at the setup call (SI: the view; its centre and scale at +8): false if the quarter is empty
bool view_quarter(int q) {
    g_master = ds_at((Bit16u)(reg_si + 8));
    for (int k = 0; k < 12; k++) g_viewKeep[k] = mem_readb(g_master + k);
    const Bitmap b = bitmap();
    const Bit16u recOff = rd16l(ds_at(g_b->rec));
    for (int k = 0; k < 8; k++) g_clipKeep[k] = mem_readb(ds_at(recOff) + 4 + k);
    g_farKeep = mem_readd(ds_at(g_b->farClip));
    const int cx = (Bit16s)(g_viewKeep[0] | g_viewKeep[1] << 8), cy = (Bit16s)(g_viewKeep[2] | g_viewKeep[3] << 8);
    Bit32s sx, sy;
    memcpy(&sx, g_viewKeep + 4, 4);
    memcpy(&sy, g_viewKeep + 8, 4);
    const int qx = (q & 1) * W, qy = (q >> 1) * H;
    int x0 = 2 * b.x0 - qx, x1 = 2 * b.x1 + 1 - qx, y0 = 2 * b.y0 - qy, y1 = 2 * b.y1 + 1 - qy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W - 1) x1 = W - 1;
    if (y1 > H - 1) y1 = H - 1;
    if (x0 > x1 || y0 > y1) return false;
    g_set = true;
    view_write(g_master, 2 * cx - qx, 2 * cy - qy, 2 * sx, 2 * sy);
    view_write(ds_at(g_b->view), 2 * cx - qx, 2 * cy - qy, 2 * sx, 2 * sy);
    mem_writew(ds_at(recOff) + 4, (Bit16u)x0);
    mem_writew(ds_at(recOff) + 6, (Bit16u)y0);
    mem_writew(ds_at(recOff) + 8, (Bit16u)x1);
    mem_writew(ds_at(recOff) + 10, (Bit16u)y1);
    const Bit64s far = (Bit64s)(Bit32s)g_farKeep * g_farTimes;
    mem_writed(ds_at(g_b->farClip), (Bit32u)(far > 0x3FFFFF ? 0x3FFFFF : far < 1 ? g_farKeep : far));   // (the game shifts it left by 9)
    return true;
}

// ----- the pictures ------------------------------------------------------------------------------------------------

void marker_clear() {
    const Bitmap b = bitmap();
    const int x0 = g_flightHalf < 0 ? 0 : g_flightHalf * (W / 2);
    const int width = g_flightHalf < 0 ? W : W / 2;
    Bit8u line[W];
    memset(line, kMarker, width);
    for (int y = 0; y < H; y++) lin_write(b.row[y] + x0, line, width);
}

// The game's radix sort draws larger unsigned depth keys first. Fine pixels keep
// their primitive's key so native scenery can cover them in the same depth order.
const Bit32u kNoFighter = 0xffffffff;
const Bit8u kTransparent = 0xff;
std::vector<Bit32u> g_fighterDepth(FW * FH), g_fighterKeys;
Bitmap g_scene;
struct Rect {
    int x0, y0, x1, y1;
};
Rect g_fighterRect;
Rect g_nativeRect;
Bit32u g_drawDepth;
bool g_fighterDraw;
enum { kNoLayer = -2, kNativeFighters = -1 };
int g_nativeLayer = kNoLayer;

// (WCARMHIRESTIME: the compositing's own host work a frame: the runs of the buffer read back, the whole picture's among
// them, the pixels read, and the host's time in it; on the page that time is the browser's, beside the emulated CPU's)
int g_timeOn = -1;              // (WCARMHIRESTIME given: read at the first frame)
unsigned g_frameRuns, g_frameFull;
unsigned long g_framePix;
double g_frameMs;
struct CompTimer {
    const bool on = g_timeOn > 0;
    std::chrono::steady_clock::time_point t0 = on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    ~CompTimer() { if (on) g_frameMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
};
void comp_rect(const Rect &r) {
    if (g_timeOn <= 0 || r.x1 < r.x0 || r.y1 < r.y0) return;
    g_frameRuns++;
    g_framePix += (unsigned long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
    if (r.x0 == g_scene.x0 && r.y0 == g_scene.y0 && r.x1 == g_scene.x1 && r.y1 == g_scene.y1) g_frameFull++;
}

void scene_clear() {
    Bit8u line[W];
    memset(line, kTransparent, W);
    for (int y = g_scene.y0; y <= g_scene.y1; y++) {
        lin_write(g_scene.row[y] + g_scene.x0, line, g_scene.x1 - g_scene.x0 + 1);
    }
}

// Model primitives with projected vertex pointers at +0C. Other fighter draw
// methods, including the distant sprites, can use the whole clip rectangle.
Rect primitive_rect(PhysPt obj, PhysPt method) {
    Rect rect = { g_scene.x0, g_scene.y0, g_scene.x1, g_scene.y1 };
    const Bit32u prologue = mem_readd(method);
    const Bit8u stack = mem_readb(method + 5);
    int vertices = 0;
    if (prologue == 0x83EC8B55 && mem_readw(method + 4) == 0x0CEC &&
        mem_readd(method + 6) == 0x66065EC4 && mem_readd(method + 10) == 0x0C478B26) {
        vertices = 3;            // flat triangle
    } else if (prologue == 0x83EC8B55 && mem_readw(method + 6) == 0x5756 &&
               mem_readd(method + 8) == 0x26065EC4 && mem_readd(method + 12) == 0x260C5FC4) {
        if (stack == 0x42 || stack == 0x46) vertices = 3; // shaded or textured triangle
        if (stack == 0x58 || stack == 0x5c) vertices = 4; // shaded or textured quad
    }
    if (!vertices) return rect;
    int x0 = W, x1 = -1, y0 = H, y1 = -1;
    for (int i = 0; i < vertices; i++) {
        const PhysPt point = far_address(mem_readd(obj + 0x0c + 4 * i));
        const int x = (Bit16s)mem_readw(point), y = (Bit16s)mem_readw(point + 2);
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    // Allow for the edge filler rounding the polygon's fixed-point intersections.
    return { std::max(rect.x0, x0 - 2), std::max(rect.y0, y0 - 2),
             std::min(rect.x1, x1 + 2), std::min(rect.y1, y1 + 2) };
}

void fighter_drawn() {
    if (!g_fighterDraw) return;
    CompTimer timer;
    g_fighterDraw = false;
    const Rect &r = g_fighterRect;
    comp_rect(r);
    const int width = r.x1 - r.x0 + 1;
    if (width <= 0) return;
    Bit8u line[W], clear[W];
    memset(clear, kTransparent, width);
    const int base = (g_pass >> 1) * H * FW + (g_pass & 1) * W;
    bool any = false;
    for (int y = r.y0; y <= r.y1; y++) {
        lin_read(g_scene.row[y] + r.x0, line, width);
        const int offset = base + y * FW + r.x0;
        bool rowDrawn = false;
        for (int x = 0; x < width; x++) {
            if (line[x] == kTransparent) continue;
            g_fine[offset + x] = line[x];
            g_fighterDepth[offset + x] = g_drawDepth;
            rowDrawn = true;
        }
        if (rowDrawn) {
            lin_write(g_scene.row[y] + r.x0, clear, width);
            any = true;
        }
    }
    if (any) g_fighterKeys.push_back(g_drawDepth);
}

void expand_native_pixel(int x, int y, Bit8u colour, Bit32u depth) {
    const int i = 2 * (y * FW + x);
    for (int offset : { 0, 1, FW, FW + 1 }) {
        if (g_fighterDepth[i + offset] >= depth) g_fine[i + offset] = colour;
    }
}

void native_layer_drawn() {
    if (g_nativeLayer == kNoLayer) return;
    CompTimer timer;
    comp_rect(g_nativeRect);
    const bool nativeFighters = g_nativeLayer == kNativeFighters;
    const Bit32u depth = nativeFighters || g_nativeLayer == (int)g_fighterKeys.size()
            ? kNoFighter : g_fighterKeys[g_nativeLayer];
    const Rect &r = g_nativeRect;
    const int width = r.x1 - r.x0 + 1;
    if (width <= 0) return;
    Bit8u line[W], clear[W];
    memset(clear, kTransparent, width);
    for (int y = r.y0; y <= r.y1; y++) {
        lin_read(g_scene.row[y] + r.x0, line, width);
        for (int x = 0; x < width; x++) {
            const Bit8u colour = line[x];
            if (colour == kTransparent) continue;
            const int column = r.x0 + x;
            g_own[y * W + column] = colour;
            if (!nativeFighters) expand_native_pixel(column, y, colour, depth);
        }
        lin_write(g_scene.row[y] + r.x0, clear, width);
    }
}

void scene_start() {
    if (g_pass < 4 && g_fighterEntries.empty()) return;
    CompTimer timer;
    g_scene = bitmap();
    std::sort(g_fighterEntries.begin(), g_fighterEntries.end());
    if (g_pass < 4) {
        scene_clear();
        return;
    }
    if (g_fighterKeys.empty()) return;
    std::sort(g_fighterKeys.begin(), g_fighterKeys.end());
    g_fighterKeys.erase(std::unique(g_fighterKeys.begin(), g_fighterKeys.end()), g_fighterKeys.end());
    for (int y = 0; y < H; y++) {
        Bit8u *row = &g_own[y * W];
        lin_read(g_scene.row[y], row, W);
        for (int x = 0; x < W; x++) expand_native_pixel(x, y, row[x], kNoFighter);
    }
    scene_clear();
}

void scene_drawn() {
    if (!g_fighterKeys.empty()) {
        native_layer_drawn();
        return;
    }
    CompTimer timer;
    for (int y = 0; y < H; y++) {
        Bit8u *row = &g_own[y * W];
        lin_read(g_scene.row[y], row, W);
        for (int x = 0; x < W; x++) expand_native_pixel(x, y, row[x], kNoFighter);
    }
}

// After the cockpit: the 640x400 shown, and the game's own buffer as the game made it (its scene under the cockpit)
void compose() {
    const Bitmap b = bitmap();
    const bool keepOtherHalf = g_flightHalf >= 0 && (g_drawnHalves & (1u << (1 - g_flightHalf)));
    Bit8u line[W];
    for (int y = 0; y < H; y++) {
        lin_read(b.row[y], line, W);
        Bit8u *own = &g_low[y * W];
        memcpy(own, &g_own[y * W], W);
        Bit8u *o0 = &g_out[2 * y * FW], *o1 = o0 + FW;
        const Bit8u *f0 = &g_fine[2 * y * FW], *f1 = f0 + FW;
        bool back = false;
        for (int x = 0; x < W; x++) {
            const Bit8u l = line[x];
            const bool active = g_flightHalf < 0 || x / (W / 2) == g_flightHalf;
            if (!active && keepOtherHalf) {
                own[x] = l;
            } else if (active && l == kMarker) {
                o0[2 * x] = f0[2 * x]; o0[2 * x + 1] = f0[2 * x + 1];
                o1[2 * x] = f1[2 * x]; o1[2 * x + 1] = f1[2 * x + 1];
                back = true;            // (own[x] is the game's scene there)
            } else {
                o0[2 * x] = o0[2 * x + 1] = o1[2 * x] = o1[2 * x + 1] = l;
                own[x] = l;
            }
        }
        if (back) lin_write(b.row[y], own, W);
    }
    if (g_flightHalf >= 0) g_drawnHalves |= 1u << g_flightHalf;
    if (g_overAny) {
        int n = 0;
        for (int i = 0; i < FW * FH; i++) if (g_overSet[i]) { g_out[i] = g_over[i]; n++; }
        static int told = 0;
        if (getenv("WCARMHIRESDEBUG") && told++ < 5) wclog(1, "Armada overlay: %d fine pixels", n);
    }
    g_lastCompose = PIC_FullIndex();
    if (getenv("WCARMHIRESCOLOURS") && (g_frames % 50) == 0) {
        // (a test aid: the colours the cockpit's stage drew this frame, and which it never used so far)
        static bool used[256];
        unsigned marker = 0;
        for (int i = 0; i < W * H; i++) {
            if (g_low[i] == kMarker) marker++;
        }
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                // (g_low now holds the fine scene where the marker was: count the cockpit's own pixels only)
                const Bit8u c = g_out[2 * y * FW + 2 * x];
                if (c == g_out[2 * y * FW + 2 * x + 1] && c == g_out[(2 * y + 1) * FW + 2 * x] &&
                    c == g_out[(2 * y + 1) * FW + 2 * x + 1]) used[c] = true;
            }
        }
        std::string unused;
        for (int c = 0; c < 256; c++) {
            if (!used[c]) { char b[8]; snprintf(b, sizeof(b), " %02X", c); unused += b; }
        }
        wclog(1, "Armada colours: never in a 2x2 block so far:%s", unused.c_str());
    }
    if (++g_frames == 1) wclog(1, "Armada: the first frame at 640x400 (far clip %u, x%d for the quarters)", (unsigned)g_farKeep, g_farTimes);
}

int g_starOk = -1;              // -1: not looked at yet
Bit16u g_starTable;             // DS: the colours' table (dwords, the distances' squares, falling)
int g_starMode = -1;            // WCARMHIRESSTARS=0: original colour search, =check: compare each result
unsigned long g_starSearches, g_starChecked, g_starWrong;
int g_starExpect = -1;

int star_code_ok() {
    if (g_starOk >= 0) return g_starOk;
    if (g_starMode < 0) {
        const char *env = getenv("WCARMHIRESSTARS");
        g_starMode = !env || !env[0] ? 1 : env[0] == '0' ? 0 : !strcmp(env, "check") ? 2 : 1;
    }
    if (!g_starMode) return g_starOk = 0;
    // C7 46 F8 00 00 EB 03 FF 46 F8 8B 5E F8 C1 E3 02 66 8B 87 [table] 66 3B 46 EC 7E 05 B8 01 00 EB 02 33 C0 0A C0 75
    // E1 8A 46 F8 04 A2 50 FF 76 FA FF 76 FC FF 36 [rec] 9A
    static const Bit8u kCode[0x37] = {
        0xC7, 0x46, 0xF8, 0x00, 0x00, 0xEB, 0x03, 0xFF, 0x46, 0xF8, 0x8B, 0x5E, 0xF8, 0xC1, 0xE3, 0x02, 0x66, 0x8B, 0x87,
        0x00, 0x00, 0x66, 0x3B, 0x46, 0xEC, 0x7E, 0x05, 0xB8, 0x01, 0x00, 0xEB, 0x02, 0x33, 0xC0, 0x0A, 0xC0, 0x75, 0xE1,
        0x8A, 0x46, 0xF8, 0x04, 0xA2, 0x50, 0xFF, 0x76, 0xFA, 0xFF, 0x76, 0xFC, 0xFF, 0x36, 0x00, 0x00, 0x9A };
    const PhysPt a = ((PhysPt)(Bit16u)(g_load + g_b->starSeg) << 4) + g_b->starSearch;
    bool ok = true;
    for (int i = 0; i < (int)sizeof(kCode); i++) {
        if (i == 0x13 || i == 0x14 || i == 0x34 || i == 0x35) continue;
        if (mem_readb(a + i) != kCode[i]) ok = false;
    }
    if (ok && mem_readw(a + 0x34) != g_b->rec) ok = false;
    g_starTable = mem_readw(a + 0x13);
    g_starOk = ok ? 1 : 0;
    wclog(1, "Armada: the stars %s", ok ? "use the host colour lookup" : "use the game's colour lookup");
    return g_starOk;
}

// At the search (mov word [bp-8], 0): the first entry not greater than the distance's square [bp-14h], its index to
// [bp-8], BX and EAX as the loop leaves them (index*4; the entry's high word, AX 0), and on after the loop
void star_search() {
    if (g_hostOff || star_code_ok() != 1) return;
    const PhysPt dsb = SegPhys(ds), bpb = SegPhys(ss) + reg_bp;
    const Bit32s dist = (Bit32s)mem_readd(bpb - 0x14);
    Bit32u e = 0;
    unsigned i = 0;
    for (;; i++) {
        if (i > 0xFFFF) return;     // (no end: the game's own loop)
        e = mem_readd(dsb + (Bit16u)(((i << 2) & 0xFFFF) + g_starTable));
        if (!((Bit32s)e > dist)) break;
    }
    if (g_starMode == 2) {
        g_starExpect = (int)i;
        return;
    }
    mem_writew(bpb - 8, (Bit16u)i);
    reg_bx = (Bit16u)(i << 2);
    reg_eax = e & 0xFFFF0000;
    reg_eip = (Bit16u)(g_b->starSearch + 0x26);
    g_starSearches++;
}

// (check: after the game's search, its index as ours)
void star_searched() {
    if (g_starExpect < 0) return;
    const Bit16u got = mem_readw(SegPhys(ss) + (Bit16u)(reg_bp - 8));
    g_starChecked++;
    if (got != (Bit16u)g_starExpect && g_starWrong++ < 5) wclog(1, "Armada: a star's colour %u, ours %d", got, g_starExpect);
    g_starExpect = -1;
}

// ----- the texture mapper's span, done here (the same pixels; the host's work instead of the emulated CPU's) --------

// The ships are texture-mapped: each span of a polygon is a loop of a dozen instructions a pixel (seg30DD:138C with a
// shading table, 13B8 without), entered by a jmp word ss:[D] (texJump) and left at texJump+53h, where everything the
// loop leaves in the registers is popped or overwritten (its count on the stack too).  At 640x400 the quarters fill
// four times the pixels, and a ship close by is most of the frame's work: here the loop is done as it does it, a
// pixel at a time (the texel at DS:SI unless FFh, through FS:[texel + R] with the table, to ES:DI; DX += AX and
// CX += BP, their carries choosing SI's step from ss:[T]; the count a word at SS:ESP, decremented to 0 or less), and
// the game goes on after the loop.  A page that is not the host's memory: the game's own loop (the pixels it writes
// are the same, so those already written do not matter).
const Bit8u kTexCode[0x54] = {
    0x36, 0xFF, 0x26, 0x00, 0x00, 0x8A, 0x1C, 0x80, 0xFB, 0xFF, 0x74, 0x0B, 0x36, 0x03, 0x1E, 0x00, 0x00, 0x64, 0x8A,
    0x1F, 0x26, 0x88, 0x1D, 0x47, 0x33, 0xDB, 0x03, 0xD0, 0x13, 0xDB, 0x03, 0xCD, 0x13, 0xDB, 0x03, 0xDB, 0x36, 0x03,
    0xB7, 0x00, 0x00, 0x67, 0xFF, 0x0C, 0x24, 0x7F, 0xD6, 0xEB, 0x22, 0x8A, 0x1C, 0x80, 0xFB, 0xFF, 0x74, 0x03, 0x26,
    0x88, 0x1D, 0x47, 0x33, 0xDB, 0x03, 0xD0, 0x13, 0xDB, 0x03, 0xCD, 0x13, 0xDB, 0x03, 0xDB, 0x36, 0x03, 0xB7, 0x00,
    0x00, 0x67, 0xFF, 0x0C, 0x24, 0x7F, 0xDE, 0x5F };
const int kTexD = 3, kTexR = 0x0F, kTexT1 = 0x27, kTexT2 = 0x4B;     // (the code's words: the dispatch, table, steps)
const int kTexShaded = 5, kTexPlain = 0x31, kTexDone = 0x53;
int g_texOk = -1;               // -1: not looked at yet
Bit16u g_texD, g_texR, g_texT;
int g_texOn = -1;               // WCARMHIRESTEX=0: the game's own loop; =check: the game's, each pixel compared with
                                // ours; =alt: ours every other 2 s, the game's between (test aids)
unsigned long g_texSpans, g_texPixels, g_texFalls, g_texChecked, g_texWrong;
unsigned long g_texFrame;       // this frame's pixels (!armstopnear's)
long g_stopNear = -1;           // !armstopnear=<pixels>: Backspace (the full stop) once a frame's texture pixels pass it
bool g_stopHeld;                // (a test aid: two pilots flying at each other stop close, wherever that is)
std::vector<std::pair<PhysPt, Bit8u> > g_texCheck;      // (check: what the span is to write, and its count's end)
int g_texCheckEnd;
bool g_texChecking;
bool g_polyChecking;            // (WCARMHIRESPOLY=check: the game's routine running, its spans its own)

bool tex_code_here() {
    const PhysPt j = ((PhysPt)(Bit16u)(g_load + g_b->texSeg) << 4) + g_b->texJump;
    for (int i = 0; i < (int)sizeof(kTexCode); i++) {
        if (i == kTexD || i == kTexD + 1 || i == kTexR || i == kTexR + 1 || i == kTexT1 || i == kTexT1 + 1 ||
            i == kTexT2 || i == kTexT2 + 1) continue;
        if (mem_readb(j + i) != kTexCode[i]) return false;
    }
    g_texD = mem_readw(j + kTexD);
    g_texR = mem_readw(j + kTexR);
    g_texT = mem_readw(j + kTexT1);
    return mem_readw(j + kTexT2) == g_texT;
}

// A byte of the game's linear memory through the TLB (false: not the host's memory just now)
inline bool tex_read(PhysPt a, Bit8u &v) {
    const HostPt t = get_tlb_read(a);
    if (t) { v = host_readb(t + a); return true; }
    return !mem_readb_checked(a, &v);
}
inline bool tex_write(PhysPt a, Bit8u v) {
    const HostPt t = get_tlb_write(a);
    if (t) { host_writeb(t + a, v); return true; }
    return !mem_writeb_checked(a, v);
}

void tex_span() {
    if (g_texOn < 0) {
        const char *env = getenv("WCARMHIRESTEX");
        g_texOn = !env || !env[0] ? 1 : env[0] == '0' ? 0 : !strcmp(env, "check") ? 2 : !strcmp(env, "alt") ? 3 : 1;
    }
    if (!g_texOn || g_hostOff || g_polyChecking || (g_texOn == 3 && ((long)(PIC_FullIndex() / 2000) & 1))) return;     // (alt: every other 2 s)
    if (g_texOk < 0) {
        g_texOk = tex_code_here();
        wclog(1, "Armada: the texture mapper's span %s", g_texOk ? "is done here" : "is not as known: the game's own");
    }
    if (!g_texOk) return;
    const PhysPt ssb = SegPhys(ss);
    const Bit16u to = mem_readw(ssb + g_texD);
    const bool shaded = to == (Bit16u)(g_b->texJump + kTexShaded);
    if (!shaded && to != (Bit16u)(g_b->texJump + kTexPlain)) return;
    Bit16u step[4];
    for (int k = 0; k < 4; k++) step[k] = mem_readw(ssb + (Bit16u)(g_texT + 2 * k));
    const Bit16u base = mem_readw(ssb + g_texR);
    const PhysPt dsb = SegPhys(ds), esb = SegPhys(es), fsb = SegPhys(fs), countAt = ssb + reg_esp;
    int n = (Bit16s)mem_readw(countAt);
    g_texCheck.clear();
    Bit16u si = reg_si, di = reg_di, dx = reg_dx, cx = reg_cx;
    const Bit16u ax = reg_ax, bp = reg_bp;
    unsigned px = 0;
    do {
        Bit8u t;
        if (!tex_read(dsb + si, t)) { g_texFalls++; return; }
        if (t != 0xFF) {
            if (shaded && !tex_read(fsb + (Bit16u)(t + base), t)) { g_texFalls++; return; }
            if (g_texOn == 2) {
                g_texCheck.push_back(std::make_pair(esb + di, t));
            } else if (!tex_write(esb + di, t)) {
                g_texFalls++;
                return;
            }
        }
        di++;
        const Bit32u u = (Bit32u)dx + ax, v = (Bit32u)cx + bp;
        dx = (Bit16u)u;
        cx = (Bit16u)v;
        si += step[((u >> 16) << 1) | (v >> 16)];
        n--;
        px++;
    } while (n > 0);
    g_texSpans++;
    g_texPixels += px;
    g_texFrame += px;
    if (g_texOn == 2) {
        g_texCheckEnd = n;
        g_texChecking = true;
        return;
    }
    mem_writew(countAt, (Bit16u)n);
    reg_eip = (Bit16u)(g_b->texJump + kTexDone);
}

// ----- the textured polygon, done here: its edges, its rows' setup and its spans ----------------------------------

// The span's twin left the rest of the routine to the emulated CPU: for each polygon its corners' clip codes and top
// corner, each edge's three slopes (idivs), and for each row its span's ends, clip and step table (two idivs): about
// a ninth of a close-up frame's work.  Here the whole routine (seg30DD:0EA2, PG 0EA8: bitmap record, count, corners far (16h
// bytes each: x, y, .., u at +6, v at +8), texture offset, segment and row length, shading table far or 0) is done as
// the emulated CPU does it, instruction by instruction: the same 32-bit registers, the same flags, every byte it writes
// on its stack (its frame, its pushes) and in ss:[D], [T], [R], in the same order, and every pixel; the game goes on
// at its return.  Its bytes are known by a hash (the four builds: one routine, its words for D, T, R and its loops'
// places apart, those checked against the span's).
//
// Nothing is guessed.  Before anything is written, every page it reads or writes (its stack, ss:[D..R], the record,
// the row table, the corners) is looked up in the page tables as the CPU would at user level (no accessed or dirty bit
// set, no TLB entry made), and if one would fault, if the corners wrap their segment, if there are none, or if the
// stack is not dword-aligned (the routine copies its arguments and calls itself then), the game's own routine does it.
// On the way, at anything the CPU would fault on (an idiv's overflow), a walk round the corners that would never end,
// a span whose pixels would land on what the routine keeps (its stack, ss:[D..R], its code, the page tables), or a
// texel or pixel that is not reachable: the emulated CPU is given the state exactly there (registers, flags, that
// instruction) and goes on from it.  WCARMHIRESPOLY=0: the game's routine (the span still ours); =check: each polygon
// worked out aside, then the game's routine run (interrupts held off meanwhile, so none of their frames land on its
// stack) and the two compared at its retf: registers, flags, every byte of the bitmap's segment, of the stack and of
// ss:[D..R]; =alt: ours every other 2 s (test aids)
const Bit32u kPolyHash = 0x259261B4;    // FNV-1a of its 734h bytes, the words below as 0
const int kPolyLen = 0x734, kPolyJ = 0x4E5, kPolyRet = 0x57F;     // from its entry: the span's jmp, its retf
const int kPolyWord[12] = { 0x39B, 0x3AB, 0x3AE, 0x3B2, 0x475, 0x47C, 0x483, 0x48A, 0x4E8, 0x4F4, 0x50C, 0x530 };
int g_polyOk = -1;
int g_polyOn = -1;              // 0 off, 1 on, 2 check, 3 alt
unsigned long g_polyDone, g_polyGame, g_polyLeft, g_polyChecked, g_polyWrong;
unsigned long g_polyWhy[8], g_polyPixels;     // (why the game's: V86, ESP, SP, aligned, its own places, apart, record, corners)

void tex_known() {
    if (g_texOk >= 0) return;
    g_texOk = tex_code_here();
    wclog(1, "Armada: the texture mapper's span %s", g_texOk ? "is done here" : "is not as known: the game's own");
}

bool poly_code_here() {
    const Bit16u e = g_b->texEntry, J = g_b->texJump;
    if ((Bit16u)(e + kPolyJ) != J || g_texOk != 1) return false;
    const PhysPt c = ((PhysPt)(Bit16u)(g_load + g_b->texSeg) << 4) + e;
    Bit32u h = 0x811C9DC5u;
    for (int i = 0; i < kPolyLen; i++) {
        Bit8u v = mem_readb(c + i);
        for (int k = 0; k < 12; k++) if (i == kPolyWord[k] || i == kPolyWord[k] + 1) v = 0;
        h = (h ^ v) * 0x01000193u;
    }
    if (h != kPolyHash) return false;
    const Bit16u want[12] = { (Bit16u)(J + 0x31), g_texR, (Bit16u)(J + 5), g_texD, g_texT, (Bit16u)(g_texT + 2),
                              (Bit16u)(g_texT + 4), (Bit16u)(g_texT + 6), g_texD, g_texR, g_texT, g_texT };
    for (int k = 0; k < 12; k++) if (mem_readw(c + kPolyWord[k]) != want[k]) return false;
    return true;
}

// (16 and 32-bit two's complement, written out: nothing left to the compiler)
inline int s16(Bit16u v) { return v < 0x8000 ? (int)v : (int)v - 0x10000; }
inline Bit64s s32(Bit32u v) { return v < 0x80000000u ? (Bit64s)v : (Bit64s)v - 0x100000000LL; }
inline Bit16u lo16(Bit32u r) { return (Bit16u)r; }
inline void set16(Bit32u &r, int v) { r = (r & 0xFFFF0000u) | (Bit16u)v; }
inline Bit32u sar16(Bit32u v) { return (v >> 16) | ((v & 0x80000000u) ? 0xFFFF0000u : 0); }

// idiv r/m32 as the core does it (false: its divide error)
bool idiv32(Bit32u &eax, Bit32u &edx, Bit32u by) {
    const Bit64s d = s32(by);
    if (d == 0) return false;
    const Bit64u u = ((Bit64u)edx << 32) | eax;
    const Bit64s num = u < 0x8000000000000000ull ? (Bit64s)u : -(Bit64s)(~u) - 1;
    if (d == -1 && num == -(Bit64s)0x7FFFFFFFFFFFFFFFLL - 1) return false;
    const Bit64s q = num / d, r = num % d;
    if (q < -0x80000000LL || q > 0x7FFFFFFFLL) return false;
    eax = (Bit32u)(Bit64u)q;
    edx = (Bit32u)(Bit64u)r;
    return true;
}

// imul r/m32 (one operand): EDX:EAX
void imul32(Bit32u &eax, Bit32u &edx, Bit32u by) {
    const Bit64u p = (Bit64u)(s32(eax) * s32(by));
    eax = (Bit32u)p;
    edx = (Bit32u)(p >> 32);
}

// A linear address as the emulated CPU reaches it at user level, from the page tables themselves (nothing set in them,
// no TLB entry made): false if the access would fault, or if the TLB holds another page for it.  pt: its page table's
// page (0: paging off)
bool lin_phys(PhysPt lin, bool write, PhysPt &phys, PhysPt &pt) {
    pt = 0;
    const Bit64u mem = (Bit64u)MEM_TotalPages() * 4096;
    if (!paging.enabled) {
        Bitu page = lin >> 12;
        if (page < LINK_START) page = paging.firstmb[page];
        phys = (PhysPt)((page << 12) | (lin & 0xFFF));
    } else {
        const PhysPt dir = (PhysPt)(paging.base.page << 12) + (lin >> 22) * 4;
        if ((Bit64u)dir + 4 > mem) return false;
        const Bit32u pde = phys_readd(dir);
        if ((pde & 5) != 5 || (write && !(pde & 2))) return false;
        pt = pde & 0xFFFFF000u;
        const PhysPt tab = pt + ((lin >> 12) & 0x3FF) * 4;
        if ((Bit64u)tab + 4 > mem) return false;
        const Bit32u pte = phys_readd(tab);
        if ((pte & 5) != 5 || (write && !(pte & 2))) return false;
        phys = (pte & 0xFFFFF000u) | (lin & 0xFFF);
    }
    if (!(get_tlb_readhandler(lin)->flags & PFLAG_INIT) && PAGING_GetPhysicalAddress(lin) != phys) return false;
    return true;
}

struct PhysRange { PhysPt s, e; };

class Poly {
public:
    bool shadow;                // (check: worked out aside, nothing written)
    std::unordered_map<PhysPt, Bit8u> over;     // (check: what it writes)
    Bit32u eax, ebx, ecx, edx, esi, edi, ebp;
    Bit16u sp, sds, ses, sfs;
    int fType;                  // the flags as the last instruction to set them left them (the core's lazy kind)
    Bit32u fV1, fV2, fRes;
    bool fCf;
    Bit16u entry, sp0, bp, lo, J, D, T, R, n;
    PhysPt ssb;
    Bit16u disp, base, step[4];
    Bit8u stk[0x100];           // SS:[sp0-90h, sp0+18h): its frame, pushes and arguments, kept as it writes them
    PhysRange keep[48];         // where its spans must not write (its stack, ss:[D..R], its code, the page tables)
    int nKeep;
    PhysPt pageLin[4];          // destination pages looked up and found clear of keep
    int nPage;
    unsigned pixels, spans;
    Bit16u leftAt;              // (where it left the game the state: an offset from the entry; 0: it did not)

    Bit8u &sb(int off) { return stk[(Bit16u)(off - lo) & 0xFF]; }
    Bit16u sr16(int off) { return (Bit16u)(sb(off) | (sb(off + 1) << 8)); }
    Bit32u sr32(int off) { return sr16(off) | ((Bit32u)sr16(off + 2) << 16); }
    void sw8(int off, Bit8u v) {
        sb(off) = v;
        if (shadow) over[ssb + (Bit16u)off] = v; else mem_writeb(ssb + (Bit16u)off, v);
    }
    void sw16(int off, int v) {
        sb(off) = (Bit8u)v;
        sb(off + 1) = (Bit8u)(v >> 8);
        if (shadow) {
            over[ssb + (Bit16u)off] = (Bit8u)v;
            over[ssb + (Bit16u)(off + 1)] = (Bit8u)(v >> 8);
        } else {
            mem_writew(ssb + (Bit16u)off, (Bit16u)v);
        }
    }
    void sw32(int off, Bit32u v) { sw16(off, (Bit16u)v); sw16(off + 2, (Bit16u)(v >> 16)); }
    void push16(int v) { sp = (Bit16u)(sp - 2); sw16(sp, v); }
    void push32(Bit32u v) { sp = (Bit16u)(sp - 4); sw32(sp, v); }
    Bit16u pop16() { const Bit16u v = sr16(sp); sp = (Bit16u)(sp + 2); return v; }
    Bit32u pop32() { const Bit32u v = sr32(sp); sp = (Bit16u)(sp + 4); return v; }
    void gw16(Bit16u off, Bit16u v) {           // ss:[D], [T], [R]
        if (shadow) {
            over[ssb + off] = (Bit8u)v;
            over[ssb + (Bit16u)(off + 1)] = (Bit8u)(v >> 8);
        } else {
            mem_writew(ssb + off, v);
        }
    }
    Bit8u shadow_read(PhysPt a) {
        const std::unordered_map<PhysPt, Bit8u>::const_iterator it = over.find(a);
        if (it != over.end()) return it->second;
        Bit8u v = 0;
        mem_readb_checked(a, &v);
        return v;
    }
    Bit16u dr16(Bit16u seg, int off) {          // the record, its row table, the corners (their pages looked up)
        const PhysPt a = ((PhysPt)seg << 4) + (Bit16u)off;
        if (!shadow) return mem_readw(a);
        return (Bit16u)(shadow_read(a) | (shadow_read(a + 1) << 8));
    }
    bool px_read(PhysPt a, Bit8u &v) {
        if (shadow) {
            const std::unordered_map<PhysPt, Bit8u>::const_iterator it = over.find(a);
            if (it != over.end()) { v = it->second; return true; }
        }
        return tex_read(a, v);
    }
    bool px_write(PhysPt a, Bit8u v) {
        if (shadow) { over[a] = v; return true; }
        return tex_write(a, v);
    }
    void flags(int type, Bit32u v1, Bit32u v2, Bit32u res, bool cf = false) {
        fType = type; fV1 = v1; fV2 = v2; fRes = res; fCf = cf;
    }

    // The lazy flags as the core would leave them after that instruction
    void lazy() const {
        switch (fType) {
        case t_ORb: lf_var1b = (Bit8u)fV1; lf_var2b = (Bit8u)fV2; lf_resb = (Bit8u)fRes; break;
        case t_XORw: case t_CMPw: case t_SUBw: lf_var1w = (Bit16u)fV1; lf_var2w = (Bit16u)fV2; lf_resw = (Bit16u)fRes; break;
        case t_DECw: SETFLAGBIT(CF, fCf); lf_var1w = (Bit16u)fV1; lf_resw = (Bit16u)fRes; break;
        case t_SARd: lf_var2b = (Bit8u)fV2; lf_var1d = fV1; lf_resd = fRes; break;
        }
        lflags.type = fType;
    }

    // The emulated CPU given the state: at an instruction of the routine (at: from its entry), or at its retf's return
    void put_state() const {
        reg_eax = eax; reg_ebx = ebx; reg_ecx = ecx; reg_edx = edx;
        reg_esi = esi; reg_edi = edi; reg_ebp = ebp;
        reg_esp = sp;
        SegSet16(ds, sds); SegSet16(es, ses); SegSet16(fs, sfs);
        SETFLAGBIT(DF, false);  // (its cld)
        cpu.direction = 1;
        lazy();
    }
    void leave_at(int at) {
        leftAt = (Bit16u)at;
        if (shadow) return;
        put_state();
        reg_eip = (Bit16u)(entry + at);
    }

    // sar edx, 10h; idiv by (at: the idiv's place)
    bool divide(Bit32u by, int at) {
        const Bit32u pre = edx;
        edx = sar16(edx);
        flags(t_SARd, pre, 16, edx);
        if (idiv32(eax, edx, by)) return true;
        leave_at(at);
        return false;
    }

    // An edge's slopes, from its corner (BX) to the next (SI): x, then u and v, into [bp-x], [bp-u], [bp-v]
    // (ECX its height << 16; at: the first idiv's place, the others 22h and 44h on)
    bool edge(int at, int x, int u, int v) {
        const Bit16u from = lo16(ebx), to = lo16(esi);
        set16(edx, dr16(sds, to) - dr16(sds, from));
        edx <<= 16;
        set16(eax, lo16(edx));
        eax <<= 16;
        if (!divide(ecx, at)) return false;
        sw32(bp - x, eax);
        for (int k = 1; k <= 2; k++) {
            edx = dr16(sds, to + 4 + 2 * k);
            eax = dr16(sds, from + 4 + 2 * k);
            edx -= eax;
            edx <<= 8;
            set16(eax, lo16(edx));
            eax <<= 16;
            if (!divide(ecx, at + 0x22 * k)) return false;
            sw32(bp - (k == 1 ? u : v), eax);
        }
        return true;
    }

    // (clip at the top: [bp-dst] += [bp-src] * CX, ECX = CX << 16: imul ecx; shrd eax, edx, 10h)
    void clip_add(int src, int dst) {
        eax = sr32(bp - src);
        imul32(eax, edx, ecx);
        eax = (eax >> 16) | (edx << 16);
        sw32(bp - dst, sr32(bp - dst) + eax);
    }

    bool keep_add(PhysPt s, PhysPt e, bool table = false) {
        if (table) for (int i = 0; i < nKeep; i++) if (keep[i].s == s && keep[i].e == e) return true;
        if (nKeep >= (int)(sizeof(keep) / sizeof(keep[0]))) return false;
        keep[nKeep].s = s;
        keep[nKeep].e = e;
        nKeep++;
        nPage = 0;              // (the pages found clear: looked at again)
        return true;
    }
    bool kept(PhysPt s, PhysPt e) const {
        for (int i = 0; i < nKeep; i++) if (s < keep[i].e && keep[i].s < e) return true;
        return false;
    }
    bool pt_keep(PhysPt pt) { return !pt || keep_add(pt, pt + 4096, true); }
    bool kept_apart() const {   // (no two of its own places on one byte: a page mapped twice, a stack in a page table)
        for (int i = 0; i < nKeep; i++) {
            for (int j = i + 1; j < nKeep; j++) if (keep[i].s < keep[j].e && keep[j].s < keep[i].e) return false;
        }
        return true;
    }

    // A linear range's pages looked up (write: as written); keep: its bytes added to what the spans must not write
    bool range_ok(PhysPt lin, unsigned len, bool write, bool keepIt) {
        while (len) {
            const unsigned part = std::min(len, 4096u - (lin & 0xFFF));
            PhysPt phys, pt;
            if (!lin_phys(lin, write, phys, pt) || !pt_keep(pt)) return false;
            if (keepIt && !keep_add(phys, phys + part)) return false;
            lin += part;
            len -= part;
        }
        return true;
    }

    // A span's pixels (ES:DI on, len of them, DI wrapping in its segment) clear of what the routine keeps (looked at
    // again whenever a page table met on the way is added to it)
    bool dest_ok(PhysPt esb, Bit16u di, unsigned len) {
        for (;;) {
            const int had = nKeep;
            if (!dest_scan(esb, di, len)) return false;
            if (nKeep == had) return true;
        }
    }
    bool dest_scan(PhysPt esb, Bit16u di, unsigned len) {
        while (len) {
            const unsigned part = std::min(len, 0x10000u - di);
            PhysPt lin = esb + di;
            unsigned left = part;
            while (left) {
                const unsigned piece = std::min(left, 4096u - (lin & 0xFFF));
                const PhysPt page = lin & ~0xFFFu;
                int i = 0;
                while (i < nPage && pageLin[i] != page) i++;
                if (i == nPage) {
                    PhysPt phys, pt;
                    if (!lin_phys(page, true, phys, pt) || !pt_keep(pt)) return false;
                    if (kept(phys, phys + 4096)) {
                        if (kept(phys + (lin & 0xFFF), phys + (lin & 0xFFF) + piece)) return false;
                    } else if (nPage < 4) {
                        pageLin[nPage++] = page;
                    }
                }
                lin += piece;
                left -= piece;
            }
            di = (Bit16u)(di + part);
            len -= part;
        }
        return true;
    }

    static bool why(int k) { g_polyWhy[k]++; return false; }
    bool prepare();
    int run();
    bool span();
};

// The call's places looked up before anything is done (false: the game's own routine, nothing changed)
bool Poly::prepare() {
    eax = reg_eax; ebx = reg_ebx; ecx = reg_ecx; edx = reg_edx; esi = reg_esi; edi = reg_edi; ebp = reg_ebp;
    sds = SegValue(ds); ses = SegValue(es); sfs = SegValue(fs);
    entry = reg_ip;
    J = (Bit16u)(entry + kPolyJ);
    D = g_texD; T = g_texT; R = g_texR;
    disp = 0; base = 0;
    for (int k = 0; k < 4; k++) step[k] = 0;
    nKeep = nPage = 0;
    pixels = spans = 0;
    leftAt = 0;
    fType = t_UNKNOWN; fV1 = fV2 = fRes = 0; fCf = false;
    if (cpu.pmode && !GETFLAG(VM)) return why(0);       // (real or V86 mode: a segment is its paragraph)
    if (reg_esp > 0xFFFF) return why(1);
    sp0 = reg_sp;
    if (sp0 < 0x100 || sp0 > 0x10000 - 0x18) return why(2);
    if ((sp0 - 0x70) & 3) return why(3);
    lo = (Bit16u)(sp0 - 0x90);
    ssb = SegPhys(ss);
    // its stack (frame, pushes, arguments, its return), ss:[D..R], its code: read or written, and kept from the spans
    if (!range_ok(ssb + lo, 0x90, true, true) || !range_ok(ssb + sp0, 0x18, false, true)) return why(4);
    if (!range_ok(ssb + D, 2, true, true) || !range_ok(ssb + T, 8, true, true) || !range_ok(ssb + R, 2, true, true)) return why(4);
    if (!range_ok(SegPhys(cs) + entry, kPolyLen, false, true)) return why(4);
    if (paging.enabled && !pt_keep((PhysPt)(paging.base.page << 12))) return why(4);
    if (!kept_apart()) return why(5);
    for (int i = 0; i < 0xA8; i++) stk[i] = mem_readb(ssb + (Bit16u)(lo + i));
    // the record and its row table (DS), the corners
    const PhysPt dsb = SegPhys(ds);
    const Bit16u rec = sr16(sp0 + 4);
    if (rec > 0x10000 - 12 || !range_ok(dsb + rec, 12, false, false)) return why(6);
    const Bit16u rows = mem_readw(dsb + rec + 2);
    if (rows > 0x10000 - 4 || !range_ok(dsb + rows, 4, false, false)) return why(6);
    n = sr16(sp0 + 6);
    const Bit16u vofs = sr16(sp0 + 8), vseg = sr16(sp0 + 10);
    if (n == 0 || n > 0x100 || (unsigned)vofs + n * 0x16u > 0x10000) return why(7);
    return range_ok(((PhysPt)vseg << 4) + vofs, n * 0x16u, false, false) || why(7);
}

// The routine from its entry (the places in comments: ARMADA.EXE's): 1 done (the state before its retf), 0 the state
// left to the game on the way
int Poly::run() {
    int guard;
    Bit16u a;
    bool cf;
    sp = sp0;
    push16(lo16(ebp));                          // 0EA2 enter 68h, 0
    bp = sp;
    set16(ebp, bp);
    sp = (Bit16u)(sp - 0x68);
    push16(sds); push16(lo16(esi)); push16(lo16(edi));      // push ds, si, di; cld (test sp, 3: taken care of)
    set16(esi, sr16(bp + 6));                   // 0EDE: the record
    {
        const Bit16u rec = lo16(esi);
        for (int k = 0; k < 4; k++) {           // the clip: left, top, right, bottom
            set16(eax, dr16(sds, rec + 4 + 2 * k));
            sw16(bp - 2 - 2 * k, lo16(eax));
        }
        set16(ebx, dr16(sds, rec + 2));
        set16(eax, dr16(sds, lo16(ebx) + 2) - dr16(sds, lo16(ebx)));
        sw16(bp - 0xA, lo16(eax));
        ses = dr16(sds, rec);
        set16(eax, dr16(sds, lo16(ebx)));
        sw16(bp - 0xC, lo16(eax));
    }
    set16(ebx, sr16(bp + 0xA));                 // lds bx, [bp+0Ah]
    sds = sr16(bp + 0xC);
    set16(eax, sr16(bp + 8));                   // mov ax, [bp+8]; mov dx, 16h; mul dx; add ax, bx
    {
        const Bit32u m = (Bit32u)lo16(eax) * 0x16u;
        set16(eax, (Bit16u)m);
        set16(edx, (Bit16u)(m >> 16));
    }
    set16(eax, lo16(eax) + lo16(ebx));
    sw16(bp - 0x10, lo16(ebx));
    sw16(bp - 0x12, lo16(eax));
    sw16(bp - 0x2E, 0);
    set16(esi, 0x7FFF);
    set16(edi, 0x8000);
    ecx = (ecx & 0xFFFF00FFu) | 0x0F00;         // mov ch, 0Fh
    do {                                        // 0F2B: each corner's clip code; the top and bottom
        const Bit16u bx = lo16(ebx), x = dr16(sds, bx), y = dr16(sds, bx + 2);
        Bit8u cl = 0;
        a = (Bit16u)(x - sr16(bp - 2)); cl = (Bit8u)((cl << 1) | (a >> 15));
        a = (Bit16u)(sr16(bp - 6) - x); cl = (Bit8u)((cl << 1) | (a >> 15));
        sw8(bp - 0x2E, (Bit8u)(sb(bp - 0x2E) | cl));
        a = (Bit16u)(y - sr16(bp - 4)); cl = (Bit8u)((cl << 1) | (a >> 15));
        a = (Bit16u)(sr16(bp - 8) - y); cl = (Bit8u)((cl << 1) | (a >> 15));
        ecx = (ecx & 0xFFFFFF00u) | cl;
        set16(eax, y);
        if (!(s16(y) > s16(lo16(esi)))) { set16(esi, y); set16(edx, bx); }
        if (!(s16(y) < s16(lo16(edi)))) set16(edi, y);
        ecx = (ecx & 0xFFFF00FFu) | (ecx & ((Bit32u)cl << 8));      // and ch, cl
        set16(ebx, bx + 0x16);
    } while (lo16(ebx) != sr16(bp - 0x12));
    {
        const Bit8u ch = (Bit8u)(ecx >> 8);     // or ch, ch: all off one side
        if (ch) { flags(t_ORb, ch, ch, ch); goto L141D; }
    }
    sw16(bp - 0x1A, lo16(edx));                 // 0F77
    sw16(bp - 0x1C, lo16(edx));
    sw16(bp - 0x68, sds);
    sw16(bp - 0x24, lo16(esi));
    if (lo16(edi) != lo16(esi)) goto L102C;
    set16(ebx, sr16(bp - 0x1A));                // 0F89: one row; its least x back from the top corner
L0F8C:
    set16(esi, lo16(ebx));
    set16(eax, dr16(sds, lo16(esi)));
L0F90:
    if (!(lo16(ebx) > sr16(bp - 0x10))) set16(ebx, sr16(bp - 0x12));
    set16(ebx, lo16(ebx) - 0x16);
    if (lo16(ebx) == sr16(bp - 0x1A)) goto L0FA6;
    if (s16(lo16(eax)) <= s16(dr16(sds, lo16(ebx)))) goto L0F90;
    goto L0F8C;
L0FA6:
    set16(ebx, sr16(bp - 0x1C));                // its greatest, on from it
L0FA9:
    set16(edi, lo16(ebx));
    set16(eax, dr16(sds, lo16(edi)));
L0FAD:
    set16(ebx, lo16(ebx) + 0x16);
    if (!(lo16(ebx) < sr16(bp - 0x12))) set16(ebx, sr16(bp - 0x10));
    if (lo16(ebx) == sr16(bp - 0x1C)) goto L0FC3;
    if (s16(lo16(eax)) >= s16(dr16(sds, lo16(ebx)))) goto L0FAD;
    goto L0FA9;
L0FC3:
    edx = (Bit32u)dr16(sds, lo16(esi)) << 16; sw32(bp - 0x2E, edx);
    edx = (Bit32u)dr16(sds, lo16(esi) + 6) << 8; sw32(bp - 0x36, edx);
    edx = (Bit32u)dr16(sds, lo16(esi) + 8) << 8; sw32(bp - 0x3E, edx);
    edx = (Bit32u)dr16(sds, lo16(edi)) << 16; sw32(bp - 0x32, edx);
    edx = (Bit32u)dr16(sds, lo16(edi) + 6) << 8; sw32(bp - 0x3A, edx);
    edx = (Bit32u)dr16(sds, lo16(edi) + 8) << 8; sw32(bp - 0x42, edx);
    eax = 0;
    sw32(bp - 0x46, 0); sw32(bp - 0x4E, 0); sw32(bp - 0x56, 0);
    sw32(bp - 0x4A, 0); sw32(bp - 0x52, 0); sw32(bp - 0x5A, 0);
    sw16(bp - 0x22, 0);
    goto L1230;
L102C:
    guard = 0;
L102C_again:                                    // the left edge: back from the top corner
    if (++guard > n + 1) { leave_at(0x102C - 0x0EA2); return 0; }     // (round and round: the game's, as it would)
    set16(ebx, sr16(bp - 0x1A));
    sw16(bp - 0x16, lo16(ebx));
    set16(esi, lo16(ebx));
    if (!(lo16(esi) > sr16(bp - 0x10))) set16(esi, sr16(bp - 0x12));
    set16(esi, lo16(esi) - 0x16);
    sw16(bp - 0x1A, lo16(esi));
    set16(ecx, dr16(sds, lo16(esi) + 2));
    set16(edx, dr16(sds, lo16(ebx) + 2));
    if (s16(lo16(edx)) < s16(sr16(bp - 4)) && s16(lo16(ecx)) <= s16(sr16(bp - 4))) {
        flags(t_CMPw, lo16(ecx), sr16(bp - 4), (Bit16u)(lo16(ecx) - sr16(bp - 4)));
        goto L102C_again;
    }
    a = lo16(ecx);
    set16(ecx, a - lo16(edx));
    if (!lo16(ecx)) { flags(t_SUBw, a, lo16(edx), 0); goto L102C_again; }
    sw16(bp - 0x1E, lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    if (!edge(0x106F - 0x0EA2, 0x46, 0x4E, 0x56)) return 0;
    set16(edx, dr16(sds, lo16(ebx)));           // 10BA
    sw16(bp - 0x2E, 0x8000);
    sw16(bp - 0x2C, lo16(edx));
    edx = (Bit32u)dr16(sds, lo16(ebx) + 6) << 8; sw32(bp - 0x36, edx);
    edx = (Bit32u)dr16(sds, lo16(ebx) + 8) << 8; sw32(bp - 0x3E, edx);
    guard = 0;
L10DE:                                          // the right edge: on from the top corner
    if (++guard > n + 1) { leave_at(0x10DE - 0x0EA2); return 0; }
    set16(ebx, sr16(bp - 0x1C));
    sw16(bp - 0x18, lo16(ebx));
    set16(esi, lo16(ebx) + 0x16);
    if (!(lo16(esi) < sr16(bp - 0x12))) set16(esi, sr16(bp - 0x10));
    sw16(bp - 0x1C, lo16(esi));
    set16(ecx, dr16(sds, lo16(esi) + 2));
    set16(edx, dr16(sds, lo16(ebx) + 2));
    if (s16(lo16(edx)) < s16(sr16(bp - 4)) && s16(lo16(ecx)) <= s16(sr16(bp - 4))) {
        flags(t_CMPw, lo16(ecx), sr16(bp - 4), (Bit16u)(lo16(ecx) - sr16(bp - 4)));
        goto L10DE;
    }
    a = lo16(ecx);
    set16(ecx, a - lo16(edx));
    if (!lo16(ecx)) { flags(t_SUBw, a, lo16(edx), 0); goto L10DE; }
    sw16(bp - 0x20, lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    if (!edge(0x1121 - 0x0EA2, 0x4A, 0x52, 0x5A)) return 0;
    set16(edx, dr16(sds, lo16(ebx)));           // 116C
    sw16(bp - 0x32, 0x8000);
    sw16(bp - 0x30, lo16(edx));
    edx = (Bit32u)dr16(sds, lo16(ebx) + 6) << 8; sw32(bp - 0x3A, edx);
    edx = (Bit32u)dr16(sds, lo16(ebx) + 8) << 8; sw32(bp - 0x42, edx);
    set16(eax, sr16(bp - 8) - sr16(bp - 0x24)); // 1190: the rows, to the clip's bottom
    a = lo16(edi);
    set16(edi, a - sr16(bp - 8));
    if (!(s16(a) > s16(sr16(bp - 8)))) set16(eax, lo16(eax) + lo16(edi));
    sw16(bp - 0x22, lo16(eax));
    a = sr16(bp - 4);                           // the clip's top
    set16(eax, a - sr16(bp - 0x24));
    if (s16(a) <= s16(sr16(bp - 0x24))) goto L1230;
    sw16(bp - 0x22, sr16(bp - 0x22) - lo16(eax));
    set16(ecx, sr16(bp - 4));
    sw16(bp - 0x24, lo16(ecx));
    set16(ebx, sr16(bp - 0x16));
    set16(ecx, lo16(ecx) - dr16(sds, lo16(ebx) + 2));
    sw16(bp - 0x1E, sr16(bp - 0x1E) - lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    clip_add(0x46, 0x2E); clip_add(0x4E, 0x36); clip_add(0x56, 0x3E);
    set16(ecx, sr16(bp - 4));
    set16(ebx, sr16(bp - 0x18));
    set16(ecx, lo16(ecx) - dr16(sds, lo16(ebx) + 2));
    sw16(bp - 0x20, sr16(bp - 0x20) - lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    clip_add(0x4A, 0x32); clip_add(0x52, 0x3A); clip_add(0x5A, 0x42);
L1230:
    {
        const Bit32u m = (Bit32u)sr16(bp - 0x24) * sr16(bp - 0xA);
        set16(eax, (Bit16u)m);
        set16(edx, (Bit16u)(m >> 16));
    }
    set16(eax, lo16(eax) + sr16(bp - 0xC));
    sw16(bp - 0x2A, lo16(eax));
    set16(eax, J + 0x31);
    if (sr32(bp + 0x14)) {                      // lfs bx, [bp+14h]: the shading table
        set16(ebx, sr16(bp + 0x14));
        sfs = sr16(bp + 0x16);
        gw16(R, lo16(ebx));
        base = lo16(ebx);
        set16(eax, J + 5);
    }
    gw16(D, lo16(eax));
    disp = lo16(eax);
    eax = sr32(bp - 0x2E); ebx = sr32(bp - 0x32); ecx = sr32(bp - 0x36);
    edx = sr32(bp - 0x3A); esi = sr32(bp - 0x3E); edi = sr32(bp - 0x42);
    sds = sr16(bp + 0x10);
L1271:                                          // a row
    push32(eax); push32(ebx); push32(ecx); push32(edx); push32(esi); push32(edi);
    if (!(s32(ebx) > s32(eax))) {
        std::swap(ebx, eax);
        std::swap(edx, ecx);
        std::swap(edi, esi);
    }
    eax >>= 16;
    if (s16(lo16(eax)) > s16(sr16(bp - 6))) goto L13DD;
    ebx >>= 16;
    if (s16(lo16(ebx)) < s16(sr16(bp - 2))) goto L13DD;
    sw16(bp - 0x26, lo16(eax));
    sw16(bp - 0x28, lo16(ebx));
    sw32(bp - 0x66, ecx);
    set16(ebx, lo16(ebx) - lo16(eax));
    if (!lo16(ebx)) goto L1342;
    ebx <<= 16;
    edx -= ecx;                                 // u across the span
    set16(eax, lo16(edx));
    eax <<= 16;
    if (!divide(ebx, 0x12C1 - 0x0EA2)) return 0;
    sw32(bp - 0x5E, eax);
    edx = (edx << 16) | (eax >> 16);
    set16(ecx, 1);
    if (lo16(edx) & 0x8000) {
        set16(ecx, 0 - lo16(ecx));
        set16(edx, lo16(edx) + 1 - (lo16(eax) < 1 ? 1 : 0));
    }
    set16(ecx, lo16(ecx) + lo16(edx));
    push16(lo16(ecx));
    push16(lo16(edx));
    edi -= esi;                                 // v across it
    edx = edi;
    set16(eax, lo16(edx));
    eax <<= 16;
    if (!divide(ebx, 0x12F0 - 0x0EA2)) return 0;
    sw32(bp - 0x62, eax);
    edx = (edx << 16) | (eax >> 16);
    set16(ecx, sr16(bp + 0x12));
    if (lo16(edx) & 0x8000) {
        set16(ecx, 0 - lo16(ecx));
        set16(edx, lo16(edx) + 1 - (lo16(eax) < 1 ? 1 : 0));
    }
    set16(eax, sr16(bp + 0x12));                // imul dx
    {
        const int m = s16(lo16(eax)) * s16(lo16(edx));
        set16(eax, (Bit16u)m);
        set16(edx, (Bit16u)((Bit32u)m >> 16));
    }
    set16(edx, pop16());
    set16(ebx, pop16());
    set16(edx, lo16(edx) + lo16(eax)); gw16(T, lo16(edx)); step[0] = lo16(edx);     // the step table
    set16(edx, lo16(edx) + lo16(ecx)); gw16((Bit16u)(T + 2), lo16(edx)); step[1] = lo16(edx);
    set16(ebx, lo16(ebx) + lo16(eax)); gw16((Bit16u)(T + 4), lo16(ebx)); step[2] = lo16(ebx);
    set16(ebx, lo16(ebx) + lo16(ecx)); gw16((Bit16u)(T + 6), lo16(ebx)); step[3] = lo16(ebx);
    a = sr16(bp - 2);
    set16(ecx, a - sr16(bp - 0x26));
    if (s16(a) > s16(sr16(bp - 0x26))) goto L143D;
L1338:
    a = sr16(bp - 0x28);
    set16(eax, a - sr16(bp - 6));
    if (s16(a) > s16(sr16(bp - 6))) goto L1466;
L1342:
    ecx = esi;
    esi >>= 16;
    {
        const Bit32u m = (Bit32u)lo16(esi) * sr16(bp + 0x12);
        set16(eax, (Bit16u)m);
        set16(edx, (Bit16u)(m >> 16));
    }
    set16(eax, lo16(eax) + sr16(bp + 0xE));
    set16(eax, lo16(eax) + sr16(bp - 0x64));
    set16(esi, lo16(eax));
    set16(eax, sr16(bp - 0x26));
    set16(edi, sr16(bp - 0x2A) + lo16(eax));
    set16(ebx, sr16(bp - 0x28) - lo16(eax));
    push32(ebp);
    edx = sr32(bp - 0x66);
    eax = sr32(bp - 0x5E);
    if (eax & 0x80000000u) { set16(eax, 0 - lo16(eax)); set16(edx, ~lo16(edx)); }
    ebp = sr32(bp - 0x62);
    if (ebp & 0x80000000u) { set16(ebp, 0 - lo16(ebp)); set16(ecx, ~lo16(ecx)); }
    set16(ebx, lo16(ebx) + 1);
    push16(lo16(ebx));
    a = lo16(ebx);
    set16(ebx, 0);
    flags(t_XORw, a, a, 0);
    if (!span()) return 0;                      // J
    set16(edi, pop16());                        // J+53h: pop di; pop ebp
    ebp = pop32();
L13DD:
    set16(edi, sr16(bp - 0xA));
    a = sr16(bp - 0x2A);
    cf = a + lo16(edi) > 0xFFFF;
    sw16(bp - 0x2A, a + lo16(edi));
    edi = pop32(); esi = pop32(); edx = pop32(); ecx = pop32(); ebx = pop32(); eax = pop32();
    a = sr16(bp - 0x22);
    sw16(bp - 0x22, a - 1);
    flags(t_DECw, a, 0, (Bit16u)(a - 1), cf);
    if ((Bit16u)(a - 1) & 0x8000) goto L141D;
    if (a == 1) goto L1422;
    a = (Bit16u)(sr16(bp - 0x1E) - 1);
    sw16(bp - 0x1E, a);
    if (!a) goto L146C;
    eax += sr32(bp - 0x46); ecx += sr32(bp - 0x4E); esi += sr32(bp - 0x56);
L1407:
    a = (Bit16u)(sr16(bp - 0x20) - 1);
    sw16(bp - 0x20, a);
    if (!a) goto L151F;
    ebx += sr32(bp - 0x4A); edx += sr32(bp - 0x52); edi += sr32(bp - 0x5A);
    goto L1271;
L1422:
    eax += sr32(bp - 0x46); ecx += sr32(bp - 0x4E); esi += sr32(bp - 0x56);
    ebx += sr32(bp - 0x4A); edx += sr32(bp - 0x52); edi += sr32(bp - 0x5A);
    goto L1271;
L143D:                                          // clipped on the left
    sw16(bp - 0x26, sr16(bp - 0x26) + lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    eax = sr32(bp - 0x5E);
    imul32(eax, edx, ecx);
    eax = (eax >> 16) | (edx << 16);
    sw32(bp - 0x66, sr32(bp - 0x66) + eax);
    eax = sr32(bp - 0x62);
    imul32(eax, edx, ecx);
    eax = (eax >> 16) | (edx << 16);
    esi += eax;
    goto L1338;
L1466:                                          // on the right
    sw16(bp - 0x28, sr16(bp - 0x28) - lo16(eax));
    goto L1342;
L146C:                                          // the left edge's next corner
    push32(ebx); push32(edx);
    sds = sr16(bp - 0x68);
    set16(ebx, sr16(bp - 0x1A));
    sw16(bp - 0x16, lo16(ebx));
    set16(esi, lo16(ebx));
    if (!(lo16(esi) > sr16(bp - 0x10))) set16(esi, sr16(bp - 0x12));
    set16(esi, lo16(esi) - 0x16);
    sw16(bp - 0x1A, lo16(esi));
    set16(ecx, dr16(sds, lo16(esi) + 2));
    set16(edx, dr16(sds, lo16(ebx) + 2));
    set16(ecx, lo16(ecx) - lo16(edx));
    if (!lo16(ecx)) set16(ecx, 1);              // cmp cx, 1; adc cx, 0
    sw16(bp - 0x1E, lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    if (!edge(0x14B0 - 0x0EA2, 0x46, 0x4E, 0x56)) return 0;
    set16(eax, dr16(sds, lo16(ebx)));
    eax = (eax << 16) | 0x8000;
    ecx = (Bit32u)dr16(sds, lo16(ebx) + 6) << 8;
    esi = (Bit32u)dr16(sds, lo16(ebx) + 8) << 8;
    sds = sr16(bp + 0x10);
    edx = pop32(); ebx = pop32();
    goto L1407;
L151F:                                          // the right edge's
    push32(eax); push32(ecx); push32(esi);
    sds = sr16(bp - 0x68);
    set16(ebx, sr16(bp - 0x1C));
    sw16(bp - 0x18, lo16(ebx));
    set16(esi, lo16(ebx) + 0x16);
    if (!(lo16(esi) < sr16(bp - 0x12))) set16(esi, sr16(bp - 0x10));
    sw16(bp - 0x1C, lo16(esi));
    set16(ecx, dr16(sds, lo16(esi) + 2));
    set16(edx, dr16(sds, lo16(ebx) + 2));
    set16(ecx, lo16(ecx) - lo16(edx));
    if (!lo16(ecx)) set16(ecx, 1);
    sw16(bp - 0x20, lo16(ecx));
    ecx = (Bit32u)lo16(ecx) << 16;
    if (!edge(0x1565 - 0x0EA2, 0x4A, 0x52, 0x5A)) return 0;
    edx = (Bit32u)dr16(sds, lo16(ebx) + 6) << 8;
    edi = (Bit32u)dr16(sds, lo16(ebx) + 8) << 8;
    set16(ebx, dr16(sds, lo16(ebx)));
    ebx = (ebx << 16) | 0x8000;
    sds = sr16(bp + 0x10);
    esi = pop32(); ecx = pop32(); eax = pop32();
    goto L1271;
L141D:                                          // pop di, si, ds; leave (its retf: the caller's)
    set16(edi, pop16());
    set16(esi, pop16());
    sds = pop16();
    sp = bp;
    set16(ebp, pop16());
    return 1;
}

// J: the span, its count pushed and BX 0 (false: left to the game, at J or at its loop's top for the pixel it could
// not reach)
bool Poly::span() {
    const bool shaded = disp == (Bit16u)(J + 5);
    const PhysPt dsb = (PhysPt)sds << 4, esb = (PhysPt)ses << 4, fsb = (PhysPt)sfs << 4;
    const int n0 = s16(sr16(sp));
    if (!shadow && !dest_ok(esb, lo16(edi), n0 > 0 ? (unsigned)n0 : 1u)) { leave_at(kPolyJ); return false; }
    Bit16u si = lo16(esi), di = lo16(edi), dx = lo16(edx), cx = lo16(ecx), bx = 0;
    const Bit16u ax = lo16(eax), bpv = lo16(ebp);
    int n = n0;
    bool cf = false;
    do {
        Bit8u t;
        bool ok = px_read(dsb + si, t);
        if (ok && t != 0xFF) {
            if (shaded) ok = px_read(fsb + (Bit16u)(t + base), t);
            if (ok) ok = px_write(esb + di, t);
        }
        if (!ok) {
            if (n == n0) { leave_at(kPolyJ); return false; }
            set16(esi, si); set16(edi, di); set16(edx, dx); set16(ecx, cx); set16(ebx, bx);
            sw16(sp, n);
            flags(t_DECw, (Bit16u)(n + 1), 0, (Bit16u)n, cf);
            leave_at(kPolyJ + (shaded ? 5 : 0x31));
            return false;
        }
        di++;
        const Bit32u u = (Bit32u)dx + ax, v = (Bit32u)cx + bpv;
        dx = (Bit16u)u;
        cx = (Bit16u)v;
        bx = (Bit16u)((((u >> 16) << 1) | (v >> 16)) << 1);
        const Bit32u s = (Bit32u)si + step[bx >> 1];
        si = (Bit16u)s;
        cf = s > 0xFFFF;
        n--;
    } while (n > 0);
    set16(esi, si); set16(edi, di); set16(edx, dx); set16(ecx, cx); set16(ebx, bx);
    sw16(sp, n);
    flags(t_DECw, (Bit16u)(n + 1), 0, (Bit16u)n, cf);
    pixels += n0 > 0 ? (unsigned)n0 : 1u;
    spans++;
    return true;
}

// (check: a 64K segment's bytes, a page at a time where the TLB has it)
void seg_read(PhysPt base, std::vector<Bit8u> &v) {
    v.resize(0x10000);
    for (unsigned i = 0; i < 0x10000;) {
        const PhysPt a = base + i;
        const unsigned part = std::min(0x10000u - i, 4096u - (a & 0xFFF));
        const HostPt t = get_tlb_read(a);
        if (t) {
            memcpy(&v[i], t + a, part);
        } else {
            for (unsigned k = 0; k < part; k++) { Bit8u c = 0; tex_read(a + k, c); v[i + k] = c; }
        }
        i += part;
    }
}

Poly g_poly;
struct PolyExpect {             // (check: the routine as ours left it, before its retf)
    bool on, ifWas;
    Bit16u sp0, ses;
    Bit32u regs[7], flags;
    Bit16u segs[3];
    std::vector<Bit8u> seg;     // the bitmap's segment before
    PhysPt segBase;
    Bit8u stack[0xA8], glob[12];
};
PolyExpect g_polyExp;

// The core's flags for the lazy state the routine left (the emulated CPU's own put back after)
Bit32u poly_flags_of(const Poly &p) {
    const LazyFlags keepL = lflags;
    const Bitu keepF = reg_flags;
    p.lazy();
    FillFlags();
    const Bit32u v = (Bit32u)(reg_flags & (FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF));
    lflags = keepL;
    reg_flags = keepF;
    return v;
}

// At the routine's entry in passes 0-3: true if it is done (the CPU at its return) or left to the game on the way
bool poly_entry() {
    if (g_polyOn < 0) {
        const char *env = getenv("WCARMHIRESPOLY");
        g_polyOn = !env || !env[0] ? 1 : env[0] == '0' ? 0 : !strcmp(env, "check") ? 2 : !strcmp(env, "alt") ? 3 : 1;
    }
    if (!g_polyOn || g_hostOff || (g_polyOn == 3 && ((long)(PIC_FullIndex() / 2000) & 1))) return false;
    tex_known();
    if (g_polyOk < 0) {
        g_polyOk = g_texOk == 1 && poly_code_here();
        wclog(1, "Armada: the textured polygon's routine %s", g_polyOk ? "is done here" : "is not as known: the game's own");
    }
    if (g_polyOk != 1) return false;
    const PhysPt e = SegPhys(cs) + reg_ip;
    if (mem_readd(e) != 0x000068C8 || mem_readd(e + 4) != 0xFC57561E) return false;     // enter 68h, 0; push ds si di; cld
    Poly &p = g_poly;
    p.shadow = g_polyOn == 2;
    p.over.clear();
    if (!p.prepare()) {
        g_polyGame++;
        return false;
    }
    const int r = p.run();
    g_texSpans += p.spans;
    g_texPixels += p.pixels;
    g_texFrame += p.pixels;
    g_polyPixels += p.pixels;
    if (p.shadow) {             // (check: what ours did kept, then the game's routine run)
        PolyExpect &x = g_polyExp;
        x.on = g_polyChecking = r == 1;
        if (!x.on) { g_polyLeft++; return false; }
        x.sp0 = p.sp0;
        x.ses = p.ses;
        const Bit32u regs[7] = { p.eax, p.ebx, p.ecx, p.edx, p.esi, p.edi, p.ebp };
        for (int k = 0; k < 7; k++) x.regs[k] = regs[k];
        x.segs[0] = p.sds; x.segs[1] = p.ses; x.segs[2] = p.sfs;
        x.flags = poly_flags_of(p);
        x.segBase = (PhysPt)p.ses << 4;
        seg_read(x.segBase, x.seg);
        for (int i = 0; i < 0xA8; i++) x.stack[i] = mem_readb(p.ssb + (Bit16u)(p.lo + i));
        const Bit16u g[3] = { p.D, p.T, p.R };
        const int gl[3] = { 2, 8, 2 };
        for (int k = 0, o = 0; k < 3; k++) for (int i = 0; i < gl[k]; i++) x.glob[o++] = mem_readb(p.ssb + (Bit16u)(g[k] + i));
        x.ifWas = GETFLAG(IF) != 0;
        SETFLAGBIT(IF, false);  // (no interrupt's frame below its stack while the game's routine runs: compared strictly)
        return false;
    }
    if (r == 1) {
        p.put_state();
        return_far();
        g_polyDone++;
    } else {
        g_polyLeft++;
    }
    return true;
}

// (check: the game's routine at its retf: as ours left it?)
void poly_check_done() {
    PolyExpect &x = g_polyExp;
    if (!x.on) return;
    x.on = g_polyChecking = false;
    SETFLAGBIT(IF, x.ifWas);
    const Poly &p = g_poly;
    FillFlags();
    const Bit32u regs[7] = { reg_eax, reg_ebx, reg_ecx, reg_edx, reg_esi, reg_edi, reg_ebp };
    const Bit16u segs[3] = { SegValue(ds), SegValue(es), SegValue(fs) };
    std::string why;
    char buf[96];
    if (reg_sp != x.sp0) { snprintf(buf, sizeof(buf), " sp %04X/%04X", reg_sp, x.sp0); why += buf; }
    for (int k = 0; k < 7; k++) {
        if (regs[k] != x.regs[k]) { snprintf(buf, sizeof(buf), " reg%d %08X/%08X", k, regs[k], x.regs[k]); why += buf; }
    }
    for (int k = 0; k < 3; k++) {
        if (segs[k] != x.segs[k]) { snprintf(buf, sizeof(buf), " seg%d %04X/%04X", k, segs[k], x.segs[k]); why += buf; }
    }
    const Bit32u f = (Bit32u)(reg_flags & (FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF));
    if (f != x.flags || GETFLAG(DF)) { snprintf(buf, sizeof(buf), " flags %03X/%03X", f, x.flags); why += buf; }
    unsigned px = 0;
    std::vector<Bit8u> now;                     // the bitmap's segment: what the game's changed, ours too, and the same
    seg_read(x.segBase, now);
    for (unsigned b = 0; b < 0x10000; b += 4096) {
        if (!memcmp(&now[b], &x.seg[b], 4096)) continue;
        for (unsigned i = b; i < b + 4096; i++) {
            if (now[i] == x.seg[i]) continue;
            const std::unordered_map<PhysPt, Bit8u>::const_iterator it = p.over.find(x.segBase + i);
            if (it == p.over.end() || it->second != now[i]) {
                if (px++ < 3) { snprintf(buf, sizeof(buf), " [%04X] %02X/%s", i, now[i], it == p.over.end() ? "-" : "ours"); why += buf; }
            }
        }
    }
    for (std::unordered_map<PhysPt, Bit8u>::const_iterator it = p.over.begin(); it != p.over.end(); ++it) {
        if (it->first < x.segBase || it->first >= x.segBase + 0x10000) continue;
        if (now[it->first - x.segBase] != it->second) {
            if (px++ < 3) { snprintf(buf, sizeof(buf), " [%04X] %02X/%02X", (unsigned)(it->first - x.segBase), now[it->first - x.segBase], it->second); why += buf; }
        }
    }
    for (int i = 0; i < 0xA8; i++) {            // its stack, every byte (interrupts held off: none of their frames)
        const PhysPt a = p.ssb + (Bit16u)(p.lo + i);
        const Bit8u v = mem_readb(a);
        const std::unordered_map<PhysPt, Bit8u>::const_iterator it = p.over.find(a);
        if (v != (it != p.over.end() ? it->second : x.stack[i])) {
            {
                if (px++ < 6) {
                    snprintf(buf, sizeof(buf), " ss:[sp0%+d] %02X/%02X (was %02X)", i - 0x90, v, it != p.over.end() ? it->second : 0x100 | x.stack[i], x.stack[i]);
                    why += buf;
                }
            }
        }
    }
    const Bit16u g[3] = { p.D, p.T, p.R };
    const int gl[3] = { 2, 8, 2 };
    for (int k = 0, o = 0; k < 3; k++) {
        for (int i = 0; i < gl[k]; i++, o++) {
            const PhysPt a = p.ssb + (Bit16u)(g[k] + i);
            const std::unordered_map<PhysPt, Bit8u>::const_iterator it = p.over.find(a);
            if (mem_readb(a) != (it != p.over.end() ? it->second : x.glob[o])) {
                if (px++ < 6) {
                    snprintf(buf, sizeof(buf), " ss:[%04X] %02X/%02X (was %02X)", (unsigned)(Bit16u)(g[k] + i), mem_readb(a), it != p.over.end() ? it->second : 0x100 | x.glob[o], x.glob[o]);
                    why += buf;
                }
            }
        }
    }
    if (px) { snprintf(buf, sizeof(buf), " (%u bytes)", px); why += buf; }
    g_polyChecked++;
    if (!why.empty() && g_polyWrong++ < 8) wclog(1, "Armada: a polygon differs from the game's:%s", why.c_str());
}

// The textured polygon's routine at its entry: done here (poly_entry) in every pass of the picture, the fighters'
// quarters and the native scene alike.  The native pass must draw: its pixels are the carriers, the scenery and the
// game's own frame under the cockpit.
void tex_entry() {
    if (g_pass >= 0 && g_pass <= 4) poly_entry();
}

// (check: the game's loop has run: each pixel as ours, and its count)
void tex_done() {
    if (!g_texChecking) return;
    g_texChecking = false;
    bool ok = mem_readw(SegPhys(ss) + reg_esp) == (Bit16u)g_texCheckEnd;
    for (size_t i = 0; i < g_texCheck.size(); i++) {
        Bit8u v;
        if (!tex_read(g_texCheck[i].first, v) || v != g_texCheck[i].second) ok = false;
    }
    g_texChecked++;
    if (!ok && g_texWrong++ < 5) wclog(1, "Armada: a texture span differs from the game's (%u pixels)", (unsigned)g_texCheck.size());
    g_texCheck.clear();
}

// ----- the library's shape turned and scaled, in the quarters ------------------------------------------------------

struct Shape { int w, h, left, top; std::vector<Bit16s> px; };

bool shape_at(PhysPt file, int index, Shape &s) {
    if (index < 0 || index > 4095) return false;
    const Bit32u table = mem_readd(file + 4) & 0xFFFFFF;
    if ((Bit32u)(4 * (index + 1)) >= table) return false;
    const PhysPt at = file + (mem_readd(file + 4 + 4 * index) & 0xFFFFF);
    const int x2 = (Bit16s)mem_readw(at), x1 = (Bit16s)mem_readw(at + 2);
    const int y1 = (Bit16s)mem_readw(at + 4), y2 = (Bit16s)mem_readw(at + 6);
    s.w = x1 + x2 + 1;
    s.h = y1 + y2 + 1;
    s.left = x1;
    s.top = y1;
    if (s.w <= 0 || s.h <= 0 || s.w > 1024 || s.h > 1024) return false;
    s.px.assign(s.w * s.h, (Bit16s)-1);
    PhysPt p = at + 8;
    for (int runs = 0; runs < 8192; runs++) {
        const Bit16u head = mem_readw(p);
        if (!head) break;
        int x = (Bit16s)mem_readw(p + 2) + x1;
        const int y = (Bit16s)mem_readw(p + 4) + y1;
        p += 6;
        int n = head >> 1;
        Bit16s *row = y >= 0 && y < s.h ? &s.px[y * s.w] : NULL;
        if (!(head & 1)) {
            for (; n > 0; n--, x++, p++) if (row && x >= 0 && x < s.w) row[x] = mem_readb(p);
            continue;
        }
        while (n > 0) {
            const Bit8u sub = mem_readb(p++);
            int run = sub >> 1;
            if (!run) return true;
            n -= run;
            if (sub & 1) {
                const Bit8u c = mem_readb(p++);
                for (; run; run--, x++) if (row && x >= 0 && x < s.w) row[x] = c;
            } else {
                for (; run; run--, x++, p++) if (row && x >= 0 && x < s.w) row[x] = mem_readb(p);
            }
        }
    }
    return true;
}

// (bitmap record, x, y, shapes far, index, degrees, scale 8.8, flags: 10h mirrored left-right, 20h upside down):
// mirrored first, then turned clockwise, in the game's pixels, sampled at each pixel's middle; clipped to the record
void turn_draw(PhysPt rec, int x, int y, PhysPt file, int index, int degrees, int scale, int flags) {
    Shape s;
    if (scale <= 0 || scale > 64 * 256 || !shape_at(file, index, s)) return;
    const double sc = scale / 256.0, w = degrees * 3.141592653589793 / 180.0, c = cos(w), n = sin(w);
    const double mx = (flags & 0x10) ? -1 : 1, my = (flags & 0x20) ? -1 : 1;
    const Bit16u seg = mem_readw(rec), rows = mem_readw(rec + 2);
    const int cx0 = (Bit16s)mem_readw(rec + 4), cy0 = (Bit16s)mem_readw(rec + 6);
    const int cx1 = (Bit16s)mem_readw(rec + 8), cy1 = (Bit16s)mem_readw(rec + 10);
    double lox = 1e9, hix = -1e9, loy = 1e9, hiy = -1e9;
    for (int k = 0; k < 4; k++) {
        const double u = ((k & 1 ? s.w : 0) - s.left) * sc * mx, v = ((k & 2 ? s.h : 0) - s.top) * sc * my;
        const double px = x + u * c - v * n, py = y + u * n + v * c;
        lox = px < lox ? px : lox; hix = px > hix ? px : hix;
        loy = py < loy ? py : loy; hiy = py > hiy ? py : hiy;
    }
    int X0 = (int)floor(lox) - 1, X1 = (int)ceil(hix) + 1, Y0 = (int)floor(loy) - 1, Y1 = (int)ceil(hiy) + 1;
    X0 = X0 < cx0 ? cx0 : X0; X1 = X1 > cx1 ? cx1 : X1;
    Y0 = Y0 < cy0 ? cy0 : Y0; Y1 = Y1 > cy1 ? cy1 : Y1;
    if (X0 > X1 || Y0 > Y1) return;
    Bit8u line[W];
    for (int Y = Y0; Y <= Y1; Y++) {
        const PhysPt row = ((PhysPt)seg << 4) + mem_readw(ds_at((Bit16u)(rows + 2 * Y))) + X0;
        const int n1 = X1 - X0 + 1;
        lin_read(row, line, n1);
        bool any = false;
        for (int X = X0; X <= X1; X++) {
            const double gx = X + 0.5 - x, gy = Y + 0.5 - y;
            const double u = (gx * c + gy * n) * mx / sc + s.left, v = (-gx * n + gy * c) * my / sc + s.top;
            const int iu = (int)floor(u), iv = (int)floor(v);
            if (iu < 0 || iv < 0 || iu >= s.w || iv >= s.h) continue;
            const Bit16s colour = s.px[iv * s.w + iu];
            if (colour < 0) continue;
            line[X - X0] = (Bit8u)colour;
            any = true;
        }
        if (any) lin_write(row, line, n1);
    }
}

// At the routine's entry in a quarter: drawn here, and returned from as its retf (the caller pops the arguments)
void turn_entry() {
    const PhysPt sp = SegPhys(ss) + reg_sp;
    const PhysPt a = sp + 4;
    const PhysPt rec = ds_at(mem_readw(a));
    const int x = (Bit16s)mem_readw(a + 2), y = (Bit16s)mem_readw(a + 4);
    const PhysPt file = ((PhysPt)mem_readw(a + 8) << 4) + mem_readw(a + 6);
    turn_draw(rec, x, y, file, (Bit16s)mem_readw(a + 10), (Bit16s)mem_readw(a + 12), (Bit16s)mem_readw(a + 14),
              mem_readw(a + 16));
    return_far();
}

bool draw_logging() {
    static const bool on = getenv("WCARMHIRESDRAWS") != NULL;
    return on;
}

void ship_entry() {
    if (g_pass == 4 && g_fighterKeys.empty() && !draw_logging()) return;
    const PhysPt sp = SegPhys(ss) + reg_sp;
    const Bit16u owner = mem_readw(sp + 4);
    const Bit8u kind = mem_readb(ds_at(owner + 7));
    g_modelFirst = kind == 2 ? (int)mem_readw(ds_at(g_listCount)) : -1;
    if (draw_logging()) {
        static std::set<unsigned> seen;
        if (seen.insert((owner << 8) | kind).second) {
            wclog(1, "Armada model: kind %u, owner %04X, %s", kind, owner, kind == 2 ? "fighter" : "native resolution");
        }
    }
    if (g_modelFirst < 0 && g_pass < 4) return_far();
}

void model_done() {
    if (g_modelFirst < 0) return;
    const PhysPt count = ds_at(g_listCount);
    const int end = mem_readw(count);
    const PhysPt entries = far_address(mem_readd(count + 2));
    for (int i = g_modelFirst; i < end; i++) {
        g_fighterEntries.push_back(mem_readd(entries + 4 * i));
    }
    g_modelFirst = -1;
    if (g_pass < 4) reg_eip = g_b->shipDone;
}

// At call far [bx]. The argument on the stack is the display-list primitive.
void list_call() {
    if (g_pass < 4) fighter_drawn();
    if (g_pass == 4 && g_fighterKeys.empty() && !draw_logging()) return;
    const Bit32u ptr = mem_readd(SegPhys(ss) + reg_sp);
    const bool fighter = std::binary_search(g_fighterEntries.begin(), g_fighterEntries.end(), ptr);
    if (g_pass < 4 && !fighter) {
        reg_eip += 2;
        return;
    }

    const PhysPt obj = far_address(ptr);
    const PhysPt table = ds_at(reg_bx);
    const Bit32u method = mem_readd(table);
    const Bit32u depth = mem_readd(obj + 2);
    if (g_pass < 4) {
        g_fighterDraw = true;
        g_fighterRect = primitive_rect(obj, far_address(method));
        g_drawDepth = depth;
    } else if (!g_fighterKeys.empty()) {
        const int layer = fighter ? kNativeFighters
                : (int)(std::lower_bound(g_fighterKeys.begin(), g_fighterKeys.end(), depth) - g_fighterKeys.begin());
        const Rect rect = primitive_rect(obj, far_address(method));
        if (g_nativeLayer != layer) {
            native_layer_drawn();
            g_nativeLayer = layer;
            g_nativeRect = rect;
        } else {
            g_nativeRect.x0 = std::min(g_nativeRect.x0, rect.x0);
            g_nativeRect.y0 = std::min(g_nativeRect.y0, rect.y0);
            g_nativeRect.x1 = std::max(g_nativeRect.x1, rect.x1);
            g_nativeRect.y1 = std::max(g_nativeRect.y1, rect.y1);
        }
    }

    if (!draw_logging()) return;
    static std::set<Bit32u> seen;
    const Bit32u key = ((Bit32u)(Bit16u)((method >> 16) - g_load) << 16) | (Bit16u)method;
    if (seen.insert(key).second) wclog(1, "Armada draws: a new kind, %04X:%04X (%s)", key >> 16, key & 0xFFFF,
                                      fighter ? "fighter" : "native resolution");
}

// ----- the cockpit's stage: the lines on the space (the target's brackets) at the fine pixels -------------------------
// (The user, 2026-11-24, of the cockpit's lines, the reticle as line art, the target display's ship at the fine pixels and
// the window's edge smoothed: "I think for now we should remove the code to make the very high resolution displays as
// they are going very slow": gone; the cockpit, the reticle and the displays are the game's own.)

armart::Target over_target(PhysPt rec) {
    armart::Target t;
    t.px = &g_over[0];
    t.set = &g_overSet[0];
    t.w = FW;
    t.h = FH;
    t.x0 = (Bit16s)mem_readw(rec + 4); t.y0 = (Bit16s)mem_readw(rec + 6);
    t.x1 = (Bit16s)mem_readw(rec + 8); t.y1 = (Bit16s)mem_readw(rec + 10);
    return t;
}

Bit8u pixel_of(PhysPt rec, int x, int y) {
    if (x < 0 || y < 0 || x >= W || y >= H) return 0;
    const Bit16u seg = mem_readw(rec), rows = mem_readw(rec + 2);
    Bit8u c = 0;
    mem_readb_checked(((PhysPt)seg << 4) + mem_readw(ds_at((Bit16u)(rows + 2 * y))) + x, &c);
    return c;
}

// The line (bitmap record, x0, y0, x1, y1, colour): one fine pixel wide, if it is drawn on the space (the target's
// brackets); else the game's own
void cockpit_line() {
    const PhysPt a = SegPhys(ss) + reg_sp + 4;
    const PhysPt rec = ds_at(mem_readw(a));
    const int x0 = (Bit16s)mem_readw(a + 2), y0 = (Bit16s)mem_readw(a + 4);
    const int x1 = (Bit16s)mem_readw(a + 6), y1 = (Bit16s)mem_readw(a + 8);
    const Bit8u colour = mem_readb(a + 10);
    // on the space: a third of its pixels on the marker or more (the reticle, drawn first, may cross a bracket's piece)
    int n = 0, on = 0;
    {
        int X = x0, Y = y0;
        const int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (int k = 0; k < 1024; k++) {
            n++;
            if (pixel_of(rec, X, Y) == kMarker) on++;
            if (X == x1 && Y == y1) break;
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; X += sx; }
            if (e2 <= dx) { err += dx; Y += sy; }
        }
    }
    const bool space = 3 * on >= n;
    if (getenv("WCARMHIRESDEBUG")) {
        // (each caller once: which of the cockpit's routines draws on the space)
        static std::set<Bit32u> seen;
        const PhysPt sp = SegPhys(ss) + reg_sp;
        const Bit32u caller = ((Bit32u)(Bit16u)(mem_readw(sp + 2) - g_load) << 16) | mem_readw(sp);
        if (seen.insert(caller * 2 + (space ? 1 : 0)).second && seen.size() < 200) {
            wclog(1, "Armada line from %04X:%04X: %d,%d - %d,%d colour %02X (%s)", caller >> 16, caller & 0xFFFF, x0, y0,
                  x1, y1, colour, space ? "space" : "cockpit");
        }
    }
    if (!space) return;
    armart::line(over_target(rec), x0, y0, x1, y1, colour);
    g_overAny = true;
    return_far();
}

// The reticle's icons (the user, 2026-11-24: "I wonder if we could have saved out reticle icons instead of runnign some
// post process ... Basically we just need thin lines for target box and thin lines for the reticle--and at least the
// reticle is a static image").  Armada's reticles are one shape file's (both sides'): the main one, a circle of radius
// 9 with four spokes from 6 to 13 out, bars across them at 13, 11, 9 and 7 (half 2, 1, 2, 1 long), and a small one, a
// dot in a diamond of radius 2 with spokes to 4.  Each is drawn here by hand at the fine pixels (doubled: a circle of
// 18, the rest as lines), one fine pixel wide, about the fine pixel of the game's own middle, in the call's colour; the
// game's shape is known by its outline (FNV-1a over its size, anchor and lit pixels), so nothing of the game's art is
// kept here.  Any other shape is the game's own.  WCARMHIRESRETICLE=0: the game's reticle (a test aid).
struct IconStroke { int kind, x0, y0, x1, y1; };     // kind 0: a line, 1: a circle of radius x0, 2: a pixel
struct Icon { Bit32u outline; std::vector<IconStroke> strokes; };

void icon_spokes(std::vector<IconStroke> &v, const int bars[][2], int nbars, int inner, int outer) {
    static const int kDir[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
    for (int d = 0; d < 4; d++) {
        const int ux = kDir[d][0], uy = kDir[d][1], px = -uy, py = ux;
        IconStroke s = { 0, ux * inner, uy * inner, ux * outer, uy * outer };
        v.push_back(s);
        for (int b = 0; b < nbars; b++) {
            const int r = bars[b][0], half = bars[b][1];
            IconStroke t = { 0, ux * r - px * half, uy * r - py * half, ux * r + px * half, uy * r + py * half };
            v.push_back(t);
        }
    }
}

const std::vector<Icon> &icons() {
    static std::vector<Icon> v;
    if (v.empty()) {
        Icon main;
        main.outline = 0xDAB5EBDF;
        IconStroke ring = { 1, 18, 0, 0, 0 };
        main.strokes.push_back(ring);
        static const int kBars[4][2] = { { 26, 4 }, { 22, 2 }, { 18, 4 }, { 14, 2 } };
        icon_spokes(main.strokes, kBars, 4, 12, 26);
        v.push_back(main);
        Icon small;
        small.outline = 0xA6A87A24;
        IconStroke dot = { 2, 0, 0, 0, 0 };
        small.strokes.push_back(dot);
        static const int kDiamond[5][2] = { { 4, 0 }, { 0, 4 }, { -4, 0 }, { 0, -4 }, { 4, 0 } };
        for (int k = 0; k < 4; k++) {
            IconStroke s = { 0, kDiamond[k][0], kDiamond[k][1], kDiamond[k + 1][0], kDiamond[k + 1][1] };
            small.strokes.push_back(s);
        }
        icon_spokes(small.strokes, NULL, 0, 4, 8);
        v.push_back(small);
    }
    return v;
}

Bit32u shape_outline(const Shape &s) {
    Bit32u h = 2166136261u;
    const int head[4] = { s.w & 255, s.h & 255, s.left & 255, s.top & 255 };
    for (int i = 0; i < 4; i++) h = (h ^ (Bit32u)head[i]) * 16777619u;
    for (size_t i = 0; i < s.px.size(); i++) h = (h ^ (s.px[i] >= 0 ? 1u : 0u)) * 16777619u;
    return h;
}

// The shape in one colour (bitmap record, x, y, shapes far, index, colour) at the view's middle: the reticle, an icon's
// if it is one of them.  WCARMHIRESRETICLES=<dir> (a test aid): each reticle met saved as <dir>/ret-<file>-<index>.txt
// (its size, anchor and pixels), and its shape file's every shape beside it (<dir>/file-<file>-<index>.txt), once each
void cockpit_mono() {
    const PhysPt a = SegPhys(ss) + reg_sp + 4;
    const int x = (Bit16s)mem_readw(a + 2), y = (Bit16s)mem_readw(a + 4);
    const PhysPt view = ds_at(g_b->view);
    if (x != (Bit16s)mem_readw(view) || y != (Bit16s)mem_readw(view + 2)) return;
    const PhysPt file = ((PhysPt)mem_readw(a + 8) << 4) + mem_readw(a + 6);
    const int index = (Bit16s)mem_readw(a + 10);
    const char *dir = getenv("WCARMHIRESRETICLES");
    if (dir && dir[0]) {
        static std::set<std::pair<PhysPt, int> > seen;
        if (seen.insert(std::make_pair(file, index)).second) {
            // (the file's own identity: its first shape's bytes, so two loads of one file are one)
            Bit32u h = 2166136261u;
            for (int i = 0; i < 64; i++) h = (h ^ mem_readb(file + i)) * 16777619u;
            for (int k = -1; k < 64; k++) {
                Shape sh;
                const int idx = k < 0 ? index : k;
                if (!shape_at(file, idx, sh)) { if (k >= 0) break; continue; }
                char name[512];
                snprintf(name, sizeof(name), k < 0 ? "%s/ret-%08X-%d.txt" : "%s/file-%08X-%d.txt", dir, h, idx);
                FILE *f = fopen(name, "w");
                if (!f) continue;
                fprintf(f, "%d %d %d %d colour %02X at %d,%d\n", sh.w, sh.h, sh.left, sh.top, mem_readb(a + 12), x, y);
                for (int r = 0; r < sh.h; r++) {
                    for (int c = 0; c < sh.w; c++) {
                        const Bit16s v = sh.px[r * sh.w + c];
                        if (v < 0) fputs(" .", f); else fprintf(f, "%02X", v);
                    }
                    fputc('\n', f);
                }
                fclose(f);
            }
            wclog(1, "Armada: a reticle, shape %d of file %08X", index, h);
        }
    }
    static int on = -1;
    if (on < 0) on = !(getenv("WCARMHIRESRETICLE") && getenv("WCARMHIRESRETICLE")[0] == '0');
    if (!on) return;
    // (each shape's icon looked up once: the file's place and the index; a file loaded elsewhere is another key)
    static std::map<std::pair<PhysPt, int>, int> known;
    std::map<std::pair<PhysPt, int>, int>::iterator k = known.find(std::make_pair(file, index));
    if (k == known.end()) {
        int which = -1;
        Shape sh;
        if (shape_at(file, index, sh)) {
            const Bit32u outline = shape_outline(sh);
            for (size_t i = 0; i < icons().size(); i++) if (icons()[i].outline == outline) which = (int)i;
            wclog(1, "Armada: the reticle (shape %d, outline %08X) %s", index, outline, which >= 0 ? "drawn from its icon" :
                  "is not one known: the game's own");
        }
        k = known.insert(std::make_pair(std::make_pair(file, index), which)).first;
    }
    if (k->second < 0) return;
    const armart::Target t = over_target(ds_at(mem_readw(a)));
    const Bit8u colour = mem_readb(a + 12);
    const int X = 2 * x, Y = 2 * y;
    const std::vector<IconStroke> &st = icons()[k->second].strokes;
    for (size_t i = 0; i < st.size(); i++) {
        if (st[i].kind == 1) armart::circle_fine(t, X, Y, st[i].x0, colour);
        else if (st[i].kind == 2) armart::plot(t, X + st[i].x0, Y + st[i].y0, colour);
        else armart::line_fine(t, X + st[i].x0, Y + st[i].y0, X + st[i].x1, Y + st[i].y1, colour);
    }
    g_overAny = true;
    return_far();
}

// WCARMHIRESCALLS=1 (a test aid, ARMADA.EXE): during the cockpit's stage, each library routine's call logged once a
// caller, with its arguments (which draws the reticle, the brackets, the radar, the displays); =2: at any time (the
// strategy map's, the menus')
const Bit16u kLibSeg[] = { 0x5F32, 0x5F91, 0x5F69, 0x5F55, 0x5F51, 0x5FB6, 0x5FB7, 0x5FCB, 0x6493, 0x5E2C, 0x5EE6,
                           0x5D8D, 0x5DE6, 0x5D70 };
const Bit16u kLibOff[] = { 0x0006, 0x0008, 0x0008, 0x0004, 0x000E, 0x0006, 0x000C, 0x0004, 0x0ECC, 0x000E, 0x000E,
                           0x0006, 0x0242, 0x0000 };
int g_calls = -1;
bool calls_on() {
    if (g_calls < 0) g_calls = getenv("WCARMHIRESCALLS") && g_b && !strcmp(g_b->exe, "ARMADA.EXE") ? atoi(getenv("WCARMHIRESCALLS")) : 0;
    return g_calls >= 1;
}
bool lib_call(Bit16u para, Bit16u ip) {
    for (size_t i = 0; i < sizeof(kLibSeg) / sizeof(kLibSeg[0]); i++) {
        if (para != kLibSeg[i] || ip != kLibOff[i]) continue;
        if (g_calls == 1 && g_pass != 5) return true;
        static std::set<Bit64u> seen;
        const PhysPt sp = SegPhys(ss) + reg_sp;
        const Bit16u retIp = mem_readw(sp), retCs = (Bit16u)(mem_readw(sp + 2) - g_load);
        const Bit64u key = ((Bit64u)i << 32) | ((Bit32u)retCs << 16) | retIp;
        if (!seen.insert(key).second) return true;
        char a[96] = "";
        for (int k = 0; k < 9; k++) snprintf(a + strlen(a), sizeof(a) - strlen(a), " %d", (Bit16s)mem_readw(sp + 4 + 2 * k));
        wclog(1, "Armada calls: %04X:%04X from %04X:%04X, args%s", para, ip, retCs, retIp, a);
        return true;
    }
    return false;
}

// ----- !armside ----------------------------------------------------------------------------------------------------

void side_snap(std::vector<Bit8u> &v) {
    const Bitu n = MEM_TotalPages() * 4096;
    v.resize(n);
    memcpy(&v[0], MemBase, n);
}

void side_report() {
    const char *dir = getenv("WCNET_DUMP_DIR");
    FILE *f = fopen((std::string(dir ? dir : ".") + "/side.txt").c_str(), "w");
    unsigned differ = 0;
    const size_t n = g_sideP.size();
    for (size_t a = 0; a < n; a++) {
        if (g_sideA[0][a] == g_sideA[1][a] && g_sideA[1][a] == g_sideA[2][a]) continue;
        differ++;
        if (f) fprintf(f, "%07X P %02x A0 %02x A1 %02x A2 %02x\n", (unsigned)a, g_sideP[a], g_sideA[0][a], g_sideA[1][a], g_sideA[2][a]);
    }
    if (f) fclose(f);
    wclog(1, "Armada side: %u bytes differ between passes 0, 1 and 2 (side.txt)", differ);
    g_sideP.clear();
    for (int k = 0; k < 3; k++) g_sideA[k].clear();
}

// ----- the section's places ----------------------------------------------------------------------------------------

// WCARMHIRESTIME=1: a test aid, every 5 s (=<ms>: that often): a frame's emulated milliseconds in the passes, its
// work (its period less the wait skipped: what the host's CPU runs) and its period, the mean and the most
double g_tTop = -1, g_tLast = -1, g_sumPass, g_sumFrame, g_sumWork, g_maxPass, g_maxFrame, g_maxWork, g_tNext;
double g_skipMs;                // the wait skipped this frame (emulated ms)
double g_abWork[2], g_abMax[2];  // (WCARMHIRESTEX=alt: the frames' work with the twin off and on)
double g_realLast = -1, g_realSum, g_realMax;    // the frames' real (wall-clock) periods, ms: what the player sees
inline double real_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
unsigned g_abN[2];
unsigned g_nTime;
unsigned long g_compRuns, g_compFull, g_compPix, g_compRunsMost, g_compPixMost;
double g_compMs, g_compMsMost;
long g_wallSec = -1;            // (the frames in each wall-clock second, and the fewest in one this window: the user's
unsigned g_wallCount, g_wallFewest = ~0u;     // measure, "the minimum framerate over 30 seconds of gameplay")
double g_timeEvery = 5000;

void time_frame_top() {
    if (g_timeOn < 0) {
        const char *env = getenv("WCARMHIRESTIME");
        g_timeOn = env != NULL;
        if (env && atoi(env) > 1) g_timeEvery = atoi(env);
    }
    if (!g_timeOn) return;
    const double now = PIC_FullIndex(), real = real_ms();
    if (g_tLast > 0 && g_realLast > 0) {
        g_realSum += real - g_realLast;
        if (real - g_realLast > g_realMax) g_realMax = real - g_realLast;
    }
    g_realLast = real;
    {
        const long sec = (long)(real / 1000);
        if (sec != g_wallSec) {
            if (g_wallSec >= 0) {
                const unsigned had = sec == g_wallSec + 1 ? g_wallCount : 0;     // (a whole second without one: 0)
                if (had < g_wallFewest) g_wallFewest = had;
            }
            g_wallSec = sec;
            g_wallCount = 0;
        }
        g_wallCount++;
    }
    if (g_tLast > 0) {
        const double period = now - g_tLast, work = period - g_skipMs;
        g_sumFrame += period;
        g_sumWork += work;
        g_nTime++;
        g_compRuns += g_frameRuns;
        g_compFull += g_frameFull;
        g_compPix += g_framePix;
        g_compMs += g_frameMs;
        if (g_frameRuns > g_compRunsMost) g_compRunsMost = g_frameRuns;
        if (g_framePix > g_compPixMost) g_compPixMost = g_framePix;
        if (g_frameMs > g_compMsMost) g_compMsMost = g_frameMs;
        if (period > g_maxFrame) g_maxFrame = period;
        if (work > g_maxWork) g_maxWork = work;
        const int ab = ((long)(g_tLast / 2000) & 1) ? 0 : 1;
        g_abWork[ab] += work;
        g_abN[ab]++;
        if (work > g_abMax[ab]) g_abMax[ab] = work;
    }
    g_skipMs = 0;
    g_frameRuns = g_frameFull = 0;
    g_framePix = 0;
    g_frameMs = 0;
    g_tLast = now;
    g_tTop = now;
    if (now >= g_tNext && g_nTime) {
        wclog(1, "Armada time: %u frames, %.1f ms a frame (most %.1f), work %.1f ms (most %.1f, %.2fM instructions), "
              "passes %.1f ms (most %.1f); real %.1f ms a frame (most %.1f), fewest %d in a wall second", g_nTime,
              g_sumFrame / g_nTime, g_maxFrame, g_sumWork / g_nTime, g_maxWork, g_maxWork * CPU_CycleMax / 1e6,
              g_sumPass / g_nTime, g_maxPass, g_realSum / g_nTime, g_realMax, g_wallFewest == ~0u ? -1 : (int)g_wallFewest);
        g_realSum = g_realMax = 0;
        g_wallFewest = ~0u;
        const char *altTex = getenv("WCARMHIRESTEX"), *altPoly = getenv("WCARMHIRESPOLY");
        if (g_abN[0] && g_abN[1] && ((altTex && !strcmp(altTex, "alt")) || (altPoly && !strcmp(altPoly, "alt")))) {
            wclog(1, "Armada time: A/B: the game's %.1f ms a frame (most %.1f), ours %.1f ms (most %.1f)",
                  g_abWork[0] / g_abN[0], g_abMax[0], g_abWork[1] / g_abN[1], g_abMax[1]);
            g_abWork[0] = g_abWork[1] = g_abMax[0] = g_abMax[1] = 0;
            g_abN[0] = g_abN[1] = 0;
        }
        if (g_starSearches || g_starChecked) {
            wclog(1, "Armada time: star colours looked up here %lu (checked %lu, %lu differ)",
                  g_starSearches, g_starChecked, g_starWrong);
            g_starSearches = g_starChecked = g_starWrong = 0;
        }
        if (g_texSpans || g_texFalls) {
            wclog(1, "Armada time: texture spans done here %lu, %lu pixels (%lu left to the game; checked %lu, %lu differ)",
                  g_texSpans, g_texPixels, g_texFalls, g_texChecked, g_texWrong);
            g_texSpans = g_texPixels = g_texFalls = 0;
        }
        if (g_polyDone || g_polyGame || g_polyLeft || g_polyChecked) {
            wclog(1, "Armada time: textured polygons done here %lu, %lu pixels (the game's %lu, left to it on the way %lu; checked %lu, "
                  "%lu differ)", g_polyDone, g_polyPixels, g_polyGame, g_polyLeft, g_polyChecked, g_polyWrong);
            wclog(1, "Armada time: polygons left to the game: %lu %lu %lu %lu %lu %lu %lu %lu", g_polyWhy[0], g_polyWhy[1],
                  g_polyWhy[2], g_polyWhy[3], g_polyWhy[4], g_polyWhy[5], g_polyWhy[6], g_polyWhy[7]);
            g_polyDone = g_polyGame = g_polyLeft = g_polyPixels = 0;
            for (int k = 0; k < 8; k++) g_polyWhy[k] = 0;
        }
        if (g_compRuns || g_compMs > 0) {
            wclog(1, "Armada time: compositing a frame: %.1f runs read back (most %lu; %.1f of them the whole picture), %.0f "
                  "pixels (most %lu), host %.2f ms (most %.2f)", (double)g_compRuns / g_nTime, g_compRunsMost,
                  (double)g_compFull / g_nTime, (double)g_compPix / g_nTime, g_compPixMost, g_compMs / g_nTime, g_compMsMost);
        }
        g_compRuns = g_compFull = g_compPix = g_compRunsMost = g_compPixMost = 0;
        g_compMs = g_compMsMost = 0;
        g_sumPass = g_sumFrame = g_sumWork = g_maxPass = g_maxFrame = g_maxWork = 0;
        g_nTime = 0;
        g_tNext = now + g_timeEvery;
    }
}

void time_passes_done() {
    if (g_timeOn <= 0 || g_tTop < 0) return;
    const double d = PIC_FullIndex() - g_tTop;
    g_sumPass += d;
    if (d > g_maxPass) g_maxPass = d;
}

void at_top() {
    if (g_jumped) {             // (the browser's call for the place jumped to: the pass was set up by the jump)
        g_jumped = false;
        if (getenv("WCARMHIRESDEBUG")) wclog(1, "Armada top: a jump's arrival (pass %d)", g_pass);
        return;
    }
    if (getenv("WCARMHIRESDEBUG") && g_pass >= 0) wclog(1, "Armada top: a frame began with pass %d unfinished", g_pass);
    view_back();                // (a frame left in the middle: the game's view again)
    g_pass = -1;
    time_frame_top();
    if (g_stopHeld) {
        KEYBOARD_AddKey(KBD_backspace, false);
        g_stopHeld = false;
    }
    if (g_stopNear >= 0 && (long)g_texFrame > g_stopNear) {
        wclog(1, "Armada: stopped close (%lu texture pixels a frame)", g_texFrame);
        KEYBOARD_AddKey(KBD_backspace, true);
        g_stopHeld = true;
        g_stopNear = -1;
    }
    g_texFrame = 0;
    if (!g_codeOk || !wanted() || vga.mode != M_VGA) return;
    const Bitmap b = bitmap();
    if (!b.ok) {
        if (getenv("WCARMHIRESDEBUG")) wclog(1, "Armada top: the bitmap's clip %d,%d-%d,%d: the game's own", b.x0, b.y0, b.x1, b.y1);
        return;
    }
    g_flightHalf = b.x1 < W / 2 ? 0 : b.x0 >= W / 2 ? 1 : -1;
    if (g_flightHalf >= 0) {
        // Quarter projection uses the whole scratch bitmap. Save the frame shared by both pilots.
        for (int y = 0; y < H; y++) lin_read(b.row[y], &g_own[y * W], W);
    } else {
        g_drawnHalves = 0;
    }
    g_pass = 0;
    std::fill(g_fighterDepth.begin(), g_fighterDepth.end(), kNoFighter);
    g_fighterKeys.clear();
    g_nativeLayer = kNoLayer;
    g_fighterDraw = false;
    if (g_side == 1) {
        g_side = 2;
        side_snap(g_sideP);
    }
}

void next_pass() {
    view_back();
    if (g_pass == 3 && g_flightHalf >= 0) {
        const Bitmap b = bitmap();
        for (int y = 0; y < H; y++) lin_write(b.row[y], &g_own[y * W], W);
    }
    if (g_side == 2 && g_pass <= 2) {
        side_snap(g_sideA[g_pass]);
        if (g_pass == 2) {
            side_report();
            g_side = 0;
        }
    }
    g_pass++;
    reg_eip = g_b->top;         // (the section again: the next quarter, or the marker's clear)
    g_jumped = true;
}

bool frame_hook(Bit16u ip) {
    const Bit16u o = (Bit16u)(ip - g_b->top);
    switch (o) {
    case 0:
        at_top();
        return true;
    case kCleared:
        g_jumped = false;
        g_fighterEntries.clear();
        g_modelFirst = -1;
        return true;
    case kSetup:
        if (g_pass >= 0 && g_pass <= 3) {
            if (!view_quarter(g_pass)) {
                reg_sp += 2;            // (the view's push, which the setup call's pop would have taken)
                next_pass();
            }
        }
        return true;
    case kDrawStart:
        if (g_pass >= 0 && g_pass <= 4) scene_start();
        return true;
    case kDrawn:
        if (g_jumped) {
            g_jumped = false;
            return true;
        }
        if (g_pass >= 0 && g_pass <= 3) {
            fighter_drawn();
            next_pass();
        } else if (g_pass == 4) {
            scene_drawn();
            marker_clear();
            if (g_overAny) {
                std::fill(g_overSet.begin(), g_overSet.end(), 0);
                g_overAny = false;
            }
            g_pass = 5;
        }
        return true;
    case kCockpit:
        g_jumped = false;
        if (g_pass == 5) {
            compose();
            time_passes_done();
        }
        g_pass = -1;
        return true;
    }
    return false;
}

void boost(bool on) {
    if (on) {
        if (g_cyclesBoost || CPU_CycleAutoAdjust) return;
        if (g_cyclesWant < 0) {
            const char *env = getenv("WCARMHIRESCYCLES");
            g_cyclesWant = env && env[0] ? atoi(env) : 3 * (int)CPU_CycleMax;
        }
        if (g_cyclesWant <= CPU_CycleMax) return;
        g_cyclesBase = CPU_CycleMax;
        g_cyclesBoost = g_cyclesWant;
        CPU_CycleMax = g_cyclesBoost;
        wclog(1, "Armada: %d cycles while the picture is 640x400 (%d otherwise)", (int)g_cyclesBoost, (int)g_cyclesBase);
    } else if (g_cyclesBoost) {
        if (CPU_CycleMax == g_cyclesBoost) CPU_CycleMax = g_cyclesBase;     // (changed by hand meanwhile: the player's)
        g_cyclesBoost = 0;
    }
}

// The wait's loop head (the timer's call): this round's spin skipped, as far as the next event allows
void wait_idle() {
    if (!g_override || CPU_Cycles <= 0) return;
    const Bit32s step = (Bit32s)(kIdleStepMs * CPU_CycleMax);
    const Bit32s skip = CPU_Cycles < step ? CPU_Cycles : step;
    CPU_IODelayRemoved += skip;
    CPU_Cycles -= skip;
    g_skipMs += (double)skip / CPU_CycleMax;
}

// A room's wait for every player's packets for the frame (seg23E6:0616..067E: each player's poll, until each has its
// packets): while the picture is 640x400 (three times the cycles) each round's spin is skipped ahead as the frame's
// wait is, so a machine waiting for the other is idle on the host, not spinning
int g_netOk = -1;
void net_wait() {
    if (!g_override || g_hostOff || CPU_Cycles <= 0) return;
    if (g_netOk < 0 && getenv("WCARMHIRESNET") && getenv("WCARMHIRESNET")[0] == '0') g_netOk = 0;     // (a test aid)
    if (g_netOk < 0) {
        static const Bit8u kCode[6] = { 0x83, 0x7E, 0xFE, 0x00, 0x74, 0x96 };    // cmp word [bp-2], 0; je (the round)
        const PhysPt a = ((PhysPt)(Bit16u)(g_load + g_b->netSeg) << 4) + g_b->netWait;
        g_netOk = mem_readd(a - 0x64) == 0x01FE46C7 && mem_readw(a - 0x60) == 0x3300;   // (mov word [bp-2], 1; xor di)
        for (int i = 0; i < 6 && g_netOk; i++) if (mem_readb(a + i) != kCode[i]) g_netOk = 0;
        wclog(1, "Armada: the room's wait %s", g_netOk ? "idles on the host" : "is not as known: the game's own");
    }
    if (!g_netOk || mem_readw(SegPhys(ss) + (Bit16u)(reg_bp - 2)) != 0) return;
    wait_idle();
}

bool g_mapModeWas;              // (the map's mode as the override was last set: its log line)

void set_override(bool on, bool map) {
    if (on == g_override && map == g_mapModeWas) return;
    if (!on || map) g_drawnHalves = 0;
    const bool was = g_override;
    g_override = on;
    g_mapModeWas = map;
    if (on) {
        if (!was) {
            const double fps = vga.draw.delay.vtotal > 0 ? 1000.0 / vga.draw.delay.vtotal : 70.0;
            VGA_SetOverride(true);
            RENDER_SetSize(FW, FH, 8, (float)fps, vga.draw.aspect_ratio, false, false);
        }
        wclog(1, "Armada: the %s picture is 640x400", map ? "strategy map's" : "flight's");
    } else {
        VGA_SetOverride(false);
        wclog(1, "Armada: the picture is the game's own");
    }
}


// ----- the strategy map ----------------------------------------------------------------------------------------------
//
// The strategy screen's map panel (x 105..301, y 15..151: 197 x 137, its middle 203,83) is drawn at one world unit a
// pixel: an object's screen place is its world place less the view's scroll (the view: DS:[76CA]; its scroll +42h,
// +44h; the limits of its middle +46h..+4Ch, the sector less half the panel).  So a view twice as wide and tall at the
// same pixel size is four of the game's own panels side by side: each frame the map's panel routine (seg14C6:066D,
// called from the screen's frame function at 3084) runs four times with the scroll shifted to each quarter of a view
// twice the size (the objects' screen places and hit boxes, which the game computes after the drawing for the next
// frame, set for each quarter as its own conversion would set them), the panel kept each time and its background put
// back, then once more as the game runs it.  Nothing is scaled: every icon, line and circle is the game's own, at its
// own pixel size, a 640x400 pixel each (the user, 2026-11-23: "everything is just zoomed out one level so that we
// don't need to size anything up").  Only this panel: the menus, dialogs and other screens are the game's own picture.
//  - The doubled view is kept within the sector as the game keeps its own: its middle's limits less another half panel
//    (or the sector's middle, where the sector is narrower than the view); the game's own scroll is put there, so the
//    game's view and the one shown have the same middle ("are we allowed to peer below it?": no).
//  - The grid: every other line drawn in the quarters (the user: "skip half the draws so the effective grid spacing on
//    a screen is the same"): a line every 20 units and a darker one every 80, 20 and 80 pixels apart as before.
//  - Clicks: the game's own conversion (seg11DE:07B8, an object's screen place and its +-5 hit box, from the map's
//    update loop only: 14C6:0AA4 -> 11DE:0927 -> 07B8) puts each object at half its distance from the middle while the
//    picture is on, so the game's own pointer (half the 640x400 one) meets its hit box where the 640x400 picture shows
//    the object, the box twice the object's size there as before.
//  - The overview's rectangle (seg14C6:44CD) is the doubled view's, kept inside the overview.
//  - The arrow keys, which the map does not use, move the view (250 units a second; 125 on the game's own map), within
//    those limits, the picture on or not; not under a dialog.
//  - The wheel: the game's own map, one level out, further out (three panels across in the picture of two: the
//    planets at two thirds of their distances, map_px; the grid drawn here, map_grid_draw); about the pointer.
//  - + and - in Move Resources, Dock and Move: a click on the top row's arrows (arrows_click; the game's own keys do the
//    rest: F1..F8, C, D, A).
// The picture: each screen refresh the game's screen doubled, and in the panel wherever the screen still holds the
// game's own pass's pixel (of the latest frame or the one before) the 640x400 panel instead: the pointer, the dialogs
// and anything else drawn over the panel stay the game's.
struct MapBuild {
    const char *exe;
    Bit16u seg, objSeg;         // the map screen's code (frame, panel, overview), its objects' code
    Bit16u frame;               // the screen's frame function's entry (55 8B EC)
    Bit16u loop, after;         // the panel's call: its first instruction (cmp [si+174h],0), after its pop cx
    Bit16u updateRet;           // the update loop's return from an object's method (call far [bx+14h]; then add sp,4)
    Bit16u conv, convRet;       // the conversion's place after +0A/+0C are computed; 11DE:0927's return from it
    Bit16u grid[4];             // the grid's line calls: minor across, minor down, major across, major down
    Bit16u ovSize, ovLines;     // the overview's rectangle: before its half-sizes are read, before its lines
    Bit16u regCall;             // the registered objects' loop (seg14C6:449A): its call of each one's draw (call far [bx+4])
    Bit16u present;             // the frame's end, before the pointer and the copy to the screen (push [rec]; call far)
    Bit16u planetConv, fleetConv;   // the objects' kinds by their update method: a planet's (world - scroll), a fleet's
    Bit16u planetBox;           // the planet's conversion after its hit box is computed (cmp [si+2],69h)
    Bit16u fleetDone, fleetBox, fleetRet;   // the fleet's: its place computed; its box computed; its caller's return
    Bit16u viewPtr, held;       // DS: the view's near pointer; the held-key table (by scan code)
    Bit16u mouseX, mouseY;      // DS: the pointer (x 0..639, y 0..199)
    // a marker beside a planet (a squadron, a fleet's other ships, the other side's presence: seg11DE:23A0, its planet
    // at +10h): its update method; its offset from the planet (2361); after 2361's call; its box computed
    Bit16u markConv, markOffset, markPlaced, markBox;
    // the dialogs with a row of arrows (seg0C92 in ARMADA.EXE), by their mouse handlers (vtable +0Ch): Move Resources,
    // Dock, Move (a squadron's fighters to another planet)
    Bit16u dlgSeg, mrEvent, dockEvent, moveEvent;
    Bit16u qStart, qEnd, qHead, qTail, qSize;   // DS: the mouse's event queue (seg6A6C:0162 puts, 0180 takes)
};
const MapBuild kMapBuilds[] = {
    { "ARMADA.EXE", 0x14C6, 0x11DE, 0x2DD2, 0x306D, 0x3094, 0x0AA7, 0x07DD, 0x0939,
      { 0x074F, 0x0783, 0x07B7, 0x07EB }, 0x4554, 0x458A, 0x44C0, 0x311F, 0x07B8, 0x2892, 0x080A, 0x28B1, 0x28D5, 0x0B08, 0x76CA, 0x8E56, 0x8EFA, 0x8EFC,
      0x2390, 0x2361, 0x23EE, 0x2412, 0x0C92, 0x11F5, 0x18EC, 0x0998, 0x6C2C, 0x6C2E, 0x6C30, 0x6C32, 0x8ED8 },
    { "ARMADACD.EXE", 0x14C9, 0x11E1, 0x2DD2, 0x306D, 0x3094, 0x0AA7, 0x07DD, 0x0939,
      { 0x074F, 0x0783, 0x07B7, 0x07EB }, 0x4554, 0x458A, 0x44C0, 0x311F, 0x07B8, 0x2892, 0x080A, 0x28B1, 0x28D5, 0x0B08, 0x774A, 0x8ED6, 0x8F7A, 0x8F7C,
      0x2390, 0x2361, 0x23EE, 0x2412, 0x0C95, 0x11F5, 0x18EC, 0x0998, 0x6CB8, 0x6CBA, 0x6CBC, 0x6CBE, 0x8F58 },
};   // (Proving Grounds has no strategy map)
enum { kPX0 = 105, kPY0 = 15, kPW = 197, kPH = 137, kPCX = 203, kPCY = 83, kMW = 2 * kPW, kMH = 2 * kPH };
enum { kMapX0 = 2 * kPX0, kMapY0 = 2 * kPY0 };      // the doubled panel on the 640x400 screen
const double kPanPerMs = 0.25;  // the arrows' speed: world units a millisecond

const MapBuild *g_m;
bool g_mapCodeOk;
int g_mapPass = -1;             // 0..3 the quarters, 4 the game's own pass; -1 none
bool g_mapJumped;
bool g_mapMode;                 // the 640x400 picture is the map's now
std::vector<Bit8u> g_mapBg(kPW * kPH), g_mapComp[2], g_mapSnap[2], g_mapMask[2], g_mapPre(kPW * kPH), g_mapPost(kPW * kPH);
bool g_mapDiff;                 // a draw that is not the map's is running in the game's own pass (its pixels: the mask)
bool g_mapTail;                 // the game's own pass is done and the rest of the frame draws over the marker
int g_mapGen;                   // the newest of the two
bool g_mapHave[2];
double g_mapLastOwn = -1e9, g_mapPanAt = -1;
double g_mapPanX, g_mapPanY;    // the arrows' part units not yet moved
struct MapObj { PhysPt at; int kind; Bit8u f[12]; };   // an object, its kind (0 planet, 1 fleet, 2 other), its +02..+0D
std::set<Bit32u> g_mapKindsTold;
std::vector<MapObj> g_mapObjs;
Bit16u g_mapScroll[2], g_mapMouse[2];
Bit16u g_mapMouseSet[2];        // the pointer as the latest quarter put it (else the mouse's own interrupt moved it)
Bit16u g_mapOvHalf[2];
bool g_mapOvSet;
unsigned g_mapFrames;
Bit16u g_mapMarker;             // the sector record's +15Ch: the selection's marker (drawn in the panel routine), or 0
int g_mapLevel = 1;             // the wheel's: 0 the game's own map, 1 one level out (the default), 2 further out
double g_mapZoomAt = -1e9;      // the latest level change (a run of the wheel's turns is one step)
unsigned g_mapGridDone;         // further out, the grid drawn in this quarter: 1 the minor lines, 2 the major
int g_mapWheel;                 // the wheel's turn not yet taken (the frame's entry takes it: the quarters' scroll and
                                // pointer are the game's own again there)
double g_mapFrameAt = -1e9;     // the map screen's frame function's latest entry
bool g_mrOk;                    // the arrows' dialogs and the event queue are as known (+ and -)
std::vector<int> g_mrPending;   // + (1) and - (-1) not yet clicked

PhysPt map_view() { return ds_at(rd16l(ds_at(g_m->viewPtr))); }
PhysPt g_mapDS;                 // the game's DS, from the map's frame and the dialog's update (the keys and the wheel
                                // come between any two instructions: an interrupt's DS, maybe)
PhysPt map_view_in(PhysPt dsb) { return dsb + mem_readw(dsb + g_m->viewPtr); }

bool map_code_here() {
    const PhysPt c = (PhysPt)(Bit16u)(g_load + g_m->seg) << 4, o = (PhysPt)(Bit16u)(g_load + g_m->objSeg) << 4;
    if (mem_readb(c + g_m->frame) != 0x55 || mem_readw(c + g_m->frame + 1) != 0xEC8B) return false;
    if (mem_readd(c + g_m->loop) != 0x0174BC83 || mem_readb(c + g_m->loop + 4) != 0x00) return false;   // cmp [si+174h],0
    if (mem_readw(c + g_m->loop + 0x16) != 0xE80E || mem_readb(c + g_m->after - 1) != 0x59 ||
        mem_readw(c + g_m->after - 5) != 0xE80E) return false;     // push cs; call 066D ... push cs; call 449A; pop cx
    if (mem_readw(c + g_m->regCall) != 0x5FFF || mem_readb(c + g_m->regCall + 2) != 0x04) return false;   // call far [bx+4]
    if (mem_readw(c + g_m->present) != 0x36FF || mem_readb(c + g_m->present + 4) != 0x9A) return false;
    if (mem_readd(o + g_m->planetConv) != 0x56EC8B55 || mem_readd(o + g_m->fleetConv) != 0x56EC8B55) return false;
    // the boxes' first check (cmp word [si+2],69h) after each; the fleet's place: add ax,-8; mov [si+0Ch],ax; its caller
    if (mem_readd(o + g_m->planetBox) != 0x69027C83 || mem_readd(o + g_m->fleetBox) != 0x69027C83) return false;
    if (mem_readd(o + g_m->fleetDone - 6) != 0x89FFF805 || mem_readw(o + g_m->fleetDone - 2) != 0x0C44 ||
        mem_readw(o + g_m->fleetRet - 2) != 0x1FFF) return false;
    // the conversion: sub ax,[bx+44h]; mov [si+0Ch],ax; cmp word [si+1Eh],0
    if (mem_readd(o + g_m->conv - 6) != 0x8944472B || mem_readb(o + g_m->conv - 1) != 0x0C ||
        mem_readd(o + g_m->conv) != 0x001E7C83) return false;
    if (mem_readw(o + g_m->convRet - 2) != 0x1FFF) return false;
    // the marker's update; its offset (idx > 0: x - 12, y + (row - count/2) * 8; else x + 12, y + 8); after the offset's
    // call (add sp,0Ah; mov ax,[si+0Ah]; add ax,-3); its box (cmp word [si+2],69h)
    if (mem_readd(o + g_m->markConv) != 0x56EC8B55 || mem_readd(o + g_m->markOffset) != 0x56EC8B55 ||
        mem_readd(o + g_m->markOffset + 0x0B) != 0x000C7E83 || mem_readd(o + g_m->markOffset + 0x11) != 0x8B0C2C83 ||
        mem_readd(o + g_m->markOffset + 0x1E) != 0x0103E2C1 || mem_readd(o + g_m->markOffset + 0x25) != 0x830C0483 ||
        mem_readw(o + g_m->markOffset + 0x29) != 0x0805) return false;
    if (mem_readw(o + g_m->markPlaced - 3) != 0xC483 || mem_readd(o + g_m->markPlaced) != 0x050A448B ||
        mem_readw(o + g_m->markPlaced + 4) != 0xFFFD || mem_readd(o + g_m->markBox) != 0x69027C83) return false;
    for (int i = 0; i < 4; i++) if (mem_readb(c + g_m->grid[i]) != 0x9A || mem_readw(c + g_m->grid[i] + 1) != 0x0006) return false;
    if (mem_readd(c + g_m->ovSize) != 0x45BF0F66 || mem_readb(c + g_m->ovSize + 4) != 0x18) return false;
    return mem_readw(c + g_m->ovLines) == 0x7D6A;
}

// The arrows' dialogs' mouse handlers: a row's left arrow at x C7..CD and its right at CF..D5, rows 8 high from y 4Ch
// (Move Resources: its row's top in [bp-8]) or 6Eh (Dock, Move: [bp-6]); a check of each at its place
bool mr_code_here() {
    const PhysPt d = (PhysPt)(Bit16u)(g_load + g_m->dlgSeg) << 4;
    const PhysPt e = d + g_m->mrEvent;
    if (mem_readd(e) != 0x83EC8B55 || mem_readb(e + 0x10F) != 0xC7 || mem_readd(e + 0x110) != 0x004CF846) return false;
    if (mem_readd(e + 0x12F) != 0x00C7FF81 || mem_readd(e + 0x135) != 0x00CDFF81) return false;
    if (mem_readd(e + 0x172) != 0x00CFFF81 || mem_readd(e + 0x178) != 0x00D5FF81) return false;
    if (mem_readd(e + 0x143) != 0x05F8468B || mem_readw(e + 0x147) != 0x0008) return false;   // (mov ax,[bp-8]; add ax,8)
    const PhysPt k = d + g_m->dockEvent;     // (cmp di,C7h ... CDh, CFh ... D5h; mov word [bp-6],6Eh; add word [bp-6],8)
    if (mem_readd(k) != 0x83EC8B55 || mem_readd(k + 0x113) != 0x6EFA46C7 || mem_readd(k + 0x174) != 0x00C7FF81 ||
        mem_readd(k + 0x17A) != 0x00CDFF81 || mem_readd(k + 0x1D4) != 0x00CFFF81 || mem_readd(k + 0x1DA) != 0x00D5FF81 ||
        mem_readd(k + 0x241) != 0x08FA4683) return false;
    const PhysPt v = d + g_m->moveEvent;     // (cmp word [bp-2],C7h ...; the same rows)
    if (mem_readd(v) != 0x83EC8B55 || mem_readd(v + 0x122) != 0x6EFA46C7 || mem_readd(v + 0x183) != 0xC7FE7E81 ||
        mem_readd(v + 0x18D) != 0xCDFE7E81 || mem_readd(v + 0x222) != 0xCFFE7E81 || mem_readd(v + 0x22C) != 0xD5FE7E81) return false;
    return true;
}

bool map_wanted() { return g_m && g_mapCodeOk && wanted() && g_mapLevel >= 1 && vga.mode == M_VGA; }

// A world distance on the 640x400 screen at the map's level: one level out a unit is a pixel; further out (the user,
// 2026-11-23: "one last zoom out level--can really give a tactical view of the situation without making it too
// crowded": three of the game's panels across and down in the picture of two) two thirds of one, the floor of 2v/3
// taken of each place itself (the same for every object, so they keep their distances as the view moves)
int map_px(int v) { return g_mapLevel >= 2 ? (v >= 0 ? 2 * v / 3 : -((2 * -v + 2) / 3)) : v; }

// World units a 640x400 pixel at the level (the game's own map: half a unit)
double map_units() { return !map_wanted() ? 0.5 : g_mapLevel >= 2 ? 1.5 : 1.0; }

// The view's half-size in world units at the level (one level out, the game's panel; further out half as much again)
int map_half_w(int level) { return level >= 2 ? kPW * 3 / 2 : kPW; }
int map_half_h(int level) { return level >= 2 ? kPH * 3 / 2 : kPH; }

// A dialog over the map (view+2A4h: Move Resources' and the like; view+2ACh: the catalog's, the menu's): the arrows
// and the wheel leave the map alone then (the catalog's list takes Up and Down)
bool map_dialog() {
    const PhysPt view = map_view();
    return mem_readw(view + 0x2A4) || mem_readw(view + 0x2AC);
}

// The view's middle at a level (0 the game's own) for the view's own middle (cx, cy): within the sector
void map_clamp(PhysPt view, int &cx, int &cy, int level) {
    const int x0 = (Bit16s)mem_readw(view + 0x46), x1 = (Bit16s)mem_readw(view + 0x48);
    const int y0 = (Bit16s)mem_readw(view + 0x4A), y1 = (Bit16s)mem_readw(view + 0x4C);
    if (level <= 0) {
        cx = cx < x0 ? x0 : cx > x1 ? x1 : cx;
        cy = cy < y0 ? y0 : cy > y1 ? y1 : cy;
        return;
    }
    const int hw = map_half_w(level), hh = map_half_h(level);
    const int left = x0 - kPCX + kPX0, right = x1 + (kPX0 + kPW - kPCX), top = y0 - kPCY + kPY0, bottom = y1 + (kPY0 + kPH - kPCY);
    cx = left + hw > right - hw ? (left + right) / 2 : std::max(left + hw, std::min(right - hw, cx));
    cy = top + hh > bottom - hh ? (top + bottom) / 2 : std::max(top + hh, std::min(bottom - hh, cy));
}

void arrows_click();

// The wheel's turn, at the frame's entry: a level in or out, about the pointer (the world place under it stays under
// it: the middle moves by the pointer's offset times the change in units a pixel)
void map_zoom(bool in) {
    g_mapWheel = 0;
    const PhysPt view = map_view();
    const int to = g_mapLevel + (in ? -1 : 1);
    if (to < 0 || to > 2 || !wanted() || map_dialog()) return;
    const int px = (Bit16s)mem_readw(ds_at(g_m->mouseX)), py = 2 * (Bit16s)mem_readw(ds_at(g_m->mouseY));
    int ox = 0, oy = 0;
    if (px >= kMapX0 && px < kMapX0 + kMW && py >= kMapY0 && py < kMapY0 + kMH) {
        ox = px - (kMapX0 + kPW);
        oy = py - (kMapY0 + kPH);
    }
    const double u0 = map_units();
    const int was = g_mapLevel;
    g_mapLevel = to;
    const double u1 = map_units();
    int cx = (Bit16s)mem_readw(view + 0x42) + kPCX, cy = (Bit16s)mem_readw(view + 0x44) + kPCY;
    cx += (int)floor(ox * (u0 - u1) + 0.5);
    cy += (int)floor(oy * (u0 - u1) + 0.5);
    map_clamp(view, cx, cy, to);
    mem_writew(view + 0x42, (Bit16u)(cx - kPCX));
    mem_writew(view + 0x44, (Bit16u)(cy - kPCY));
    mem_writew(view + 0x52, 0);         // (the game's own glide to a place, if one was going)
    g_mapHave[0] = g_mapHave[1] = false;    // (the new level's picture from its next frame)
    g_mapZoomAt = PIC_FullIndex();
    static const char *const name[3] = { "the game's own", "one level out", "further out" };
    wclog(1, "Armada map: %s (from %s; the middle %d,%d; the pointer %d,%d)", name[to], name[was], cx, cy, px, py);
}

// At the frame function's entry (the picture on or not): the wheel's turn, the arrows' move, and the game's scroll put
// where the doubled view is
void map_frame() {
    const double now = PIC_FullIndex();
    g_mapFrameAt = now;
    g_mapDS = ds_at(0);
    if (g_mapWheel) map_zoom(g_mapWheel > 0);
    if (g_mrOk && !g_mrPending.empty()) arrows_click();
    const PhysPt view = map_view();
    int cx = (Bit16s)mem_readw(view + 0x42) + kPCX, cy = (Bit16s)mem_readw(view + 0x44) + kPCY;
    const int wasX = cx, wasY = cy;
    const PhysPt held = ds_at(g_m->held);
    const bool free = !map_dialog();
    const int ax = free ? (mem_readb(held + 0x4D) == 1) - (mem_readb(held + 0x4B) == 1) : 0;
    const int ay = free ? (mem_readb(held + 0x50) == 1) - (mem_readb(held + 0x48) == 1) : 0;
    if ((ax || ay) && g_mapPanAt >= 0) {
        const double dt = std::min(now - g_mapPanAt, 100.0);
        const double speed = kPanPerMs * map_units();   // (the same on the screen at every level)
        g_mapPanX += ax * speed * dt;
        g_mapPanY += ay * speed * dt;
        const int mx = (int)g_mapPanX, my = (int)g_mapPanY;
        g_mapPanX -= mx;
        g_mapPanY -= my;
        cx += mx;
        cy += my;
        mem_writew(view + 0x52, 0);     // (the game's own glide to a place, if one was going: the arrows win)
    } else if (!ax && !ay) {
        g_mapPanX = g_mapPanY = 0;
    }
    g_mapPanAt = now;
    if (map_wanted()) map_clamp(view, cx, cy, g_mapLevel);          // (out: the view's limits at its level)
    else if (cx != wasX || cy != wasY) map_clamp(view, cx, cy, 0);  // (the game's own map: its own, when moved)
    if (cx != wasX || cy != wasY) {
        mem_writew(view + 0x42, (Bit16u)(cx - kPCX));
        mem_writew(view + 0x44, (Bit16u)(cy - kPCY));
    }
}

// The objects' screen places for the quarter whose scroll is (sx, sy), each where the game itself puts it: a planet as
// seg11DE:07B8 sets it (its hit box too, its calls aside), a fleet as 2892 does (its planet's place + 12,-8: beside it,
// as the game draws it), a marker beside a planet (seg11DE:23A0: its planet at +10h) at its own offset from that
// planet; anything else from the game's own update's place (at half the distance from the middle while the picture is
// on) mapped into the quarter
// The object's update method (load-relative segment, offset)
void map_update_of(PhysPt o, Bit16u &seg, Bit16u &off) {
    const PhysPt vt = ds_at(mem_readw(o));
    seg = (Bit16u)(mem_readw(vt + 2) - g_load);
    off = mem_readw(vt);
}

// A planet the map keeps (its kind 0 entry), or NULL
const MapObj *map_planet(PhysPt at) {
    for (size_t k = 0; k < g_mapObjs.size(); k++) if (g_mapObjs[k].at == at && g_mapObjs[k].kind == 0) return &g_mapObjs[k];
    return NULL;
}

// An object drawn beside a planet: the planet and the object's offset from it in game pixels, as the game itself sets
// it: a fleet (2892) at 12,-8; a marker (23A0, its planet at +10h: a squadron, the other side's presence) by its index
// +14h, its row +16h and the planet's count +40h (2361); anything else of the map's with a planet at +10h at the offset
// the game's own update gave it
bool map_beside(const MapObj &m, PhysPt &planet, int &dx, int &dy) {
    const PhysPt o = m.at;
    if (m.kind == 1) {
        planet = ds_at(mem_readw(o + 0x12));
        dx = 12; dy = -8;
        return true;
    }
    if (m.kind != 2) return false;
    planet = ds_at(mem_readw(o + 0x10));
    const MapObj *p = map_planet(planet);
    if (!p) return false;
    Bit16u useg, uoff;
    map_update_of(o, useg, uoff);
    if (useg == g_m->objSeg && uoff == g_m->markConv) {
        const int idx = (Bit16s)mem_readw(o + 0x14), row = (Bit16s)mem_readw(o + 0x16), n = (Bit16s)mem_readw(planet + 0x40);
        dx = idx > 0 ? -12 : 12;
        dy = idx > 0 ? (Bit16s)(Bit16u)((row - (n >> 1)) << 3) : 8;
        return true;
    }
    dx = (Bit16s)(m.f[8] | m.f[9] << 8) - (Bit16s)(p->f[8] | p->f[9] << 8);
    dy = (Bit16s)(m.f[10] | m.f[11] << 8) - (Bit16s)(p->f[10] | p->f[11] << 8);
    return true;
}

// A planet's world place (+10h, +12h) as a place in quarter q's panel (the game's 320x200 terms): its 640x400 place
// (the view's middle cx, cy at the panel's middle, distances by map_px) less the quarter's corner
void map_planet_in(PhysPt o, int q, int cx, int cy, int &a, int &b) {
    a = kPX0 + kPW + map_px((Bit16s)mem_readw(o + 0x10)) - map_px(cx) - (q & 1) * kPW;
    b = kPY0 + kPH + map_px((Bit16s)mem_readw(o + 0x12)) - map_px(cy) - (q >> 1) * kPH;
}

void map_objects_at(int q, int cx, int cy) {
    for (int pass = 0; pass < 3; pass++) {
        for (size_t i = 0; i < g_mapObjs.size(); i++) {
            if (g_mapObjs[i].kind != pass) continue;
            const PhysPt o = g_mapObjs[i].at;
            int a, b;
            if (pass >= 1) {
                // beside its planet (put in this quarter already: the planets go first), at the game's own offset
                PhysPt planet;
                int dx, dy;
                if (map_beside(g_mapObjs[i], planet, dx, dy)) {
                    mem_writew(o + 0x0A, (Bit16u)((Bit16s)mem_readw(planet + 0x0A) + dx));
                    mem_writew(o + 0x0C, (Bit16u)((Bit16s)mem_readw(planet + 0x0C) + dy));
                    continue;
                }
                const int a0 = (Bit16s)(g_mapObjs[i].f[8] | g_mapObjs[i].f[9] << 8), b0 = (Bit16s)(g_mapObjs[i].f[10] | g_mapObjs[i].f[11] << 8);
                const int X = g_mapMode ? 2 * a0 : kMapX0 + kPW + map_px(a0 - kPCX + cx) - map_px(cx);
                const int Y = g_mapMode ? 2 * b0 : kMapY0 + kPH + map_px(b0 - kPCY + cy) - map_px(cy);
                mem_writew(o + 0x0A, (Bit16u)(kPX0 + X - kMapX0 - (q & 1) * kPW));
                mem_writew(o + 0x0C, (Bit16u)(kPY0 + Y - kMapY0 - (q >> 1) * kPH));
                continue;
            }
            map_planet_in(o, q, cx, cy, a, b);
            mem_writew(o + 0x0A, (Bit16u)a);
            mem_writew(o + 0x0C, (Bit16u)b);
            if (!mem_readw(o + 0x1E)) {
                mem_writew(o + 0x02, 0);
                mem_writew(o + 0x04, 0);
                continue;
            }
            int l = a - 5, r = a + 5, t = b - 5, d = b + 5;
            if (l < kPX0 && r > kPX0) l = kPX0;
            if (r > kPX0 + kPW - 1 && l < kPX0 + kPW - 1) r = kPX0 + kPW - 1;
            if (t < kPY0 && d > kPY0) t = kPY0;
            if (d > kPY0 + kPH - 1 && t < kPY0 + kPH - 1) d = kPY0 + kPH - 1;
            if (!(l >= kPX0 && r <= kPX0 + kPW - 1 && t >= kPY0 && d <= kPY0 + kPH - 1) &&
                l >= 0x50 && r <= 0x146 && t >= -10 && d <= 0xB0) {
                l = t = r = d = -1;     // (near the panel, not in it: no box)
            }
            mem_writew(o + 0x02, (Bit16u)l);
            mem_writew(o + 0x04, (Bit16u)t);
            mem_writew(o + 0x06, (Bit16u)r);
            mem_writew(o + 0x08, (Bit16u)d);
        }
    }
}

// An object to put in each quarter (once), its kind by its update method
void map_keep_object(Bit16u near) {
    if (!near) return;
    const PhysPt at = ds_at(near);
    for (size_t i = 0; i < g_mapObjs.size(); i++) if (g_mapObjs[i].at == at) return;
    const PhysPt vt = ds_at(mem_readw(at));
    const Bit16u useg = (Bit16u)(mem_readw(vt + 2) - g_load), uoff = mem_readw(vt);
    MapObj m;
    m.at = at;
    m.kind = useg != g_m->objSeg ? 2 : uoff == g_m->planetConv ? 0 : uoff == g_m->fleetConv ? 1 : 2;
    if (m.kind == 2 && g_mapKindsTold.insert((Bit32u)useg << 16 | uoff).second) {
        wclog(1, "Armada map: an object of another kind (update %04X:%04X) placed from its own place", useg, uoff);
    }
    for (int k = 0; k < 12; k++) m.f[k] = mem_readb(at + 2 + k);
    g_mapObjs.push_back(m);
}

// The mouse's interrupt moved the pointer while a quarter had it (it writes the game's +8EFA/8EFC itself): that place
// is the real one now (put back after the quarters, not the one from before them: a move then was lost till the next)
void map_mouse_moved() {
    const Bit16u x = mem_readw(ds_at(g_m->mouseX)), y = mem_readw(ds_at(g_m->mouseY));
    if (x != g_mapMouseSet[0] || y != g_mapMouseSet[1]) { g_mapMouse[0] = x; g_mapMouse[1] = y; }
}

void map_quarter(int q) {
    const PhysPt view = map_view();
    const int cx = (Bit16s)g_mapScroll[0] + kPCX, cy = (Bit16s)g_mapScroll[1] + kPCY;
    const int sx = cx - kPW + (q & 1) * kPW - kPX0, sy = cy - kPH + (q >> 1) * kPH - kPY0;
    mem_writew(view + 0x42, (Bit16u)sx);
    mem_writew(view + 0x44, (Bit16u)sy);
    map_objects_at(q, cx, cy);
    g_mapGridDone = 0;
    // the pointer in the quarter's terms (it is the 640x400 one: x in 640ths, y in 200ths, as the game keeps it)
    map_mouse_moved();
    const int px = (Bit16s)g_mapMouse[0], py = 2 * (Bit16s)g_mapMouse[1];
    g_mapMouseSet[0] = (Bit16u)(2 * (kPX0 + px - kMapX0 - (q & 1) * kPW));
    g_mapMouseSet[1] = (Bit16u)(kPY0 + py - kMapY0 - (q >> 1) * kPH);
    mem_writew(ds_at(g_m->mouseX), g_mapMouseSet[0]);
    mem_writew(ds_at(g_m->mouseY), g_mapMouseSet[1]);
}

void map_panel_read(std::vector<Bit8u> &to, int stride, int x0, int y0) {
    const Bitmap b = bitmap();
    for (int y = 0; y < kPH; y++) lin_read(b.row[kPY0 + y] + kPX0, &to[(y0 + y) * stride + x0], kPW);
}

void map_panel_write(const std::vector<Bit8u> &from) {
    const Bitmap b = bitmap();
    for (int y = 0; y < kPH; y++) lin_write(b.row[kPY0 + y] + kPX0, &from[y * kPW], kPW);
}

void map_present();

// At the panel's call (the frame's first arrival): the quarters begin
void map_loop() {
    if (g_mapJumped) { g_mapJumped = false; return; }
    if (g_mapTail) map_present();       // (a frame that ended another way: its panel put back all the same)
    g_mapPass = -1;
    if (!map_wanted()) return;
    const Bitmap b = bitmap();
    if (!b.row[0]) return;
    for (int g = 0; g < 2; g++) {
        if (g_mapComp[g].empty()) { g_mapComp[g].assign(kMW * kMH, 0); g_mapSnap[g].assign(kPW * kPH, 0); g_mapMask[g].assign(kPW * kPH, 0); }
    }
    map_panel_read(g_mapBg, kPW, 0, 0);
    const PhysPt view = map_view();
    g_mapScroll[0] = mem_readw(view + 0x42);
    g_mapScroll[1] = mem_readw(view + 0x44);
    g_mapObjs.clear();
    g_mapMarker = 0;
    if ((Bit16s)mem_readw(ds_at((Bit16u)(reg_si + 0x174))) >= 0) {
        const Bit16u rec = (Bit16u)(mem_readw(ds_at((Bit16u)(reg_si + 0x174))) * 0x185 + mem_readw(ds_at((Bit16u)(reg_si + 0x176))));
        g_mapMarker = mem_readw(ds_at((Bit16u)(rec + 0x15C)));
    }
    const int n = (Bit16s)mem_readw(view + 0x6C);
    for (int i = 0; i < n && i < 256; i++) map_keep_object(mem_readw(view + 0x70 + 2 * i));
    const Bit16u cnt = mem_readw(view + 0x288);
    const PhysPt list = ((PhysPt)mem_readw(view + 0x28C) << 4) + mem_readw(view + 0x28A);
    for (int i = 0; i < cnt && i < 256; i++) {
        const Bit16u obj = mem_readw(list + 2 * i);
        const PhysPt vt = ds_at(mem_readw(ds_at(obj)));
        if ((Bit16u)(mem_readw(vt + 6) - g_load) == g_m->objSeg) map_keep_object(obj);   // (the map's own draws)
    }
    map_keep_object(g_mapMarker);
    g_mapMouse[0] = g_mapMouseSet[0] = mem_readw(ds_at(g_m->mouseX));
    g_mapMouse[1] = g_mapMouseSet[1] = mem_readw(ds_at(g_m->mouseY));
    g_mapPass = 0;
    map_quarter(0);
}

// After the panel's call
void map_after() {
    g_mapJumped = false;
    if (g_mapPass < 0) return;
    const int next = 1 - g_mapGen;
    if (g_mapPass <= 3) {
        map_panel_read(g_mapComp[next], kMW, (g_mapPass & 1) * kPW, (g_mapPass >> 1) * kPH);
        map_panel_write(g_mapBg);
        if (g_mapPass < 3) {
            map_quarter(++g_mapPass);
        } else {
            const PhysPt view = map_view();
            mem_writew(view + 0x42, g_mapScroll[0]);
            mem_writew(view + 0x44, g_mapScroll[1]);
            for (size_t i = 0; i < g_mapObjs.size(); i++) {
                for (int k = 0; k < 12; k++) mem_writeb(g_mapObjs[i].at + 2 + k, g_mapObjs[i].f[k]);
            }
            map_mouse_moved();
            mem_writew(ds_at(g_m->mouseX), g_mapMouse[0]);
            mem_writew(ds_at(g_m->mouseY), g_mapMouse[1]);
            std::fill(g_mapMask[next].begin(), g_mapMask[next].end(), 0);
            g_mapDiff = false;
            g_mapPass = 4;
        }
        reg_eip = g_m->loop;            // (the panel again: the next quarter, or the game's own)
        g_mapJumped = true;
        return;
    }
    // the game's own panel kept; the rest of the frame (dialogs, the widgets) then draws over the marker colour, so that
    // every pixel it writes is marked, a dialog's black over the map's black too (map_present puts the panel back)
    map_panel_read(g_mapSnap[next], kPW, 0, 0);
    g_mapPost.assign(kPW * kPH, kMarker);
    map_panel_write(g_mapPost);
    g_mapTail = true;
    g_mapPass = -1;
    if (++g_mapFrames == 1) wclog(1, "Armada: the strategy map's first frame at 640x400 (%d objects)", (int)g_mapObjs.size());
    // WCARMHIRESDEBUG: every 3 s the objects in the doubled view, where the 640x400 picture has them (the click rigs')
    static double told = -1e9;
    if (getenv("WCARMHIRESDEBUG") && PIC_FullIndex() - told > 3000.0) {
        told = PIC_FullIndex();
        const PhysPt view = map_view();
        const int cx = (Bit16s)mem_readw(view + 0x42) + kPCX, cy = (Bit16s)mem_readw(view + 0x44) + kPCY;
        std::string line, more;
        const auto planetXY = [&](PhysPt o, int &X, int &Y) {
            X = kMapX0 + kPW + map_px((Bit16s)mem_readw(o + 0x10)) - map_px(cx);
            Y = kMapY0 + kPH + map_px((Bit16s)mem_readw(o + 0x12)) - map_px(cy);
        };
        for (size_t i = 0; i < g_mapObjs.size(); i++) {
            const PhysPt o = g_mapObjs[i].at;
            int X, Y;
            if (g_mapObjs[i].kind == 0) {
                if (!mem_readw(o + 0x1E)) continue;
                planetXY(o, X, Y);
            } else {
                PhysPt planet;
                int dx, dy;
                if (!map_beside(g_mapObjs[i], planet, dx, dy) || !map_planet(planet)) continue;
                planetXY(planet, X, Y);
                X += dx;
                Y += dy;
            }
            if (X < kMapX0 || X >= kMapX0 + kMW || Y < kMapY0 || Y >= kMapY0 + kMH) continue;
            char b[48];
            snprintf(b, sizeof(b), " %X@%d,%d", (unsigned)(o - SegPhys(ds)), X, Y);
            (g_mapObjs[i].kind == 0 ? line : more) += b;
            if (g_mapObjs[i].kind) more += g_mapObjs[i].kind == 1 ? "F" : "M";
        }
        wclog(1, "Armada map: middle %d,%d; objects (640x400):%s; beside them:%s", cx, cy, line.c_str(), more.c_str());
        // the registered objects (what seg14C6:449A draws: view+288h, a count and a far list of near pointers), each
        // with its methods +0 (the update's) and +4 (the draw), as load-relative seg:off
        const Bit16u cnt = mem_readw(view + 0x288);
        const PhysPt list = ((PhysPt)mem_readw(view + 0x28C) << 4) + mem_readw(view + 0x28A);
        std::string reg;
        for (int i = 0; i < cnt && i < 64; i++) {
            const Bit16u obj = mem_readw(list + 2 * i);
            const PhysPt vt = ds_at(mem_readw(ds_at(obj)));
            char b[96];
            snprintf(b, sizeof(b), " %X[%04X:%04X %04X:%04X @%d,%d]", obj, (Bit16u)(mem_readw(vt + 2) - g_load), mem_readw(vt),
                     (Bit16u)(mem_readw(vt + 6) - g_load), mem_readw(vt + 4), (Bit16s)mem_readw(ds_at(obj) + 0xA),
                     (Bit16s)mem_readw(ds_at(obj) + 0xC));
            reg += b;
        }
        wclog(1, "Armada map: registered %u:%s", (unsigned)cnt, reg.c_str());
        if (g_mapMarker) {
            const PhysPt mk = ds_at(g_mapMarker), vt = ds_at(mem_readw(mk));
            wclog(1, "Armada map: marker %X [%04X:%04X %04X:%04X %04X:%04X] @%d,%d +10=%X +12=%X", g_mapMarker,
                  (Bit16u)(mem_readw(vt + 2) - g_load), mem_readw(vt), (Bit16u)(mem_readw(vt + 6) - g_load), mem_readw(vt + 4),
                  (Bit16u)(mem_readw(vt + 10) - g_load), mem_readw(vt + 8), (Bit16s)mem_readw(mk + 0xA), (Bit16s)mem_readw(mk + 0xC),
                  mem_readw(mk + 0x10), mem_readw(mk + 0x12));
        }
    }
}

// The frame's end, before the pointer and the copy to the screen: what the rest of the frame wrote over the panel is
// marked, the panel is the frame's own again, and the frame's picture is the newest
void map_present() {
    if (!g_mapTail) return;
    g_mapTail = false;
    const int next = 1 - g_mapGen;
    map_panel_read(g_mapPost, kPW, 0, 0);
    std::vector<Bit8u> &m = g_mapMask[next];
    for (int i = 0; i < kPW * kPH; i++) {
        if (g_mapPost[i] != kMarker) m[i] = 1;
        else g_mapPost[i] = g_mapSnap[next][i];
    }
    map_panel_write(g_mapPost);
    g_mapHave[next] = true;
    g_mapGen = next;
    g_mapLastOwn = PIC_FullIndex();
}

// Further out the grid is drawn here, the game's own line calls skipped (they reach only a game's panel of the world
// a quarter): a line every 30 units in the minor colour and every 120 in the major's, 20 and 80 pixels apart on the
// screen as at the other levels, each at a world place of the game's own lines; at the first of each kind's calls in
// a quarter (the game draws the minor ones first, over the panel's background), across the whole panel as the game's
void map_grid_draw(bool major, Bit8u colour) {
    const Bitmap bm = bitmap();
    if (!bm.row[0]) return;
    const int q = g_mapPass, cx = (Bit16s)g_mapScroll[0] + kPCX, cy = (Bit16s)g_mapScroll[1] + kPCY;
    const int every = major ? 120 : 30;
    std::vector<Bit8u> line(kPW, colour);
    for (int down = 0; down < 2; down++) {
        const int c = down ? cx : cy, phase = down ? 25 : 15, half = down ? kPW : kPH;
        const int from = c - 2 * half - every, to = c + 2 * half + every;
        for (int w = from - ((from - phase) % every + every) % every; w <= to; w += every) {
            if (down) {
                const int x = kPX0 + kPW + map_px(w) - map_px(cx) - (q & 1) * kPW;
                if (x < kPX0 || x >= kPX0 + kPW) continue;
                for (int y = kPY0; y < kPY0 + kPH; y++) lin_write(bm.row[y] + x, &colour, 1);
            } else {
                const int y = kPY0 + kPH + map_px(w) - map_px(cy) - (q >> 1) * kPH;
                if (y < kPY0 || y >= kPY0 + kPH) continue;
                lin_write(bm.row[y] + kPX0, &line[0], kPW);
            }
        }
    }
}

// The grid's line call in a quarter: one level out every other line kept (minor every 20 units, major every 80, in
// the world); further out none (map_grid_draw)
void map_grid(int which) {
    if (g_mapPass < 0 || g_mapPass > 3) return;
    const PhysPt sp = SegPhys(ss) + reg_sp;     // (rec, x0, y0, x1, y1, colour)
    if (g_mapLevel >= 2) {
        const unsigned kind = which >= 2 ? 2 : 1;
        if (!(g_mapGridDone & kind)) {
            g_mapGridDone |= kind;
            map_grid_draw(kind == 2, (Bit8u)mem_readw(sp + 0x0A));
        }
        reg_eip += 5;                   // (past the call; the caller pops)
        return;
    }
    const PhysPt view = map_view();
    const bool across = which == 0 || which == 2;
    const int world = across ? (Bit16s)mem_readw(sp + 4) + (Bit16s)mem_readw(view + 0x44)
                             : (Bit16s)mem_readw(sp + 2) + (Bit16s)mem_readw(view + 0x42);
    const int phase = across ? 15 : 25;         // (the major lines' place: the panel's corner, 105,15, mod 40)
    const int every = which >= 2 ? 80 : 20;
    if ((((world - phase) % every) + every) % every != 0) reg_eip += 5;     // (past the call; the caller pops)
}

// While the picture is on, the game's own update puts each planet at half its distance from the middle (map_conv); its
// fleet then goes at half its offset (12,-8 game pixels: 6,-4), where the 640x400 picture draws it beside its planet,
// and the hit boxes are what the picture shows: a planet's +-3 (its circle, 12 pixels across on the 640x400 screen),
// a fleet's +-2 (its icon).  The game's own +-5 and +-3 at half the offsets overlapped: a click on a fleet took its
// planet.  (The user, 2026-11-23: "I always remebmer seeing ships and carriers right next to a planet")  A marker
// beside a planet (seg11DE:23A0: a squadron of fighters left of it, a column 8 apart; the other side's presence below
// right) the same: half its offset (2361's -12 or +12 across, its rows 8 apart: 4) and a box of +-2.  Its offset was
// left whole at first: the user's Phantom drawn 12 pixels left of its planet answered a click 24 to the left ("the
// player must click most of the way towards the destination nav point to select the phantom at the source").
PhysPt g_mapConvObj;            // the planet map_conv has just put (its box: map_planet_box)
PhysPt g_mapMarkObj;            // the marker map_mark has just put (its box)
PhysPt g_mapFleetObj;           // the fleet map_fleet has just put (its box)
std::set<PhysPt> g_mapHalved;   // the planets whose place now is the halved one (map_conv's), not the game's own

bool map_from(Bit16u ret) {
    const PhysPt bp = SegPhys(ss) + reg_bp;
    return mem_readw(bp + 2) == ret && (Bit16u)(mem_readw(bp + 4) - g_load) == g_m->objSeg;
}

void map_set_box(PhysPt o, int r) {
    const int a = (Bit16s)mem_readw(o + 0x0A), b = (Bit16s)mem_readw(o + 0x0C);
    mem_writew(o + 0x02, (Bit16u)(a - r));
    mem_writew(o + 0x06, (Bit16u)(a + r));
    mem_writew(o + 0x04, (Bit16u)(b - r));
    mem_writew(o + 0x08, (Bit16u)(b + r));
}

void map_planet_box() {
    const PhysPt o = ds_at((Bit16u)reg_si);
    if (o != g_mapConvObj) return;
    g_mapConvObj = 0;
    map_set_box(o, 3);
}

// The fleet's place (2892: its planet's + 12,-8) and its box, while its planet is at its halved place
void map_fleet(bool box) {
    if (g_mapPass >= 0) return;
    const PhysPt o = ds_at((Bit16u)reg_si);
    if (box) {
        if (o == g_mapFleetObj) map_set_box(o, 2);
        g_mapFleetObj = 0;
        return;
    }
    g_mapFleetObj = 0;
    if (!map_from(g_m->fleetRet) || !g_mapHalved.count(ds_at(mem_readw(o + 0x12)))) return;
    mem_writew(o + 0x0A, (Bit16u)((Bit16s)mem_readw(o + 0x0A) - 6));
    mem_writew(o + 0x0C, (Bit16u)((Bit16s)mem_readw(o + 0x0C) + 4));
    g_mapFleetObj = o;
}

// A marker's place (23A0: its planet's + 2361's offset, just computed) and its box, while its planet is at its halved
// place: half the offset (12 and multiples of 8: exact)
void map_mark(bool box) {
    if (g_mapPass >= 0) return;
    const PhysPt o = ds_at((Bit16u)reg_si);
    if (box) {
        if (o == g_mapMarkObj) map_set_box(o, 2);
        g_mapMarkObj = 0;
        return;
    }
    g_mapMarkObj = 0;
    const PhysPt planet = ds_at(mem_readw(o + 0x10));
    if (!g_mapHalved.count(planet)) return;
    const int px = (Bit16s)mem_readw(planet + 0x0A), py = (Bit16s)mem_readw(planet + 0x0C);
    const int dx = (Bit16s)mem_readw(o + 0x0A) - px, dy = (Bit16s)mem_readw(o + 0x0C) - py;
    mem_writew(o + 0x0A, (Bit16u)(px + dx / 2));
    mem_writew(o + 0x0C, (Bit16u)(py + dy / 2));
    g_mapMarkObj = o;
}

// The registered objects' draws: in a quarter only the map's own (planets, fleets), not the overview and the buttons;
// in the game's own pass each other draw's pixels in the panel are marked (the BEGIN and DONE buttons, the map's
// pointer): the picture shows the game's own there
void map_reg_call() {
    if (g_mapPass < 0 || g_mapPass > 4) return;
    const PhysPt vt = ds_at((Bit16u)reg_bx);
    if ((Bit16u)(mem_readw(vt + 6) - g_load) == g_m->objSeg) return;
    if (g_mapPass <= 3) {
        reg_eip += 3;                   // (past the call; the caller pops)
        return;
    }
    // (every pixel it writes, a black fill over black too: the panel is the marker colour while it draws, then what it
    // left alone is put back)
    map_panel_read(g_mapPre, kPW, 0, 0);
    g_mapPost.assign(kPW * kPH, kMarker);
    map_panel_write(g_mapPost);
    g_mapDiff = true;
}

void map_reg_ret() {
    if (!g_mapDiff) return;
    g_mapDiff = false;
    map_panel_read(g_mapPost, kPW, 0, 0);
    std::vector<Bit8u> &m = g_mapMask[1 - g_mapGen];
    bool any = false;
    for (int i = 0; i < kPW * kPH; i++) {
        if (g_mapPost[i] != kMarker) { m[i] = 1; any = true; }
        else g_mapPost[i] = g_mapPre[i];
    }
    if (any) map_panel_write(g_mapPost);
    else map_panel_write(g_mapPre);
}

// The overview's rectangle: the doubled view's half-sizes for its computation, the result kept inside the overview
void map_overview(bool lines) {
    // (drawn in the game's own pass, 4: the quarters skip it; it was gated off there too at first, so the rectangle
    // stayed the game's own size until 2026-11-23)
    if (!g_mapMode || (g_mapPass >= 0 && g_mapPass <= 3)) {
        if (lines && g_mapOvSet) { g_mapOvSet = false; }
        return;
    }
    const PhysPt di = ds_at((Bit16u)reg_di);
    if (!lines) {
        g_mapOvHalf[0] = mem_readw(di + 0x18);
        g_mapOvHalf[1] = mem_readw(di + 0x1A);
        const int k = g_mapLevel >= 2 ? 3 : 2;    // (the view's size in the game's panels across)
        mem_writew(di + 0x18, (Bit16u)(k * (Bit16s)g_mapOvHalf[0]));
        mem_writew(di + 0x1A, (Bit16u)(k * (Bit16s)g_mapOvHalf[1]));
        g_mapOvSet = true;
        return;
    }
    if (!g_mapOvSet) return;
    g_mapOvSet = false;
    mem_writew(di + 0x18, g_mapOvHalf[0]);
    mem_writew(di + 0x1A, g_mapOvHalf[1]);
    const struct { int off, lo, hi; } f[4] = { { 0x20, 0x13, 0x56 }, { 0x28, 0x13, 0x56 }, { 0x24, 0x64, 0x98 }, { 0x2C, 0x64, 0x98 } };
    for (int i = 0; i < 4; i++) {
        const Bit32s v = (Bit32s)mem_readd(di + f[i].off);
        mem_writed(di + f[i].off, (Bit32u)(v < f[i].lo ? f[i].lo : v > f[i].hi ? f[i].hi : v));
    }
}

// A screen refresh's 640x400 picture while the map's is on: the game's screen doubled; in the panel, where the screen
// has the game's own pass's pixel (the newest frame's, else the one before: the screen may show either), the doubled
// view's 2x2 there
void map_compose() {
    const Bit8u *scr = vga.fastmem;
    const int g0 = g_mapGen, g1 = 1 - g_mapGen;
    for (int y = 0; y < H; y++) {
        Bit8u *o0 = &g_out[2 * y * FW], *o1 = o0 + FW;
        const bool rowIn = y >= kPY0 && y < kPY0 + kPH;
        for (int x = 0; x < W; x++) {
            const Bit8u v = scr[y * W + x];
            if (rowIn && x >= kPX0 && x < kPX0 + kPW) {
                const int p = (y - kPY0) * kPW + (x - kPX0);
                const std::vector<Bit8u> *c = NULL;
                if (g_mapHave[g0] && g_mapSnap[g0][p] == v) c = g_mapMask[g0][p] ? NULL : &g_mapComp[g0];
                else if (g_mapHave[g1] && g_mapSnap[g1][p] == v) c = g_mapMask[g1][p] ? NULL : &g_mapComp[g1];
                if (c) {
                    const int u = 2 * (x - kPX0), w = 2 * (y - kPY0);
                    const Bit8u *f0 = &(*c)[w * kMW + u], *f1 = f0 + kMW;
                    o0[2 * x] = f0[0]; o0[2 * x + 1] = f0[1];
                    o1[2 * x] = f1[0]; o1[2 * x + 1] = f1[1];
                    continue;
                }
            }
            o0[2 * x] = o0[2 * x + 1] = o1[2 * x] = o1[2 * x + 1] = v;
        }
    }
}

// The conversion's place (+0A/+0C just computed): from the map's update loop, while the picture is on, at half the
// distance from the middle, where the 640x400 picture has the object (its pixel there, halved: the game's pointer)
void map_conv() {
    if (g_mapPass >= 0) return;
    const PhysPt o = ds_at((Bit16u)reg_si);
    const PhysPt bp = SegPhys(ss) + reg_bp;
    const PhysPt bp0 = SegPhys(ss) + mem_readw(bp);
    if (!g_mapMode || mem_readw(bp + 2) != g_m->convRet || (Bit16u)(mem_readw(bp + 4) - g_load) != g_m->objSeg ||
        mem_readw(bp0 + 2) != g_m->updateRet || (Bit16u)(mem_readw(bp0 + 4) - g_load) != g_m->seg) {
        if (!g_mapHalved.empty()) g_mapHalved.erase(o);     // (the game's own place: its fleet and markers' too)
        return;
    }
    // the object's 640x400 place: kMapX0 + (its place in the doubled view) = kMapX0 + a - 6, kMapY0 + b + 54
    // (a place a on the game's panel is the doubled view's column a - (kPCX - kPW) - kPX0 ... : with the game's middle
    // and the doubled view's the same, column u = a + kPW - kPCX + kPX0 - kPX0 = a - 6; on the screen kMapX0 + u, and
    // the game's pointer half that: (kMapX0 + a - 6) >> 1; likewise down: row v = b + kPH - kPCY = b + 54)
    // (further out: the distances from the middle by map_px, of the world places themselves: the picture's places)
    const PhysPt view = map_view();
    const int cx = (Bit16s)mem_readw(view + 0x42) + kPCX, cy = (Bit16s)mem_readw(view + 0x44) + kPCY;
    const int X = kMapX0 + kPW + map_px((Bit16s)mem_readw(o + 0x10)) - map_px(cx);
    const int Y = kMapY0 + kPH + map_px((Bit16s)mem_readw(o + 0x12)) - map_px(cy);
    mem_writew(o + 0x0A, (Bit16u)(X >> 1));
    mem_writew(o + 0x0C, (Bit16u)(Y >> 1));
    g_mapConvObj = o;
    g_mapHalved.insert(o);
}

// + and - in the dialogs with a row of arrows (the user, 2026-11-23: "increasing resource count for transport or
// carrier"; "if there are gaps we can add those": the game's own keys are F1..F8 for the buttons, C and D for a
// dialog's Cancel and Done, A for the Move dialog's All, none for these arrows; "yes +/- on the dock is also good....
// and what about undock.... and move...maybe those could just do the top item....other ones you have to click"):
//  - Move Resources (0C92:11F5): + the top row's left arrow (a ton from the planet onto the ship), - its right;
//  - Dock (18EC): + the top row's right arrow (one more docked), - its left (one undocked);
//  - Move (0998, a squadron sent to another planet): + the right (one more going), - the left (one more staying).
// The click is the game's own: a press and a release put in the mouse's event queue (seg6A6C: 7 bytes each: kind 1
// press / 2 release, the button, x in 640ths, y, the buttons held), from the map's frame (the game's own flow, never
// inside the mouse's interrupt), so the dialog's handler takes it as a click at that arrow, its limits and all, the
// pointer where it was.  One a frame; a key held repeats as the keyboard repeats it.
bool mr_queue_put(PhysPt ds, Bit8u kind, int x, int y, Bit8u held) {
    const Bit16u start = mem_readw(ds + g_m->qStart), end = mem_readw(ds + g_m->qEnd), size = mem_readw(ds + g_m->qSize);
    const Bit16u head = mem_readw(ds + g_m->qHead), tail = mem_readw(ds + g_m->qTail);
    if (size != 7 || start >= end || (end - start) / size < 4 || head < start || head >= end || tail < start || tail >= end) return false;
    Bit16u next = (Bit16u)(tail + size);
    if (next >= end) next = start;
    if (next == head) return false;     // (full: the next frame)
    const Bit8u ev[7] = { kind, 1, (Bit8u)(x & 0xFF), (Bit8u)(x >> 8), (Bit8u)(y & 0xFF), (Bit8u)(y >> 8), held };
    for (int k = 0; k < 7; k++) mem_writeb(ds + tail + k, ev[k]);
    mem_writew(ds + g_m->qTail, next);
    return true;
}

// The dialog over the map now, by its mouse handler (its vtable +0Ch): 1 Move Resources, 2 Dock, 3 Move; else 0
int arrows_dialog(PhysPt dsb) {
    const Bit16u obj = mem_readw(map_view_in(dsb) + 0x2A4);
    if (!obj) return 0;
    const PhysPt vt = dsb + mem_readw(dsb + obj);
    if ((Bit16u)(mem_readw(vt + 0x0E) - g_load) != g_m->dlgSeg) return 0;
    const Bit16u h = mem_readw(vt + 0x0C);
    return h == g_m->mrEvent ? 1 : h == g_m->dockEvent ? 2 : h == g_m->moveEvent ? 3 : 0;
}

// At the map's frame: the next + or - clicked
void arrows_click() {
    const int kind = arrows_dialog(g_mapDS);
    if (!kind) { g_mrPending.clear(); return; }
    const PhysPt ds = g_mapDS;
    if (mem_readw(ds + g_m->qHead) != mem_readw(ds + g_m->qTail)) return;   // (the game's own events first)
    const bool plus = g_mrPending.front() > 0;
    const bool left = kind == 1 ? plus : !plus;
    const int x = 2 * (left ? 0xCA : 0xD2), y = (kind == 1 ? 0x4C : 0x6E) + 4;
    if (mr_queue_put(ds, 1, x, y, 1) && mr_queue_put(ds, 2, x, y, 0)) g_mrPending.erase(g_mrPending.begin());
}

// The keys: the main row's = (+, shifted or not) and -, as the keyboard gives them (its repeat while held: the
// emulated keyboard's, 30 a second after half a second); they go on to the game too, which has no use for them there.
// (Not the keypad's: on the strategy screen the game's own update takes a held keypad - (and keypad +, with its
// flag DS:16AC set) to set the side's record's +18h)
bool mr_key(int kbdKey, bool pressed) {
    if (!pressed || (kbdKey != KBD_equals && kbdKey != KBD_minus) || !g_m || !g_mrOk) return false;
    if (PIC_FullIndex() - g_mapFrameAt > 300.0 || !arrows_dialog(g_mapDS)) return false;
    if (g_mrPending.size() < 2) g_mrPending.push_back(kbdKey == KBD_equals ? 1 : -1);
    return false;
}

// The wheel on the strategy map (the user, 2026-11-23: "seamlessly zoom in (2x) and zoom out (normal) using wheel"):
// up, the game's own map (its 320x200 picture doubled); down, one level out (the default).  About the pointer: the
// place under it stays under it (one level out a unit is a 640x400 pixel, the game's own map two), as far as the
// view's limits let it; the pointer off the map: about the middle.  Not while a dialog is over the map.
bool map_wheel(int dy) {
    if (!dy || !g_m || !g_mapCodeOk || !wanted() || PIC_FullIndex() - g_mapFrameAt > 300.0) return false;
    if (PIC_FullIndex() - g_mapZoomAt < 300.0) return true;   // (a trackpad's run of turns: one level a flick)
    g_mapWheel = dy > 0 ? 1 : -1;
    return true;
}

}  // namespace

void arm_hires_loaded(const char *exe, Bit16u loadSeg) {
    if (g_override) set_override(false, false);
    boost(false);
    g_b = NULL;
    g_pass = -1;
    g_flightHalf = -1;
    g_drawnHalves = 0;
    g_set = false;
    if (!exe) return;
    for (size_t i = 0; i < sizeof(kBuilds) / sizeof(kBuilds[0]); i++) {
        if (strcmp(exe, kBuilds[i].exe) == 0) g_b = &kBuilds[i];
    }
    g_load = loadSeg;
    g_codeOk = false;
    g_texOk = g_starOk = g_netOk = g_polyOk = -1;
    g_polyExp.on = g_polyChecking = false;
    g_m = NULL;
    g_mapCodeOk = false;
    g_mapPass = -1;
    g_mapJumped = false;
    g_mapMode = false;
    g_mapHave[0] = g_mapHave[1] = false;
    g_mapTail = g_mapDiff = false;
    g_mapLastOwn = -1e9;
    g_mapLevel = 1;
    g_mapWheel = 0;
    g_mapFrameAt = -1e9;
    g_mrOk = false;
    g_mrPending.clear();
    g_mapHalved.clear();
    g_mapConvObj = g_mapMarkObj = g_mapFleetObj = 0;
    for (size_t i = 0; i < sizeof(kMapBuilds) / sizeof(kMapBuilds[0]); i++) {
        if (strcmp(exe, kMapBuilds[i].exe) == 0) g_m = &kMapBuilds[i];
    }
    if (g_m) {
        g_mapCodeOk = map_code_here();
        g_mrOk = g_mapCodeOk && mr_code_here();
        wclog(1, "Armada: %s's strategy map %s; its Move Resources, Dock and Move %s", exe, g_mapCodeOk ? "can be drawn at 640x400" :
              "is not as known: the game's own", g_mrOk ? "take + and -" : "are the game's own");
    }
    if (g_b) wanted();
}

void arm_hires_watch(void (*watch)(Bit16u ip)) {
    now_wanted();
    // (the arrows on the map, the wheel's knowing the map is up, and + and - in Move Resources: high resolution or not)
    if (g_m && g_mapCodeOk) watch(g_m->frame);
    if (!g_b || !g_used) return;
    for (int o : { 0, (int)kCleared, (int)kSetup, (int)kDrawStart, (int)kDrawn, (int)kCockpit }) watch((Bit16u)(g_b->top + o));
    for (int i = 0; i < 2; i++) if (g_b->waitCall[i]) watch(g_b->waitCall[i]);
    watch(g_b->turnEntry);
    watch(g_b->texJump);
    watch(g_b->starSearch);
    if (getenv("WCARMHIRESSTARS") && !strcmp(getenv("WCARMHIRESSTARS"), "check")) watch((Bit16u)(g_b->starSearch + 0x26));
    if (g_b->netWait) watch(g_b->netWait);
    if (getenv("WCARMHIRESTEX") && !strcmp(getenv("WCARMHIRESTEX"), "check")) watch((Bit16u)(g_b->texJump + kTexDone));
    if (getenv("WCARMHIRESPOLY") && !strcmp(getenv("WCARMHIRESPOLY"), "check")) watch((Bit16u)(g_b->texEntry + kPolyRet));
    watch(g_b->texEntry);
    watch(g_b->listCall);
    watch(g_b->shipEntry);
    watch(g_b->modelDone);
    watch(g_b->lineEntry);
    watch(g_b->monoEntry);
    if (calls_on()) for (size_t i = 0; i < sizeof(kLibSeg) / sizeof(kLibSeg[0]); i++) watch(kLibOff[i]);
    if (g_m && g_mapCodeOk) {
        for (Bit16u a : { g_m->loop, g_m->after, g_m->conv, g_m->planetBox, g_m->fleetDone, g_m->fleetBox, g_m->markPlaced, g_m->markBox,
                          g_m->ovSize, g_m->ovLines, g_m->regCall, (Bit16u)(g_m->regCall + 3), g_m->present }) watch(a);
        for (int i = 0; i < 4; i++) watch(g_m->grid[i]);
    }
}

bool arm_hires_hook(Bit32u ip) {
    if (ip > 0xFFFF) return false;
    const Bit16u para = (Bit16u)(SegValue(cs) - g_load);
    if (g_m && g_mapCodeOk && para == g_m->seg && ip == g_m->frame) { map_frame(); return true; }
    if (!g_b || !g_used) return false;
    if (g_m && g_mapCodeOk) {
        if (para == g_m->seg) {
            if (ip == g_m->loop) { map_loop(); return true; }
            if (ip == g_m->after) { map_after(); return true; }
            for (int i = 0; i < 4; i++) if (ip == g_m->grid[i]) { map_grid(i); return true; }
            if (ip == g_m->ovSize) { map_overview(false); return true; }
            if (ip == g_m->ovLines) { map_overview(true); return true; }
            if (ip == g_m->regCall) { map_reg_call(); return true; }
            if (ip == g_m->regCall + 3) { map_reg_ret(); return true; }
            if (ip == g_m->present) { map_present(); return true; }
        } else if (para == g_m->objSeg) {
            if (ip == g_m->conv) { map_conv(); return true; }
            if (ip == g_m->planetBox) { map_planet_box(); return true; }
            if (ip == g_m->fleetDone) { map_fleet(false); return true; }
            if (ip == g_m->fleetBox) { map_fleet(true); return true; }
            if (ip == g_m->markPlaced) { map_mark(false); return true; }
            if (ip == g_m->markBox) { map_mark(true); return true; }
        }
    }
    if (para == g_b->frameSeg) {
        if ((Bit16u)ip == g_b->top && g_pass < 0 && !g_jumped) {
            const bool was = g_codeOk;
            g_codeOk = code_here();
            if (g_codeOk != was) {
                wclog(1, "Armada: %s's flight picture %s", g_b->exe,
                      g_codeOk ? "can be drawn at 640x400" : "is not as known: the game's own");
            }
        }
        return frame_hook((Bit16u)ip);
    }
    if (g_b->netWait && para == g_b->netSeg && ip == g_b->netWait) {
        net_wait();
        return true;
    }
    for (int i = 0; i < 2; i++) {
        if (g_b->waitCall[i] && para == g_b->waitSeg[i] && ip == g_b->waitCall[i]) {
            const PhysPt at = SegPhys(cs) + ip;
            if (mem_readb(at) == 0x9A && mem_readd(at + 0xF) == 0x00017700) wait_idle();
            return true;
        }
    }
    if (g_pass == 5 && level() >= 1) {
        if (para == g_b->lineSeg && ip == g_b->lineEntry) { cockpit_line(); return true; }
        if (para == g_b->monoSeg && ip == g_b->monoEntry) { cockpit_mono(); return true; }
    }
    if (calls_on() && lib_call(para, (Bit16u)ip)) {
        if (para == g_b->turnSeg && ip == g_b->turnEntry && g_pass >= 0 && g_pass <= 3) turn_entry();
        return true;
    }
    if (g_pass < 0 || g_pass > 4) return false;
    if (para == g_b->texSeg && ip == g_b->texJump) {
        tex_span();
        return true;
    }
    if (para == g_b->starSeg && ip == g_b->starSearch) {
        star_search();
        return true;
    }
    if (para == g_b->starSeg && ip == (Bit16u)(g_b->starSearch + 0x26)) {
        star_searched();
        return true;
    }
    if (para == g_b->texSeg && ip == g_b->texEntry) {
        tex_entry();
        return true;
    }
    if (para == g_b->texSeg && ip == (Bit16u)(g_b->texJump + kTexDone)) {
        tex_done();
        return true;
    }
    if (para == g_b->texSeg && ip == (Bit16u)(g_b->texEntry + kPolyRet)) {
        poly_check_done();
        return true;
    }
    if (para == g_b->turnSeg && ip == g_b->turnEntry) {
        if (g_pass <= 3) turn_entry();
        return true;
    }
    if (para == g_b->shipSeg) {
        if (ip == g_b->shipEntry) { ship_entry(); return true; }
        if (ip == g_b->modelDone) { model_done(); return true; }
    }
    if (para == g_b->listSeg && ip == g_b->listCall) { list_call(); return true; }
    return false;
}

// On from the first frame composed; off as soon as the screen shows anything but the last one (the game's copy of
// its buffer leaves exactly that between frames: a menu, a message, the end of a battle drawn otherwise), or after a
// second without one
void arm_hires_tick() {
    if (!g_b) {
        if (g_override) set_override(false, false);
        boost(false);
        return;
    }
    now_wanted();
    const double now = PIC_FullIndex(), since = now - g_lastCompose;
    bool want = wanted() && g_codeOk && vga.mode == M_VGA && since < 1000.0;
    static double checked = 0;
    const double copyDelay = g_flightHalf >= 0 ? 80.0 : 40.0;
    if (want && g_override && g_pass < 0 && since > copyDelay && now - checked > 20.0) {
        checked = now;
        if (memcmp(vga.fastmem, &g_low[0], W * H) != 0) {
            if (getenv("WCARMHIRESDEBUG")) {
                int n = 0, first = -1;
                for (int i = 0; i < W * H; i++) if (vga.fastmem[i] != g_low[i]) { n++; if (first < 0) first = i; }
                wclog(1, "Armada screen: %d pixels not the frame's, the first at %d,%d (%02X, ours %02X), %.0f ms since",
                      n, first % W, first / W, vga.fastmem[first], g_low[first], since);
            }
            want = false;
            g_lastCompose = -1e9;   // (until the next frame composed)
        }
    }
    if (!g_override && since > 250.0) want = false;
    // the strategy map's: on while its frames come (each composes its panel), off a moment after they stop
    const bool map = !want && map_wanted() && g_mapHave[g_mapGen] && now - g_mapLastOwn < 300.0;
    g_mapMode = map;
    set_override(want || map, map);
    boost(want);
}

bool arm_hires_script_item(const std::string &item, double t) {
    // !armstopnear=<pixels>: the full stop (Backspace) once a frame's texture pixels pass that (a test aid)
    if (item.compare(0, 13, "!armstopnear=") == 0) {
        g_stopNear = atol(item.c_str() + 13);
        wclog(1, "key script %.1fs: a stop at %ld texture pixels a frame", t, g_stopNear);
        return true;
    }
    // !armhost=0|1: the texture spans, the stars and the room's wait the game's own, or done here (a test aid)
    if (item.compare(0, 9, "!armhost=") == 0) {
        g_hostOff = item[9] == '0';
        wclog(1, "key script %.1fs: the spans, stars and wait %s", t, g_hostOff ? "the game's own" : "done here");
        return true;
    }
    // !armmapdump=<name>: the doubled panel and the game's own pass's (the newest) to $WCNET_DUMP_DIR/<name>.ppm and
    // <name>-own.ppm, in the screen's palette (a test aid)
    if (item.compare(0, 12, "!armmapdump=") == 0) {
        const char *dir = getenv("WCNET_DUMP_DIR");
        const std::string base = std::string(dir ? dir : ".") + "/" + item.substr(12);
        const int g = g_mapGen;
        for (int k = 0; k < 2 && g_mapHave[g]; k++) {
            const std::vector<Bit8u> &v = k ? g_mapSnap[g] : g_mapComp[g];
            const int w = k ? kPW : kMW, h = k ? kPH : kMH;
            FILE *f = fopen((base + (k ? "-own.ppm" : ".ppm")).c_str(), "wb");
            if (!f) continue;
            fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int i = 0; i < w * h; i++) {
                const Bit8u c = v[i];
                const Bit8u rgb[3] = { (Bit8u)(vga.dac.rgb[c].red << 2), (Bit8u)(vga.dac.rgb[c].green << 2), (Bit8u)(vga.dac.rgb[c].blue << 2) };
                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
        }
        wclog(1, "key script %.1fs: the map's panels to %s.ppm", t, base.c_str());
        return true;
    }
    // !armwheel=<n>: the mouse's wheel (n > 0 up: the game's own map; n < 0 down: one level out)
    if (item.compare(0, 10, "!armwheel=") == 0) {
        const bool took = map_wheel(atoi(item.c_str() + 10));
        wclog(1, "key script %.1fs: the wheel %s%s", t, item.c_str() + 10, took ? "" : " (not the map's)");
        return true;
    }
    if (item == "!armside") {
        g_side = 1;
        return true;
    }
    if (item.compare(0, 10, "!armhires=") == 0) {
        arm_hires_set(item.compare(10, std::string::npos, "space") == 0 || atoi(item.c_str() + 10) ? 1 : 0);
        (void)t;
        return true;
    }
    return false;
}

int arm_hires_pass() { return g_pass; }

void arm_hires_set(int lvl) {
    level();
    g_level = lvl > 0 ? 1 : 0;
    g_mapLevel = 1;
    now_wanted();
    wclog(1, "Armada: the high-resolution picture %s", g_level ? "on" : "off");
}

// The ` key: on <-> off
void arm_hires_flip() {
    if (g_never) return;
    g_level = level() ? 0 : 1;
    g_mapLevel = 1;
    now_wanted();
    wclog(1, "Armada: the high-resolution picture %s", g_level ? "on" : "off");
}

int arm_hires_level() { return g_override ? level() : 0; }

bool arm_hires_on() { return g_override; }

bool arm_hires_key(int kbdKey, bool pressed) { return mr_key(kbdKey, pressed); }

bool arm_hires_wheel(int dy) { return map_wheel(dy); }

}  // namespace wc

void wc_arm_hires_vsync() {
    if (!wc::g_override) return;
    if (wc::g_mapMode) wc::map_compose();
    if (!RENDER_StartUpdate()) return;
    for (int y = 0; y < wc::FH; y++) RENDER_DrawLine(&wc::g_out[y * wc::FW]);
    RENDER_EndUpdate(false);
}

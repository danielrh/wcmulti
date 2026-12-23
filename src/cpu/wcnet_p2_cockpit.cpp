/*
 *  Privateer 2: The Darkening -- cockpits.
 *
 *  The game flies with no cockpit: a gunsight, a radar and a few bars on the bare sky.  The user, 2026-12-22: "there
 *  are a lot of cockpits in the retrovega source code that are all BSD licensed for our use.  They have labels
 *  screens, manual controls, etc.  Can we select the most appropriate cockpit for each ship type and borrow it right
 *  from the retrovega game.  This can be an option in launch, or ideally toggled with the ` key, so that we can
 *  finally have cockpits in Privateer 2"; "We will need to recycle cockpits (maybe dye them different colors) to make
 *  this possible since privateer has so many ship types"; of the Heretic: "it should have the pacifiers one"; "the
 *  center reticle is often below the bottom of the cockpit.  Should we shift it down or change the viewport in this
 *  mode".
 *
 *  All of it is the emulator's, on the finished picture (640 x 480, true colour), and the game is not touched:
 *    - the game's picture is slid up kShift rows, whole -- the world, the gunsight and the targets' boxes together,
 *      so the aim is the game's own -- and the gunsight stands in the glass, clear of the dashboard;
 *    - the game's own instruments are lifted out first and set on the cockpit's screens: the radar on its scope, the
 *      velocity and its two bars on the left screen, the two bars under the radar on the right one;
 *    - the cockpit (wcnet_p2_cockpits.h, made by scripts/p2cockpits.py from retrovega/art/cockpits) over it, dyed
 *      for the ship flown (kSeats: eight plates for twenty ships);
 *    - its moving parts (the user, 2026-12-23: "stick and throttle have to move.  The warning lams needs to work.
 *      The comm video needs to turn up in one of the displays"): the pilot's hand on the stick, nine ways, by the
 *      ship's turning; the throttle's handle by the speed; the lamps -- LOCK while somebody has us for a target,
 *      the master warning blinking at new damage and lit while the hull is hurt, COM while a comm shows, TARGET
 *      with a target chosen, the afterburner's past the ship's top speed; a comm's picture lifted from the game's
 *      corner onto the right screen (the two bars then under the velocity on the left).
 *  Made to cost little (the user: "The browser needs to be optimized both with and without the cockpit being on"):
 *  the plate is kept in the window's own pixels with each row's covered stretches, so a picture is a few hundred
 *  copies of rows; only the glass's rows are slid.
 *  Docs: docs/privateer2.md, 6g.
 */
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <string>
#include <chrono>
#include <algorithm>

#include "dosbox.h"
#include "wcnet_p2.h"
#include "wcnet_log.h"
#include "wcnet_p2_cockpits.h"

void GFX_DumpNextFrame(const char *path);     // (src/gui/sdlmain.cpp)

namespace wc {
namespace {

enum { kW = 640, kH = 480, kShift = 60 };
enum { PACIFER, SCHROED, GAWAIN, REDEEMR, FRANKLN, LANCELT, PROGENY, GODDARD, PACIFER_NIGHT, REDEEMR_NIGHT };
// (a seat: the plate, the turn of its colours round the wheel -- 0 as painted --, their strength)
struct Seat { int art; float hue, sat; };
// The dealer's eighteen rows (d:0xA7E7C, their tags KN, ML, PL, PR: four makers), then the two new ships.  The
// Heretic's is the user's choice; the rest are mine, a maker's ships alike and no two ships the same.
const Seat kSeats[20] = {
    { REDEEMR, 0.f,   1.f  },    //  0 Drakkar         KN01
    { LANCELT, 0.f,   1.f  },    //  1 Danrik          KN02
    { GAWAIN,  0.f,   1.f  },    //  2 Duress          ML01
    { PACIFER, 0.f,   1.f  },    //  3 Heretic         ML02
    { GODDARD, 0.f,   1.f  },    //  4 Faldari         ML03
    { GODDARD, 0.55f, 0.9f },    //  5 Faldari Mk II   ML3A
    { PROGENY, 0.f,   1.f  },    //  6 Freij           ML06
    { PROGENY, 0.45f, 1.f  },    //  7 Freij Mk II     ML6A
    { SCHROED, 0.f,   1.f  },    //  8 Straith         PL01: the starter, cramped (the user: "the upgrades will feel fantastic")
    { SCHROED, 0.50f, 0.9f },    //  9 Velacia         PL02
    { FRANKLN, 0.f,   1.f  },    // 10 Skecis          PL03
    { FRANKLN, 0.30f, 1.6f },    // 11 Skecis Mk II    PL3A
    { LANCELT, 0.30f, 0.8f },    // 12 Kalrechi        PL04
    { GAWAIN,  0.45f, 0.8f },    // 13 Aurora          PR01
    { SCHROED, 0.92f, 1.0f },    // 14                 PR02 (17,000: cramped too)
    { REDEEMR, 0.88f, 1.2f },    // 15                 PR03
    { PACIFER, 0.88f, 0.9f },    // 16                 PR04
    { GAWAIN,  0.70f, 0.9f },    // 17                 PR05
    { PACIFER_NIGHT, 0.55f, 0.9f },    // 18 the Military Light (the Heretic's seat): the night cockpit (the user's)
    { REDEEMR_NIGHT, 0.42f, 1.3f } };  // 19 the Ecantona (the Skecis Mk II's): the night cockpit

std::vector<Bit8u> g_blob;         // the plate (kW * kH: 0 clear, else a colour of g_rgb), then the parts
Bit8u g_rgb[256][3];
Bit32u g_pix[256];                 // the colours as the window keeps them
std::vector<Bit32u> g_plate;       // the plate in the window's pixels (4 bytes a point)
struct Run { short y, x0, x1; };
std::vector<Run> g_runs;           // each row's covered stretches
int g_glassRows = kH;              // rows below this are all cockpit
int g_ship = -1, g_art = -1, g_fmt = -1;
bool g_was = false;
// (where the radar stands on the scope: the mark's)
bool g_drawn = false;

bool unbase64(const char *const *pieces, std::vector<Bit8u> &out) {
    Bit32u acc = 0;
    int bits = 0;
    for (; *pieces; pieces++) {
        for (const char *p = *pieces; *p; p++) {
            const char c = *p;
            int v;
            if (c >= 'A' && c <= 'Z') v = c - 'A';
            else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
            else if (c >= '0' && c <= '9') v = c - '0' + 52;
            else if (c == '+') v = 62;
            else if (c == '/') v = 63;
            else continue;
            acc = acc << 6 | (Bit32u)v;
            bits += 6;
            if (bits >= 8) { bits -= 8; out.push_back((Bit8u)(acc >> bits)); }
        }
    }
    return !out.empty();
}
void dye(const Bit8u *in, float hue, float sat, Bit8u *out) {
    float r = in[0] / 255.f, g = in[1] / 255.f, b = in[2] / 255.f;
    const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn;
    // (as painted; and the screens' own dark green stays, whatever the dye: the game's instruments are read on it)
    const bool screen = mx < 0.30f && g >= r && g >= b && g - r > 0.02f;
    if ((hue == 0.f && sat == 1.f) || d < 1e-5f || screen) { out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; return; }
    float h = mx == r ? (g - b) / d : mx == g ? 2.f + (b - r) / d : 4.f + (r - g) / d;
    h = h / 6.f + hue;
    h -= floorf(h);
    const float s = std::min(1.f, d / mx * sat), v = mx;
    const int i = (int)(h * 6.f) % 6;
    const float f = h * 6.f - floorf(h * 6.f), p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
    switch (i) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    out[0] = (Bit8u)(r * 255.f + .5f); out[1] = (Bit8u)(g * 255.f + .5f); out[2] = (Bit8u)(b * 255.f + .5f);
}
bool load(int ship, int ri, int gi, int bi) {
    const int fmt = ri | gi << 4 | bi << 8;
    if (ship == g_ship && fmt == g_fmt) return !g_plate.empty();
    g_ship = ship;
    g_fmt = fmt;
    g_plate.clear();
    const Seat &seat = kSeats[ship];
    if (seat.art != g_art) {
        g_art = seat.art;
        g_blob.clear();
        std::vector<Bit8u> packed;
        const P2CockpitArt &art = kP2Cockpits[g_art];
        if (!unbase64(art.packed, packed) || !p2_unzlib(&packed[0], packed.size(), g_blob, (size_t)art.size) || (int)g_blob.size() != art.size
            || art.size < kW * kH) {
            wclog(1, "Privateer 2: the cockpit %s does not unpack", art.name);
            g_blob.clear();
            return false;
        }
        for (int k = 0; k < art.nparts; k++) {
            const P2CockpitPart &p = art.parts[k];
            if (p.x < 0 || p.y < 0 || p.w <= 0 || p.h <= 0 || p.x + p.w > kW || p.y + p.h > kH || p.at < kW * kH || p.at + p.w * p.h > art.size) {
                wclog(1, "Privateer 2: the cockpit %s has a part out of its bounds", art.name);
                g_blob.clear();
                return false;
            }
        }
    }
    if (g_blob.empty()) return false;
    g_pix[0] = 0;
    for (int i = 1; i < 256; i++) {
        // (the pilot's hand's colours take no dye)
        const bool own = i <= kP2Cockpits[g_art].dyed;
        dye(kP2Cockpits[g_art].palette + 3 * (i - 1), own ? seat.hue : 0.f, own ? seat.sat : 1.f, g_rgb[i]);
        Bit8u px[4] = { 0, 0, 0, 0xFF };
        px[ri] = g_rgb[i][0]; px[gi] = g_rgb[i][1]; px[bi] = g_rgb[i][2];
        memcpy(&g_pix[i], px, 4);
    }
    g_plate.resize((size_t)kW * kH);
    g_runs.clear();
    g_glassRows = 0;
    for (int y = 0; y < kH; y++) {
        const Bit8u *row = &g_blob[(size_t)y * kW];
        int x = 0;
        bool whole = true;
        while (x < kW) {
            while (x < kW && !row[x]) { x++; whole = false; }
            const int x0 = x;
            while (x < kW && row[x]) { g_plate[(size_t)y * kW + x] = g_pix[row[x]]; x++; }
            if (x > x0) { const Run r = { (short)y, (short)x0, (short)x }; g_runs.push_back(r); }
        }
        if (!whole) g_glassRows = y + 1;
    }
    wclog(1, "Privateer 2: the cockpit of ship %d is the %s (dyed %.2f; %u stretches, glass to row %d)", ship, kP2Cockpits[g_art].name, seat.hue,
          (unsigned)g_runs.size(), g_glassRows);
    return true;
}
void part(Bit8u *pixels, int pitch, const P2CockpitPart &p) {
    const Bit8u *src = &g_blob[(size_t)p.at];
    for (int j = 0; j < p.h; j++) {
        Bit32u *row = (Bit32u *)(pixels + (size_t)(p.y + j) * pitch) + p.x;
        for (int i = 0; i < p.w; i++, src++) if (*src) row[i] = g_pix[*src];
    }
}
// (a piece of the game's picture, lifted before the picture is slid; what it comes to on a screen is kept while
// the game's own points stay as they were -- the velocity and the bars change seldom)
struct Piece {
    int x, y, w, h;
    std::vector<Bit32u> src, was;       // the window's own pixels
    std::vector<Bit32u> out;            // as set in the box: 0 = not drawn
    int ow, oh, ox, oy, key;
    bool same;
    void take(const Bit8u *pixels, int pitch) {
        src.resize((size_t)w * h);
        for (int j = 0; j < h; j++) memcpy(&src[(size_t)j * w], pixels + (size_t)(y + j) * pitch + (size_t)x * 4, (size_t)w * 4);
        same = was.size() == src.size() && !memcmp(&was[0], &src[0], src.size() * 4);
        if (!same) was = src;
    }
    int lit_rows(int ri, int gi, int bi, int rows) const {     // (its first rows: a window's title)
        int n = 0;
        for (size_t i = 0; i < src.size() && i < (size_t)rows * w; i++) { const Bit8u *c = (const Bit8u *)&src[i]; if (c[ri] + c[gi] + c[bi] >= 60) n++; }
        return n;
    }
    int lit(int ri, int gi, int bi) const {
        int n = 0;
        for (size_t i = 0; i < src.size(); i++) { const Bit8u *c = (const Bit8u *)&src[i]; if (c[ri] + c[gi] + c[bi] >= 60) n++; }
        return n;
    }
    // set into a box, as large as it fits (never enlarged): its lit points only, or (solid) all of it; the place
    // and the scale told
    void put(Bit8u *pixels, int pitch, int ri, int gi, int bi, const int *box, int pad, bool solid, int dim = 60) {
        const double s = std::min(1.0, std::min((double)(box[2] - 2 * pad) / w, (double)(box[3] - 2 * pad) / h));
        const int dw = std::max(1, (int)(w * s)), dh = std::max(1, (int)(h * s));
        const int x0 = box[0] + (box[2] - dw) / 2, y0 = box[1] + (box[3] - dh) / 2;
        const int k = x0 | y0 << 10 | dw << 20 | (solid ? 1 << 30 : 0) | (dim < 60 ? 1 << 29 : 0);
        if (!same || k != key || (int)out.size() != dw * dh) {
            key = k; ow = dw; oh = dh; ox = x0; oy = y0;
            out.assign((size_t)dw * dh, 0);
            for (int j = 0; j < dh; j++) {
                const int sy0 = j * h / dh, sy1 = std::min(h, std::max(sy0 + 1, (j + 1) * h / dh));
                for (int i = 0; i < dw; i++) {
                    const int sx0 = i * w / dw, sx1 = std::min(w, std::max(sx0 + 1, (i + 1) * w / dw));
                    // (the brightest of the points it stands for and their mean, half and half: thin lines stay lines)
                    int best = 0, br = 0, bg = 0, bb = 0, sr = 0, sg = 0, sb = 0, n = 0;
                    for (int yy = sy0; yy < sy1; yy++) {
                        const Bit8u *c = (const Bit8u *)&src[(size_t)yy * w + sx0];
                        for (int xx = sx0; xx < sx1; xx++, c += 4) {
                            const int v = c[ri] + c[gi] + c[bi];
                            if (v > best) { best = v; br = c[ri]; bg = c[gi]; bb = c[bi]; }
                            sr += c[ri]; sg += c[gi]; sb += c[bi]; n++;
                        }
                    }
                    if (!n || (!solid && best < dim)) continue;
                    Bit8u o[4] = { 0, 0, 0, 0xFF };
                    if (solid) { o[ri] = (Bit8u)(sr / n); o[gi] = (Bit8u)(sg / n); o[bi] = (Bit8u)(sb / n); }
                    // (the user: "some kind of wireframe max filter": the brightest point it stands for, lines whole)
                    else { o[ri] = (Bit8u)br; o[gi] = (Bit8u)bg; o[bi] = (Bit8u)bb; }
                    Bit32u v;
                    memcpy(&v, o, 4);
                    out[(size_t)j * dw + i] = v ? v : 1;
                }
            }
        }
        for (int j = 0; j < oh; j++) {
            if (oy + j < 0 || oy + j >= kH) continue;
            Bit32u *row = (Bit32u *)(pixels + (size_t)(oy + j) * pitch);
            const Bit32u *o = &out[(size_t)j * ow];
            for (int i = 0; i < ow; i++) if (o[i] && ox + i >= 0 && ox + i < kW) row[ox + i] = o[i];
        }
    }
};
// The radar: Wing Commander's scope in the cockpit's round glass -- dead ahead its middle, dead astern its rim, the
// ring between them abeam -- from the game's objects (p2_cockpit_contacts)
void dot(Bit8u *pixels, int pitch, int ri, int gi, int bi, int x, int y, int half, const Bit8u *rgb, bool hollow) {
    for (int j = -half; j <= half; j++) {
        for (int i = -half; i <= half; i++) {
            if (hollow && abs(i) != half && abs(j) != half) continue;
            const int px = x + i, py = y + j;
            if (px < 0 || py < 0 || px >= kW || py >= kH) continue;
            Bit8u *p = pixels + (size_t)py * pitch + (size_t)px * 4;
            p[ri] = rgb[0]; p[gi] = rgb[1]; p[bi] = rgb[2];
        }
    }
}
void scope(Bit8u *pixels, int pitch, int ri, int gi, int bi, const P2CockpitArt &art) {
    static const Bit8u kRing[3] = { 0, 96, 84 }, kCross[3] = { 0, 70, 62 };
    // (its two lines, each one distance from the painted rim all the way round: the packer's; the middle's cross)
    for (int k = 0; k < art.nparts; k++) {
        const P2CockpitPart &p = art.parts[k];
        if (p.kind != 4) continue;
        const Bit8u *src = &g_blob[(size_t)p.at];
        for (int j = 0; j < p.h; j++) {
            Bit8u *row = pixels + (size_t)(p.y + j) * pitch + (size_t)p.x * 4;
            for (int i = 0; i < p.w; i++, src++, row += 4) if (*src) { row[ri] = kRing[0]; row[gi] = kRing[1]; row[bi] = kRing[2]; }
        }
    }
    const double cx = art.scope[0] / 4., cy = art.scope[1] / 4.;
    for (int k = -3; k <= 3; k++) {
        dot(pixels, pitch, ri, gi, bi, (int)(cx + .5) + k, (int)(cy + .5), 0, kCross, false);
        dot(pixels, pitch, ri, gi, bi, (int)(cx + .5), (int)(cy + .5) + k, 0, kCross, false);
    }
    static const Bit8u kColour[6][3] = { { 150, 170, 190 }, { 255, 48, 40 }, { 60, 230, 255 }, { 235, 235, 235 }, { 255, 170, 30 }, { 255, 32, 32 } };
    P2Contact c[96];
    const int n = p2_cockpit_contacts(c, 96);
    const int half = art.rays[0] >= 4 * 36 ? 1 : 0;
    // (the stations first, the enemies and the chosen one last: on top)
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < n; i++) {
            const int rank = c[i].target || c[i].kind == 1 || c[i].kind == 5 ? 2 : c[i].kind == 3 ? 0 : 1;
            if (rank != pass) continue;
            // (along its own ray: that ray's length to the outer line, a point short of it)
            const double rad = sqrt((double)c[i].x * c[i].x + (double)c[i].y * c[i].y);
            double turn = atan2((double)c[i].y, (double)c[i].x) / 6.2831853 * 64.;
            if (turn < 0) turn += 64.;
            const int k0 = (int)turn & 63, k1 = (k0 + 1) & 63;
            const double len = (art.rays[k0] + (art.rays[k1] - art.rays[k0]) * (turn - floor(turn))) / 4. - 1.5;
            const int x = (int)(cx + (rad > 1e-6 ? c[i].x / rad : 0) * rad * len + .5), y = (int)(cy - (rad > 1e-6 ? c[i].y / rad : 0) * rad * len + .5);
            if (c[i].kind == 5) dot(pixels, pitch, ri, gi, bi, x, y, 2, kColour[5], false);
            else if (c[i].kind == 3) dot(pixels, pitch, ri, gi, bi, x, y, half, kColour[3], false);
            else {
                // (a ship: a point; the one chosen in a box of its colour)
                dot(pixels, pitch, ri, gi, bi, x, y, half, kColour[c[i].kind], false);
                if (half == 0) dot(pixels, pitch, ri, gi, bi, x + 1, y, 0, kColour[c[i].kind], false);
                if (c[i].target) dot(pixels, pitch, ri, gi, bi, x, y, half + 3, kColour[c[i].kind], true);
            }
        }
    }
}
// (the game's instruments on its 640 x 480; a comm: its title, its picture 90 x 90 at 12,23, the caller's name)
// The game's own instruments on its 640 x 480 (the user's picture of a fight, 2026-12-23): the speed's number and
// its two bars under it; the two bars under the radar; our ship and its shields; the target's drawing and the lines
// under it; a comm's picture and the caller's name (the lines of what to say stay where the game writes them).
Piece g_velnum, g_velall, g_velbars, g_lowbars, g_lowA, g_lowB, g_shield, g_shield2, g_twire, g_ttext, g_comm, g_cmenu, g_creply;
// (the game's windows down its right side -- the user, 2026-12-23: "Damage window: Press D.  Guns window: Press G.
// Missile window: Press M.  Mines & Decoys window: Press B" -- each known by its title's bar)
Piece g_win[4];
double g_winSince[4] = { 0, 0, 0, 0 };
bool g_winOn[4] = { false, false, false, false };
// (the user, 2026-12-23, of a small screen's text: "are there unused hotkeys we could have the users hold to read
// text or zoom in on it somehow": the game has no I, K, L, P, U or V -- V held shows what the two large screens
// hold at the game's own size, on a darkened ground at each side of the glass)
bool g_read = false;
void shade(Bit8u *pixels, int pitch, int x, int y, int w, int h) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= kH) continue;
        Bit8u *p = pixels + (size_t)j * pitch + (size_t)std::max(0, x) * 4;
        for (int i = std::max(0, x); i < x + w && i < kW; i++, p += 4) { p[0] = (Bit8u)(p[0] / 5); p[1] = (Bit8u)(p[1] / 5); p[2] = (Bit8u)(p[2] / 5); }
    }
}
void piece(Piece &p, int x, int y, int w, int h) { p.x = x; p.y = y; p.w = w; p.h = h; }

}   // namespace

// The emulator's, on each picture it has finished: true = the cockpit is on it (the next is to be drawn whole)
bool p2_cockpit_draw(Bit8u *pixels, int pitch, int w, int h, int step, int ri, int gi, int bi) {
    g_drawn = false;
    P2CockpitState st;
    if (w != kW || h != kH || step != 4 || !pixels || ((size_t)pixels & 3) || (pitch & 3) || !p2_cockpit_view(&st) || st.ship < 0 || st.ship >= 20
        || !load(st.ship, ri, gi, bi)) {
        g_was = false;
        return false;
    }
    if (!g_was) {
        // (this picture may be one the emulator drew only in part: the next is whole)
        g_was = true;
        return true;
    }
    const P2CockpitArt &art = kP2Cockpits[g_art];
    if (!g_comm.w) {
        piece(g_velnum, 322, 8, 80, 16); piece(g_velall, 236, 4, 168, 56); piece(g_velbars, 262, 24, 116, 32); piece(g_lowbars, 254, 438, 132, 36);
        piece(g_lowA, 270, 438, 100, 17); piece(g_lowB, 254, 455, 132, 19);     // (the two bars under the radar, each)
        // (our ship and its shields: beside the target's box, or left of the damage window when that is open)
        piece(g_shield, 142, 384, 108, 90); piece(g_shield2, 388, 384, 114, 90);
        piece(g_twire, 8, 364, 112, 80); piece(g_ttext, 8, 444, 128, 32); piece(g_comm, 12, 23, 90, 100);
        // (the comms' lines with no picture -- whom to call -- and the replies under a picture)
        piece(g_cmenu, 8, 6, 172, 120); piece(g_creply, 8, 126, 172, 52);
        // (missiles, guns, mines and decoys, damage)
        piece(g_win[0], 534, 6, 104, 122); piece(g_win[1], 534, 126, 104, 142); piece(g_win[2], 534, 266, 104, 68); piece(g_win[3], 504, 388, 134, 90);
    }
    Piece *all[17] = { &g_lowA, &g_lowB, &g_velnum, &g_velall, &g_velbars, &g_lowbars, &g_shield, &g_shield2, &g_twire, &g_ttext, &g_comm, &g_cmenu, &g_creply,
                       &g_win[0], &g_win[1], &g_win[2], &g_win[3] };
    for (int k = 0; k < 17; k++) all[k]->take(pixels, pitch);
    for (int k = 0; k < 4; k++) {
        if (g_win[k].same) continue;
        const bool on = g_win[k].lit_rows(ri, gi, bi, 16) > 300;
        if (on && !g_winOn[k]) g_winSince[k] = p2_cockpit_ms();
        g_winOn[k] = on;
    }
    // (the comms' window with no picture in it: its title's bar lit)
    static bool menu = false;
    if (!g_cmenu.same) menu = g_cmenu.lit_rows(ri, gi, bi, 16) > 300;
    // (a comm's picture is a filled square: most of its points lit)
    static bool comm = false;
    if (!g_comm.same) comm = g_comm.lit(ri, gi, bi) > g_comm.w * 90 * 6 / 10;
    {
        static bool wasComm = false;
        static int shots = 0;
        if (comm != wasComm) {
            wasComm = comm;
            wclog(1, "Privateer 2: a comm's picture %s the cockpit's screen", comm ? "on" : "off");
            // (the rigs': that picture kept, WCP2COMMSHOT=<file>)
            const char *shot = getenv("WCP2COMMSHOT");
            if (comm && shot && shot[0] && shots++ < 4) GFX_DumpNextFrame((std::string(shot) + (char)('0' + shots) + ".ppm").c_str());
        }
    }
    // the picture slid up: the glass's rows only, the rest is the cockpit's; where its instruments were, nothing
    const int rows = std::min(g_glassRows, kH - kShift);
    memmove(pixels, pixels + (size_t)kShift * pitch, (size_t)rows * pitch);
    if (g_glassRows > rows) memset(pixels + (size_t)rows * pitch, 0, (size_t)(g_glassRows - rows) * pitch);
    // (the game's radar, the bars under it, our ship's shields, the target's box: where the glass shows them)
    // (and the windows that are open, and the comms' -- its title, picture, name and lines -- while it is)
    int gone[10][4] = { { 256, 352, 128, 88 }, { 254, 438, 132, 36 }, { 142, 384, 108, 90 }, { 388, 384, 114, 90 }, { 8, 346, 132, 132 } };
    int ngone = 5;
    for (int k = 0; k < 4; k++) if (g_winOn[k]) { gone[ngone][0] = g_win[k].x; gone[ngone][1] = g_win[k].y; gone[ngone][2] = g_win[k].w; gone[ngone][3] = g_win[k].h; ngone++; }
    if (comm || menu) { gone[ngone][0] = 8; gone[ngone][1] = 6; gone[ngone][2] = 172; gone[ngone][3] = 172; ngone++; }
    for (int k = 0; k < ngone; k++) {
        for (int j = gone[k][1] - kShift; j < gone[k][1] + gone[k][3] - kShift; j++) {
            if (j >= 0 && j < g_glassRows) memset(pixels + (size_t)j * pitch + (size_t)gone[k][0] * 4, 0, (size_t)gone[k][2] * 4);
        }
    }
    // the cockpit: each row's covered stretches
    for (size_t k = 0; k < g_runs.size(); k++) {
        const Run &r = g_runs[k];
        memcpy(pixels + (size_t)r.y * pitch + (size_t)r.x0 * 4, &g_plate[(size_t)r.y * kW + r.x0], (size_t)(r.x1 - r.x0) * 4);
    }
    // its moving parts: the throttle, the lamps, the hand on the stick (over them all)
    const int pose = (st.stickY < 0 ? 0 : st.stickY > 0 ? 2 : 1) * 3 + st.stickX + 1;
    const int level = std::max(0, std::min(7, (int)(st.throttle * 7.f + .5f)));
    const bool blink = ((Bit64u)p2_cockpit_ms() / 250) & 1;
    const bool lamp[5] = { st.lock, st.warn && (!st.warnNew || blink), comm, st.target, st.burner };
    // (the painted damage: its plates one by one as the armour goes, all of them at three quarters gone)
    int plates = 0;
    for (int k = 0; k < art.nparts; k++) if (art.parts[k].kind == 3) plates++;
    const int broken = std::min(plates, (int)(st.damage / 0.75f * plates + 0.999f));
    for (int k = 0; k < art.nparts; k++) if (art.parts[k].kind == 3 && art.parts[k].arg < broken) part(pixels, pitch, art.parts[k]);
    for (int k = 0; k < art.nparts; k++) {
        const P2CockpitPart &p = art.parts[k];
        if ((p.kind == 1 && p.arg == level) || (p.kind == 2 && p.arg < 5 && (lamp[p.arg] ? 1 : 0) == p.state)) part(pixels, pitch, p);
    }
    for (int k = 0; k < art.nparts; k++) if (art.parts[k].kind == 0 && art.parts[k].arg == pose) part(pixels, pitch, art.parts[k]);
    // the instruments on its screens
    scope(pixels, pitch, ri, gi, bi, art);
    // (the user: the speed "into the smaller windows", "the two largest displays could show the target ship", "the
    // shield display probably needs a smaller window and to be scaled", "some things can float in space too....
    // maybe things like the gun meter that already looks like it has a bevel")
    // (our own ship and its shields -- the D key's, 388,384 -- on the small screen; the one beside the target's box,
    // 142,384, is the target's and goes with it)
    g_shield2.put(pixels, pitch, ri, gi, bi, art.shield, 1, false);
    static bool target = false;
    if (!g_ttext.same) target = g_ttext.lit(ri, gi, bi) > 40;
    // (the windows open, the latest first: the right screen's unless a comm's picture has it, then the left's
    // unless the target has it)
    int order[4] = { 0, 1, 2, 3 }, nwin = 0, shown[4];
    for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) if (g_winSince[order[j]] > g_winSince[order[i]]) std::swap(order[i], order[j]);
    for (int i = 0; i < 4; i++) if (g_winOn[order[i]]) shown[nwin++] = order[i];
    int next = 0;
    if (comm) g_comm.put(pixels, pitch, ri, gi, bi, art.right, 1, true);
    else if (next < nwin) g_win[shown[next++]].put(pixels, pitch, ri, gi, bi, art.right, 1, false);
    if (target) {
        // (the target: its lines at their own size when the screen is wide and tall enough, its drawing over them)
        const int room = art.left[3] >= g_ttext.h + 26 && art.left[2] >= g_ttext.w + 2 ? g_ttext.h + 2 : art.left[3] * 42 / 100;
        const int lower[4] = { art.left[0], art.left[1] + art.left[3] - room, art.left[2], room };
        // (its drawing, and its shields' picture beside it when the game shows one)
        const bool theirs = g_shield.lit(ri, gi, bi) > 400;
        const int half = theirs ? art.left[2] * 55 / 100 : art.left[2];
        const int upper[4] = { art.left[0], art.left[1], half, art.left[3] - room }, beside[4] = { art.left[0] + half, art.left[1], art.left[2] - half, art.left[3] - room };
        g_twire.put(pixels, pitch, ri, gi, bi, upper, 1, false);
        if (theirs) g_shield.put(pixels, pitch, ri, gi, bi, beside, 1, false);
        g_ttext.put(pixels, pitch, ri, gi, bi, lower, 0, false);
    } else if (next < nwin) g_win[shown[next++]].put(pixels, pitch, ri, gi, bi, art.left, 1, false);
    if (g_read) {
        const int top = 96;
        if (target) {
            const int a[4] = { 14, top, g_twire.w, g_twire.h }, b[4] = { 14, top + g_twire.h, g_ttext.w, g_ttext.h };
            shade(pixels, pitch, 8, top - 6, g_ttext.w + 12, g_twire.h + g_ttext.h + 12);
            g_twire.put(pixels, pitch, ri, gi, bi, a, 0, false, 40);
            g_ttext.put(pixels, pitch, ri, gi, bi, b, 0, false, 40);
        }
        Piece *right = comm ? &g_comm : nwin ? &g_win[shown[0]] : NULL;
        if (right) {
            const int a[4] = { kW - 14 - right->w, top, right->w, right->h };
            shade(pixels, pitch, a[0] - 6, top - 6, right->w + 12, right->h + 12);
            right->put(pixels, pitch, ri, gi, bi, a, 0, comm, 40);
        }
    }
    // (the comms' lines float at the glass's top left, as the game writes them: whom to call, or what to answer)
    if (comm) { const int at[4] = { g_creply.x, 6, g_creply.w, g_creply.h }; g_creply.put(pixels, pitch, ri, gi, bi, at, 0, false, 40); }
    else if (menu) { const int at[4] = { g_cmenu.x, 6, g_cmenu.w, g_cmenu.h }; g_cmenu.put(pixels, pitch, ri, gi, bi, at, 0, false, 40); }
    // (the cockpit's own speed indicators: the dial's needle from rest to full at twice the top speed -- the
    // afterburner's --, the bar full at the top speed)
    if (art.dial[2]) {
        static const Bit8u kNeedle[3] = { 236, 228, 206 };
        const double f = std::min(1.0, (double)st.speed / 2.0), a = (art.dial[4] + (art.dial[5] - art.dial[4]) * f) * 3.14159265 / 180.;
        const double cx = art.dial[0] / 4., cy = art.dial[1] / 4., rx = art.dial[2] / 4. - 1, ry = art.dial[3] / 4. - 1;
        const int steps = (int)(2 * std::max(rx, ry)) + 4;
        for (int k = -steps / 6; k <= steps; k++) {
            const double t = (double)k / steps;
            dot(pixels, pitch, ri, gi, bi, (int)(cx + sin(a) * rx * t + .5), (int)(cy - cos(a) * ry * t + .5), 0, kNeedle, false);
        }
    }
    if (art.sbar[2]) {
        static const Bit8u kBar[3] = { 40, 210, 190 };
        const double f = std::min(1.0, std::max(0.0, (double)st.speed));
        const int x = art.sbar[0] + 1, y = art.sbar[1] + 1, w = art.sbar[2] - 2, h = art.sbar[3] - 2;
        const int fw = art.sbar[4] ? w : (int)(w * f + .5), fh = art.sbar[4] ? (int)(h * f + .5) : h;
        for (int j = 0; j < fh; j++) {
            for (int i = 0; i < fw; i++) dot(pixels, pitch, ri, gi, bi, x + i, art.sbar[4] ? y + h - 1 - j : y + j, 0, kBar, false);
        }
    }
    // (the bars float in the glass as the game draws them, bevels and all: the speed's at the top, the two that
    // stood under the radar under the gunsight; the speed's number in its small window, or with its bars)
    if (art.velnum[2]) {
        const int at[4] = { g_velbars.x, 4, g_velbars.w, g_velbars.h };
        g_velnum.put(pixels, pitch, ri, gi, bi, art.velnum, 1, false);
        g_velbars.put(pixels, pitch, ri, gi, bi, at, 0, false, 12);
    } else {
        const int at[4] = { g_velall.x, 4, g_velall.w, g_velall.h };
        g_velall.put(pixels, pitch, ri, gi, bi, at, 0, false, 12);
    }
    {
        // (the two from under the radar: at the top too, one each side of the speed's -- the user, 2026-12-23:
        // "center under the crosshairs is too distracting for play", "we can push all the bars across the very top")
        const int left[4] = { g_velbars.x - 10 - g_lowA.w, 5, g_lowA.w, g_lowA.h }, right[4] = { g_velbars.x + g_velbars.w + 10, 4, g_lowB.w, g_lowB.h };
        g_lowA.put(pixels, pitch, ri, gi, bi, left, 0, false, 12);
        g_lowB.put(pixels, pitch, ri, gi, bi, right, 0, false, 12);
    }
    g_drawn = true;
    return true;
}
// (the wall's clock, for the rigs' meter)
double p2_wall_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// A point of the game's radar (shares of the picture), where it stands on the cockpit's scope; false: no cockpit
void p2_cockpit_read(bool held) { g_read = held; }
bool p2_cockpit_radar(double *x, double *y) {
    (void)x; (void)y;
    return g_drawn;
}

}   // namespace wc

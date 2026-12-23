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
 *      for the ship flown (kSeats: eight plates for twenty ships).
 *  Docs: docs/privateer2.md, 6g.
 */
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <algorithm>

#include "dosbox.h"
#include "wcnet_p2.h"
#include "wcnet_log.h"
#include "wcnet_p2_cockpits.h"

namespace wc {
namespace {

enum { kW = 640, kH = 480, kShift = 60 };
enum { PACIFER, SCHROED, GAWAIN, REDEEMR, FRANKLN, LANCELT, PROGENY, GODDARD };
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
    { FRANKLN, 0.f,   1.f  },    //  8 Straith         PL01
    { FRANKLN, 0.30f, 1.6f },    //  9 Velacia         PL02
    { SCHROED, 0.f,   1.f  },    // 10 Skecis          PL03
    { SCHROED, 0.50f, 0.9f },    // 11 Skecis Mk II    PL3A
    { LANCELT, 0.30f, 0.8f },    // 12 Kalrechi        PL04
    { GAWAIN,  0.45f, 0.8f },    // 13 Aurora          PR01
    { FRANKLN, 0.92f, 1.8f },    // 14                 PR02
    { REDEEMR, 0.88f, 1.2f },    // 15                 PR03
    { PACIFER, 0.88f, 0.9f },    // 16                 PR04
    { GAWAIN,  0.70f, 0.9f },    // 17                 PR05
    { PACIFER, 0.55f, 0.9f },    // 18 the Military Light (the Heretic's seat)
    { REDEEMR, 0.42f, 1.3f } };  // 19 the Ecantona (the Skecis Mk II's)

std::vector<Bit8u> g_plate;        // kW * kH: 0 clear, else a colour of g_rgb
Bit8u g_rgb[256][3];
int g_ship = -1, g_art = -1;
bool g_was = false;
// (where the radar stands on the scope: the mark's)
double g_radarX = 0, g_radarY = 0, g_radarScale = 0;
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
bool load(int ship) {
    if (ship == g_ship) return !g_plate.empty();
    g_ship = ship;
    const Seat &seat = kSeats[ship];
    if (seat.art != g_art) {
        g_art = seat.art;
        g_plate.clear();
        std::vector<Bit8u> packed;
        if (!unbase64(kP2Cockpits[g_art].packed, packed) || !p2_unzlib(&packed[0], packed.size(), g_plate, kW * kH) || g_plate.size() != kW * kH) {
            wclog(1, "Privateer 2: the cockpit %s does not unpack", kP2Cockpits[g_art].name);
            g_plate.clear();
            return false;
        }
    }
    if (g_plate.empty()) return false;
    for (int i = 1; i < 256; i++) dye(kP2Cockpits[g_art].palette + 3 * (i - 1), seat.hue, seat.sat, g_rgb[i]);
    wclog(1, "Privateer 2: the cockpit of ship %d is the %s (dyed %.2f)", ship, kP2Cockpits[g_art].name, seat.hue);
    return true;
}
// (a piece of the game's picture, lifted before the picture is slid)
struct Piece {
    int x, y, w, h;
    std::vector<Bit8u> rgb;
    void take(const Bit8u *pixels, int pitch, int step, int ri, int gi, int bi) {
        rgb.resize((size_t)w * h * 3);
        for (int j = 0; j < h; j++) {
            const Bit8u *p = pixels + (size_t)(y + j) * pitch + (size_t)x * step;
            Bit8u *o = &rgb[(size_t)j * w * 3];
            for (int i = 0; i < w; i++, p += step, o += 3) { o[0] = p[ri]; o[1] = p[gi]; o[2] = p[bi]; }
        }
    }
    // set into a screen, as large as it fits (never enlarged), its lit points only; the place and the scale told
    void put(Bit8u *pixels, int pitch, int step, int ri, int gi, int bi, const int *box, int pad, double *ox, double *oy, double *sc) const {
        const double s = std::min(1.0, std::min((double)(box[2] - 2 * pad) / w, (double)(box[3] - 2 * pad) / h));
        const int dw = std::max(1, (int)(w * s)), dh = std::max(1, (int)(h * s));
        const int x0 = box[0] + (box[2] - dw) / 2, y0 = box[1] + (box[3] - dh) / 2;
        if (ox) { *ox = x0; *oy = y0; *sc = s; }
        for (int j = 0; j < dh; j++) {
            const int sy0 = j * h / dh, sy1 = std::max(sy0 + 1, (j + 1) * h / dh);
            if (y0 + j < 0 || y0 + j >= kH) continue;
            for (int i = 0; i < dw; i++) {
                const int sx0 = i * w / dw, sx1 = std::max(sx0 + 1, (i + 1) * w / dw);
                if (x0 + i < 0 || x0 + i >= kW) continue;
                // (the brightest of the points it stands for: thin lines stay lines)
                int best = 0, br = 0, bg = 0, bb = 0, sr = 0, sg = 0, sb = 0, n = 0;
                for (int yy = sy0; yy < sy1 && yy < h; yy++) {
                    for (int xx = sx0; xx < sx1 && xx < w; xx++) {
                        const Bit8u *c = &rgb[((size_t)yy * w + xx) * 3];
                        const int v = c[0] + c[1] + c[2];
                        if (v > best) { best = v; br = c[0]; bg = c[1]; bb = c[2]; }
                        sr += c[0]; sg += c[1]; sb += c[2]; n++;
                    }
                }
                if (best < 60 || !n) continue;
                Bit8u *p = pixels + (size_t)(y0 + j) * pitch + (size_t)(x0 + i) * step;
                p[ri] = (Bit8u)((br + sr / n) / 2); p[gi] = (Bit8u)((bg + sg / n) / 2); p[bi] = (Bit8u)((bb + sb / n) / 2);
            }
        }
    }
};
Piece g_velocity = { 236, 4, 168, 56 }, g_radar = { 256, 352, 128, 88 }, g_bars = { 254, 438, 132, 36 };

}   // namespace

// The emulator's, on each picture it has finished: true = the cockpit is on it (the next is to be drawn whole)
bool p2_cockpit_draw(Bit8u *pixels, int pitch, int w, int h, int step, int ri, int gi, int bi) {
    g_drawn = false;
    int ship = -1;
    if (w != kW || h != kH || step < 3 || !pixels || !p2_cockpit_view(&ship) || ship < 0 || ship >= 20 || !load(ship)) {
        g_was = false;
        return false;
    }
    if (!g_was) {
        // (this picture may be one the emulator drew only in part: the next is whole)
        g_was = true;
        return true;
    }
    const P2CockpitArt &art = kP2Cockpits[g_art];
    g_velocity.take(pixels, pitch, step, ri, gi, bi);
    g_radar.take(pixels, pitch, step, ri, gi, bi);
    g_bars.take(pixels, pitch, step, ri, gi, bi);
    // the picture slid up; where its instruments were, nothing
    memmove(pixels, pixels + (size_t)kShift * pitch, (size_t)(kH - kShift) * pitch);
    memset(pixels + (size_t)(kH - kShift) * pitch, 0, (size_t)kShift * pitch);
    const Piece *gone[2] = { &g_radar, &g_bars };
    for (int k = 0; k < 2; k++) {
        for (int j = gone[k]->y - kShift; j < gone[k]->y + gone[k]->h - kShift; j++) {
            if (j >= 0 && j < kH) memset(pixels + (size_t)j * pitch + (size_t)gone[k]->x * step, 0, (size_t)gone[k]->w * step);
        }
    }
    // the cockpit
    const Bit8u *src = &g_plate[0];
    for (int y = 0; y < kH; y++) {
        Bit8u *p = pixels + (size_t)y * pitch;
        for (int x = 0; x < kW; x++, p += step) {
            const Bit8u c = *src++;
            if (!c) continue;
            p[ri] = g_rgb[c][0]; p[gi] = g_rgb[c][1]; p[bi] = g_rgb[c][2];
        }
    }
    // the instruments on its screens
    g_radar.put(pixels, pitch, step, ri, gi, bi, art.radar, 2, &g_radarX, &g_radarY, &g_radarScale);
    g_velocity.put(pixels, pitch, step, ri, gi, bi, art.left, 3, NULL, NULL, NULL);
    g_bars.put(pixels, pitch, step, ri, gi, bi, art.right, 3, NULL, NULL, NULL);
    g_drawn = true;
    return true;
}
// A point of the game's radar (shares of the picture), where it stands on the cockpit's scope; false: no cockpit
bool p2_cockpit_radar(double *x, double *y) {
    if (!g_drawn) return false;
    *x = (g_radarX + (*x * kW - g_radar.x) * g_radarScale) / kW;
    *y = (g_radarY + (*y * kH - g_radar.y) * g_radarScale) / kH;
    return true;
}

}   // namespace wc

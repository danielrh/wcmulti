/*
 *  Privateer's added ships' cockpits (wcnet_priv_ships.h, docs/privateer.md section 42): made at run time from the
 *  game's own cockpit files.  The user (2026-11-27): "It would look like a very cramped version of the centurion
 *  cockpit with 2 VDUs instead of one ... manufature at runtime the actual cockpit from the centurion and orion
 *  pieces ... the location of vdus etc can be takend from the stiletto_cp folder it's just the art looks too
 *  cartooney so should come from this game being cut and pasted instead."
 *
 *  None of the game's art is in this program: a ship's recipe is a list of cuts (which rectangle of which of the
 *  game's cockpits goes where) and the places of its instruments.  The recipe's source is
 *  scripts/privships/stilcock.py, which draws it for looking at and writes the table (wcnet_priv_stiletto.h); the
 *  code below does to the player's own files what the script does (their outputs are compared byte for byte:
 *  WCPRIVCKDUMP=<dir> writes this side's).
 *
 *  A cockpit file (DATA\COCKPITS\<name>.IFF, FORM COCK):
 *    FORM FRNT, RITE, BACK, LEFT (and TUR1, TUR2 a turret's): a view -- SHAP its picture (a shape pack of one 320 x
 *      200 shape) and TPLT its template: the spans of every row where the picture has NO pixel.  There the flight's
 *      picture shows: space, and the instruments, which are drawn under the cockpit;
 *    OFFS: the gunsight's rows above the screen's middle (the view's centre);  FONT;
 *    FORM CMFD: FORM AMFD per VDU (INFO: x1, y1, x2, y2, the view, the VDU's number and letter), SOFT;
 *    FORM CHUD: HINF (a colour, a box per view), FORM HSFT (the speeds' texts on the glass -- SSPD, ASPD: INFO a place
 *      from the box's corner and the label -- the target's and nav point's marks, the gunsight);
 *    FORM DIAL: RADR (INFO its box), SHLD (box, the eight bars' places, their art), ENER and FUEL (FORM VIEW: box,
 *      DATA the bar's direction and box, SHAP its art), AUTO (box, the light's two pictures), and -- the Tarsus's
 *      way, on the panel -- SSPD and ASPD (box, DATA the label);
 *    FORM DAMG, FORM CDMG (the damage's sparks: the PAK's pictures and their places).
 *  A shape: four words (its extents right, left, up, down of its origin), then stretches of a row: a word (pixels
 *  * 2, + 1 packed), x, y, the pixels -- packed as pieces of (count * 2 + 1, colour) or (count * 2, colours); a zero
 *  word ends it.  A shape pack: its length, a table of offsets (24 bits), the shapes.
 */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <algorithm>
#include "wcnet_priv_ships.h"
#include "wcnet_log.h"

namespace wc {

namespace {

struct PrivCut { int op, src, sx, sy, w, h, dx, dy; };
struct PrivCockpitLayout { int vduLeft[4], vduRight[4], radar[4], shield[4], fuel[4], energy[4], set[4], kps[4], autopilot[4], sight[2]; };
#include "wcnet_priv_stiletto.h"
#include "wcnet_priv_demon.h"

typedef std::vector<Bit8u> Bytes;
enum { W = 320, H = 200, kNone = -1 };

// ---- IFF ------------------------------------------------------------------------------------------------------------

struct Chunk {
    std::string tag;            // a chunk's tag, or a FORM's type
    bool form;
    Bytes data;
    std::vector<Chunk> kids;
    Chunk() : form(false) {}
    // The n-th child of that name (0: none).
    const Chunk *find(const char *name, int n = 0) const {
        for (size_t i = 0; i < kids.size(); i++) if (kids[i].tag == name && n-- == 0) return &kids[i];
        return 0;
    }
    Chunk *find(const char *name, int n = 0) { return const_cast<Chunk *>(static_cast<const Chunk *>(this)->find(name, n)); }
};

Bit32u be32(const Bit8u *p) { return ((Bit32u)p[0] << 24) | ((Bit32u)p[1] << 16) | ((Bit32u)p[2] << 8) | p[3]; }
Bit32u le32(const Bit8u *p) { return ((Bit32u)p[3] << 24) | ((Bit32u)p[2] << 16) | ((Bit32u)p[1] << 8) | p[0]; }
int le16s(const Bit8u *p) { return (Bit16s)(p[0] | (p[1] << 8)); }
void add16(Bytes &v, int x) { v.push_back((Bit8u)x); v.push_back((Bit8u)(x >> 8)); }
void add32(Bytes &v, Bit32u x) { add16(v, (int)(x & 0xFFFF)); add16(v, (int)(x >> 16)); }
void add32be(Bytes &v, Bit32u x) { v.push_back((Bit8u)(x >> 24)); v.push_back((Bit8u)(x >> 16)); v.push_back((Bit8u)(x >> 8)); v.push_back((Bit8u)x); }

bool iff_parse(const Bytes &d, size_t at, size_t end, std::vector<Chunk> *out, int depth = 0) {
    while (at + 8 <= end) {
        const Bit32u n = be32(&d[at + 4]);
        if (n > end - at - 8 || depth > 8) return false;
        Chunk c;
        if (!memcmp(&d[at], "FORM", 4)) {
            if (n < 4) return false;
            c.form = true;
            c.tag.assign((const char *)&d[at + 8], 4);
            if (!iff_parse(d, at + 12, at + 8 + n, &c.kids, depth + 1)) return false;
        } else {
            c.tag.assign((const char *)&d[at], 4);
            c.data.assign(d.begin() + at + 8, d.begin() + at + 8 + n);
        }
        out->push_back(c);
        at += 8 + n + (n & 1);
    }
    return true;
}

bool iff_root(const Bytes &d, Chunk *root) {
    std::vector<Chunk> top;
    if (d.size() < 12 || !iff_parse(d, 0, d.size(), &top) || top.empty() || !top[0].form) return false;
    *root = top[0];
    return true;
}

void iff_build(const Chunk &c, Bytes *out) {
    if (c.form) {
        Bytes body(c.tag.begin(), c.tag.end());
        for (size_t i = 0; i < c.kids.size(); i++) iff_build(c.kids[i], &body);
        out->insert(out->end(), (const Bit8u *)"FORM", (const Bit8u *)"FORM" + 4);
        add32be(*out, (Bit32u)body.size());
        out->insert(out->end(), body.begin(), body.end());
        return;
    }
    out->insert(out->end(), c.tag.begin(), c.tag.end());
    add32be(*out, (Bit32u)c.data.size());
    out->insert(out->end(), c.data.begin(), c.data.end());
    if (c.data.size() & 1) out->push_back(0);
}

Chunk leaf(const char *tag, const Bytes &data) { Chunk c; c.tag = tag; c.data = data; return c; }
Chunk form(const char *type) { Chunk c; c.tag = type; c.form = true; return c; }

// A descent by names; 0 when any is missing.
const Chunk *path(const Chunk &root, const char *a, const char *b = 0, const char *c = 0) {
    const Chunk *k = root.find(a);
    if (k && b) k = k->find(b);
    if (k && c) k = k->find(c);
    return k;
}

// ---- Shapes ---------------------------------------------------------------------------------------------------------

struct Pixel { int x, y; Bit8u c; };
struct Shape { int ext[4]; std::vector<Pixel> pix; };      // (in the file's order: a row's stretches left to right, rows down)

bool shape_decode(const Bytes &v, size_t at, Shape *out) {
    if (at + 8 > v.size()) return false;
    for (int i = 0; i < 4; i++) out->ext[i] = le16s(&v[at + 2 * i]);
    at += 8;
    out->pix.clear();
    for (;;) {
        if (at + 2 > v.size()) return false;
        const int h = v[at] | (v[at + 1] << 8);
        if (!h) return true;
        if (at + 6 > v.size()) return false;
        int x = le16s(&v[at + 2]);
        const int y = le16s(&v[at + 4]);
        at += 6;
        int n = h >> 1;
        if (!(h & 1)) {
            if (at + n > v.size()) return false;
            for (int i = 0; i < n; i++) { Pixel p = { x + i, y, v[at + i] }; out->pix.push_back(p); }
            at += n;
            continue;
        }
        while (n > 0) {
            if (at + 2 > v.size()) return false;
            const int c = v[at++], r = c >> 1;
            if (!r) return false;
            if (!(c & 1) && at + r > v.size()) return false;
            for (int i = 0; i < r; i++) { Pixel p = { x + i, y, (c & 1) ? v[at] : v[at + i] }; out->pix.push_back(p); }
            at += (c & 1) ? 1 : r;
            x += r; n -= r;
        }
    }
}

// A pack's shapes' offsets.
bool pack_offsets(const Bytes &v, std::vector<size_t> *out) {
    if (v.size() < 8) return false;
    const size_t first = le32(&v[4]) & 0xFFFFFF;
    if (first < 8 || first > v.size() || (first - 4) % 4) return false;
    for (size_t j = 0; j < (first - 4) / 4; j++) out->push_back(le32(&v[4 + 4 * j]) & 0xFFFFFF);
    return true;
}

bool pack_shape(const Bytes &v, size_t index, Shape *out) {
    std::vector<size_t> offs;
    return pack_offsets(v, &offs) && index < offs.size() && shape_decode(v, offs[index], out);
}

// A stretch of a row packed: repeats of 3 or more as (count * 2 + 1, colour), the rest as (count * 2, colours).
void pack_run(const Bit8u *run, int len, Bytes *out) {
    Bytes lit;
    int k = 0;
    while (k <= len) {
        int n = 1;
        if (k < len) while (k + n < len && run[k + n] == run[k] && n < 127) n++;
        if (k == len || n >= 3) {
            for (size_t i = 0; i < lit.size(); i += 127) {
                const size_t part = lit.size() - i < 127 ? lit.size() - i : 127;
                out->push_back((Bit8u)(part * 2));
                out->insert(out->end(), lit.begin() + i, lit.begin() + i + part);
            }
            lit.clear();
            if (k == len) break;
            out->push_back((Bit8u)(n * 2 + 1));
            out->push_back(run[k]);
        } else {
            lit.insert(lit.end(), run + k, run + k + n);
        }
        k += n;
    }
}

// A canvas (kNone: no pixel) from (x0, y0) as a shape whose origin is the canvas's (ox, oy).
void shape_encode(const std::vector<int> &canvas, int w, int h, int ox, int oy, const int ext[4], Bytes *out) {
    for (int i = 0; i < 4; i++) add16(*out, ext[i]);
    Bytes run;
    for (int y = 0; y < h; y++) {
        int x = 0;
        while (x < w) {
            if (canvas[y * w + x] == kNone) { x++; continue; }
            const int x0 = x;
            run.clear();
            while (x < w && canvas[y * w + x] != kNone) run.push_back((Bit8u)canvas[y * w + x++]);
            add16(*out, (int)run.size() * 2 + 1);
            add16(*out, x0 - ox);
            add16(*out, y - oy);
            pack_run(&run[0], (int)run.size(), out);
        }
    }
    add16(*out, 0);
}

void pack_build(const Bytes &shape, Bytes *out) {
    add32(*out, 8 + (Bit32u)shape.size());
    add32(*out, 8);
    out->insert(out->end(), shape.begin(), shape.end());
}

// ---- The recipe -----------------------------------------------------------------------------------------------------

bool view_canvas(const Chunk &cockpit, const char *view, std::vector<int> *canvas) {
    const Chunk *shap = path(cockpit, view, "SHAP");
    Shape s;
    if (!shap || !pack_shape(shap->data, 0, &s)) return false;
    canvas->assign(W * H, kNone);
    for (size_t i = 0; i < s.pix.size(); i++) {
        const Pixel &p = s.pix[i];
        if (p.x >= 0 && p.x < W && p.y >= 0 && p.y < H) (*canvas)[p.y * W + p.x] = p.c;
    }
    return true;
}

// (onto what `out` holds)
bool compose_onto(const PrivCut *cuts, size_t count, const std::vector<int> src[3], std::vector<int> *out) {
    for (size_t k = 0; k < count; k++) {
        const PrivCut &c = cuts[k];
        if (c.src < 0 || c.src > 2) return false;
        int colour = kNone;
        if (c.op == 2) {
            if (c.sx < 0 || c.sx >= W || c.sy < 0 || c.sy >= H) return false;
            colour = src[c.src][c.sy * W + c.sx];
            if (colour == kNone) return false;         // (another release's art: the recipe does not fit it)
        }
        for (int j = 0; j < c.h; j++) {
            for (int i = 0; i < c.w; i++) {
                const int x = c.dx + i, y = c.dy + j;
                if (x < 0 || x >= W || y < 0 || y >= H) continue;
                int &to = (*out)[y * W + x];
                if (c.op == 2) { to = colour; continue; }
                if (c.op == 3) { to = kNone; continue; }
                const int sx = c.op == 4 ? c.sx + c.w - 1 - i : c.sx + i, sy = c.sy + j;      // (4: the source's pixels copied turned left to right)
                const int p = sx >= 0 && sx < W && sy >= 0 && sy < H ? src[c.src][sy * W + sx] : kNone;
                if (p != kNone) to = p;
                else if (c.op == 1) to = kNone;
            }
        }
    }
    return true;
}

bool compose(const PrivCut *cuts, size_t count, const std::vector<int> src[3], std::vector<int> *out) {
    out->assign(W * H, kNone);
    return compose_onto(cuts, count, src, out);
}

// A view's template: the spans of every row where the picture has no pixel.
void tplt_build(const std::vector<int> &canvas, Bytes *out) {
    Bytes spans;
    int rows = 0;
    for (int y = 0; y < H; y++) {
        int x = 0;
        while (x < W) {
            if (canvas[y * W + x] != kNone) { x++; continue; }
            const int x0 = x;
            while (x < W && canvas[y * W + x] == kNone) x++;
            add16(spans, x0); add16(spans, y); add16(spans, x - x0);
            rows = y + 1;
        }
    }
    add16(spans, 0xFFFF);
    add16(*out, (int)(12 + spans.size()) / 2);
    add16(*out, 2); add16(*out, W); add16(*out, rows); add16(*out, 0); add16(*out, 0);
    out->insert(out->end(), spans.begin(), spans.end());
}

Bytes rect(int x, int y, int w, int h) { Bytes b; add16(b, x); add16(b, y); add16(b, x + w); add16(b, y + h); return b; }

// Four words moved by (dx, dy).
Bytes moved(const Bit8u *info, int dx, int dy) {
    Bytes b;
    for (int i = 0; i < 4; i++) add16(b, le16s(info + 2 * i) + ((i & 1) ? dy : dx));
    return b;
}

void centre(const Bit8u *info, int *cx, int *cy) {
    *cx = (le16s(info) + le16s(info + 4)) >> 1;
    *cy = (le16s(info + 2) + le16s(info + 6)) >> 1;
}

// A gauge's FORM VIEW moved so that its box's middle is the bay's.
bool gauge(const Chunk *view, const int r[4], Chunk *out) {
    const Chunk *info = view ? view->find("INFO") : 0, *data = view ? view->find("DATA") : 0, *shap = view ? view->find("SHAP") : 0;
    if (!info || !data || !shap || info->data.size() != 8 || data->data.size() != 9) return false;
    int cx, cy;
    centre(&info->data[0], &cx, &cy);
    const int dx = r[0] + r[2] / 2 - cx, dy = r[1] + r[3] / 2 - cy;
    *out = form("VIEW");
    out->kids.push_back(leaf("INFO", moved(&info->data[0], dx, dy)));
    Bytes d(1, data->data[0]);
    const Bytes m = moved(&data->data[1], dx, dy);
    d.insert(d.end(), m.begin(), m.end());
    out->kids.push_back(leaf("DATA", d));
    out->kids.push_back(*shap);
    return true;
}

Chunk amfd(const int r[4], int number, int letter) {
    Bytes b;
    for (int i = 0; i < 4; i++) add16(b, r[i]);
    b.push_back(0); b.push_back((Bit8u)number); b.push_back((Bit8u)letter);
    Chunk f = form("AMFD");
    f.kids.push_back(leaf("INFO", b));
    return f;
}

// (backCuts: cuts made of the Centurion's view behind, which is then drawn backDown rows lower; none: that view as it is)
bool recipe_cockpit(PrivTreFile file, const PrivCut *cuts, size_t cutCount, const PrivCut *backCuts, size_t backCount, int backDown, const PrivCockpitLayout &L, Bytes *iff, Bytes *pak) {
    static const char *const names[3] = { "FIGHTCK", "TUGCK", "CLUNKCK" };
    Chunk ck[3];
    std::vector<int> src[3];
    for (int i = 0; i < 3; i++) {
        Bytes d;
        if (!file(std::string("..\\..\\DATA\\COCKPITS\\") + names[i] + ".IFF", &d) || !iff_root(d, &ck[i]) || ck[i].tag != "COCK" ||
            !view_canvas(ck[i], "FRNT", &src[i])) return false;
    }
    if (!file("..\\..\\DATA\\COCKPITS\\FIGHTCK.PAK", pak)) return false;
    const Chunk &cent = ck[0], &tug = ck[1], &clunk = ck[2];

    std::vector<int> canvas;
    if (!compose(cuts, cutCount, src, &canvas)) return false;
    Chunk frnt = form("FRNT");
    {
        static const int ext[4] = { W - 1, 0, 0, H - 1 };
        Bytes shape, pack, tplt;
        shape_encode(canvas, W, H, 0, 0, ext, &shape);
        pack_build(shape, &pack);
        tplt_build(canvas, &tplt);
        frnt.kids.push_back(leaf("SHAP", pack));
        frnt.kids.push_back(leaf("TPLT", tplt));
    }

    const Chunk *soft = path(cent, "CMFD", "SOFT"), *hinf = path(cent, "CHUD", "HINF"), *hsftIn = path(cent, "CHUD", "HSFT"),
                *hdamg = path(cent, "CHUD", "DAMG"), *dc = cent.find("DIAL");
    const Chunk *sh = dc ? dc->find("SHLD") : 0, *autoIn = dc ? dc->find("AUTO") : 0;
    const Chunk *rite = cent.find("RITE"), *back = cent.find("BACK"), *left = cent.find("LEFT"), *font = cent.find("FONT"),
                *damg = cent.find("DAMG"), *cdmg = cent.find("CDMG");
    if (!soft || !hinf || hinf->data.size() < 9 || !hsftIn || !hdamg || !sh || !autoIn || !rite || !back || !left || !font || !damg || !cdmg) return false;
    const Chunk *shInfo = sh->find("INFO"), *shData = sh->find("DATA"), *shShap = sh->find("SHAP"), *auInfo = autoIn->find("INFO"), *auShap = autoIn->find("SHAP");
    if (!shInfo || !shData || !shShap || !auInfo || auInfo->data.size() != 8 || !auShap) return false;

    Chunk cmfd = form("CMFD");
    cmfd.kids.push_back(amfd(L.vduLeft, 0x1A, 'l'));
    cmfd.kids.push_back(amfd(L.vduRight, 0x1B, 'r'));
    cmfd.kids.push_back(*soft);

    Chunk chud = form("CHUD");
    {
        Bytes h(hinf->data.begin(), hinf->data.begin() + 9);       // the colour, the forward view's box; no turret's
        h.resize(17, 0);
        chud.kids.push_back(leaf("HINF", h));
        Chunk hsft = form("HSFT");
        const int hx = le16s(&h[1]), hy = le16s(&h[3]);             // (the speeds' places are from the box's corner)
        for (size_t i = 0; i < hsftIn->kids.size(); i++) {
            Chunk k = hsftIn->kids[i];
            if (k.tag == "SSPD" || k.tag == "ASPD") {
                const int *r = k.tag == "SSPD" ? L.set : L.kps;
                Chunk *info = k.find("INFO");
                if (!info || info->data.size() < 4) return false;
                Bytes b; add16(b, r[0] - hx); add16(b, r[1] - hy);
                if (r[2]) b.resize(info->data.size(), 0);                   // (the number without its word: "SET ", "KPS " made empty)
                else b.insert(b.end(), info->data.begin() + 4, info->data.end());
                info->data = b;
            }
            hsft.kids.push_back(k);
        }
        chud.kids.push_back(hsft);
        chud.kids.push_back(*hdamg);
    }

    Chunk dial = form("DIAL");
    {
        Chunk radr = form("RADR");
        radr.kids.push_back(leaf("INFO", rect(L.radar[0], L.radar[1], L.radar[2], L.radar[3])));
        dial.kids.push_back(radr);
        Chunk shld = form("SHLD");
        const int scx = L.shield[0] + L.shield[2] / 2, scy = L.shield[1] + L.shield[3] / 2;
        Bytes b; add16(b, scx - 20); add16(b, scy - 18); add16(b, scx + 21); add16(b, scy + 19);
        shld.kids.push_back(leaf("INFO", b));
        shld.kids.push_back(*shData);
        shld.kids.push_back(*shShap);
        dial.kids.push_back(shld);
        Chunk ener = form("ENER"), fuel = form("FUEL"), view;
        if (L.energy[2] == 0) {                 // (no size: the Centurion's own gauge, where the Centurion has it)
            const Chunk *own = path(cent, "DIAL", "ENER");
            if (!own) return false;
            dial.kids.push_back(*own);
        } else {
            if (!gauge(path(clunk, "DIAL", "ENER", "VIEW"), L.energy, &view)) return false;
            ener.kids.push_back(view);
            dial.kids.push_back(ener);
        }
        if (!gauge(path(tug, "DIAL", "FUEL", "VIEW"), L.fuel, &view)) return false;
        fuel.kids.push_back(view);
        dial.kids.push_back(fuel);
        Chunk au = form("AUTO");
        int acx, acy;
        centre(&auInfo->data[0], &acx, &acy);
        au.kids.push_back(leaf("INFO", moved(&auInfo->data[0], L.autopilot[0] + L.autopilot[2] / 2 - acx, L.autopilot[1] + L.autopilot[3] / 2 - acy)));
        au.kids.push_back(*auShap);
        dial.kids.push_back(au);
    }

    Chunk behind = *back;
    if (backCount) {
        std::vector<int> bc;
        if (!view_canvas(cent, "BACK", &bc) || !compose_onto(backCuts, backCount, src, &bc) || backDown < 0 || backDown >= H) return false;
        bc.insert(bc.begin(), (size_t)backDown * W, kNone);
        bc.resize(W * H);
        static const int ext[4] = { W - 1, 0, 0, H - 1 };
        Bytes shape, pack, tplt;
        shape_encode(bc, W, H, 0, 0, ext, &shape);
        pack_build(shape, &pack);
        tplt_build(bc, &tplt);
        behind = form("BACK");
        behind.kids.push_back(leaf("SHAP", pack));
        behind.kids.push_back(leaf("TPLT", tplt));
    }
    Chunk root = form("COCK");
    root.kids.push_back(frnt);
    root.kids.push_back(*rite);
    root.kids.push_back(behind);
    root.kids.push_back(*left);
    Bytes offs; add16(offs, L.sight[0]); add16(offs, L.sight[1]);
    root.kids.push_back(leaf("OFFS", offs));
    root.kids.push_back(*font);
    root.kids.push_back(cmfd);
    root.kids.push_back(chud);
    root.kids.push_back(dial);
    root.kids.push_back(*damg);
    root.kids.push_back(*cdmg);
    iff->clear();
    iff_build(root, iff);
    return true;
}

bool read_host(const std::string &name, Bytes *out) {
    FILE *f = fopen(name.c_str(), "rb");
    if (!f) return false;
    out->clear();
    Bit8u buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->insert(out->end(), buf, buf + n);
    fclose(f);
    return true;
}

void dump_host(const std::string &leafName, const Bytes &d) {
    const char *dir = getenv("WCPRIVCKDUMP");       // (a rig's: what was made, for comparing with the script's)
    if (!dir) return;
    if (FILE *f = fopen((std::string(dir) + "/" + leafName).c_str(), "wb")) { if (!d.empty()) fwrite(&d[0], 1, d.size(), f); fclose(f); }
}

}   // namespace

// The Bolt Reflector's picture (the user, 2026-12-20: "can you make art for it?", "Use a combination of righteous
// fire speed enhancer and shield generator"; then "the combination sprite ... doesn't look right.  I think we should go
// with the speed enhancer but the sides of the shield rotated a bit on front and back...and coloration should be
// strictly steltek meaning glowey green and smooth metal").  Righteous Fire's Speed Enhancer is the body (its picture a
// filled rectangle: the ground joined to its corners left out); the shield generator's two dishes (its picture's
// left and right ends) are turned to the body's long axis (found from its pixels) and set on its two ends, the far
// one behind the body, the near one over it (its dark inside left open).  The colours are the bay's palette's
// (OPTPALS.PAK's 18th) two ramps alone: the body's saturated patches the green one (97-109) by their brightness, a
// spot at each dish's hub too; everything else the grey one (161-191) by its brightness evened with its neighbours'.
// Both sources are the player's own files' pictures (SHIPSTUF.IFF's SHAP: a pack of one shape).
bool priv_item_picture(PrivTreFile file, const std::vector<Bit8u> &shield, const std::vector<Bit8u> &enhancer, std::vector<Bit8u> *out) {
    enum { kBayPalette = 18, N = 160, O = 80, kMetal0 = 161, kMetalN = 31, kGreen0 = 97, kGreenN = 13 };
    Shape a, b;
    Bytes pals;
    std::vector<size_t> po;
    if (!pack_shape(shield, 0, &a) || !pack_shape(enhancer, 0, &b) || a.pix.empty() || b.pix.empty()) return false;
    if (!file("..\\..\\DATA\\OPTIONS\\OPTPALS.PAK", &pals) || !pack_offsets(pals, &po) || po.size() <= kBayPalette ||
        po[kBayPalette] + 4 + 768 > pals.size()) return false;
    const Bit8u *pal = &pals[po[kBayPalette] + 4];
    double lumOf[256], satOf[256];
    for (int i = 0; i < 256; i++) {
        const int r = pal[3 * i], g = pal[3 * i + 1], bl = pal[3 * i + 2], mx = std::max(r, std::max(g, bl)), mn = std::min(r, std::min(g, bl));
        lumOf[i] = (0.3 * r + 0.59 * g + 0.11 * bl) / 63.0;
        satOf[i] = mx ? (double)(mx - mn) / mx : 0;
    }
    int ax0 = a.pix[0].x, ax1 = ax0, ay0 = a.pix[0].y, ay1 = ay0, bx0 = b.pix[0].x, bx1 = bx0, by0 = b.pix[0].y, by1 = by0;
    for (size_t i = 0; i < a.pix.size(); i++) {
        ax0 = std::min(ax0, a.pix[i].x); ax1 = std::max(ax1, a.pix[i].x); ay0 = std::min(ay0, a.pix[i].y); ay1 = std::max(ay1, a.pix[i].y);
    }
    for (size_t i = 0; i < b.pix.size(); i++) {
        bx0 = std::min(bx0, b.pix[i].x); bx1 = std::max(bx1, b.pix[i].x); by0 = std::min(by0, b.pix[i].y); by1 = std::max(by1, b.pix[i].y);
    }
    if (ax0 < -O + 24 || ax1 >= O - 24 || ay0 < -O + 24 || ay1 >= O - 24 || bx0 < -O + 24 || bx1 >= O - 24 || by0 < -O + 24 || by1 >= O - 24) return false;
    // the body, its ground left out
    std::vector<int> body(N * N, kNone), dish(N * N, kNone);
    for (size_t i = 0; i < b.pix.size(); i++) body[(b.pix[i].y + O) * N + b.pix[i].x + O] = b.pix[i].c;
    for (size_t i = 0; i < a.pix.size(); i++) dish[(a.pix[i].y + O) * N + a.pix[i].x + O] = a.pix[i].c;
    const int ground = body[(by0 + O) * N + bx0 + O];
    {
        std::vector<int> todo;
        const int corners[4][2] = { { bx0, by0 }, { bx1, by0 }, { bx0, by1 }, { bx1, by1 } };
        for (int i = 0; i < 4; i++) todo.push_back((corners[i][1] + O) * N + corners[i][0] + O);
        while (!todo.empty()) {
            const int at = todo.back();
            todo.pop_back();
            if (body[at] != ground || ground == kNone) continue;
            body[at] = kNone;
            const int x = at % N, y = at / N;
            if (x > 0) todo.push_back(at - 1);
            if (x + 1 < N) todo.push_back(at + 1);
            if (y > 0) todo.push_back(at - N);
            if (y + 1 < N) todo.push_back(at + N);
        }
    }
    // its long axis
    double n = 0, mx = 0, my = 0;
    for (int i = 0; i < N * N; i++) if (body[i] != kNone) { n++; mx += i % N - O; my += i / N - O; }
    if (n < 400) return false;
    mx /= n; my /= n;
    double sxx = 0, syy = 0, sxy = 0;
    for (int i = 0; i < N * N; i++) if (body[i] != kNone) {
        const double dx = i % N - O - mx, dy = i / N - O - my;
        sxx += dx * dx; syy += dy * dy; sxy += dx * dy;
    }
    const double ang = 0.5 * atan2(2 * sxy, sxx - syy), ux = cos(ang), uy = sin(ang);
    double t0 = 0, t1 = 0;
    for (int i = 0; i < N * N; i++) if (body[i] != kNone) {
        const double t = (i % N - O - mx) * ux + (i / N - O - my) * uy;
        t0 = std::min(t0, t); t1 = std::max(t1, t);
    }
    // the layers: 1 the far dish, 2 the body, 3 the near dish
    std::vector<int> col(N * N, kNone), kind(N * N, 0);
    const double kInset = 2.0;
    double hub[2][2];
    for (int side = 0; side < 2; side++) {
        // (the far dish, the generator's right end, first: the body goes over it)
        const bool nearOne = side == 1;
        const int px0 = nearOne ? ax0 : ax1 - 17, px1 = nearOne ? ax0 + 16 : ax1;
        int qy0 = ay1, qy1 = ay0;
        for (size_t i = 0; i < a.pix.size(); i++) if (a.pix[i].x >= px0 && a.pix[i].x <= px1) { qy0 = std::min(qy0, a.pix[i].y); qy1 = std::max(qy1, a.pix[i].y); }
        const double cx = (px0 + px1) / 2.0, cy = (qy0 + qy1) / 2.0, t = nearOne ? t0 + kInset : t1 - kInset;
        const double tx = mx + ux * t, ty = my + uy * t;
        hub[side][0] = tx; hub[side][1] = ty;
        if (side == 1) for (int i = 0; i < N * N; i++) if (body[i] != kNone) { col[i] = body[i]; kind[i] = 2; }
        for (int Y = (int)ty - 22; Y <= (int)ty + 22; Y++) for (int X = (int)tx - 22; X <= (int)tx + 22; X++) {
            if (X < -O || X >= O || Y < -O || Y >= O) continue;
            const double dx = X - tx, dy = Y - ty;
            const int sx = (int)floor(cx + dx * ux + dy * uy + 0.5), sy = (int)floor(cy - dx * uy + dy * ux + 0.5);
            if (sx < px0 || sx > px1 || sy < -O || sy >= O) continue;
            const int v = dish[(sy + O) * N + sx + O], at = (Y + O) * N + X + O;
            if (v == kNone) continue;
            if (nearOne && kind[at] == 2 && lumOf[v] <= 0.22) continue;        // (its dark inside: the body shows)
            col[at] = v; kind[at] = nearOne ? 3 : 1;
        }
    }
    // the colours
    std::vector<char> glow(N * N, 0), keep(N * N, 0);
    for (int i = 0; i < N * N; i++) glow[i] = kind[i] == 2 && satOf[col[i]] > 0.45 && lumOf[col[i]] > 0.12;
    for (int y = 1; y < N - 1; y++) for (int x = 1; x < N - 1; x++) {
        if (!glow[y * N + x]) continue;
        int k = 0;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) k += glow[(y + j) * N + x + i];
        keep[y * N + x] = k >= 5;               // (patches, not specks)
    }
    std::vector<int> canvas(N * N, kNone);
    int x0 = N, x1 = -1, y0 = N, y1 = -1;
    for (int y = 1; y < N - 1; y++) for (int x = 1; x < N - 1; x++) {
        const int at = y * N + x;
        if (!kind[at]) continue;
        const double l = lumOf[col[at]];
        if (keep[at]) {
            const double t = std::min(1.0, std::max(0.0, (l - 0.1) / 0.6));
            canvas[at] = kGreen0 + (int)((1 - t) * (kGreenN - 1) + 0.5);
        } else {
            bool isHub = false;
            for (int h = 0; h < 2 && kind[at] != 2; h++) {
                const double dx = x - O - hub[h][0], dy = y - O - hub[h][1];
                isHub = isHub || dx * dx + dy * dy <= 5;
            }
            double sum = l;
            int cnt = 1;
            const int nb[4] = { at - 1, at + 1, at - N, at + N };
            for (int k = 0; k < 4; k++) if (kind[nb[k]]) { sum += lumOf[col[nb[k]]]; cnt++; }
            const double even = 0.5 * l + 0.5 * sum / cnt;
            const double t = std::min(1.0, std::max(0.0, even * (kind[at] == 2 ? 1.25 : 1.9)));
            canvas[at] = isHub ? kGreen0 + 3 : kMetal0 + (int)((1 - t) * (kMetalN - 1) + 0.5);
        }
        x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    if (x1 < 0) return false;
    // (set kRaise up from the pictures' origin: clear of the bay's "Cost" line)
    enum { kRaise = 5 };
    const int ext[4] = { x1 - O, O - x0, O + kRaise - y0, y1 - O - kRaise };
    Bytes shape;
    shape_encode(canvas, N, N, O, O + kRaise, ext, &shape);
    out->clear();
    pack_build(shape, out);
    dump_host("REFLECT.SHP", *out);
    return true;
}

bool priv_ship_cockpit(const PrivAddedShip &ship, PrivTreFile file, std::vector<Bit8u> *iff, std::vector<Bit8u> *pak) {
    // WCPRIVCKDIR=<dir>: <cockpit>.IFF and .PAK from there (a rig's: scripts/privships/stilcock.py --files, a recipe
    // tried before it is built in)
    if (const char *dir = getenv("WCPRIVCKDIR")) {
        if (read_host(std::string(dir) + "/" + ship.cockpit + ".IFF", iff) && read_host(std::string(dir) + "/" + ship.cockpit + ".PAK", pak)) return true;
    }
    if (!strcmp(ship.cockpit, "STILCK")) {
        if (!recipe_cockpit(file, kStilettoCuts, sizeof(kStilettoCuts) / sizeof(kStilettoCuts[0]), kStilettoBack, sizeof(kStilettoBack) / sizeof(kStilettoBack[0]), kStilettoBackDown, kStilettoLayout, iff, pak)) return false;
    } else if (!strcmp(ship.cockpit, "DEMNCK")) {
        if (!recipe_cockpit(file, kDemonCuts, sizeof(kDemonCuts) / sizeof(kDemonCuts[0]), 0, 0, 0, kDemonLayout, iff, pak)) return false;
    } else {
        return false;
    }
    dump_host(std::string(ship.cockpit) + ".IFF", *iff);
    dump_host(std::string(ship.cockpit) + ".PAK", *pak);
    return true;
}

// The ship's appearance with a picture for the weapons display (FORM MFDS's WEAP).  A ship no player flew has none,
// and the display reads it (the game's error 150E): its own target-display drawing -- the first four parts: the two
// halves, the body, the engines -- as one shape, nose up, in the colour the Centurion's picture uses most.
// False: the appearance is good as it is (it has one), or cannot be read.
bool priv_ship_appearance(const PrivAddedShip &ship, PrivTreFile file, std::vector<Bit8u> *iff) {
    if (const char *dir = getenv("WCPRIVCKDIR")) {
        if (read_host(std::string(dir) + "/" + ship.appearance + ".IFF", iff)) return true;
    }
    Bytes d, cd;
    Chunk root, croot;
    if (!file(std::string("..\\..\\DATA\\APPEARNC\\") + ship.appearance + ".IFF", &d) || !iff_root(d, &root)) return false;
    Chunk *bm = root.find("BM3D");
    Chunk *mfds = bm ? bm->find("MFDS") : 0;
    const Chunk *targ = mfds ? mfds->find("TARG") : 0;
    if (!targ || mfds->find("WEAP")) return false;
    if (!file("..\\..\\DATA\\APPEARNC\\FIGHTER.IFF", &cd) || !iff_root(cd, &croot)) return false;
    const Chunk *cweap = path(croot, "BM3D", "MFDS", "WEAP");
    Shape cs;
    if (!cweap || !pack_shape(cweap->data, 0, &cs) || cs.pix.empty()) return false;
    int used[256] = {0}, colour = 0;
    for (size_t i = 0; i < cs.pix.size(); i++) used[cs.pix[i].c]++;
    for (int i = 1; i < 256; i++) if (used[i] > used[colour]) colour = i;

    int ext[4] = {0, 0, 0, 0};
    std::vector<Pixel> all;
    for (int part = 0; part < 4; part++) {
        Shape s;
        if (!pack_shape(targ->data, part, &s)) return false;
        for (int i = 0; i < 4; i++) if (part == 0 || s.ext[i] > ext[i]) ext[i] = s.ext[i];
        all.insert(all.end(), s.pix.begin(), s.pix.end());
    }
    // (nose up: y turned over, the extents up and down exchanged)
    const int flipped[4] = { ext[0], ext[1], ext[3], ext[2] };
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    for (size_t i = 0; i < all.size(); i++) {
        all[i].y = -all[i].y;
        if (i == 0 || all[i].x < x0) x0 = all[i].x;
        if (i == 0 || all[i].x > x1) x1 = all[i].x;
        if (i == 0 || all[i].y < y0) y0 = all[i].y;
        if (i == 0 || all[i].y > y1) y1 = all[i].y;
    }
    if (all.empty() || x1 - x0 > 400 || y1 - y0 > 400) return false;
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    std::vector<int> canvas(w * h, kNone);
    for (size_t i = 0; i < all.size(); i++) canvas[(all[i].y - y0) * w + (all[i].x - x0)] = colour;
    Bytes shape, pack;
    shape_encode(canvas, w, h, -x0, -y0, flipped, &shape);
    pack_build(shape, &pack);
    mfds->kids.push_back(leaf("WEAP", pack));
    iff->clear();
    iff_build(root, iff);
    dump_host(std::string(ship.appearance) + ".IFF", *iff);
    return true;
}

// The ship in its hull's upgrade bay.  OPTIONS\SHIPART.IFF: FORM SHAR { per hull FORM FIGH, MRCH, CLNK, TUGS { FORM
// APPR { SHAP: the ship as it stands in the bay, a 320 x 200 shape }, FORM GUNS { FORM GUNT per kind: INFO, DESC the
// mounts, SHAP its picture on each }, FORM MISC } }.  The only pictures of an added ship are its appearance's views
// (VSHP: 37 packs of one shape, in the flight's palette, PALETTE\SPACE.PAL).  One of them is made twice the size for the
// bay (the user: "want size to fill the screen mostly"), each pixel given the nearest of the colours the hull's own
// picture uses, by the bay's palette (OPTIONS\OPTPALS.PAK's 18th: the one whose colours the Centurion's picture
// shows on the screen; measured).  The guns' pictures, drawn where the hull's own ship has its mounts, are emptied.
bool priv_ship_bay(const PrivAddedShip &ship, PrivTreFile file, const std::vector<Bit8u> &shipart, std::vector<Bit8u> *out) {
    static const char *const tags[4] = { "CLNK", "TUGS", "FIGH", "MRCH" };
    enum { kBayPalette = 18 };
    Chunk root;
    Bytes app, space, pals;
    if (ship.hull < 0 || ship.hull > 3 || ship.bayView < 0 || !iff_root(shipart, &root)) return false;
    Chunk *hull = root.find(tags[ship.hull]);
    Chunk *appr = hull ? hull->find("APPR") : 0;
    Chunk *shap = appr ? appr->find("SHAP") : 0;
    Shape own;
    if (!shap || !pack_shape(shap->data, 0, &own) || own.pix.empty()) return false;
    if (!file(std::string("..\\..\\DATA\\APPEARNC\\") + ship.appearance + ".IFF", &app) || !file("..\\..\\DATA\\PALETTE\\SPACE.PAL", &space) ||
        !file("..\\..\\DATA\\OPTIONS\\OPTPALS.PAK", &pals) || space.size() < 4 + 768) return false;
    std::vector<size_t> po;
    if (!pack_offsets(pals, &po) || po.size() <= kBayPalette || po[kBayPalette] + 4 + 768 > pals.size()) return false;
    const Bit8u *bay = &pals[po[kBayPalette] + 4], *fly = &space[4];
    bool used[256] = { false };
    for (size_t i = 0; i < own.pix.size(); i++) used[own.pix[i].c] = true;
    used[0] = false;

    // the view: the n-th pack of VSHP
    Chunk aroot;
    if (!iff_root(app, &aroot)) return false;
    const Chunk *vshp = path(aroot, "BM3D", "VSHP");
    if (!vshp) return false;
    const Bytes &v = vshp->data;
    size_t at = 0;
    for (int k = 0; k < ship.bayView; k++) {
        if (at + 8 > v.size() || le32(&v[at]) < 8) return false;
        at += le32(&v[at]);
    }
    Shape view;
    if (at + 8 > v.size() || !shape_decode(v, at + (le32(&v[at + 4]) & 0xFFFFFF), &view) || view.pix.empty()) return false;
    int x0 = view.pix[0].x, x1 = x0, y0 = view.pix[0].y, y1 = y0;
    for (size_t i = 0; i < view.pix.size(); i++) {
        const Pixel &p = view.pix[i];
        if (p.x < x0) x0 = p.x;
        if (p.x > x1) x1 = p.x;
        if (p.y < y0) y0 = p.y;
        if (p.y > y1) y1 = p.y;
    }
    const int sw = x1 - x0 + 1, sh = y1 - y0 + 1;
    if (sw > 400 || sh > 400) return false;
    std::vector<int> src(sw * sh, kNone);
    for (size_t i = 0; i < view.pix.size(); i++) {
        const Pixel &p = view.pix[i];
        src[(p.y - y0) * sw + (ship.bayMirror ? x1 - p.x : p.x - x0)] = p.c;
    }
    // Twice the size, the pixel-art way (each pixel made four: a corner takes its two neighbours' colour where they
    // agree and the others differ -- edges stay edges, nothing is blurred), in the bay's room for it: right of the
    // dealer's panel, above the floor's rail.
    const int dw = sw * 2, dh = sh * 2;
    std::vector<int> big(dw * dh, kNone);
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            const int e = src[y * sw + x];
            const int b = y > 0 ? src[(y - 1) * sw + x] : kNone, h = y + 1 < sh ? src[(y + 1) * sw + x] : kNone;
            const int d = x > 0 ? src[y * sw + x - 1] : kNone, f = x + 1 < sw ? src[y * sw + x + 1] : kNone;
            int e0 = e, e1 = e, e2 = e, e3 = e;
            if (b != h && d != f) {
                if (d == b) e0 = d;
                if (b == f) e1 = f;
                if (d == h) e2 = d;
                if (h == f) e3 = f;
            }
            big[(2 * y) * dw + 2 * x] = e0; big[(2 * y) * dw + 2 * x + 1] = e1;
            big[(2 * y + 1) * dw + 2 * x] = e2; big[(2 * y + 1) * dw + 2 * x + 1] = e3;
        }
    }
    enum { kLeft = 100, kRight = 320, kTop = 22, kBottom = 150 };
    const int dx = kLeft + (kRight - kLeft - dw) / 2 + ship.bayRight, dy = kBottom - dh - (kBottom - kTop - dh) / 3;
    std::vector<int> canvas(W * H, kNone);
    int nearest[256];
    for (int i = 0; i < 256; i++) nearest[i] = -1;
    for (int y = 0; y < dh; y++) {
        for (int x = 0; x < dw; x++) {
            const int c0 = big[y * dw + x];
            if (c0 == kNone || dx + x < 0 || dx + x >= W || dy + y < 0 || dy + y >= H) continue;
            if (nearest[c0] < 0) {
                const int R = fly[3 * c0], G = fly[3 * c0 + 1], B = fly[3 * c0 + 2];
                long best = -1;
                for (int c = 1; c < 256; c++) {
                    if (!used[c]) continue;
                    const long dd = (long)(bay[3 * c] - R) * (bay[3 * c] - R) + (long)(bay[3 * c + 1] - G) * (bay[3 * c + 1] - G) + (long)(bay[3 * c + 2] - B) * (bay[3 * c + 2] - B);
                    if (best < 0 || dd < best) { best = dd; nearest[c0] = c; }
                }
                if (nearest[c0] < 0) return false;
            }
            canvas[(dy + y) * W + dx + x] = nearest[c0];
        }
    }
    Bytes shape, pack;
    shape_encode(canvas, W, H, 0, 0, own.ext, &shape);
    pack_build(shape, &pack);
    shap->data = pack;

    // the guns' pictures: each an empty shape (a mounted gun is not drawn; its place in the bay still sells it)
    if (Chunk *guns = hull->find("GUNS")) {
        for (size_t g = 0; g < guns->kids.size(); g++) {
            Chunk *gs = guns->kids[g].find("SHAP");
            std::vector<size_t> offs;
            if (!gs || !pack_offsets(gs->data, &offs) || offs.empty()) continue;
            Bytes empty, all;
            for (int i = 0; i < 4; i++) add16(empty, 0);
            add16(empty, 0);
            add32(all, (Bit32u)(4 + 4 * offs.size() + empty.size() * offs.size()));
            for (size_t k = 0; k < offs.size(); k++) add32(all, (Bit32u)(4 + 4 * offs.size() + empty.size() * k));
            for (size_t k = 0; k < offs.size(); k++) all.insert(all.end(), empty.begin(), empty.end());
            gs->data = all;
        }
    }
    out->clear();
    iff_build(root, out);
    return true;
}

// A view of an appearance (the n-th pack of VSHP) as a canvas of the flight's colours.
bool appearance_view(PrivTreFile file, const char *appearance, int n, bool mirror, std::vector<int> *src, int *sw, int *sh) {
    Bytes app;
    Chunk aroot;
    if (!file(std::string("..\\..\\DATA\\APPEARNC\\") + appearance + ".IFF", &app) || !iff_root(app, &aroot)) return false;
    const Chunk *vshp = path(aroot, "BM3D", "VSHP");
    if (!vshp) return false;
    const Bytes &v = vshp->data;
    size_t at = 0;
    for (int k = 0; k < n; k++) {
        if (at + 8 > v.size() || le32(&v[at]) < 8) return false;
        at += le32(&v[at]);
    }
    Shape view;
    if (at + 8 > v.size() || !shape_decode(v, at + (le32(&v[at + 4]) & 0xFFFFFF), &view) || view.pix.empty()) return false;
    int x0 = view.pix[0].x, x1 = x0, y0 = view.pix[0].y, y1 = y0;
    for (size_t i = 0; i < view.pix.size(); i++) {
        const Pixel &p = view.pix[i];
        if (p.x < x0) x0 = p.x;
        if (p.x > x1) x1 = p.x;
        if (p.y < y0) y0 = p.y;
        if (p.y > y1) y1 = p.y;
    }
    *sw = x1 - x0 + 1; *sh = y1 - y0 + 1;
    if (*sw > 400 || *sh > 400) return false;
    src->assign(*sw * *sh, kNone);
    for (size_t i = 0; i < view.pix.size(); i++) {
        const Pixel &p = view.pix[i];
        (*src)[(p.y - y0) * *sw + (mirror ? x1 - p.x : p.x - x0)] = p.c;
    }
    return true;
}

// The ship in the takeoff and landing scenes.  MIDGAMES\TAKEOFFS.PAK and LANDINGS.PAK: a pack (the offsets' top byte
// 0xC1) of the scene's palette (4 bytes, then 256 colours), a small picture, and per scene ship (SHIP2CHR.IFF's
// number, entries 2-5) a pack of 30 shapes: the ship flying past, each frame in one box.  The added ship's frames
// are made from one view of its appearance, as wide as the hull's ship is in each frame and about the same place,
// in the nearest of the colours the hull's frames use.
bool priv_ship_scene(const PrivAddedShip &ship, PrivTreFile file, const std::vector<Bit8u> &pak, bool landing, std::vector<Bit8u> *out) {
    std::vector<size_t> offs;
    Bytes space;
    if (ship.sceneView < 0 || !pack_offsets(pak, &offs) || offs.size() < (size_t)ship.sceneShip + 3 || !file("..\\..\\DATA\\PALETTE\\SPACE.PAL", &space) || space.size() < 4 + 768) return false;
    const size_t which = 2 + ship.sceneShip;
    std::vector<Bytes> parts;
    for (size_t i = 0; i < offs.size(); i++) {
        const size_t end = i + 1 < offs.size() ? offs[i + 1] : pak.size();
        if (offs[i] > end || end > pak.size()) return false;
        parts.push_back(Bytes(pak.begin() + offs[i], pak.begin() + end));
    }
    if (parts[0].size() < 4 + 768) return false;
    const Bit8u *pal = &parts[0][4], *fly = &space[4];
    std::vector<size_t> frames;
    if (!pack_offsets(parts[which], &frames) || frames.empty()) return false;
    std::vector<Shape> own(frames.size());
    bool used[256] = { false };
    for (size_t f = 0; f < frames.size(); f++) {
        if (!shape_decode(parts[which], frames[f], &own[f]) || own[f].pix.empty()) return false;
        for (size_t i = 0; i < own[f].pix.size(); i++) used[own[f].pix[i].c] = true;
    }
    used[0] = false;
    // The ship turns as it passes, as the game's own do (the user: "The ship should rotate as it lands or launches
    // like the others do").  The game's frames: taking off, it comes at the camera's left, passes nose to the right
    // and leaves tail on; landing, it passes nose to the left and leaves.  Ours: the five views between nose-on and
    // tail-on of the ring that `sceneView` begins (nose-on its first), by the frame's place in the scene.
    static const Bit8u kTakeoff[30] = { 1,1,1,1,1,1,1,1,1,1, 2,2,2,2, 3,3,3,3,3, 4,4,4,4, 5,5,5,5,5,5,5 };
    static const Bit8u kLanding[30] = { 3,3,3,3,3,3,3,3,3, 4,4,4,4,4, 5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5 };
    std::vector<int> views[6];
    int vw[6], vh[6];
    for (int v = 1; v <= 5; v++) if (!appearance_view(file, ship.appearance, ship.sceneView + v, landing, &views[v], &vw[v], &vh[v])) return false;
    int nearest[256];
    for (int c0 = 0; c0 < 256; c0++) {
        const int R = fly[3 * c0], G = fly[3 * c0 + 1], B = fly[3 * c0 + 2];
        long best = -1;
        nearest[c0] = 1;
        for (int c = 1; c < 256; c++) {
            if (!used[c]) continue;
            const long dd = (long)(pal[3 * c] - R) * (pal[3 * c] - R) + (long)(pal[3 * c + 1] - G) * (pal[3 * c + 1] - G) + (long)(pal[3 * c + 2] - B) * (pal[3 * c + 2] - B);
            if (best < 0 || dd < best) { best = dd; nearest[c0] = c; }
        }
    }
    Bytes shapes;
    std::vector<Bit32u> at;
    for (size_t f = 0; f < own.size(); f++) {
        int x0 = own[f].pix[0].x, x1 = x0, y0 = own[f].pix[0].y, y1 = y0;
        for (size_t i = 0; i < own[f].pix.size(); i++) {
            const Pixel &p = own[f].pix[i];
            if (p.x < x0) x0 = p.x;
            if (p.x > x1) x1 = p.x;
            if (p.y < y0) y0 = p.y;
            if (p.y > y1) y1 = p.y;
        }
        const size_t step = f * 30 / own.size();
        const int v = landing ? kLanding[step] : kTakeoff[step];
        const std::vector<int> &src = views[v];
        const int sw = vw[v], sh = vh[v];
        // as wide as the hull's ship is in the frame, but never drawn more than a quarter larger than it was
        // painted (a short ship's side view as long as the Centurion's is all blocks)
        double scale = (double)(x1 - x0 + 1) / sw;
        if (scale > 1.25) scale = 1.25;
        const int dw = (int)(sw * scale + 0.5) > 0 ? (int)(sw * scale + 0.5) : 1, dh = (int)(sh * scale + 0.5) > 0 ? (int)(sh * scale + 0.5) : 1;
        x0 = (x0 + x1) / 2 - dw / 2;
        const int top = (y0 + y1) / 2 - dh / 2;
        // a canvas about the frame's box, with room above and below it
        const int cw = dw, ch = dh, ox = -x0, oy = -top;
        std::vector<int> canvas(cw * ch, kNone);
        for (int y = 0; y < dh; y++) {
            for (int x = 0; x < dw; x++) {
                const int sx = (int)((x + 0.5) / scale), sy = (int)((y + 0.5) / scale);
                if (sx >= sw || sy >= sh || src[sy * sw + sx] == kNone) continue;
                canvas[y * cw + x] = nearest[src[sy * sw + sx]];
            }
        }
        at.push_back((Bit32u)shapes.size());
        shape_encode(canvas, cw, ch, ox, oy, own[f].ext, &shapes);
    }
    Bytes anim;
    add32(anim, (Bit32u)(4 + 4 * at.size() + shapes.size()));
    for (size_t f = 0; f < at.size(); f++) add32(anim, (Bit32u)(4 + 4 * at.size() + at[f]) | (le32(&parts[which][4 + 4 * f]) & 0xFF000000u));
    anim.insert(anim.end(), shapes.begin(), shapes.end());
    parts[which] = anim;
    out->clear();
    Bit32u total = 4 + 4 * (Bit32u)parts.size(), place = total;
    for (size_t i = 0; i < parts.size(); i++) total += (Bit32u)parts[i].size();
    add32(*out, total);
    for (size_t i = 0; i < parts.size(); i++) { add32(*out, place | (le32(&pak[4 + 4 * i]) & 0xFF000000u)); place += (Bit32u)parts[i].size(); }
    for (size_t i = 0; i < parts.size(); i++) out->insert(out->end(), parts[i].begin(), parts[i].end());
    dump_host(std::string(ship.name) + (landing ? "-LANDINGS.PAK" : "-TAKEOFFS.PAK"), *out);
    return true;
}

// The ship on the landing pads.  OPTIONS\OPTIONS.IFF: FORM OPTS { TABL: an offset per record; the records: a
// length and a FORM SCEN -- a room's regions, FORM BACK (PALT: its palette's number in OPTPALS.PAK; the pictures of
// OPTSHPS.PAK it is made of) and, a pad's, FORM SHIP { INFO: a hull per picture; SHAP: a pack, the player's ship
// standing on that pad, per hull } }.  The added ship's: the view it has in the upgrade bay, as wide as its hull's
// ship is on that pad and standing where that stands, in the nearest of the colours that picture uses.
bool pad_ship(const PrivAddedShip &ship, const std::vector<int> &src, int sw, int sh, const Bit8u *fly, const Bytes &pals, Chunk *scene) {
    Chunk *back = scene->find("BACK"), *shipForm = scene->find("SHIP");
    const Chunk *palt = back ? back->find("PALT") : 0;
    Chunk *info = shipForm ? shipForm->find("INFO") : 0, *shap = shipForm ? shipForm->find("SHAP") : 0;
    std::vector<size_t> po, offs;
    if (!palt || palt->data.empty() || !info || !shap || !pack_offsets(pals, &po) || !pack_offsets(shap->data, &offs)) return false;
    const size_t pn = palt->data[0];
    if (pn >= po.size() || po[pn] + 4 + 768 > pals.size()) return false;
    const Bit8u *pal = &pals[po[pn] + 4];
    size_t which = offs.size();
    for (size_t i = 0; i < info->data.size() && i < offs.size(); i++) if (info->data[i] == ship.hull) which = i;
    Shape own;
    if (which == offs.size() || !shape_decode(shap->data, offs[which], &own) || own.pix.empty()) return false;
    bool used[256] = { false };
    int x0 = own.pix[0].x, x1 = x0, y1 = own.pix[0].y;
    for (size_t i = 0; i < own.pix.size(); i++) {
        const Pixel &p = own.pix[i];
        used[p.c] = true;
        if (p.x < x0) x0 = p.x;
        if (p.x > x1) x1 = p.x;
        if (p.y > y1) y1 = p.y;
    }
    used[0] = false;
    int nearest[256];
    for (int c0 = 0; c0 < 256; c0++) {
        const int R = fly[3 * c0], G = fly[3 * c0 + 1], B = fly[3 * c0 + 2];
        long best = -1;
        nearest[c0] = 1;
        for (int c = 1; c < 256; c++) {
            if (!used[c]) continue;
            const long dd = (long)(pal[3 * c] - R) * (pal[3 * c] - R) + (long)(pal[3 * c + 1] - G) * (pal[3 * c + 1] - G) + (long)(pal[3 * c + 2] - B) * (pal[3 * c + 2] - B);
            if (best < 0 || dd < best) { best = dd; nearest[c0] = c; }
        }
    }
    // A pad's own touch, by its palette's number: Perry Naval Base's (0x1F) -- the user: "Both ships should be a
    // tiny bit smaller and more centered at Perry" (the hull's ship stands at the hatch's right edge there).
    double size = 1.0;
    int moveX = 0, moveY = 0;
    if (pn == 0x1F) { size = 0.86; moveX = -16; moveY = -7; }
    const int dw = (int)((x1 - x0 + 1) * size + 0.5);
    const double scale = (double)dw / sw;
    const int dh = (int)(sh * scale + 0.5) > 0 ? (int)(sh * scale + 0.5) : 1;
    x0 += (x1 - x0 + 1 - dw) / 2 + moveX;
    y1 += moveY;
    std::vector<int> canvas(dw * dh, kNone);
    for (int y = 0; y < dh; y++) {
        for (int x = 0; x < dw; x++) {
            const int sx = (int)((x + 0.5) / scale), sy = (int)((y + 0.5) / scale);
            if (sx < sw && sy < sh && src[sy * sw + sx] != kNone) canvas[y * dw + x] = nearest[src[sy * sw + sx]];
        }
    }
    // the pack again: the other hulls' pictures as they are
    std::vector<Bytes> shapes;
    for (size_t i = 0; i < offs.size(); i++) {
        const size_t end = i + 1 < offs.size() ? offs[i + 1] : shap->data.size();
        if (offs[i] > end) return false;
        shapes.push_back(Bytes(shap->data.begin() + offs[i], shap->data.begin() + end));
    }
    shapes[which].clear();
    shape_encode(canvas, dw, dh, -x0, -(y1 - dh + 1), own.ext, &shapes[which]);
    Bytes pack;
    Bit32u total = 4 + 4 * (Bit32u)shapes.size(), place = total;
    for (size_t i = 0; i < shapes.size(); i++) total += (Bit32u)shapes[i].size();
    add32(pack, total);
    for (size_t i = 0; i < shapes.size(); i++) { add32(pack, place | (le32(&shap->data[4 + 4 * i]) & 0xFF000000u)); place += (Bit32u)shapes[i].size(); }
    for (size_t i = 0; i < shapes.size(); i++) pack.insert(pack.end(), shapes[i].begin(), shapes[i].end());
    shap->data = pack;
    return true;
}

bool priv_ship_pads(const PrivAddedShip &ship, PrivTreFile file, const std::vector<Bit8u> &options, std::vector<Bit8u> *out) {
    const Bytes &d = options;
    Bytes space, pals;
    if (ship.padView < 0 || d.size() < 24 || memcmp(&d[0], "FORM", 4) || memcmp(&d[8], "OPTSTABL", 8)) return false;
    const Bit32u rows = be32(&d[16]) / 4;
    if (20 + rows * 4 > d.size() || !file("..\\..\\DATA\\PALETTE\\SPACE.PAL", &space) || space.size() < 4 + 768 || !file("..\\..\\DATA\\OPTIONS\\OPTPALS.PAK", &pals)) return false;
    std::vector<int> src;
    int sw, sh;
    if (!appearance_view(file, ship.appearance, ship.padView, ship.bayMirror != 0, &src, &sw, &sh)) return false;
    Bytes body;
    std::vector<Bit32u> table;
    int pads = 0;
    for (Bit32u r = 0; r < rows; r++) {
        const Bit32u at = le32(&d[20 + 4 * r]);
        if (at == 0) { table.push_back(0); continue; }
        if (at + 4 > d.size()) return false;
        const Bit32u len = le32(&d[at]);
        if (len > d.size() - at - 4) return false;
        std::vector<Chunk> top;
        Bytes record;
        if (iff_parse(d, at + 4, at + 4 + len, &top) && top.size() == 1 && top[0].form && pad_ship(ship, src, sw, sh, &space[4], pals, &top[0])) {
            iff_build(top[0], &record);
            pads++;
        } else {
            record.assign(d.begin() + at + 4, d.begin() + at + 4 + len);
        }
        table.push_back(20 + rows * 4 + (Bit32u)body.size());
        add32(body, (Bit32u)record.size());
        body.insert(body.end(), record.begin(), record.end());
    }
    if (!pads) return false;
    out->assign(d.begin(), d.begin() + 20);
    for (Bit32u r = 0; r < rows; r++) add32(*out, table[r]);
    out->insert(out->end(), body.begin(), body.end());
    const Bit32u total = (Bit32u)out->size() - 8;
    (*out)[4] = (Bit8u)(total >> 24); (*out)[5] = (Bit8u)(total >> 16); (*out)[6] = (Bit8u)(total >> 8); (*out)[7] = (Bit8u)total;
    return true;
}

}

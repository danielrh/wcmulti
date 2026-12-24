#!/usr/bin/env python3
"""Privateer 2's cockpits: RetroVega's eight (retrovega/art/cockpits, BSD, ours) made into src/cpu/wcnet_p2_cockpits.h.

Each is its base plate with the throttle and the joystick set in, fitted to Privateer 2's 640 x 480: the canopy's rows
(down to the dashboard's top in the middle) are stretched to end at row TOP, the dashboard's fill the rest -- the
game's picture is slid up under it, and its gunsight has to stay in the glass (docs/privateer2.md, 6g).  A plate with
no dashboard across the middle (the Schroedinger's V) is stretched whole.  Then 255 colours and a clear one (0), the
rows packed (zlib) and written as base64 text; the screens the game's own instruments are copied onto go with it.

    python3 scripts/p2cockpits.py            writes the header
    python3 scripts/p2cockpits.py --sheet F  also a picture of the eight as fitted
"""
import base64, json, os, sys, zlib
from PIL import Image
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, 'retrovega', 'art', 'cockpits')
OUT = os.path.join(ROOT, 'src', 'cpu', 'wcnet_p2_cockpits.h')
NAMES = ['PACIFER', 'SCHROED', 'GAWAIN', 'REDEEMR', 'FRANKLN', 'LANCELT', 'PROGENY', 'GODDARD']
# (each plate in the gritty style; two more in the night style, for the Military Light and the Ecantona)
ENTRIES = [(n, 'gritty') for n in NAMES] + [('PACIFER', 'night'), ('REDEEMR', 'night')]
TOP = 286          # the dashboard's top row on the 480
WHOLE = {'SCHROED'}


def dash_top(im):
    a = np.asarray(im)[..., 3]
    for y in range(60, 400):
        if (a[y, 300:340] > 128).all():
            return y
    return 200


sys.path.insert(0, os.path.join(ROOT, 'retrovega', 'tools'))
LAMPS = {'lock': 0, 'warn': 1, 'com_lamp': 2, 'target_lamp': 3, 'ab_lamp': 4}
THROTTLE_LEVELS, THROTTLE_TRAVEL = 8, 14
DAMAGE = ['armor', 'warnings', 'shields', 'aux_flight_display', 'iff', 'hull', 'communications', 'navigation', 'em',
          'power_distribution', 'engineering_vdu', 'sensor_aux_vdu', 'survival_vdu', 'speed', 'fuel', 'ejection', 'canopy']


class Fit:
    """a plate's rows on the 480: the canopy's stretched to TOP, the dashboard's the rest (or the whole by 1.2)"""
    def __init__(self, name, base):
        self.whole = name in WHOLE
        self.dt = 0 if self.whole else dash_top(base)
        self.top = 0 if self.whole else TOP

    def image(self, im):
        if self.whole:
            return im.resize((640, 480), Image.LANCZOS)
        out = Image.new('RGBA', (640, 480), (0, 0, 0, 0))
        out.paste(im.crop((0, 0, 640, self.dt)).resize((640, self.top), Image.LANCZOS), (0, 0))
        out.paste(im.crop((0, self.dt, 640, 400)).resize((640, 480 - self.top), Image.LANCZOS), (0, self.top))
        return out

    def y(self, y):
        if self.whole:
            return y * 1.2
        return y * self.top / self.dt if y < self.dt else self.top + (y - self.dt) * (480 - self.top) / (400 - self.dt)

    def box(self, r):
        x, y, w, h = r
        y0, y1 = self.y(y), self.y(y + h)
        return [int(x), int(round(y0)), int(w), int(round(y1 - y0))]


def throttle_layer(c, im, f):
    """the throttle at f of its way (rvpack.py's throttle_lean, cockpit.c's lean): its foot stays, the handle goes"""
    a = np.asarray(im)
    alpha = a[..., 3] >= 128
    ys, xs = np.nonzero(alpha)
    top, bot = int(ys.min()), int(ys.max())
    pivot = int(c.get('pivot', top + round(0.78 * (bot - top))))
    if 'travel' in c:
        tdx, tdy = c['travel']
    else:
        up = ys < pivot
        pts = np.stack([xs[up], ys[up]], 1).astype(np.float64)
        ev, evec = np.linalg.eigh(np.cov((pts - pts.mean(0)).T))
        v = evec[:, 1] if ev[1] >= 8 * max(ev[0], 1e-6) else np.array([0.0, -1.0])
        v = v if v[1] < 0 else -v
        tdx, tdy = v[0] * THROTTLE_TRAVEL, v[1] * THROTTLE_TRAVEL
    tdx, tdy = tdx * f, min(0.0, tdy * f)
    layer = np.zeros((400, 640, 4), np.uint8)
    L = float(pivot)
    for yy in range(int(np.floor(tdy)), a.shape[0]):
        if yy >= pivot:
            src, xo = yy, 0.0
        else:
            up = pivot - yy
            u = up * L / (L - tdy)
            src, xo = int(round(pivot - u)), tdx * u / L
        if src < 0 or src >= a.shape[0]:
            continue
        Y = c['y'] + yy
        if Y < 0 or Y >= 400:
            continue
        X = c['x'] + int(round(xo))
        row = a[src]
        x0, x1 = max(0, X), min(640, X + a.shape[1])
        layer[Y, x0:x1] = row[x0 - X:x1 - X]
    return Image.fromarray(layer, 'RGBA')


def fitted(name):
    import panels
    A = os.path.join(ART, name)
    d = json.load(open(os.path.join(A, 'cockpit.json')))
    base = Image.open(os.path.join(A, 'base.png')).convert('RGBA')
    fit = Fit(name, base)
    layers = []         # (kind, arg, state, a 640 x 400 layer)
    # the pilot's hand on the stick, nine ways, over the stick's socket; else the bare joystick
    sj = os.path.join(A, 'stick', 'stick.json')
    if os.path.exists(sj):
        st, so = json.load(open(sj)), json.load(open(os.path.join(A, 'stick', 'socket.json')))
        base.alpha_composite(Image.open(os.path.join(A, 'stick', 'socket.png')).convert('RGBA'), (so['x'], so['y']))
        for k, p in enumerate(st['poses']):
            lay = Image.new('RGBA', (640, 400), (0, 0, 0, 0))
            lay.alpha_composite(Image.open(os.path.join(A, 'stick', p['file'])).convert('RGBA'), (p['x'], p['y']))
            layers.append((0, k, 0, lay))
    else:
        c = d['controls']['joystick']
        base.alpha_composite(Image.open(os.path.join(A, 'joystick.png')).convert('RGBA'), (c['x'], c['y']))
    c = d['controls'].get('throttle')
    if c:
        tim = Image.open(os.path.join(A, 'throttle.png')).convert('RGBA')
        for k in range(THROTTLE_LEVELS):
            layers.append((1, k, 0, throttle_layer(c, tim, k / (THROTTLE_LEVELS - 1.0))))
    # the lamps: each one's other state (retrovega/tools/panels.py's lamp_states), where it differs from the plate
    pj = json.load(open(os.path.join(ROOT, 'retrovega', 'data', 'panels.json')))['cockpits'].get(name, {})
    a = np.asarray(base).copy()
    # the speed's own indicators (the user: "would be nice to connect velocity to the associated indicators"): a
    # dial's painted needle painted out (panels.py's erase_needle; the layer draws it at the speed), a speed or
    # engine bar's glass
    dial, sbar = [0] * 6, [0] * 5
    for ctl in pj.get('controls', []):
        if ctl['fn'] == 'speed_dial' and not dial[2]:
            cx, cy = ctl['at']
            panels.erase_needle(a, cx, cy, ctl['r'], ctl['painted'], tail=ctl.get('tail', 2))
            sy = fit.y(cy + 1) - fit.y(cy)
            dial = [int(round(cx * 4)), int(round(fit.y(cy) * 4)), int(round(ctl['r'] * 4)), int(round(ctl['r'] * sy * 4)), int(ctl['a0']), int(ctl['a1'])]
        if ctl['fn'] in ('speed_bar', 'engine_bar') and (not sbar[2] or ctl['fn'] == 'speed_bar'):
            sbar = fit.box(ctl['rect']) + [1 if ctl.get('dir') == 'v' else 0]
    base = Image.fromarray(a, 'RGBA')
    for ctl in pj.get('controls', []):
        if ctl['fn'] not in LAMPS or ctl.get('kind') != 'lamp':
            continue
        painted, other = panels.lamp_states(a, ctl)
        diff = (other[..., :3] != a[..., :3]).any(-1) & (a[..., 3] >= 128)
        if not diff.any():
            continue
        lay = other.copy()
        lay[..., 3] = np.where(diff, 255, 0)
        layers.append((2, LAMPS[ctl['fn']], 0 if painted else 1, Image.fromarray(lay, 'RGBA')))
    R = d['regions']
    rad = R['radar']
    regions = {'radar': fit.box([rad['cx'] - rad['r'], rad['cy'] - rad['r'], 2 * rad['r'], 2 * rad['r']]),
               'left': fit.box(R['mfd_left']), 'right': fit.box(R['mfd_right'])}
    # the painted damage (art/cockpits/<ship>/damage): the plates that leave the three screens the game's instruments
    # stand on alone and are not a control's, in DAMAGE's order: they come one by one as the armour goes
    screens = [[rad['cx'] - rad['r'], rad['cy'] - rad['r'], 2 * rad['r'], 2 * rad['r']], R['mfd_left'], R['mfd_right']]
    rank = 0
    for ident in DAMAGE:
        for dm in d.get('damage', []):
            if dm['id'] != ident or dm.get('attach'):
                continue
            if any(dm['x'] < sx + sw and sx < dm['x'] + dm['w'] and dm['y'] < sy + sh and sy < dm['y'] + dm['h'] for sx, sy, sw, sh in screens):
                continue
            pim = Image.open(os.path.join(A, dm['file'])).convert('RGBA')
            lay = Image.new('RGBA', (640, 400), (0, 0, 0, 0))
            lay.alpha_composite(pim, (dm['x'], dm['y']) if pim.size != (640, 400) else (0, 0))
            layers.append((3, rank, 0, lay))
            rank += 1
    # The small windows (the user, 2026-12-23: "it would be great if those velocity displays could go into the smaller
    # windows ... that way the two largest displays could show the target ship", "the shield display probably needs a
    # smaller window and to be scaled"): the game's own ship-and-shields picture on the survival display, then the
    # speed's number, its two bars and the two bars under the radar each on the window of the rest it shows largest
    # in (data/panels.json's displays); one that would be under 0.4 of its size has none (w 0: the layer shows it on
    # a large screen while that is free)
    pjd = json.load(open(os.path.join(ROOT, 'retrovega', 'data', 'panels.json')))['cockpits'].get(name, {}).get('displays', [])
    big = [R['mfd_left'], R['mfd_right'], [rad['cx'] - rad['r'], rad['cy'] - rad['r'], 2 * rad['r'], 2 * rad['r']]]

    def over(a, b):
        return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]
    slots = [fit.box(dsp) for dsp in pjd if not any(over(dsp, b) for b in big) and not over(dsp, R['survival'])]
    regions['shield'] = fit.box(R['survival'])
    for key, (iw, ih) in (('velnum', (80, 16)), ('velbars', (116, 32)), ('lowbars', (132, 36))):
        best, score = None, 0.4
        for sl in slots:
            sc = min((sl[2] - 2) / iw, (sl[3] - 2) / ih, 1.0)
            if sc > score:
                best, score = sl, sc
        regions[key] = best or [0, 0, 0, 0]
        if best:
            slots.remove(best)
    regions['dial'], regions['sbar'] = dial, sbar
    print('   %s windows: shield %s, speed %s, its bars %s, the lower bars %s' % (name, regions['shield'], regions['velnum'], regions['velbars'], regions['lowbars']))
    return fit.image(base), regions, [(k, arg, state, fit.image(lay)) for k, arg, state, lay in layers]


# ---- the look (the user, 2026-12-23: the plates "look a bit cartoony but Privateer 2 is a bit gritty"; of the options
# shown "the grittier one looks consistently better", the hand and stick "FMV effect ... Effect stronger is good and of
# course dimmed for the dark one", no tinted hand, the night one for "the two new ships", and "it will need to match
# with any painted-on damage effects"): everything of a plate goes through one of these on the 640 x 480 ----

_NOISE = np.random.default_rng(7).normal(0, 1, (480, 640))


def _desat(a, k):
    g = (a * [0.3, 0.59, 0.11]).sum(-1, keepdims=True)
    return g + (a - g) * k


def _emissive(a):
    """lit lamps and readouts: bright and saturated, or very bright (they keep their own colours)"""
    from scipy import ndimage
    mx, mn = a.max(-1), a.min(-1)
    sat = np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-6), 0)
    return ndimage.gaussian_filter((((mx > 0.62) & (sat > 0.45)) | (mx > 0.86)).astype(np.float64), 1.2).clip(0, 1)[..., None]


def _grain(a, amount):
    return a + _NOISE[..., None] * amount * (0.4 + a.mean(-1, keepdims=True))


# (the Schroedinger's plate "is considered looking a bit oily" -- the user, 2026-12-23, who chose B of four on a
# sheet: what is brighter than the knee pressed down toward it, the lit lamps left as they are)
MATTE = {'SCHROED': (0.42, 0.35)}


def matte(rgb, name):
    if name not in MATTE:
        return rgb
    knee, slope = MATTE[name]
    e = _emissive(rgb)
    v = rgb.max(-1, keepdims=True)
    out = rgb * np.where(v > knee, (knee + (v - knee) * slope) / np.maximum(v, 1e-6), 1.0)
    return out * (1 - e) + rgb * e


def look(rgb, mode):
    """a 480 x 640 x 3 picture (0..1) of the cockpit in the look: gritty (greyer, darker, cooler, grain) or night
    (nearly dark, only what glows)"""
    from scipy import ndimage
    a = rgb
    e = _emissive(a)
    if mode == 'night':
        b = np.stack([ndimage.median_filter(ndimage.grey_closing(a[..., c], size=(3, 3)), size=3) for c in range(3)], -1)
        o = np.clip(_desat(b, 0.35), 0, 1) ** 1.6 * 0.42 * np.array([0.85, 0.95, 1.15])
        glow = ndimage.gaussian_filter(e[..., 0], 4)[..., None]
        return _grain(o * (1 - e) + a * e + a * glow * 0.25, 0.03).clip(0, 1)
    o = np.clip(_desat(a, 0.5), 0, 1) ** 1.35 * np.array([0.92, 0.97, 1.06])
    return _grain(o * (1 - e) + a * e, 0.035).clip(0, 1)


def film(rgba, mode):
    """the hand on the stick as a piece of film: soft, low chroma, scan lines, grain; dimmed in the night cockpit"""
    from scipy import ndimage
    a = np.asarray(rgba).astype(np.float64) / 255
    al, a = a[..., 3], a[..., :3]
    strength = 1.5
    o = np.stack([ndimage.median_filter(ndimage.gaussian_filter(a[..., c], 0.9 * strength), size=3) for c in range(3)], -1)
    blur = np.stack([ndimage.gaussian_filter(o[..., c], 5) for c in range(3)], -1)
    o = o + (o - blur) * 0.35
    o = np.clip(_desat(o, 0.55), 0, 1) ** 1.25 * np.array([1.0, 0.95, 0.88]) * (0.45 if mode == 'night' else 1.0)
    lines = np.ones((480, 1, 1))
    lines[1::2] = 1 - 0.24 * strength
    o = _grain(o * lines, 0.05 * strength).clip(0, 1)
    return o, al >= 0.5


def scope_glass(plain, solid, box, name):
    """the radar's round glass as painted (the user: "It needs to be perfectly cenetered in whatever artwork is there
    ...the distance from the outside rim has to be exactly consistent across the entire radius around"): the dark
    patch about the listed box's middle, looked for inside that box grown by half (at the darkest level that keeps
    it off the search's edge); then the largest upright oval about the patch's own middle that stays a point or two
    inside it.  The gap between the oval and the glass's rim is told, the least and the most of it."""
    from scipy import ndimage
    x, y, w, h = box
    x0, y0, x1, y1 = max(0, x - w // 2), max(0, y - h // 2), min(640, x + w + w // 2), min(480, y + h + h // 2)
    glass = None
    for level in (0.24, 0.20, 0.16, 0.13, 0.10):
        dark = ((plain.max(-1) < level) & solid)[y0:y1, x0:x1]
        lab, _ = ndimage.label(dark)
        cy, cx = (y + h // 2) - y0, (x + w // 2) - x0
        ids = [lab[cy + dy, cx + dx] for dy in range(-4, 5) for dx in range(-4, 5) if lab[cy + dy, cx + dx]]
        if not ids:
            continue
        g = ndimage.binary_fill_holes(lab == max(set(ids), key=ids.count))
        if g[0].any() or g[-1].any() or g[:, 0].any() or g[:, -1].any():
            continue
        glass = np.zeros((480, 640), bool)
        glass[y0:y1, x0:x1] = g
        break
    if glass is None:
        raise SystemExit('%s: the radar\'s glass is not found about %s' % (name, box))
    # (the scope's lines keep one distance from the painted rim all the way round, whatever its shape: the points 3
    # in from it are the outer line, those halfway from there to the glass's deepest point the line abeam; a contact
    # is set along the ray from the deepest point's middle, that ray's own length to the outer line)
    dist = ndimage.distance_transform_edt(glass)
    deep = dist.max()
    ys, xs = np.nonzero(dist >= deep - 1.0)
    mx, my = float(xs.mean()), float(ys.mean())
    inset = 3.0
    mid = inset + (deep - inset) / 2.0
    rings = [(dist >= inset) & (dist < inset + 1.0), (dist >= mid) & (dist < mid + 1.0)]
    rays = []
    for k in range(64):
        t = 2 * np.pi * k / 64
        r = 0.0
        while r < 200:
            qx, qy = int(round(mx + np.cos(t) * (r + 0.5))), int(round(my - np.sin(t) * (r + 0.5)))
            if not (0 <= qx < 640 and 0 <= qy < 480) or dist[qy, qx] < inset + 1.0:
                break
            r += 0.5
        rays.append(int(round(r * 4)))
    gys, gxs = np.nonzero(glass)
    print('   %s radar listed %s, the glass %d,%d %d x %d, its middle %.1f,%.1f, the rays to the outer line %.1f to %.1f' % (
        name, box, gxs.min(), gys.min(), gxs.max() - gxs.min() + 1, gys.max() - gys.min() + 1, mx, my, min(rays) / 4.0, max(rays) / 4.0))
    return {'centre': (int(round(mx * 4)), int(round(my * 4))), 'rays': rays, 'rings': rings}


def main():
    out_path = os.environ.get('P2COCKPITS_OUT', OUT)
    sheet = None
    if '--sheet' in sys.argv:
        sheet = Image.new('RGB', (640 * 5, 480 * 2), (10, 10, 40))
    lines = ['// Made by scripts/p2cockpits.py from retrovega/art/cockpits and retrovega/data/panels.json (BSD,',
             '// LICENSE-BSD.md): do not edit.  Each cockpit fitted to 640 x 480 in 255 colours (1..255; 0 is clear): its',
             '// plate (640 x 480 bytes), then its moving parts each a box of bytes, all in one zlib stream, as base64.',
             '// A part: kind 0 the hand on the stick (arg the pose, 0..8: the row forward, upright, back, the column',
             '// left, middle, right), 1 the throttle (arg its setting, 0..7), 2 a lamp (arg 0 lock, 1 master warning,',
             '// 2 comm, 3 target, 4 afterburner; state: the state it shows, the plate showing the other).',
             'struct P2CockpitPart { unsigned char kind, arg, state; short x, y, w, h; int at; };',
             '// 3 a damage plate (arg its rank: the plates come in that order as the armour goes).  dyed: the palette\'s first',
             '// colours are the cockpit\'s and take a ship\'s dye; the rest are the pilot\'s hand\'s and do not.',
             '// 4 a line of the radar\'s scope (arg 0 the outer one, 3 points inside the painted glass all the way round; 1 the',
             '// one abeam; a byte not 0 is a point of it).  scope: the glass\'s middle, in quarters of a point; rays: from it to',
             '// the outer line, 64 ways round from the right, anticlockwise, in quarters of a point.',
             'struct P2CockpitArt { const char *name; int scope[2]; short rays[64]; int left[4], right[4], shield[4], velnum[4], velbars[4], lowbars[4];',
             '                      int dial[6];   // the speed dial: its middle and its needle\'s reach across and down (quarters of a point), its angles at rest and at full (degrees clockwise from up); reach 0: none',
             '                      int sbar[5];   // a speed bar\'s glass (x, y, w, h; 1 = it fills upward); w 0: none',
             '                      const unsigned char *palette; int dyed;',
             '                      const char *const *packed; int size; const P2CockpitPart *parts; int nparts; };', '']
    total = 0
    recs = []
    cache = {}
    for i, (name, mode) in enumerate(ENTRIES):
        if name not in cache:
            cache[name] = fitted(name)
        im, reg, layers = cache[name]
        a = np.asarray(im)
        plain = a[..., :3].astype(np.float64) / 255
        solid = a[..., 3] >= 128
        styled = look(matte(plain, name), mode)
        # the hand's colours apart (they take no dye): 40 of the 255, the plate's the rest
        hands = [film(lay, mode) for kind, arg, state, lay in layers if kind == 0]
        nplate = 215 if hands else 255
        q = Image.fromarray((styled * 255 + .5).astype(np.uint8), 'RGB').quantize(nplate, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        pal = (q.getpalette() + [0] * 768)[:nplate * 3]
        idx = np.asarray(q).astype(np.uint8) + 1
        idx[~solid] = 0
        if hands:
            px = np.concatenate([o[m] for o, m in hands])
            hq = Image.fromarray((px * 255 + .5).astype(np.uint8).reshape(-1, 1, 3), 'RGB').quantize(40, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
            pal += (hq.getpalette() + [0] * 768)[:120]
        pal = (pal + [0] * 765)[:765]
        palf = np.array(pal, np.float64).reshape(255, 3)
        blob = bytearray(idx.tobytes())
        parts = []
        hi = 0
        for kind, arg, state, lay in layers:
            la = np.asarray(lay)
            if kind == 0:
                rgb, m = hands[hi]
                hi += 1
                lo, hi_ = nplate, 255
            else:
                # (the part set on the plate, the whole given the look: the part's own points of it)
                m = la[..., 3] >= 128
                comp = plain.copy()
                comp[m] = la[..., :3][m].astype(np.float64) / 255
                rgb = look(matte(comp, name), mode)
                lo, hi_ = 0, nplate
            if not m.any():
                continue
            ys, xs = np.nonzero(m)
            x0, x1, y0, y1 = int(xs.min()), int(xs.max()) + 1, int(ys.min()), int(ys.max()) + 1
            crop = rgb[y0:y1, x0:x1] * 255
            d2 = ((crop[:, :, None, :] - palf[None, None, lo:hi_, :]) ** 2).sum(-1)
            pi = (d2.argmin(-1) + 1 + lo).astype(np.uint8)
            pi[~m[y0:y1, x0:x1]] = 0
            parts.append((kind, arg, state, x0, y0, x1 - x0, y1 - y0, len(blob)))
            blob += pi.tobytes()
        sc = scope_glass(plain, solid, reg['radar'], name)
        for k, ring in enumerate(sc['rings']):
            ys, xs = np.nonzero(ring)
            x0, x1, y0, y1 = int(xs.min()), int(xs.max()) + 1, int(ys.min()), int(ys.max()) + 1
            parts.append((4, k, 0, x0, y0, x1 - x0, y1 - y0, len(blob)))
            blob += ring[y0:y1, x0:x1].astype(np.uint8).tobytes()
        packed = zlib.compress(bytes(blob), 9)
        total += len(packed)
        b64 = base64.b64encode(packed).decode()
        lines.append('static const unsigned char kP2CockpitPal%d[765] = {%s};' % (i, ','.join(str(v) for v in pal)))
        lines.append('static const P2CockpitPart kP2CockpitParts%d[] = {%s};' % (i, ', '.join('{%d,%d,%d,%d,%d,%d,%d,%d}' % p for p in parts)))
        # (pieces: a compiler's limit on one string's length is not to be met)
        lines.append('static const char *const kP2CockpitData%d[] = {' % i)
        for k in range(0, len(b64), 16000):
            lines.append('\n'.join('"%s"' % b64[j:j + 160] for j in range(k, min(len(b64), k + 16000), 160)) + ',')
        lines.append('0 };')
        lines.append('')
        if sheet:
            back = Image.new('RGB', (640, 480), (10, 10, 40))
            p = np.array([0, 0, 0] + pal, np.uint8).reshape(256, 3)
            full = idx.copy()
            blobb = bytes(blob)
            for kind, arg, state, x, y, w, h, at in parts:
                if (kind == 0 and arg == 4) or (kind == 1 and arg == THROTTLE_LEVELS - 1) or (kind == 3 and i % 2):
                    sp = np.frombuffer(blobb, np.uint8, w * h, at).reshape(h, w)
                    reg_ = full[y:y + h, x:x + w]
                    reg_[sp != 0] = sp[sp != 0]
            cp = Image.fromarray(p[full], 'RGB')
            mask = Image.fromarray(((full != 0) * 255).astype(np.uint8), 'L')
            back.paste(cp, (0, 0), mask)
            sheet.paste(back, ((i % 5) * 640, (i // 5) * 480))
        recs.append((name + ('-N' if mode == 'night' else ''), reg, len(blob), len(parts), nplate, sc))
        print(name, mode, 'parts', len(parts), 'bytes', len(blob), 'packed', len(packed))
    lines.append('static const P2CockpitArt kP2Cockpits[%d] = {' % len(recs))
    for i, (name, reg, size, nparts, nplate, sc) in enumerate(recs):
        lines.append('    { "%s", {%d,%d}, {%s}, {%s}, {%s}, {%s}, {%s}, {%s}, {%s}, {%s}, {%s}, kP2CockpitPal%d, %d, kP2CockpitData%d, %d, kP2CockpitParts%d, %d },' % (
            name, sc['centre'][0], sc['centre'][1], ','.join(map(str, sc['rays'])), ','.join(map(str, reg['left'])),
            ','.join(map(str, reg['right'])), ','.join(map(str, reg['shield'])), ','.join(map(str, reg['velnum'])),
            ','.join(map(str, reg['velbars'])), ','.join(map(str, reg['lowbars'])), ','.join(map(str, reg['dial'])), ','.join(map(str, reg['sbar'])), i, nplate, i, size, i, nparts))
    lines.append('};')
    open(out_path, 'w').write('\n'.join(lines) + '\n')
    print('%s: %d cockpits, %d bytes packed, %d of text' % (out_path, len(recs), total, os.path.getsize(out_path)))
    if sheet:
        sheet.save(sys.argv[sys.argv.index('--sheet') + 1])


if __name__ == '__main__':
    main()

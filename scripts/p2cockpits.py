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
    # (a third screen for a comm's picture: the survival display's, or the largest glass left)
    regions['comm'] = fit.box(R['survival'])
    return fit.image(base), regions, [(k, arg, state, fit.image(lay)) for k, arg, state, lay in layers]


def main():
    out_path = os.environ.get('P2COCKPITS_OUT', OUT)
    sheet = None
    if '--sheet' in sys.argv:
        sheet = Image.new('RGB', (640 * 4, 480 * 2), (10, 10, 40))
    lines = ['// Made by scripts/p2cockpits.py from retrovega/art/cockpits and retrovega/data/panels.json (BSD,',
             '// LICENSE-BSD.md): do not edit.  Each cockpit fitted to 640 x 480 in 255 colours (1..255; 0 is clear): its',
             '// plate (640 x 480 bytes), then its moving parts each a box of bytes, all in one zlib stream, as base64.',
             '// A part: kind 0 the hand on the stick (arg the pose, 0..8: the row forward, upright, back, the column',
             '// left, middle, right), 1 the throttle (arg its setting, 0..7), 2 a lamp (arg 0 lock, 1 master warning,',
             '// 2 comm, 3 target, 4 afterburner; state: the state it shows, the plate showing the other).',
             'struct P2CockpitPart { unsigned char kind, arg, state; short x, y, w, h; int at; };',
             'struct P2CockpitArt { const char *name; int radar[4], left[4], right[4], comm[4]; const unsigned char *palette;',
             '                      const char *const *packed; int size; const P2CockpitPart *parts; int nparts; };', '']
    total = 0
    recs = []
    for i, name in enumerate(NAMES):
        im, reg, layers = fitted(name)
        a = np.asarray(im)
        q = im.convert('RGB').quantize(255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        idx = np.asarray(q).astype(np.uint8) + 1
        idx[a[..., 3] < 128] = 0
        pal = (q.getpalette() + [0] * 768)[:765]
        palf = np.array(pal, np.float64).reshape(255, 3)
        blob = bytearray(idx.tobytes())
        parts = []
        for kind, arg, state, lay in layers:
            la = np.asarray(lay)
            m = la[..., 3] >= 128
            if not m.any():
                continue
            ys, xs = np.nonzero(m)
            x0, x1, y0, y1 = int(xs.min()), int(xs.max()) + 1, int(ys.min()), int(ys.max()) + 1
            crop = la[y0:y1, x0:x1, :3].astype(np.float64)
            # (the plate's own colours, the nearest)
            d2 = ((crop[:, :, None, :] - palf[None, None, :, :]) ** 2).sum(-1)
            pi = (d2.argmin(-1) + 1).astype(np.uint8)
            pi[~m[y0:y1, x0:x1]] = 0
            parts.append((kind, arg, state, x0, y0, x1 - x0, y1 - y0, len(blob)))
            blob += pi.tobytes()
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
                if (kind == 0 and arg == 2) or (kind == 1 and arg == THROTTLE_LEVELS - 1) or kind == 2:
                    sp = np.frombuffer(blobb, np.uint8, w * h, at).reshape(h, w)
                    reg_ = full[y:y + h, x:x + w]
                    reg_[sp != 0] = sp[sp != 0]
            cp = Image.fromarray(p[full], 'RGB')
            mask = Image.fromarray(((full != 0) * 255).astype(np.uint8), 'L')
            back.paste(cp, (0, 0), mask)
            sheet.paste(back, ((i % 4) * 640, (i // 4) * 480))
        recs.append((name, reg, len(blob), len(parts)))
        print(name, 'parts', len(parts), 'bytes', len(blob), 'packed', len(packed))
    lines.append('static const P2CockpitArt kP2Cockpits[%d] = {' % len(NAMES))
    for i, (name, reg, size, nparts) in enumerate(recs):
        lines.append('    { "%s", {%s}, {%s}, {%s}, {%s}, kP2CockpitPal%d, kP2CockpitData%d, %d, kP2CockpitParts%d, %d },' % (
            name, ','.join(map(str, reg['radar'])), ','.join(map(str, reg['left'])), ','.join(map(str, reg['right'])),
            ','.join(map(str, reg['comm'])), i, i, size, i, nparts))
    lines.append('};')
    open(out_path, 'w').write('\n'.join(lines) + '\n')
    print('%s: %d cockpits, %d bytes packed, %d of text' % (out_path, len(NAMES), total, os.path.getsize(out_path)))
    if sheet:
        sheet.save(sys.argv[sys.argv.index('--sheet') + 1])


if __name__ == '__main__':
    main()

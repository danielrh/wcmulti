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


def fitted(name):
    d = json.load(open(os.path.join(ART, name, 'cockpit.json')))
    base = Image.open(os.path.join(ART, name, 'base.png')).convert('RGBA')
    for part in ('throttle', 'joystick'):
        c = d['controls'].get(part)
        if c:
            base.alpha_composite(Image.open(os.path.join(ART, name, part + '.png')).convert('RGBA'), (c['x'], c['y']))
    if name in WHOLE:
        dt, top = 0, 0
        out = base.resize((640, 480), Image.LANCZOS)
    else:
        dt, top = dash_top(base), TOP
        out = Image.new('RGBA', (640, 480), (0, 0, 0, 0))
        out.paste(base.crop((0, 0, 640, dt)).resize((640, top), Image.LANCZOS), (0, 0))
        out.paste(base.crop((0, dt, 640, 400)).resize((640, 480 - top), Image.LANCZOS), (0, top))

    def my(y):
        return y * 1.2 if name in WHOLE else (y * top / dt if y < dt else top + (y - dt) * (480 - top) / (400 - dt))

    def box(r):
        x, y, w, h = r
        y0, y1 = my(y), my(y + h)
        return [int(x), int(round(y0)), int(w), int(round(y1 - y0))]
    R = d['regions']
    rad = R['radar']
    regions = {'radar': box([rad['cx'] - rad['r'], rad['cy'] - rad['r'], 2 * rad['r'], 2 * rad['r']]),
               'left': box(R['mfd_left']), 'right': box(R['mfd_right'])}
    return out, regions


def main():
    sheet = None
    if '--sheet' in sys.argv:
        sheet = Image.new('RGB', (640 * 4, 480 * 2), (10, 10, 40))
    lines = ['// Made by scripts/p2cockpits.py from retrovega/art/cockpits (BSD, LICENSE-BSD.md): do not edit.',
             '// Each cockpit fitted to 640 x 480: 255 colours (1..255; 0 is clear), the rows zlib-packed, as base64.',
             'struct P2CockpitArt { const char *name; int radar[4], left[4], right[4]; const unsigned char *palette; const char *const *packed; };', '']
    total = 0
    for i, name in enumerate(NAMES):
        im, reg = fitted(name)
        a = np.asarray(im)
        q = im.convert('RGB').quantize(255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        idx = np.asarray(q).astype(np.uint8) + 1
        idx[a[..., 3] < 128] = 0
        pal = (q.getpalette() + [0] * 768)[:765]
        packed = zlib.compress(idx.tobytes(), 9)
        total += len(packed)
        b64 = base64.b64encode(packed).decode()
        lines.append('static const unsigned char kP2CockpitPal%d[765] = {%s};' % (i, ','.join(str(v) for v in pal)))
        # (pieces: a compiler's limit on one string's length is not to be met)
        lines.append('static const char *const kP2CockpitData%d[] = {' % i)
        for k in range(0, len(b64), 16000):
            lines.append('\n'.join('"%s"' % b64[j:j + 160] for j in range(k, min(len(b64), k + 16000), 160)) + ',')
        lines.append('0 };')
        lines.append('')
        if sheet:
            back = Image.new('RGB', (640, 480), (10, 10, 40))
            rgb = np.zeros((480, 640, 3), np.uint8)
            p = np.array([0, 0, 0] + pal, np.uint8).reshape(256, 3)
            rgb = p[idx]
            cp = Image.fromarray(rgb, 'RGB')
            mask = Image.fromarray(((idx != 0) * 255).astype(np.uint8), 'L')
            back.paste(cp, (0, 0), mask)
            sheet.paste(back, ((i % 4) * 640, (i // 4) * 480))
        NAMES[i] = (name, reg)
    lines.append('static const P2CockpitArt kP2Cockpits[%d] = {' % len(NAMES))
    for i, (name, reg) in enumerate(NAMES):
        lines.append('    { "%s", {%s}, {%s}, {%s}, kP2CockpitPal%d, kP2CockpitData%d },' % (
            name, ','.join(map(str, reg['radar'])), ','.join(map(str, reg['left'])), ','.join(map(str, reg['right'])), i, i))
    lines.append('};')
    open(OUT, 'w').write('\n'.join(lines) + '\n')
    print('%s: %d cockpits, %d bytes packed, %d of text' % (OUT, len(NAMES), total, os.path.getsize(OUT)))
    if sheet:
        sheet.save(sys.argv[sys.argv.index('--sheet') + 1])


if __name__ == '__main__':
    main()

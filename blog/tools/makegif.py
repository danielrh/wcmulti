"""Comparison GIFs from the rigs' per-wave-frame PPMs (!rapshot): screens paired by the game's own frame number,
exact palette (the game's 256 colours + label colours), timing 40/40/50 ms = the game's 23.3 frames a second.

  makegif.py OUT.gif LAYOUT(wide|tall|one|grid) FIRST LAST STEP CROP(x0,y0,x1,y1) SCALE  label=dir/prefix[@crop] ...

DIGITS= the frame number's width in the names (4: Raptor's !rapshot, 5: X-Wing's !xwrec); SUFFIX= after it;
FRAME_MS= the game's frame time (unset: Raptor's 23.3 a second); DELTA=1 unchanged pixels transparent
"""
import sys, os
from PIL import Image, ImageDraw, ImageFont

out, layout, first, last, step = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
crop = tuple(int(v) for v in sys.argv[6].split(','))
scale = int(sys.argv[7])
srcs = [a.split('=', 1) for a in sys.argv[8:]]
suffix = os.environ.get('SUFFIX', '')
DIGITS = int(os.environ.get('DIGITS', '4'))     # the frame number's width in the file names
font = ImageFont.load_default(size=12 if scale == 1 else 18)
BG, FG = (16, 20, 18), (235, 238, 232)
LH = 18 if scale == 1 else 26
if not any(l for l, _ in srcs): LH = 0
GAP = 6 * scale // max(scale, 1) + 2

frames = []
for f in range(first, last + 1, step):
    shots = []
    for label, pre in srcs:
        pre2, c2 = (pre.split('@') + [None])[:2]
        p = f"{pre2}{f:0{DIGITS}d}{'-' + suffix if suffix else ''}.ppm"
        if not os.path.exists(p): shots = None; break
        im = Image.open(p).convert('RGB').crop(tuple(int(v) for v in c2.split(',')) if c2 else crop)
        if scale > 1: im = im.resize((im.width * scale, im.height * scale), Image.NEAREST)
        shots.append((label, im))
    if not shots: continue
    w, h = shots[0][1].size
    n = len(shots)
    if layout == 'wide':
        W, H = n * w + (n - 1) * GAP, h + LH
        pos = [(i * (w + GAP), LH) for i in range(n)]
        lab = [(i * (w + GAP) + 4, 2) for i in range(n)]
    elif layout == 'grid':
        W, H = 2 * w + GAP, 2 * (h + LH) + GAP
        pos = [((i % 2) * (w + GAP), (i // 2) * (h + LH + GAP) + LH) for i in range(n)]
        lab = [(x + 4, y - LH + 2) for x, y in pos]
    else:  # tall / one
        W, H = w, n * (h + LH) + (n - 1) * GAP
        pos = [(0, i * (h + LH + GAP) + LH) for i in range(n)]
        lab = [(4, y - LH + 2) for x, y in pos]
    c = Image.new("RGB", (W, H), BG); d = ImageDraw.Draw(c); d.fontmode = "1"
    for (label, im), p, l in zip(shots, pos, lab):
        c.paste(im, p)
        if label: d.text(l, label, fill=FG, font=font)
    frames.append(c)

cols = set()
for fr in frames: cols.update(c for _, c in fr.getcolors(1 << 20))
print(len(frames), 'frames', len(cols), 'colours', frames[0].size)
if len(cols) <= 256:
    lst = sorted(cols); pal = Image.new('P', (1, 1)); flat = [v for c in lst for v in c]
    pal.putpalette(flat + [0] * (768 - len(flat)))
else:
    pal = frames[len(frames) // 2].quantize(256, method=Image.Quantize.MEDIANCUT)
q = [fr.quantize(palette=pal, dither=Image.Dither.NONE) for fr in frames]
dur = [(40, 40, 50)[i % 3] for i in range(len(q))]
if step > 1: dur = [43 * step] * len(q)
if os.environ.get('FRAME_MS'):
    # the game's own frame time (X-Wing: 1000 / 63): each GIF delay in 10 ms steps, rounded so the clip keeps real time
    T = float(os.environ['FRAME_MS']) * step
    dur = [int(round((i + 1) * T, -1) - round(i * T, -1)) for i in range(len(q))]
if out.endswith('.png'):
    frames[0].save(out); print(out); sys.exit(0)
if os.environ.get('DELTA') and len(cols) < 256:
    # (DELTA=1) a pixel the same as in the frame before is left transparent (the frame before stays): the parts that
    # do not move (a cockpit) cost next to nothing
    import numpy as np
    T = len(cols)
    pal = q[0].getpalette()[:3 * T] + [255, 0, 255]
    prev = np.array(q[0])
    for i in range(1, len(q)):
        cur = np.array(q[i])
        d = np.where(cur == prev, T, cur).astype(np.uint8)
        prev = cur
        im = Image.fromarray(d, 'P'); im.putpalette(pal)
        q[i] = im
    q[0].putpalette(pal)
    q[0].save(out, save_all=True, append_images=q[1:], duration=dur, loop=0, optimize=False, disposal=1, transparency=T)
else:
    q[0].save(out, save_all=True, append_images=q[1:], duration=dur, loop=0, optimize=False, disposal=1)
print(out, os.path.getsize(out) // 1024, 'KB')

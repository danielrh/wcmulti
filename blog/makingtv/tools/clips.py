"""Clips and stills from the recordings (lab.py): the host's and the guest's screens at the same wall-clock moments,
side by side (wide) or one above the other (tall), every picture the game showed (60 a second), the other pilots'
markers drawn as the emulator's overlay draws them (the recording has the game's picture, the markers as events).

  clips.py video OUT.mp4 wide|tall FROM TO  LABEL=TAKEDIR [LABEL=TAKEDIR]   [--crop x0,y0,x1,y1] [--scale S] [--fps N]
  clips.py still OUT.png wide|tall AT       LABEL=TAKEDIR [LABEL=TAKEDIR]   [--crop ...] [--scale S]

FROM, TO, AT: the first take's emulated seconds (its key script's seconds: since its boot).  The second take's moment is
the first's by the wall clock.  A poster (OUT with .jpg) is written beside each video.  Needs ffmpeg (libx264).
"""
import argparse, os, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lab import Take, paired

FONTS = os.path.expanduser('~/.cache/wcwalk/fonts')
def font(name, size):
    p = os.path.join(FONTS, name)
    return ImageFont.truetype(p if os.path.exists(p) else '/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf', size)

BG, FG = (16, 20, 18), (235, 238, 232)
CYAN = (80, 232, 255)

def draw_markers(pic, marks):
    # as the emulator's overlay draws them (sdlmain.cpp DrawPartner): a bracket round the ship, its callsign and distance
    # above; off the picture a diamond at the edge the way to turn, the label below
    d = ImageDraw.Draw(pic)
    w, h = pic.size
    f = font('IBMPlexMono-SemiBold.ttf', max(12, h // 32))
    for x, y, size, on, label in marks:
        cx, cy = x * w, y * h
        half = max(6, size * w / 2) if on else 6
        if on:
            arm = half / 3 + 2
            for col, grow in (((16, 16, 16), 1), (CYAN, 0)):
                hh = half + grow
                for sx in (-1, 1):
                    for sy in (-1, 1):
                        X, Y = cx + sx * hh, cy + sy * hh
                        d.line([(X, Y), (X - sx * (arm + grow), Y)], fill=col, width=2 + grow)
                        d.line([(X, Y), (X, Y - sy * (arm + grow))], fill=col, width=2 + grow)
            ty = cy - half - f.size - 4
        else:
            d.polygon([(cx, cy - half), (cx + half, cy), (cx, cy + half), (cx - half, cy)], fill=CYAN, outline=(16, 16, 16))
            ty = cy + half + 3
        tw = d.textlength(label, font=f)
        tx = min(max(0, cx - tw / 2), w - tw)
        d.text((tx, max(0, min(h - f.size, ty))), label, font=f, fill=(225, 245, 255), stroke_width=2, stroke_fill=(0, 0, 0))

def pane(take, ms, crop, scale, marks=True):
    im = take.picture(ms).copy()
    if marks: draw_markers(im, take.markers(ms))
    if crop: im = im.crop(crop)
    if scale != 1: im = im.resize((int(im.width * scale) // 2 * 2, int(im.height * scale) // 2 * 2), Image.LANCZOS)
    return im

def compose(panes, labels, layout):
    lf = font('ChakraPetch-SemiBold.ttf', 17)
    LH, GAP = (26 if any(labels) else 0), 6
    w, h = panes[0].size
    n = len(panes)
    if layout == 'wide': W, H = n * w + (n - 1) * GAP, h + LH; pos = [(i * (w + GAP), LH) for i in range(n)]
    else: W, H = w, n * (h + LH) + (n - 1) * GAP; pos = [(0, i * (h + LH + GAP) + LH) for i in range(n)]
    W, H = W + W % 2, H + H % 2
    c = Image.new('RGB', (W, H), BG); d = ImageDraw.Draw(c)
    for im, (x, y), lab in zip(panes, pos, labels):
        c.paste(im, (x, y))
        if lab: d.text((x + 6, y - LH + 3), lab, fill=FG, font=lf)
    return c

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('what', choices=['video', 'still']); ap.add_argument('out'); ap.add_argument('layout', choices=['wide', 'tall'])
    ap.add_argument('times', nargs='+')
    ap.add_argument('--crop'); ap.add_argument('--scale', type=float, default=1.0); ap.add_argument('--fps', type=int, default=60)
    ap.add_argument('--crf', type=int, default=24); ap.add_argument('--nomarks', action='store_true')
    a = ap.parse_args()
    nt = 2 if a.what == 'video' else 1
    ts, srcs = [float(t) for t in a.times[:nt]], [s.split('=', 1) for s in a.times[nt:]]
    labels = [l for l, _ in srcs]; takes = [Take(d) for _, d in srcs]
    crop = tuple(int(v) for v in a.crop.split(',')) if a.crop else None
    def frame(ms):
        mss = [ms] + [paired(takes[0], t, ms) for t in takes[1:]]
        return compose([pane(t, m, crop, a.scale, not a.nomarks) for t, m in zip(takes, mss)], labels, a.layout)
    if a.what == 'still':
        frame(ts[0] * 1000).save(a.out); print(a.out); return
    first = frame(ts[0] * 1000)
    W, H = first.size
    ff = subprocess.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{W}x{H}', '-r', str(a.fps),
                           '-i', '-', '-threads', '2', '-c:v', 'libx264', '-preset', 'slow', '-crf', str(a.crf), '-pix_fmt', 'yuv420p',
                           '-movflags', '+faststart', '-an', a.out], stdin=subprocess.PIPE)
    n = int(round((ts[1] - ts[0]) * a.fps))
    for i in range(n):
        im = first if i == 0 else frame(ts[0] * 1000 + i * 1000.0 / a.fps)
        ff.stdin.write(im.tobytes())
    ff.stdin.close(); ff.wait()
    first.convert('RGB').save(os.path.splitext(a.out)[0] + '.jpg', quality=82)
    print(a.out, os.path.getsize(a.out) // 1024, 'KB', f'{W}x{H}', n, 'frames')

if __name__ == '__main__':
    main()

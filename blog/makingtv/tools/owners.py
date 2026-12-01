"""The owners, seen from above: a machine's WCNET_TV_OWNLOG lines (run.err) drawn as a map of the level's ground over
time, each moving object coloured by the seat whose machine flies it (filled: awake, its AI running; hollow: asleep),
the pilots as arrows.  An MP4 (and a poster, .jpg) or one still (.png).

  owners.py RUN.ERR OUT.mp4|OUT.png FROM TO [--size 720] [--fps 30] [--names HOST,GUEST]

FROM, TO: that machine's emulated seconds (a .png: the picture at FROM).
"""
import argparse, math, os, re, subprocess
from PIL import Image, ImageDraw, ImageFont

BG, GRID, FG, DIM = (15, 22, 18), (34, 46, 39), (225, 233, 226), (127, 165, 141)
SEAT = [(240, 192, 74), (143, 163, 255), (95, 211, 141), (239, 138, 118)]
FONTS = os.path.expanduser('~/.cache/wcwalk/fonts')
def font(name, size):
    p = os.path.join(FONTS, name)
    return ImageFont.truetype(p if os.path.exists(p) else '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', size)

def parse(path):
    out = []
    for line in open(path, errors='replace'):
        m = re.search(r'ownlog (\d+) self (\d+) P (.*?) O(.*)$', line)
        if not m: continue
        ms = int(m.group(1))
        pil = {int(a): (float(b), float(c)) for a, b, c in (p.split(':') for p in m.group(3).split())}
        objs = {}
        for o in m.group(4).split():
            i, cls, x, z, own, awake = o.split(':')
            objs[int(i)] = (float(x), float(z), int(own), int(awake), int(cls))
        out.append((ms, pil, objs))
    return out

def wrap(v, c): return (v - c + 2048) % 4096 - 2048

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log'); ap.add_argument('out'); ap.add_argument('t0', type=float); ap.add_argument('t1', type=float)
    ap.add_argument('--size', type=int, default=720); ap.add_argument('--fps', type=int, default=30)
    ap.add_argument('--names', default='HOST,GUEST')
    a = ap.parse_args()
    names = a.names.split(',')
    rows = [r for r in parse(a.log) if a.t0 * 1000 - 500 <= r[0] <= a.t1 * 1000 + 500]
    assert rows, 'no ownlog lines in that time'
    # one view for the whole clip: about the pilots' tracks (wrapped about the first sample's first pilot)
    c0 = next(iter(rows[0][1].values()))
    xs = [c0[0] + wrap(p[0], c0[0]) for r in rows for p in r[1].values()]
    zs = [c0[1] + wrap(p[1], c0[1]) for r in rows for p in r[1].values()]
    cx, cz = (min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2
    half = max(320.0, (max(xs) - min(xs)) / 2 + 160, (max(zs) - min(zs)) / 2 + 160)
    S, SS = a.size, 2
    k = S * SS / (2 * half)
    def at(x, z): return ((wrap(x, cx)) * k + S * SS / 2, S * SS / 2 - wrap(z, cz) * k)
    f, fs = font('IBMPlexSans.ttf', 15 * SS), font('IBMPlexSans.ttf', 13 * SS)

    def picture(ms):
        j = max(0, min(len(rows) - 2, max(i for i in range(len(rows)) if rows[i][0] <= ms) if rows[0][0] <= ms else 0))
        (m0, p0, o0), (m1, p1, o1) = rows[j], rows[j + 1]
        u = max(0.0, min(1.0, (ms - m0) / max(1, m1 - m0)))
        def lerp(a0, a1): return (a0[0] + wrap(a1[0], a0[0]) * u, a0[1] + wrap(a1[1], a0[1]) * u)
        im = Image.new('RGB', (S * SS, S * SS), BG); d = ImageDraw.Draw(im)
        step = 100
        g0x, g0z = math.floor((cx - half) / step) * step, math.floor((cz - half) / step) * step
        for gx in range(int(g0x), int(cx + half) + step, step):
            X = at(gx, cz)[0]; d.line([(X, 0), (X, S * SS)], fill=GRID, width=SS)
        for gz in range(int(g0z), int(cz + half) + step, step):
            Y = at(cx, gz)[1]; d.line([(0, Y), (S * SS, Y)], fill=GRID, width=SS)
        pil = {s: lerp(p0[s], p1.get(s, p0[s])) for s in p0}
        # the objects
        for i, (x, z, own, awake, cls) in o0.items():
            if i in o1: x, z = lerp((x, z), o1[i][:2])
            X, Y = at(x, z); col = SEAT[own % 4]; r = (5 if awake else 4) * SS
            if awake: d.ellipse([X - r, Y - r, X + r, Y + r], fill=col)
            else: d.ellipse([X - r, Y - r, X + r, Y + r], outline=col, width=2 * SS)
        # the pilots: arrows along their way
        for s, (x, z) in pil.items():
            q = p1.get(s, p0[s]); hx, hz = wrap(q[0], p0[s][0]), wrap(q[1], p0[s][1])
            ang = math.atan2(hx, hz) if abs(hx) + abs(hz) > 1e-3 else 0.0
            X, Y = at(x, z); L = 13 * SS
            pts = [(X + L * math.sin(ang), Y - L * math.cos(ang)), (X + L * 0.6 * math.sin(ang + 2.5), Y - L * 0.6 * math.cos(ang + 2.5)),
                   (X + L * 0.6 * math.sin(ang - 2.5), Y - L * 0.6 * math.cos(ang - 2.5))]
            d.polygon(pts, fill=SEAT[s % 4], outline=(255, 255, 255), width=SS)
            # (the host's name to the left of its arrow, the others' to the right: two pilots together stay readable)
            left = s == 0
            d.text((X + (-16 if left else 16) * SS, Y), names[s] if s < len(names) else f'SEAT {s + 1}', font=f, fill=FG,
                   stroke_width=3 * SS, stroke_fill=BG, anchor='rm' if left else 'lm')
        # the key
        y = 10 * SS
        for s in sorted(set(own for _, _, own, _, _ in o0.values()) | set(pil)):
            col = SEAT[s % 4]; r = 5 * SS
            d.ellipse([12 * SS, y + 4 * SS, 12 * SS + 2 * r, y + 4 * SS + 2 * r], fill=col)
            d.text((30 * SS, y), f"flown by {names[s] if s < len(names) else 'seat ' + str(s + 1)}'s machine", font=fs, fill=FG)
            y += 20 * SS
        d.text((12 * SS, y + 2 * SS), 'filled: awake (its brain running)   hollow: asleep', font=fs, fill=DIM)
        d.text((S * SS - 12 * SS, S * SS - 24 * SS), f'{ms / 1000:6.1f} s', font=fs, fill=DIM, anchor='ra')
        return im.resize((S, S), Image.LANCZOS)

    if a.out.endswith('.png'):
        picture(a.t0 * 1000).save(a.out); print(a.out); return
    ff = subprocess.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{S}x{S}', '-r', str(a.fps), '-i', '-',
                           '-threads', '2', '-c:v', 'libx264', '-preset', 'slow', '-crf', '26', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', a.out],
                          stdin=subprocess.PIPE)
    n = int((a.t1 - a.t0) * a.fps)
    for i in range(n):
        im = picture(a.t0 * 1000 + i * 1000 / a.fps)
        if i == n // 2: im.save(os.path.splitext(a.out)[0] + '.jpg', quality=85)     # (the poster: mid-clip, the pilots apart)
        ff.stdin.write(im.tobytes())
    ff.stdin.close(); ff.wait()
    print(a.out, os.path.getsize(a.out) // 1024, 'KB')

if __name__ == '__main__':
    main()

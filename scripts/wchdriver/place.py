#!/usr/bin/env python3
"""Wing Commander's TURNSCALE against the 640 x 400 picture's placing (src/cpu/wcnet_wch.cpp, docs/wc-hires.md).

SUPERTM.DRV's turned-and-scaled shape routine (its VGA entry, 32 routines: four kinds of turn by four of mirror, shrunk
or magnified) is called by a small DOS program (harness.asm, assembled with nasm, run in DOSBox) on two test shapes in
which every pixel has a colour of its own, for every case of CASES below; so each pixel the driver draws says which
source pixel it is.  Against that, the picture's own drawing (a twin of shape_scaled) and its placing (a twin of
pend_resolve's matching: the middles, then the colours climbed to a fine pixel at a time) are scored for each kind of
routine: the share of the driver's pixels whose colour is in the picture's 2 x 2 block there ("agree"), and the share
with no fine pixel of the picture within a game pixel ("apart": once filled in beside it as the game's own, the user's
"double hull" of 2026-11-30; never now, the game pixels being H's).

    scripts/wchdriver/place.py [--game wc] [--dosbox build-native/src/dosbox] [--out DIR] [--raw]

--raw scores the drawing without the placing (what the picture did before 2026-11-30).  The driver comes from the
user's game folder (GAMEDAT/SUPERTM.DRV, Origin's container, entry 0 LZW) and is written only to --out.
"""
import argparse, collections, json, math, os, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'retrovega', 'tools'))
from wcformat import lzw_decode   # noqa: E402

SHAPES = [(15, 11, 4, 3), (10, 8, 7, 5)]          # (w, h, left, top): every pixel its own colour, 245 of them
DEGS = [0, 1, 10, 30, 45, 60, 80, 89, 90, 91, 100, 135, 170, 179, 180, 181, 200, 269, 270, 271, 300, 359]
FLAGS = [0, 0x10, 0x20, 0x30]
SCALES = [37, 64, 100, 128, 160, 200, 230, 255, 256, 257, 300, 400, 512, 700, 1024, 1300]
WIN = (96, 36, 128, 128)                          # harness.asm's window of the buffer (x0, y0, w, h)
KEEP = 2                                          # pend_resolve's kMatchKeep: middles nearer (fine pixels) keep the place drawn


def unpack_driver(path):
    d = open(path, 'rb').read()
    first = struct.unpack_from('<I', d, 4)[0] & 0xFFFFFF
    ents = [struct.unpack_from('<I', d, 4 + 4 * i)[0] for i in range((first - 4) // 4)]
    off, flag = ents[0] & 0xFFFFFF, ents[0] >> 24
    end = min([e & 0xFFFFFF for e in ents if (e & 0xFFFFFF) > off] or [len(d)])
    blk = d[off:end]
    return lzw_decode(blk[4:], struct.unpack_from('<I', blk, 0)[0]) if flag == 1 else blk


def shape_bytes(W, H, left, top, base):
    b = struct.pack('<4h', W - left - 1, left, top, H - top - 1)
    for v in range(H):
        b += struct.pack('<Hhh', 2 * W, -left, v - top) + bytes(base + v * W + u for u in range(W))
    return b + struct.pack('<H', 0)


def run_driver(game, dosbox, out):
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, 'ST.BIN'), 'wb').write(unpack_driver(os.path.join(game, 'GAMEDAT', 'SUPERTM.DRV')))
    bodies, base = [], 1
    for (W, H, l, t) in SHAPES:
        bodies.append(shape_bytes(W, H, l, t, base))
        base += W * H
    at, offs = 4 + 4 * len(bodies), []
    for b in bodies:
        offs.append(at)
        at += len(b)
    open(os.path.join(out, 'SHAPES.BIN'), 'wb').write(
        struct.pack('<I', at) + b''.join(struct.pack('<I', o) for o in offs) + b''.join(bodies))
    cases = [(160, 100, i, d, s, f) for i in range(len(SHAPES)) for d in DEGS for f in FLAGS for s in SCALES]
    open(os.path.join(out, 'CASES.BIN'), 'wb').write(b''.join(struct.pack('<6h', *c) for c in cases))
    here = os.path.dirname(os.path.abspath(__file__))
    subprocess.check_call(['nasm', '-f', 'bin', '-o', os.path.join(out, 'HARNESS.COM'), os.path.join(here, 'harness.asm')])
    open(os.path.join(out, 'h.conf'), 'w').write('[cpu]\ncycles=max\n')
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
    subprocess.run(['timeout', '300', dosbox, '-conf', os.path.join(out, 'h.conf'), '-c', 'mount c ' + out, '-c', 'c:',
                    '-c', 'harness', '-c', 'exit'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    data = open(os.path.join(out, 'OUT.BIN'), 'rb').read()
    if len(data) != len(cases) * WIN[2] * WIN[3]:
        sys.exit('the harness wrote %d bytes, not %d' % (len(data), len(cases) * WIN[2] * WIN[3]))
    return cases, data


def driver_map(cases, data, i):
    """case i: the buffer's (x, y) -> the shape's (u, v)"""
    x0, y0, ww, wh = WIN
    idx = cases[i][2]
    W = SHAPES[idx][0]
    base = 1 + sum(w * h for (w, h, _, _) in SHAPES[:idx])
    win = data[i * ww * wh:(i + 1) * ww * wh]
    m = {}
    for k, c in enumerate(win):
        if c:
            m[(x0 + k % ww, y0 + k // ww)] = ((c - base) % W, (c - base) // W)
    return m


def drawn(x, y, W, H, l, t, deg, scale, flags):
    """shape_scaled's twin (call()'s fold of 180 and over first): fine (X, Y) -> (u, v)"""
    deg %= 360
    turn = flags
    if deg >= 180:
        deg -= 180
        turn ^= 0x30
    out = {}
    if scale == 256 and deg == 0 and not (turn & 0x30):
        for v in range(H):
            for u in range(W):
                for a in (0, 1):
                    for b in (0, 1):
                        out[(2 * (x - l + u) + a, 2 * (y - t + v) + b)] = (u, v)
        return out
    sc, fx, fy, corner = scale / 256.0, bool(turn & 0x10), bool(turn & 0x20), scale > 256
    w = deg * math.pi / 180
    c, n = math.cos(w), math.sin(w)
    mx, my = (-1 if fx else 1), (-1 if fy else 1)
    lox = loy = 1e9
    hix = hiy = -1e9
    for k in range(4):
        u = ((W if k & 1 else 0) - 0.5 - l) * sc * mx
        v = ((H if k & 2 else 0) - 0.5 - t) * sc * my
        px, py = x + 0.5 + u * c - v * n, y + 0.5 + u * n + v * c
        lox, hix, loy, hiy = min(lox, px), max(hix, px), min(loy, py), max(hiy, py)
    X0, X1, Y0, Y1 = math.floor(lox * 2), math.ceil(hix * 2), math.floor(loy * 2), math.ceil(hiy * 2)
    du = math.floor(c * 0.5 * mx / sc * 65536 + 0.5)
    dv = math.floor(-n * 0.5 * my / sc * 65536 + 0.5)
    h = 0 if corner else 0.5
    for Y in range(Y0, Y1):
        gx, gy = (X0 + 0.5) / 2 - x - h, (Y + 0.5) / 2 - y - h
        fu = 1 - 1 / 65536 if corner and fx else h
        fv = 1 - 1 / 65536 if corner and fy else h
        uu = math.floor(((gx * c + gy * n) * mx / sc + fu + l) * 65536)
        vv = math.floor(((-gx * n + gy * c) * my / sc + fv + t) * 65536)
        for X in range(X0, X1):
            iu, iv = uu >> 16, vv >> 16
            if 0 <= iu < W and 0 <= iv < H:
                out[(X, Y)] = (iu, iv)
            uu += du
            vv += dv
    return out


def placed(m, fine):
    """pend_resolve's matching: the move (fine pixels) of the drawing to the driver's pixels m"""
    ch = list(m)
    n = len(ch)
    if n < 4:
        return 0, 0
    x0, y0 = WIN[0], WIN[1]
    x1, y1 = x0 + WIN[2] - 1, y0 + WIN[3] - 1
    gx, gy = sum(p[0] + .5 for p in ch) / n, sum(p[1] + .5 for p in ch) / n
    sx = sy = 0
    for r in range(2):
        cx = cy = 0.0
        k = out = 0
        for (X, Y) in fine:
            XX, YY = X + sx, Y + sy
            if XX < 2 * x0 or XX >= 2 * (x1 + 1) or YY < 2 * y0 or YY >= 2 * (y1 + 1):
                out += 1
                continue
            cx, cy, k = cx + XX + .5, cy + YY + .5, k + 1
        if not k or (r and not out):
            break
        nx, ny = sx + math.floor(2 * gx - cx / k + .5), sy + math.floor(2 * gy - cy / k + .5)
        if (nx, ny) == (sx, sy):
            break
        sx, sy = nx, ny
    if max(abs(sx), abs(sy)) < KEEP:
        return 0, 0
    samp = ch[::n // 200 if n > 200 else 1]

    def agree(ox, oy):
        return sum(any(fine.get((2 * x + a - ox, 2 * y + b - oy)) == m[(x, y)] for a in (0, 1) for b in (0, 1))
                   for (x, y) in samp)
    best, bx, by = -1, 0, 0
    for c, (ox, oy) in enumerate(((0, 0), (sx, sy))):
        if c == 1 and sx == 0 and sy == 0:
            break
        cx, cy, here = ox, oy, agree(ox, oy)
        for _ in range(6):
            nx, ny, top = cx, cy, here
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                a = agree(cx + dx, cy + dy)
                if a > top:
                    top, nx, ny = a, cx + dx, cy + dy
            if (nx, ny) == (cx, cy):
                break
            cx, cy, here = nx, ny, top
        if here > best or (here == best and abs(cx) + abs(cy) < abs(bx) + abs(by)):
            best, bx, by = here, cx, cy
    return bx, by


def kind(d, f, s):
    d %= 360
    if d >= 180:
        d, f = d - 180, f ^ 0x30
    turn = 'none' if d == 0 else 'right angle' if d == 90 else '1-89' if d < 90 else '91-179'
    mirror = {0: '-', 0x10: 'x', 0x20: 'y', 0x30: 'xy'}[f & 0x30]
    return turn, mirror, 'shrunk' if s < 256 else 'as is' if s == 256 else 'magnified'


def main():
    global KEEP
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', default=os.path.join(ROOT, 'wc'))
    ap.add_argument('--dosbox', default=os.path.join(ROOT, 'build-native', 'src', 'dosbox'))
    ap.add_argument('--out', default='/tmp/wchdriver')
    ap.add_argument('--raw', action='store_true')
    ap.add_argument('--keep', type=int, default=2)
    a = ap.parse_args()
    KEEP = a.keep
    cases, data = run_driver(a.game, a.dosbox, a.out)
    agg = collections.defaultdict(lambda: [0, 0, 0, 0])
    for i, (x, y, idx, d, s, f) in enumerate(cases):
        W, H, l, t = SHAPES[idx]
        m = driver_map(cases, data, i)
        fine = drawn(x, y, W, H, l, t, d, s, f)
        if not a.raw:
            sx, sy = placed(m, fine)
            fine = {(X + sx, Y + sy): v for (X, Y), v in fine.items()}
        g = agg[kind(d, f, s)]
        for (X, Y), src in m.items():
            g[0] += 1
            g[1] += src in [fine.get((2 * X + p, 2 * Y + q)) for p in (0, 1) for q in (0, 1)]
            g[2] += not any((2 * X + p, 2 * Y + q) in fine for p in range(-2, 4) for q in range(-2, 4))
        g[3] += 1
    print('%-12s %-6s %-10s %5s %7s %7s' % ('turn', 'mirror', 'scale', 'cases', 'agree', 'apart'))
    worst = 100.0
    for k in sorted(agg):
        n, ag, ap_, c = agg[k]
        worst = min(worst, 100.0 * ag / max(n, 1))
        print('%-12s %-6s %-10s %5d %6.1f%% %6.2f%%' % (k + (c, 100.0 * ag / max(n, 1), 100.0 * ap_ / max(n, 1))))
    print('lowest agreement %.1f%%' % worst)


if __name__ == '__main__':
    main()

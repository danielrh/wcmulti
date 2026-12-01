"""The post's charts as inline SVG (the page's colours by CSS variables: light and dark), written into index.html
between <!-- chart:NAME --> and <!-- /chart:NAME -->.  The speed numbers are docs/terminalvelocity.md's measurements;
the smoothing and boss charts read capture.sh's logs.

  charts.py INDEX.HTML [CAPTURES]
"""
import os, re, sys
from html import escape

def bars(name, title, groups, series, unit, vmax, ref=None, narrow=False):
    """horizontal bars: groups [(label, [value per series])], series [(label, css var)]; ref (value, label): a dashed
    line.  narrow: for a phone (360 wide): each group's label above its bars, not beside them"""
    W, L, R, BH, GAPB, GAPG, TOP = (360, 6, 40, 14, 2, 14, 34) if narrow else (640, 236, 48, 14, 2, 16, 30)
    GL = 20 if narrow else 0                      # (a group's own label line above it)
    n = len(series)
    gh = n * BH + (n - 1) * GAPB
    H = TOP + len(groups) * (gh + GL) + (len(groups) - 1) * GAPG + 46
    x = lambda v: L + (W - L - R) * v / vmax
    o = [f'<svg class="chart" viewBox="0 0 {W} {H}" role="img" aria-labelledby="{name}-t{int(narrow)}"><title id="{name}-t{int(narrow)}">{escape(title)}</title>']
    for t in range(0, int(vmax) + 1, 20 if vmax > 100 or narrow else 10):
        o.append(f'<line class="grid" x1="{x(t):.1f}" x2="{x(t):.1f}" y1="{TOP - 6}" y2="{H - 40}"/>'
                 f'<text class="tick" x="{x(t):.1f}" y="{H - 24}" text-anchor="middle">{t}</text>')
    if len(series) > 1:
        lx = L
        for lab, var in series:
            o.append(f'<rect x="{lx}" y="6" width="12" height="12" rx="3" style="fill:var({var})"/>'
                     f'<text class="lab" x="{lx + 18}" y="16">{escape(lab)}</text>')
            lx += 30 + 8 * len(lab)
    if ref:
        lab = (f'<text class="tick" x="{W - 2}" y="16" text-anchor="end">{escape(ref[1])}</text>' if narrow else
               f'<text class="tick" x="{x(ref[0]) + 4:.1f}" y="{TOP - 10}">{escape(ref[1])}</text>')
        o.append(f'<line class="ref" x1="{x(ref[0]):.1f}" x2="{x(ref[0]):.1f}" y1="{TOP - 6}" y2="{H - 40}"/>' + lab)
    y = TOP
    dec = any(u % 1 for _, us in groups for u in us)
    for glab, vals in groups:
        if narrow:
            o.append(f'<text class="lab" x="{L}" y="{y + 13}">{escape(glab)}</text>')
            y += GL
        else:
            o.append(f'<text class="lab" x="{L - 10}" y="{y + gh / 2 + 4:.1f}" text-anchor="end">{escape(glab)}</text>')
        for (slab, var), v in zip(series, vals):
            w = max(1.0, x(v) - L)
            r = min(4, w / 2)
            path = f'M{L},{y} h{w - r:.1f} a{r},{r} 0 0 1 {r},{r} v{BH - 2 * r} a{r},{r} 0 0 1 {-r},{r} h{-(w - r):.1f} z'
            tip = f'{glab}: {v:g} {unit}' + (f' ({slab})' if len(series) > 1 else '')
            label = f'{v:.1f}' if dec else f'{v:g}'
            o.append(f'<g class="bar"><path d="{path}" style="fill:var({var})"/>'
                     f'<rect x="{L}" y="{y - 1}" width="{W - L}" height="{BH + 2}" fill="transparent"><title>{escape(tip)}</title></rect>'
                     + (f'<text class="val in" x="{x(v) - 6:.1f}" y="{y + BH - 3}" text-anchor="end">{label}</text></g>' if ref and v > 0.8 * ref[0]
                      else f'<text class="val" x="{x(v) + 6:.1f}" y="{y + BH - 3}">{label}</text></g>'))
            y += BH + GAPB
        y += GAPG - GAPB
    o.append(f'<text class="tick" x="{(L + W - R) / 2:.0f}" y="{H - 4}" text-anchor="middle">{escape(unit)}</text></svg>')
    return ''.join(o)

def lines(name, title, series, xlab, ylab, xr, yr, fmt=lambda v: f'{v:g}', yticks=None, ends=None, dash=None, narrow=False):
    """series [(label, css var, [(x, y)])]: 2px lines, direct labels at the right end (ends: their words), a legend
    above; dash: per series a stroke-dasharray or None (two lines that lie on each other stay both visible).
    narrow: for a phone (360 wide), the legend in rows"""
    W, L, R, T, B, H = (360, 40, 56, 70, 40, 260) if narrow else (640, 64, 96, 30, 40, 280)
    X = lambda v: L + (W - L - R) * (v - xr[0]) / (xr[1] - xr[0])
    Y = lambda v: T + (H - T - B) * (1 - (v - yr[0]) / (yr[1] - yr[0]))
    o = [f'<svg class="chart" viewBox="0 0 {W} {H}" role="img" aria-labelledby="{name}-t{int(narrow)}"><title id="{name}-t{int(narrow)}">{escape(title)}</title>']
    for v in (yticks or [yr[0] + (yr[1] - yr[0]) * k / 4 for k in range(5)]):
        o.append(f'<line class="grid" x1="{L}" x2="{W - R}" y1="{Y(v):.1f}" y2="{Y(v):.1f}"/>'
                 f'<text class="tick" x="{L - 8}" y="{Y(v) + 4:.1f}" text-anchor="end">{fmt(v)}</text>')
    import math
    step = max(1, math.ceil((xr[1] - xr[0]) / (3 if narrow else 6)))
    t = xr[0] - xr[0] % step + (step if xr[0] % step else 0)
    while t <= xr[1]:
        o.append(f'<text class="tick" x="{X(t):.1f}" y="{H - B + 18}" text-anchor="middle">{t:g}</text>'); t += step
    o.append(f'<text class="tick" x="{W - R}" y="{H - 4}" text-anchor="end">{escape(xlab)}</text>')
    o.append(f'<text class="tick" x="{L - 8}" y="{T - 14}" text-anchor="start">{escape(ylab)}</text>')
    lx, ly = (L - 8, 6) if narrow else (L + 120, 8)
    for lab, var, pts in series:
        o.append(f'<rect x="{lx}" y="{ly}" width="14" height="4" rx="2" style="fill:var({var})"/><text class="lab" x="{lx + 20}" y="{ly + 6}">{escape(lab)}</text>')
        if narrow: ly += 18
        else: lx += 40 + 7 * len(lab)
    for i, (lab, var, pts) in enumerate(series):
        d = ' '.join(f'{"M" if k == 0 else "L"}{X(a):.1f},{Y(b):.1f}' for k, (a, b) in enumerate(pts))
        da = dash[i] if dash else None
        o.append(f'<path class="line" d="{d}" style="stroke:var({var}){";stroke-dasharray:" + da if da else ""}"/>')
        a, b = pts[-1]
        o.append(f'<text class="lab" x="{X(a) + 8:.1f}" y="{Y(b) + 4 + 14 * i:.1f}">{escape(ends[i] if ends else lab)}</text>')
        for a, b in pts[::max(1, len(pts) // 40)]:
            o.append(f'<circle cx="{X(a):.1f}" cy="{Y(b):.1f}" r="5" fill="transparent"><title>{escape(lab)}: {fmt(b)} at {a:.1f} s</title></circle>')
    o.append('</svg>')
    return ''.join(o)

def speed(narrow=False):
    return bars('speed', 'Frames a second on two browser pages on one machine, host and guest',
                [("The game's own drawing", [21.1, 27.8]), ('Span routines in wasm', [53.8, 55.1]),
                 ('+ polygon filler, terrain height', [57.4, 57.0])],
                [('host', '--s1'), ('guest', '--s2')], 'frames a second', 70, ref=(60, 'the 60 fps cap'), narrow=narrow)

def crowd(narrow=False):
    return bars('crowd', "A crowded fight: the host's frames a second (median) by Graphics Options",
                [("Best, shadow mask emulated", [52]), ('Shadows 486', [71]), ('Debris Normal', [64]),
                 ('Both lowered', [76]), ("Best, shadow mask in wasm", [71])],
                [('host', '--s1')], 'frames a second', 80, narrow=narrow)

def smooth(cap, t0, t1, narrow=False):
    """the other ship's speed as drawn, frame to frame, in the host's game (WCNET_TV_SMOOTHLOG lines): where its
    reports put it (carried on by its rates) and where the eased drawing puts it"""
    import math
    pts = []
    for line in open(os.path.join(cap, 'duo/host/run.err'), errors='replace'):
        m = re.search(r'smooth ([0-9.]+) raw (-?\d+) (-?\d+) (-?\d+) (-?\d+) drawn (-?\d+) (-?\d+) (-?\d+) (-?\d+)', line)
        if m:
            v = [float(x) for x in m.groups()]
            if t0 * 1000 <= v[0] <= t1 * 1000: pts.append(v)
    raw, drawn = [], []
    for a, b in zip(pts, pts[1:]):
        dt = (b[0] - a[0]) / 1000
        if dt <= 0.001: continue
        raw.append((b[0] / 1000, math.dist(a[1:4], b[1:4]) / 65536 / dt))
        drawn.append((b[0] / 1000, math.dist(a[5:8], b[5:8]) / 65536 / dt))
    top = max(v for _, v in raw)
    ymax = 10 * math.ceil(min(top, 100) / 10)
    clip = lambda ps: [(t, min(v, ymax)) for t, v in ps]
    return lines('smooth', "The other ship's drawn speed, frame by frame, in the host's game",
                 [('as its reports put it', '--s3', clip(raw)), ('as drawn now (eased)', '--s1', clip(drawn))],
                 "the host's seconds", 'units a second', (t0, t1), (0, ymax), fmt=lambda v: f'{v:.0f}',
                 yticks=list(range(0, ymax + 1, 10)), ends=['reports', 'drawn'], narrow=narrow)

def boss(cap, narrow=False):
    """the boss's hit points in each game over the fight (!tvnav lines; the guest booted 1 s after the host)"""
    series = []
    for who, late, var in (('host', 0.0, '--s1'), ('guest', 0.0, '--s2')):
        pts = []
        for line in open(os.path.join(cap, f'boss/{who}/run.err'), errors='replace'):
            m = re.search(r'key script ([0-9.]+)s: Terminal Velocity: nav \d+, type 5: boss \d+ hp (-?\d+)', line)
            if m: pts.append((float(m.group(1)) + late, int(m.group(2)) / 1000))
        series.append((f"{who}'s game", var, pts))
    t0 = min(p[0][0] for _, _, p in series); t1 = max(p[-1][0] for _, _, p in series)
    return lines('boss', "The boss's hit points in the host's game and the guest's", series, "each machine's own seconds",
                 'hit points (thousands)', (t0, t1), (0, 520), fmt=lambda v: f'{v:.0f}', yticks=[0, 100, 200, 300, 400, 500],
                 ends=['host', 'guest'], dash=[None, '6 5'], narrow=narrow)

def inject(index, name, make):
    svg = f'<div class="wide-only">{make(False)}</div><div class="narrow-only">{make(True)}</div>'
    s = open(index).read()
    a, b = f'<!-- chart:{name} -->', f'<!-- /chart:{name} -->'
    i, j = s.index(a) + len(a), s.index(b)
    open(index, 'w').write(s[:i] + svg + s[j:])

if __name__ == '__main__':
    index = sys.argv[1]
    inject(index, 'speed', speed)
    inject(index, 'crowd', crowd)
    if len(sys.argv) > 2:
        cap = sys.argv[2]
        t0, t1 = (float(v) for v in os.environ.get('SMOOTH', '119 122.5').split())
        if os.path.exists(os.path.join(cap, 'duo/host/run.err')): inject(index, 'smooth', lambda n: smooth(cap, t0, t1, n))
        if os.path.exists(os.path.join(cap, 'boss/host/run.err')): inject(index, 'boss', lambda n: boss(cap, n))
    print('charts written into', index)

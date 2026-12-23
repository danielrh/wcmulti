# tex.py: the game's pixel maps and shade tables (FORM BRPM in SPACETEX.IFF's files), a Kilrathi shade table made
# from the flight's palette, and a textured picture of a model
import os, sys, struct, colorsys, numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import br3d
WORK = os.environ.get('P2SHIPS', os.path.expanduser('~/dev/p2ships/work'))
T = WORK + '/tex/'
PAL = np.frombuffer(open(WORK + '/flight.pal', 'rb').read(), np.uint8).reshape(256, 3).astype(float)
_pm = {}
def pixmap(name):
    name = name.lower().replace('.pix', '').replace('.tab', '')
    if name not in _pm:
        d = open(T + name + '.iff', 'rb').read(); c = {t: d[a:a+s] for t, a, s in br3d.chunks(d, 12, len(d))}
        w, _, _, w2, h, _, _ = struct.unpack('<7H', c[b'PMIF']); px = np.frombuffer(br3d.undef(c[b'PMDT']), np.uint8)
        _pm[name] = px.reshape(h, len(px) // h)
    return _pm[name]
def nearest(rgb):
    return int(((PAL - np.array(rgb)) ** 2).sum(1).argmin())
def kilrathi_tab(base='game', brown=(1.00, 0.74, 0.46), red=(1.0, 0.12, 0.07), sat_min=0.42, gain=1.7, lift=1.0):
    # each texel colour of the base table at each shade: its brightness on an earthy brown ramp; a strongly coloured
    # one (the donor's painted stripes and marks) on a red ramp
    b = pixmap(base); out = np.zeros_like(b); rows = b.shape[0]
    mid = PAL[b[rows // 2]] / 255.0
    def is_accent(c):       # (the donor's warning paint: red, orange, yellow, strongly coloured)
        h, sa, v = colorsys.rgb_to_hsv(*c); return sa > sat_min + 0.1 and v > 0.3 and (h < 0.17 or h > 0.94)
    accent = np.array([is_accent(c) for c in mid])
    for r in range(rows):
        col = PAL[b[r]] / 255.0; lum = col @ np.array([0.30, 0.59, 0.11])
        for i in range(256):
            k = min(1.0, lum[i] * gain) ** lift       # (lift under 1: the dim shades raised)
            c = np.array(red if accent[i] else brown) * k * 255
            out[r, i] = nearest(c)
    return out
def render(m, size, view, tabs, donors, light=(0.4, 0.7, 0.6)):
    # tabs: a function (donor material dict) -> the shade table array; donors: name -> br3d Model (for the materials)
    P = m.pos
    if view == 'top':   X, Y, Z = P[:, 0], P[:, 2], P[:, 1]
    elif view == 'side': X, Y, Z = P[:, 2], -P[:, 1], P[:, 0]
    elif view == 'front': X, Y, Z = P[:, 0], -P[:, 1], P[:, 2]
    else:  # three-quarter
        a = np.radians(35); b = np.radians(28)
        x1 = P[:, 0] * np.cos(a) - P[:, 2] * np.sin(a); z1 = P[:, 0] * np.sin(a) + P[:, 2] * np.cos(a)
        X = x1; Y = z1 * np.sin(b) - P[:, 1] * np.cos(b); Z = P[:, 1] * np.sin(b) + z1 * np.cos(b)
    r = max(np.ptp(X), np.ptp(Y)) / 2 * 1.08 + 1e-6; cx = (X.max() + X.min()) / 2; cy = (Y.max() + Y.min()) / 2
    sx = (X - cx) / r * size / 2 + size / 2; sy = (Y - cy) / r * size / 2 + size / 2
    img = np.zeros((size, size, 3), np.uint8); zb = np.full((size, size), -1e30)
    L = np.array(light) / np.linalg.norm(light); Q = np.stack([X, Y, Z], 1); uv = m.vraw[:, 3:5]
    for fi, (a, b, c) in enumerate(m.tri):
        n = np.cross(Q[b] - Q[a], Q[c] - Q[a]); ln = np.linalg.norm(n)
        if ln < 1e-12: continue
        shade = 0.30 + 0.70 * abs((n / ln) @ L)
        dn, mn = m.fmat[fi]; mat = donors[dn].matdict[mn]
        pix = pixmap(mat['MCMP'].split(b'\0')[0].decode()); tab = tabs(mat); row = tab[min(tab.shape[0] - 1, int(shade * (tab.shape[0] - 1)))]
        xs = [sx[a], sx[b], sx[c]]; ys = [sy[a], sy[b], sy[c]]; zs = [Z[a], Z[b], Z[c]]
        x0, x1 = max(int(min(xs)), 0), min(int(max(xs)) + 1, size - 1); y0, y1 = max(int(min(ys)), 0), min(int(max(ys)) + 1, size - 1)
        if x1 < x0 or y1 < y0: continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        den = (ys[1]-ys[2])*(xs[0]-xs[2]) + (xs[2]-xs[1])*(ys[0]-ys[2])
        if abs(den) < 1e-9: continue
        w0 = ((ys[1]-ys[2])*(gx-xs[2]) + (xs[2]-xs[1])*(gy-ys[2])) / den; w1 = ((ys[2]-ys[0])*(gx-xs[2]) + (xs[0]-xs[2])*(gy-ys[2])) / den; w2 = 1 - w0 - w1
        z = w0*zs[0] + w1*zs[1] + w2*zs[2]
        sub = zb[y0:y1+1, x0:x1+1]; ok = (w0 >= 0) & (w1 >= 0) & (w2 >= 0) & (z > sub)
        if not ok.any(): continue
        u = (w0*uv[a, 0] + w1*uv[b, 0] + w2*uv[c, 0]) % 1.0; v = (w0*uv[a, 1] + w1*uv[b, 1] + w2*uv[c, 1]) % 1.0
        tx = pix[(v * (pix.shape[0] - 1)).astype(int), (u * (pix.shape[1] - 1)).astype(int)]
        sub[ok] = z[ok]; img[y0:y1+1, x0:x1+1][ok] = PAL[row[tx]][ok]
    return img

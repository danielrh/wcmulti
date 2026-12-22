# br3d.py: Privateer 2's BRender models (FORM BR3D in SPACEGEO.IFF's files): read, write, render
import struct, zlib, numpy as np
def chunks(d, a, e):
    while a + 8 <= e:
        t = d[a:a+4]; sz = struct.unpack('>I', d[a+4:a+8])[0]
        yield t, a + 8, sz
        a += 8 + sz + (sz & 1)
def undef(b):
    assert b[:4] == b'Def!'; u, c = struct.unpack('<II', b[4:12]); r = zlib.decompress(b[12:12+c]); assert len(r) == u; return r
class Model: pass
def load(path):
    d = open(path, 'rb').read(); assert d[:4] == b'FORM' and d[8:12] == b'BR3D'
    m = Model(); m.mats = []; m.raw = d
    for t, a, sz in chunks(d, 12, len(d)):
        b = d[a:a+sz]
        if t == b'3DNM': m.name = b.split(b'\0')[0].decode()
        elif t == b'3PVT': m.pivot = struct.unpack('<3f', b)
        elif t == b'3VTS': nv = struct.unpack('<H', b)[0]
        elif t == b'3FCS': nf = struct.unpack('<H', b)[0]
        elif t == b'3FLG': m.flags = struct.unpack('<H', b)[0]
        elif t == b'VERS': V = undef(b)
        elif t == b'FACS': F = undef(b)
        elif t == b'FMTS': M = undef(b)
        elif t == b'FORM':
            mat = {}
            for t2, a2, s2 in chunks(d, a + 4, a + sz): mat[t2.decode()] = d[a2:a2+s2]
            m.mats.append(mat)
    v = np.frombuffer(V, dtype='<f4').reshape(nv, 10)
    m.pos = v[:, 0:3].copy(); m.uv = v[:, 3:5].copy(); m.vraw = v.copy()
    f = np.frombuffer(F, dtype=np.uint8).reshape(nf, 36)
    m.tri = f[:, 0:6].copy().view('<u2').reshape(nf, 3).astype(int); m.fraw = f.copy()
    m.fmat = [M[32*i:32*i+32].split(b'\0')[0].decode() for i in range(nf)]
    return m
def render(m, size=220, view='top', light=(0.4, 0.7, 0.6)):
    # orthographic, z-buffered, flat shaded by the face's normal; returns an HxW uint8
    P = m.pos
    if view == 'top':   X, Y, Z = P[:, 0], P[:, 2], P[:, 1]
    elif view == 'side': X, Y, Z = P[:, 2], -P[:, 1], P[:, 0]
    else:               X, Y, Z = P[:, 0], -P[:, 1], P[:, 2]
    c = (P.max(0) + P.min(0)) / 2; r = (P.max(0) - P.min(0)).max() / 2 * 1.08 + 1e-6
    cx = {'top': (c[0], c[2]), 'side': (c[2], -c[1]), 'front': (c[0], -c[1])}[view]
    sx = (X - cx[0]) / r * size / 2 + size / 2; sy = (Y - cx[1]) / r * size / 2 + size / 2
    img = np.zeros((size, size), np.uint8); zb = np.full((size, size), -1e30)
    L = np.array(light) / np.linalg.norm(light)
    Q = np.stack([X, Y, Z], 1)
    for a, b, cc in m.tri:
        n = np.cross(Q[b] - Q[a], Q[cc] - Q[a]); ln = np.linalg.norm(n)
        if ln < 1e-12: continue
        n /= ln
        shade = int(60 + 190 * abs(n @ L))
        xs = [sx[a], sx[b], sx[cc]]; ys = [sy[a], sy[b], sy[cc]]; zs = [Z[a], Z[b], Z[cc]]
        x0, x1 = max(int(min(xs)), 0), min(int(max(xs)) + 1, size - 1); y0, y1 = max(int(min(ys)), 0), min(int(max(ys)) + 1, size - 1)
        if x1 < x0 or y1 < y0: continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        den = (ys[1]-ys[2])*(xs[0]-xs[2]) + (xs[2]-xs[1])*(ys[0]-ys[2])
        if abs(den) < 1e-9: continue
        w0 = ((ys[1]-ys[2])*(gx-xs[2]) + (xs[2]-xs[1])*(gy-ys[2])) / den
        w1 = ((ys[2]-ys[0])*(gx-xs[2]) + (xs[0]-xs[2])*(gy-ys[2])) / den
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        z = w0*zs[0] + w1*zs[1] + w2*zs[2]
        sub = zb[y0:y1+1, x0:x1+1]; ok = inside & (z > sub)
        sub[ok] = z[ok]; img[y0:y1+1, x0:x1+1][ok] = shade
    return img

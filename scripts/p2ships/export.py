# export.py: a kit model written as the game's FORM BR3D, and a BIGF archive written back with files replaced/added
import struct, zlib, sys, numpy as np
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
import br3d, kit
def chunk(tag, body): return tag + struct.pack('>I', len(body)) + body + (b'\0' if len(body) & 1 else b'')
def deflated(body):
    c = zlib.compress(body, 9); return b'Def!' + struct.pack('<II', len(body), len(c)) + c
def write_br3d(m, name, tab=None, prefix=None):
    # vertices: the donors' u, v kept; normals made again from the faces (the pieces were turned and warped)
    P = m.pos.astype(np.float64); T = m.tri
    fn = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    vn = np.zeros_like(P)
    for k in range(3): np.add.at(vn, T[:, k], fn)
    ln = np.linalg.norm(vn, axis=1); ln[ln < 1e-12] = 1; vn /= ln[:, None]
    V = np.zeros((len(P), 10), '<f4'); V[:, 0:3] = P; V[:, 3:5] = m.vraw[:, 3:5]; V[:, 7:10] = vn
    # materials: one for each donor material used (renamed with the prefix so two donors' names cannot meet)
    mats = {}; names = []
    for dn, mn in m.fmat:
        key = (dn, mn)
        if key not in mats:
            src = dict(kit.donor(dn).__dict__.get('matdict') or {x['MNAM'].split(b'\0')[0].decode(): x for x in kit.donor(dn).mats})[mn]
            new = ((prefix or '') + mn)[:31]
            mats[key] = (new, src)
        names.append(mats[key][0])
    edges = {}; F = bytearray()
    for fi, (a, b, c) in enumerate(T):
        e = [edges.setdefault((min(x, y), max(x, y)), len(edges)) for x, y in ((a, b), (b, c), (c, a))]
        n = fn[fi]; l = np.linalg.norm(n); n = n / l if l > 1e-12 else np.array([0, 1.0, 0])
        F += struct.pack('<6H', a, b, c, *e) + struct.pack('<IHH', 0, 0xFFFF, 0) + struct.pack('<4f', n[0], n[1], n[2], float(n @ P[a]))
    M = b''.join(nm.encode().ljust(32, b'\0') for nm in names)
    body = b'BR3D' + chunk(b'3DNM', name.encode().ljust(14, b'\0')) + chunk(b'3PVT', struct.pack('<3f', 0, 0, 0)) \
        + chunk(b'3VTS', struct.pack('<H', len(P))) + chunk(b'3FCS', struct.pack('<H', len(T))) + chunk(b'3FLG', struct.pack('<H', 0)) \
        + chunk(b'VERS', deflated(V.tobytes())) + chunk(b'FACS', deflated(bytes(F))) + chunk(b'FMTS', deflated(M)) \
        + chunk(b'MATS', struct.pack('<I', len(mats)))
    for (dn, mn), (new, src) in mats.items():
        b = b'BMAT' + chunk(b'MNAM', new.encode().ljust(32, b'\0')) + chunk(b'MINF', src['MINF']) \
            + chunk(b'MSNM', (tab.encode().ljust(14, b'\0') if tab else src['MSNM'])) + chunk(b'MCMP', src['MCMP'])
        body += chunk(b'FORM', b)
    return b'FORM' + struct.pack('>I', len(body)) + body
def read_big(path):
    d = open(path, 'rb').read(); n = struct.unpack('>I', d[8:12])[0]; a = 16; out = []
    for i in range(n):
        off, sz = struct.unpack('>II', d[a:a+8]); e = d.index(b'\0', a + 8); out.append((d[a+8:e].decode('latin1'), d[off:off+sz])); a = e + 1
    return out, d[:16]
def write_big(path, files):
    head = 16 + sum(8 + len(n) + 1 for n, _ in files); off = head; idx = b''; data = b''
    for n, b in files:
        idx += struct.pack('>II', off, len(b)) + n.encode('latin1') + b'\0'; data += b; off += len(b)
    open(path, 'wb').write(b'BIGF' + struct.pack('>I', off) + struct.pack('>II', len(files), head) + idx + data)

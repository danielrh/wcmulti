# armada.py: Wing Commander Armada's ship models (FORM REAL / APPR / POLY in DATA.TRE's OBJECTS\*.IFF) as br3d Models
import os, struct, numpy as np, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import br3d
def load(path):
    d = open(path, 'rb').read()
    def find(tag, start=0):
        i = d.find(tag, start)
        if i < 0: return b''
        sz = struct.unpack('>I', d[i+4:i+8])[0]; return d[i+8:i+8+sz]
    m = br3d.Model(); v = find(b'VERT')
    m.pos = np.frombuffer(v, dtype='<i4').reshape(-1, 3).astype(np.float32) / 256.0
    tris = []; mats = []
    i = d.find(b'TRIS')
    if i >= 0:
        f = np.frombuffer(find(b'FACE', i), dtype='<u2').reshape(-1, 4)
        for t, a, b, c in f:
            if a == b or b == c: continue
            tris.append((a, b, c)); mats.append(int(t))
    i = d.find(b'QUAD')
    if i >= 0:
        f = np.frombuffer(find(b'FACE', i), dtype='<u2').reshape(-1, 5)
        for t, a, b, c, e in f: tris += [(a, b, c), (a, c, e)]; mats += [int(t)] * 2
    m.tri = np.array(tris, dtype=int); m.fmat = mats; m.name = path.split('/')[-1]
    return m

# kit.py: new ships put together from pieces of the game's own (a piece: the faces of a model whose centre passes a
# test; moved, turned, scaled, mirrored), as a br3d Model with each face's donor material kept
import os, sys, numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import br3d
WORK = os.environ.get('P2SHIPS', os.path.expanduser('~/dev/p2ships/work'))    # geo/, tex/ (big.py's output), flight.pal
G = WORK + '/geo/'
_cache = {}
def donor(name):
    if name not in _cache: _cache[name] = br3d.load(G + name + '.iff')
    return _cache[name]
def piece(name, test=None, scale=(1, 1, 1), yaw=0, roll=0, pitch=0, move=(0, 0, 0), mirror=False, zflip=None, zsquash=None, pivot=None):
    m = donor(name); cen = m.pos[m.tri].mean(1)
    keep = np.ones(len(m.tri), bool) if test is None else np.array([bool(test(c)) for c in cen])
    tri = m.tri[keep]; used = np.unique(tri); remap = -np.ones(len(m.pos), int); remap[used] = np.arange(len(used))
    p = m.pos[used].astype(np.float64); raw = m.vraw[used].copy()
    if zsquash is not None: p[:, 2] = zsquash[0] + (p[:, 2] - zsquash[0]) * zsquash[1]     # (about a z, by a factor)
    p = p * np.array(scale)
    def rot(p, ang, a, b):
        c, s = np.cos(np.radians(ang)), np.sin(np.radians(ang)); q = p.copy(); q[:, a] = c * p[:, a] - s * p[:, b]; q[:, b] = s * p[:, a] + c * p[:, b]; return q
    if pivot is not None: p -= np.array(pivot)
    p = rot(p, pitch, 1, 2); p = rot(p, roll, 0, 1); p = rot(p, yaw, 0, 2)
    if pivot is not None: p += np.array(pivot)
    t = remap[tri]
    if zflip is not None: p[:, 2] = 2 * zflip - p[:, 2]; t = t[:, ::-1]
    if mirror: p[:, 0] = -p[:, 0]; t = t[:, ::-1]
    p += np.array(move)
    return dict(pos=p, tri=t, raw=raw, mat=[(name, f) for f, k in zip(m.fmat, keep) if k])
def join(pieces, name='KIT'):
    m = br3d.Model(); off = 0; P = []; T = []; M = []; R = []
    for pc in pieces:
        P.append(pc['pos']); T.append(pc['tri'] + off); M += pc['mat']; R.append(pc['raw']); off += len(pc['pos'])
    m.pos = np.concatenate(P).astype(np.float32); m.tri = np.concatenate(T); m.fmat = M; m.vraw = np.concatenate(R); m.name = name
    return m
def both(name, test, **kw):   # a piece and its mirror image
    return [piece(name, test, **kw), piece(name, test, mirror=True, **kw)]
def show(models, out, S=260):
    from PIL import Image, ImageDraw
    sh = Image.new('L', (3 * S, len(models) * S)); dr = ImageDraw.Draw(sh)
    for k, (label, m) in enumerate(models):
        for j, v in enumerate(('top', 'side', 'front')): sh.paste(Image.fromarray(br3d.render(m, S, v)), (j * S, k * S))
        e = m.pos.max(0) - m.pos.min(0); dr.text((3, k * S + 3), f"{label}: {len(m.pos)} vertices, {len(m.tri)} faces, {e[0]:.1f} x {e[1]:.1f} x {e[2]:.1f}", fill=255)
    sh.save(out)

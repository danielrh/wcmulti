# dralthi.py: the Dralthi chosen by the user on 2026-12-22 ("Dralthi F2 looks better... lets keep that and add some
# delicate struts to connect the cockpit with the wings"): PR2B's body without its wings, its nose pulled right back
# and the whole shortened and set aft (the cockpit in the middle by the engines); ML03's two lobes flattened and
# pulled to half discs either side of an open channel; PR2B's nose cone, slimmed, as the struts between them.
import sys, numpy as np
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from kit import *
cen = lambda c: not (abs(c[0]) > 0.95 and c[2] > 0.2)
def centre(back=1.0, squash=0.30, s=(1.25, 1.25, 0.85)):
    return [piece('pr2b_d1', lambda c: cen(c) and c[2] >= -1.1, scale=s, move=(0, 0, back)),
            piece('pr2b_d1', lambda c: c[2] < -1.1, zsquash=(-1.1, squash), scale=s, move=(0, 0, back))]
def mirror2(pc):
    q = dict(pc); q['pos'] = pc['pos'].copy(); q['pos'][:, 0] *= -1; q['tri'] = pc['tri'][:, ::-1]; return [pc, q]
def round_lobe(pc, gap, R, zc, thick):
    p = pc['pos'].copy(); x0 = p[:, 0].min(); z0, z1 = p[:, 2].min(), p[:, 2].max()
    t = (p[:, 2] - z0) / (z1 - z0); bins = np.linspace(0, 1, 11); w = []
    for a, b in zip(bins[:-1], bins[1:]):
        s = (t >= a - 0.06) & (t <= b + 0.06); w.append((p[s, 0] - x0).max() if s.any() else 0.0)
    wz = np.interp(t, (bins[:-1] + bins[1:]) / 2, np.maximum(w, 0.2))
    zz = zc + (t * 2 - 1) * R; target = np.sqrt(np.maximum(R * R - (zz - zc) ** 2, (0.15 * R) ** 2))
    p[:, 0] = gap + np.minimum((p[:, 0] - x0) / wz, 1.0) * target; p[:, 2] = zz; p[:, 1] *= thick
    q = dict(pc); q['pos'] = p; return q
def strut(z, y=0.0, length=0.55, thick=0.45, sweep=0):
    # PR2B's nose cone laid across: its base at the pod's side, its tip in the wing
    return piece('pr2b_d1', lambda c: c[2] < -1.1, scale=(thick, thick, length), yaw=90 + sweep, move=(0, y, z))
def dralthi(struts=((1.0, 0.05, 0), (2.9, 0.05, 0)), **kw):
    lobes = mirror2(round_lobe(piece('ml03_d1', lambda c: c[0] > 0.80), 1.0, 3.3, 0.3, 0.45))
    st = sum([mirror2(strut(z, y, sweep=sw, **kw)) for z, y, sw in struts], [])
    return join(centre() + lobes + st, 'DRALTHI')

# transport.py: the Kilrathi transport (the user, 2026-12-22: "mdre_d1 with some sharper angles could be good", "just a
# few sharper angles and the brown texturing"; of the sheet's five "M4 is good ... but M4 modified so the crates are
# still squarish ... the asymmetric crates"; the paint "P1"): MDRE at 0.16, everything off the axis swept forward
# (z -= 0.7|x| + 0.3|y|), the bow's front 35% drawn to a point, the two port-side boxes left as they are.
# transport(): mdre(-0.7, -0.3, (0.35, 0.15), crates=True); its shade table tex.kilrathi_tab(base='c-b-gr-y',
# gain=1.15, sat_min=0.62) (MDRE's textures are made for that table, not the fighters').  The emulator makes the same
# (src/cpu/wcnet_p2_ships.cpp make_transport).
import sys, numpy as np
from kit import *
import br3d
def mdre(sweep=0.0, rake=0.0, prow=None, s=0.16, squashy=1.0, crates=False):
    pc = piece('mdre_d1', scale=(s, s * squashy, s)); p = pc['pos']
    p -= (p.max(0) + p.min(0)) / 2
    z0, z1 = p[:, 2].min(), p[:, 2].max()
    if prow:        # the front `prow[0]` of the length drawn to a point `prow[1]` of its width
        zt = z0 + prow[0] * (z1 - z0); t = np.clip((zt - p[:, 2]) / (zt - z0), 0, 1); f = 1 - (1 - prow[1]) * t
        p[:, 0] *= f; p[:, 1] *= f; p[:, 2] -= 0.25 * (z1 - z0) * prow[0] * t ** 2
    # (crates: the two boxes at the port side keep their shape -- the user: "M4 modified so the crates are still squarish")
    box = (p[:, 0] < -1.6) & (p[:, 2] > -9) & (p[:, 2] < 10) if crates else np.zeros(len(p), bool)
    p[~box, 2] += (sweep * np.abs(p[:, 0]) + rake * np.abs(p[:, 1]))[~box]
    return pc
def transport(): return join([mdre(-0.7, -0.3, (0.35, 0.15), crates=True)], 'KILTR')

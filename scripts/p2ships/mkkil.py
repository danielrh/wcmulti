#!/usr/bin/env python3
# mkkil.py OUTDIR: KILGEO.IFF (SPACEGEO.IFF + krant_d1.iff, dralt_d1.iff) and KILTEX.IFF (SPACETEX.IFF + kiltab.iff)
import sys, os, struct, numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dralthi import *
import export, tex
out = sys.argv[1]; G = os.path.expanduser('~/dev/p2game/')
wing = lambda c: abs(c[0]) > 1.2 and c[2] > 0.2
krant = join([piece('ml1b_d1', lambda c: not wing(c)), piece('ml1b_d1', wing, zflip=1.3)], 'KRANT')
kw = wing
def kcentre(s=(0.8, 0.7, 0.7), nose=0.6, back=1.1):
    return [piece('ml1b_d1', lambda c: not kw(c) and c[2] >= -1.6, scale=s, move=(0, -0.12, back)),
            piece('ml1b_d1', lambda c: not kw(c) and c[2] < -1.6, zsquash=(-1.6, nose), scale=s, move=(0, -0.12, back))]
dralthi = join(kcentre() + mirror2(round_lobe(piece('ml03_d1', lambda c: c[0] > 0.80), 1.0, 3.3, 0.3, 0.42)), 'DRALTHI')
files, _ = export.read_big(G + 'SPACEGEO.IFF')
files += [('krant_d1.iff', export.write_br3d(krant, 'krant_d1', tab='kiltab.tab', prefix='K')),
          ('dralt_d1.iff', export.write_br3d(dralthi, 'dralt_d1', tab='kiltab.tab', prefix='D'))]
export.write_big(out + '/KILGEO.IFF', files)
t = tex.kilrathi_tab()
src = open(tex.T + 'game.iff', 'rb').read()
pmif = [src[a:a+s] for tg, a, s in __import__('br3d').chunks(src, 12, len(src)) if tg == b'PMIF'][0]
body = b'BRPM' + export.chunk(b'PMIF', pmif) + export.chunk(b'PMDT', export.deflated(t.tobytes()))
tfiles, _ = export.read_big(G + 'SPACETEX.IFF')
tfiles.append(('kiltab.iff', b'FORM' + struct.pack('>I', len(body)) + body))
export.write_big(out + '/KILTEX.IFF', tfiles)
for n, m in (('krant', krant), ('dralthi', dralthi)): print(n, len(m.pos), 'vertices', len(m.tri), 'faces', np.round(m.pos.min(0), 2), np.round(m.pos.max(0), 2))

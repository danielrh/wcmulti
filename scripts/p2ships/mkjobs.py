#!/usr/bin/env python3
# mkjobs.py: the Kilrathi jobs' mission file (KILJOBS.IFF: the booths' 101st and 102nd jobs), written as the game's own
# are -- FORM BOOT: TEXT (sixteen strings a job, Huffman-coded: here a full tree of eight levels, so a string is its
# own bytes and 255 its end), DATA (the ships' labels), then four scripts a job (000A..001D).  Every word of it is
# ours; the scripts follow the game's own jobs 91 (three to destroy, more arriving by the clock) and 81 (a patrol paid
# by the kill).  Out: the file, and src/cpu/wcnet_p2_kiljobs.inc (its bytes, for the emulator to write on drive C).
#   mkjobs.py [out.iff] [out.inc]
import struct, sys, zlib, os
DRALTHI, KRANT, CLAN = 128, 125, 4
NONE = 0x7ffffffe
def text_chunk(strings):
    n = len(strings); head = 8 + 8 * n
    # the tree: node 256 + i has children 256 + 2i + 1 and 256 + 2i + 2 down to the leaves; built bottom up so the
    # root is the last node (as the game's are)
    # level by level: leaves 0..255; parents numbered upward
    nodes = []; level = list(range(256)); nxt = 256
    while len(level) > 1:
        up = []
        for k in range(0, len(level), 2):
            nodes.append((level[k + 1], level[k]))        # (the child for a 1 bit, the child for a 0 bit)
            up.append(nxt); nxt += 1
        level = up
    root = level[0]
    tree = struct.pack('<3I', 0, nxt, root) + b''.join(struct.pack('<2I', a, b) for a, b in nodes)
    body = b''; ents = []
    for s in strings:
        b = s.encode('latin1') + b'\xff'
        assert 0xff not in b[:-1]
        ents.append((head + len(tree) + len(body), 0)); body += b
    # a byte's bits from the top: bit 7 chooses at the root (256 symbols: the last pairing), down to bit 0 at the leaves
    return struct.pack('<II', head, n) + b''.join(struct.pack('<II', *e) for e in ents) + tree + body
def data_chunk(labels):
    offs = []; at = 4 * len(labels); blob = b''
    for l in labels: offs.append(at + len(blob)); blob += l.encode('latin1') + b'\0'
    d = struct.pack('<%dI' % len(offs), *offs) + blob; z = zlib.compress(d, 9)
    return b'Def!' + struct.pack('<II', len(d), len(z)) + z
def script(cmds): return b''.join(struct.pack('<%di' % len(c), *c) for c in cmds)
def ship(t, x, y, z, last): return (3, t, 17, 96, x, y, z, 9999, 9998, CLAN)
MARK = (3, 134, 21, 0, 0, 0, 0, 9999, 9999, 2)
END = [(2,)]
# job 100: a strike (after the game's job 91)
strike = [(1, 197), (32, 1, 1), (34, 6000, 0), (31, NONE, NONE), MARK]
for y in (5, 0, 10): strike += [(3, DRALTHI, 17, 96, 15, y, 60, 9999, 9998, CLAN), (4, 1, 1, 1, -1), (7, 0)]
for (x, y, z, t, kind) in ((12, 5, 70, 470, DRALTHI), (12, 10, 73, 700, KRANT), (1, -5, 79, 820, DRALTHI)):
    strike += [(3, 134, 19, 0, x, y, z, 9999, 9998, CLAN), (9, t), (18, kind, 14, 96), (19, 1, 1, 1, -1)]
strike += END
# job 101: the rim lane swept (after the game's job 81)
PAY = 700
lane = [(221, [DRALTHI, DRALTHI]), (222, [DRALTHI, DRALTHI]), (223, [KRANT, DRALTHI]), (224, [KRANT, DRALTHI, DRALTHI])]
sweep = []
for i, (nav, ships) in enumerate(lane):
    sweep += [(1, nav)]
    if i == 0: sweep += [(32, 1, 1), (31, NONE, NONE), (34, PAY, 0)]
    sweep += [(3, 134, 21, 20, 0, 0, 0, 9999, 9999, 2)]
    for k, t in enumerate(ships):
        sweep += [(3, t, 17, 96, 8 * (k == 1), (2, 4, -4)[k], 10 * (k == 2), 9999, 9998, CLAN), (4, 1, 1, 1, 3), (7, 1 if t == KRANT else 0)]
    sweep += [(4, 6, 1, 1, -1)]
sweep += END
KILLS = sum(len(s) for _, s in lane)
def nav(n): return '\xf7' + chr(n) + '\xf8'
T = [' '] * 32
T[0] = ('FROM: FRONTIER WATCH, CIS OUTER PATROL.\xfe\xfeSomething is raiding the old survey lane out past Leviatha. The wrecks we find are '
        'cut open by weapons we cannot name, and the raiders answer no hail: only static. The survivors call them Kilrathi.\xfe\xfe'
        'Three of their light fighters, flat twin-bladed craft, are holding at NAV 197 ' + nav(197) + '. Destroy them. Be quick about it: '
        'they do not fly alone for long. ')
T[1] = 'WORKING FOR: FRONTIER WATCH, CIS OUTER PATROL.\xfeDestroy the Kilrathi fighters holding at NAV 197 ' + nav(197) + '. '
T[2] = ('FROM: FRONTIER WATCH, CIS OUTER PATROL.\xfeTO: SER LEV ARRIS\xfe\xfeKills confirmed. Whatever they are, they can be '
        'beaten. Your account has been credited, and the lane is quiet, for now. ')
T[3] = ('FROM: FRONTIER WATCH, CIS OUTER PATROL.\xfeTO: SER LEV ARRIS\xfe\xfeThe raiders are still out there, and another '
        'freighter is overdue. We will find a pilot who can finish the job. ')
T[16] = ("FROM: FREE TRADERS' GUILD, RIM OFFICE.\xfe\xfeNo freighter has come back from the rim lane in a month. We need a pilot "
         'to sweep it end to end: NAV 221 ' + nav(221) + ', 222, 223 and 224. The raiders there are Kilrathi. They do not talk, they do '
         'not ransom, and they do not run.\xfe\xfeWe will pay %dCR for every one of them you destroy. ' % PAY)
T[17] = ("WORKING FOR: FREE TRADERS' GUILD, RIM OFFICE.\xfeSweep the rim lane, NAV 221 " + nav(221) + ', 222, 223 and 224. Destroy every '
         'Kilrathi ship you find. ')
T[18] = ("FROM: FREE TRADERS' GUILD, RIM OFFICE.\xfeTO: SER LEV ARRIS\xfe\xfeThe lane is open again, Ser Arris. Your credits have been "
         'deposited. ')
T[19] = ("FROM: FREE TRADERS' GUILD, RIM OFFICE.\xfeTO: SER LEV ARRIS\xfe\xfeThe rim lane is still closed, and our ships still do not "
         'come home. We expected better. ')
def chunk(tag, body): return tag.encode() + struct.pack('>I', len(body)) + body + (b'\0' if len(body) & 1 else b'')
body = b'BOOT' + chunk('TEXT', text_chunk(T)) + chunk('DATA', data_chunk(['KILRATHI DRALTHI', 'KILRATHI KRANT']))
for m, s in enumerate((strike, sweep)):
    body += chunk('%03dA' % m, script(s))
    for x in 'BCD': body += chunk('%03d%s' % (m, x), script(END))
out = b'FORM' + struct.pack('>I', len(body)) + body
if __name__ == '__main__':
    here = os.path.dirname(os.path.abspath(__file__))
    iff = sys.argv[1] if len(sys.argv) > 1 else 'KILJOBS.IFF'
    inc = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, '../../src/cpu/wcnet_p2_kiljobs.inc')
    open(iff, 'wb').write(out)
    with open(inc, 'w') as f:
        f.write('// scripts/p2ships/mkjobs.py: KILJOBS.IFF (the Kilrathi jobs: a strike at nav 197 paying 6000, the rim lane swept paying %d a kill, %d ships)\n' % (PAY, KILLS))
        for i in range(0, len(out), 24): f.write(','.join('%d' % b for b in out[i:i+24]) + ',\n')
    print(len(out), 'bytes; the sweep', KILLS, 'ships,', KILLS * PAY, 'credits')

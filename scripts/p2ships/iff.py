#!/usr/bin/env python3
# iff.py FILE [depth] [maxitems]: the IFF tree (FORM/CAT/LIST nest; sizes big-endian)
import sys,struct
d=open(sys.argv[1],'rb').read(); maxd=int(sys.argv[2]) if len(sys.argv)>2 else 3; maxn=int(sys.argv[3]) if len(sys.argv)>3 else 12
def walk(a,e,dep):
    n=0
    while a+8<=e:
        t=d[a:a+4]; sz=struct.unpack('>I',d[a+4:a+8])[0]
        if not all(32<=c<127 for c in t): print('  '*dep+'?? at',hex(a)); return
        n+=1
        if t in (b'FORM',b'CAT ',b'LIST'):
            if n<=maxn: print('  '*dep+f"{t.decode()} {d[a+8:a+12].decode('latin1')} {sz} @{a:x}")
            if dep<maxd and n<=maxn: walk(a+12,a+8+sz,dep+1)
        else:
            if n<=maxn: print('  '*dep+f"{t.decode('latin1')} {sz} @{a:x} {d[a+8:a+8+min(sz,24)].hex()}")
        a+=8+sz+(sz&1)
    if n>maxn: print('  '*dep+f"... {n} items")
walk(0,len(d),0)

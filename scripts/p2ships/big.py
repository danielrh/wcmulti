#!/usr/bin/env python3
# big.py FILE [OUTDIR]: list (and unpack) an EA BIGF archive
import sys,struct,os
d=open(sys.argv[1],'rb').read()
assert d[:4]==b'BIGF'
n=struct.unpack('>I',d[8:12])[0]; a=16; out=sys.argv[2] if len(sys.argv)>2 else None
for i in range(n):
    off,sz=struct.unpack('>II',d[a:a+8]); e=d.index(b'\0',a+8); name=d[a+8:e].decode('latin1'); a=e+1
    print(f"{off:8x} {sz:8d} {name}")
    if out:
        os.makedirs(out,exist_ok=True); open(os.path.join(out,name.replace('\\','_').replace('/','_')),'wb').write(d[off:off+sz])

#!/usr/bin/env python3
# navmap.py: Privateer 2's nav points (the program's table at d:0xB90E0, 226 of 20 bytes) drawn: lanes (near
# neighbours joined), the navs a mission's script names in red, the rest green; three projections
import struct, json, sys, numpy as np, collections
from PIL import Image, ImageDraw
d=open(__import__('os').path.expanduser('~/dev/p2re/dark.bin'),'rb').read()
P=np.array([struct.unpack_from('<3i',d,0xb90e0+20*n) for n in range(226)],float)
B=[d[0xb90e0+20*n+12:0xb90e0+20*n+20] for n in range(226)]
used=set(int(k) for k in json.load(open('missnav.json')) if 0<=int(k)<226)
# conservative too: any "1, n" pair in any script
import glob, os
def chunks(f):
    b=open(f,'rb').read(); a=12; out={}
    while a+8<=len(b):
        t=b[a:a+4]; sz=struct.unpack('>I',b[a+4:a+8])[0]; out[t.decode('latin1')]=b[a+8:a+8+sz]; a+=8+sz+(sz&1)
    return out
loose=set()
for f in glob.glob(os.path.expanduser('~/dev/p2game/MISSION*.IFF')):
    for k,v in chunks(f).items():
        if len(k)==4 and k[:3].isdigit():
            w=struct.unpack('<%di'%(len(v)//4),v)
            for i in range(len(w)-1):
                if w[i]==1 and 0<=w[i+1]<226: loose.add(w[i+1])
D=np.linalg.norm(P[:,None]-P[None],axis=2); np.fill_diagonal(D,1e9)
edges=set()
for i in range(226):
    for j in np.argsort(D[i])[:3]:
        if D[i,j]<6400: edges.add((min(i,j),int(max(i,j))))
adj=collections.defaultdict(set)
for a,b in edges: adj[a].add(b); adj[b].add(a)
if __name__=='__main__':
    S=900; img=Image.new('RGB',(3*S,S),(12,12,20)); dr=ImageDraw.Draw(img)
    for k,(ax,ay,name) in enumerate(((0,1,'x across, y up'),(0,2,'x across, z up'),(2,1,'z across, y up'))):
        def pt(i): return (k*S+S/2+P[i,ax]/32000*S/2, S/2-P[i,ay]/32000*S/2)
        for a,b in edges: dr.line([pt(a),pt(b)],fill=(70,70,90))
        for i in range(226):
            x,y=pt(i); c=(255,70,60) if i in used else (255,170,60) if i in loose else (70,220,110)
            r=6 if i<9 else 3
            dr.ellipse([x-r,y-r,x+r,y+r],fill=c); dr.text((x+4,y-10),str(i),fill=(200,200,200))
        dr.text((k*S+8,6),name+'  (red: named by a mission; orange: maybe; green: by none; big dots: navs 0-8)',fill=(255,255,120))
    img.save(sys.argv[1] if len(sys.argv)>1 else '/tmp/navmap.png')
    print('strict used',len(used),'loose',len(loose|used),'free',226-len(loose|used)); print('degree',collections.Counter(len(adj[i]) for i in range(226)))

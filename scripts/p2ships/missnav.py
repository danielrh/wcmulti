# missnav.py: the nav points the missions' scripts name (command 1: "at nav n"), by file
import struct, os, glob, collections, json
ARGS={0:0,1:1,2:0,3:9,4:4,5:2,6:0,7:1,8:1,9:1,10:1,11:1,12:1,13:0,14:1,15:1,16:1,17:1,18:9,19:4,20:2,21:1,22:1,23:4,24:0,25:0,26:0,27:0,28:1,29:1,30:1,31:2,32:2,33:2,34:2,35:2,36:2,37:2,38:4,39:1,40:2}
def chunks(f):
    b=open(f,'rb').read(); a=12; out={}
    while a+8<=len(b):
        t=b[a:a+4]; sz=struct.unpack('>I',b[a+4:a+8])[0]; out[t.decode('latin1')]=b[a+8:a+8+sz]; a+=8+sz+(sz&1)
    return out
used=collections.defaultdict(set); bad=0; total=0; types=collections.Counter(); cur=0
for f in sorted(glob.glob(os.path.expanduser('~/dev/p2game/MISSION*.IFF'))):
    c=chunks(f); name=os.path.basename(f)
    for k,v in sorted(c.items()):
        if len(k)!=4 or not k[:3].isdigit() or k[3] not in 'ABCD': continue
        w=struct.unpack('<%di'%(len(v)//4),v); i=0; total+=1; ok=True
        while i<len(w):
            cmd=w[i]
            if cmd not in ARGS: ok=False; break
            a=w[i+1:i+1+ARGS[cmd]]
            if cmd==1:
                if a[0]==0x7ffffffd: cur+=1
                else: used[a[0]].add(f"{name[7]}{k}")
            if cmd==3: types[a[0]]+=1
            i+=1+ARGS[cmd]
        if not ok or i!=len(w): bad+=1
print('scripts',total,'not parsed cleanly',bad,'; "the nav we are at"',cur)
print('navs named:',len(used)); print(sorted(used))
json.dump({str(k):sorted(v) for k,v in used.items()},open('missnav.json','w'))
print('ship types made by missions:',sorted(types.items()))

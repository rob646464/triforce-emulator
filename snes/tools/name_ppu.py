"""Attach pin and signal names to an extracted netlist: name_ppu.py 5c77|5c78 in.net out.net
Pins: the printed pad label, or (unlabelled pads) the pin number between labelled neighbours."""
import os,re,struct,collections,sys
C,src,out=sys.argv[1:4]
pins=[]
for l in open('data/snes-ppu-docs/%s/pinout.txt'%C):
    m=re.match(r'(\d{3})\. (\S+( D\d)?)',l)
    if m: pins.append(m.group(2).lower().replace('cpu ',''))
assert len(pins)==100
F='build/%s/names_p.txt'%C      # written by the patch step
lab=[l.split() for l in open(F if os.path.exists(F) else 'build/%s/names.txt'%C)]
P={}; key=lambda s:s.upper().lstrip('/')
for s,n,x,y,ly in lab:
    for k in pins:
        if key(k)==s.replace('TOUMEI','TRANSPARENT'): P.setdefault(k,(int(n),int(x),int(y)))
pads=[]
for l in open('build/%s/pads.txt'%C):
    q=l.split(); a=list(map(int,q[:4])); w,h=a[2]-a[0],a[3]-a[1]
    if 300<w<1300 and 300<h<1300 and not(1800<a[0]<15500-1300 and 1800<a[1]<14500): pads.append(((a[0]+a[2])//2,(a[1]+a[3])//2,int(q[7])))
named={v[0] for v in P.values()}; cx=sum(p[0] for p in pads)/len(pads); cy=sum(p[1] for p in pads)/len(pads)
W=max(p[0] for p in pads); H=max(p[1] for p in pads)
def side(x,y): d=(x,H-y,W-x,y); k=d.index(min(d)); return k,(y,x,-y,-x)[k]      # ring order: left down, bottom right, right up, top left
ring=sorted((side(x,y),n,x,y) for x,y,n in pads)
inv={v[0]:k for k,v in P.items()}; seq=[inv.get(n) for _,n,_,_ in ring]; print(len(ring),'pads;',sum(s is None for s in seq),'without a readable label')
# unlabelled pads: walk the pin list in step with the ring
sup={'vcc','gnd','nc','avcc'}; order=[p for p in pins]
i0=next(i for i,s in enumerate(seq) if s); j=order.index(seq[i0]); 
for k in range(len(ring)):
    i=(i0+k)%len(ring); want=order[j%100]
    while want in sup and not(seq[i] in sup): j+=1; want=order[j%100]
    if seq[i] is None:
        if ring[i][1]>2: P[want]=(ring[i][1],0,0); seq[i]=want
    elif seq[i]!=want: print('order mismatch at',seq[i],'expected',want); j=order.index(seq[i])
    j+=1
for s,(sk,n,x,y) in zip(seq,ring):
    if n>2 and inv.get(n) is None: print('  by position:',s,(x,y))
miss=[p for p in pins if p not in P and p not in sup]; print('pins missing',miss)
names={'pwr':1,'gnd':2}
for k,v in P.items():
    if v[0]>2 and k not in sup: names[k]=v[0]
b=open(src,'rb').read(); v,n,nt,g,p,m,nc=struct.unpack_from('<IIIIIBI',b,4); e=4+25+nc*4+n*10+nt*13; geom=b[b.index(b'GEOM',e):]; assert len(geom)==4+4*nt
# names of the web netlist, carried over by transistor position (tools/cmp5c78.py), come first
F='build/%s/webnames_p.txt'%C
for l in open(F) if os.path.exists(F) else []:
    k,x=l.split()
    if int(x)>2: names.setdefault(k,int(x))
R=collections.defaultdict(collections.Counter); m1=collections.defaultdict(collections.Counter)
for s,x,_,_,ly in lab:
    if s[0]=='_' and len(s)>2 and int(x)>2 and '?' not in s: (R if ly=='m2' else m1)[s.lower()][int(x)]+=1
used=set(names.values()); vote=collections.defaultdict(collections.Counter)
for s,c in R.items():
    for x,k in c.items(): vote[x][s]+=k
win={x:c.most_common(1)[0][0] for x,c in vote.items()}
for s,c in R.items():
    i=1
    for x,k in c.most_common():
        if win[x]==s and x not in used: names[s if i==1 and s not in names else '%s#%d'%(s,i)]=x; used.add(x); i+=1
for s,c in m1.items():      # labels on metal1: only if nothing else claims the name or net
    x,k=c.most_common(1)[0]
    if s not in names and x not in used and len(c)==1: names[s+'~']=x; used.add(x)
print('named nets',len(names))
f=open(out,'wb'); f.write(b[:e]); f.write(struct.pack('<I',len(names)))
for k,x in names.items(): q=k.encode(); f.write(struct.pack('<H',len(q))+q+struct.pack('<I',x))
f.write(geom); f.close()

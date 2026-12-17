"""Read the author's signal labels. Pass 1 (no args): write glyph sheet build/glyphs.png.
"""
import numpy as np, collections, os, pickle, sys
C=sys.argv[1]   # 5c77 or 5c78
L=np.load('build/'+C+'/labels.npy',mmap_mode='r')
H,W=L.shape
ys,xs=np.nonzero(np.asarray(L)>>24>127)
px=set(zip(xs.tolist(),ys.tolist()))
# clusters: pixels within 3 px of each other
seen=set(); strips=[]
R=[(dx,dy) for dx in range(-3,4) for dy in range(-3,4) if dx or dy]
for p in px:
    if p in seen: continue
    st=[p]; seen.add(p); c=[]
    while st:
        x,y=st.pop(); c.append((x,y))
        for dx,dy in R:
            q=(x+dx,y+dy)
            if q in px and q not in seen: seen.add(q); st.append(q)
    strips.append(c)
def text(c):
    """bitmap with text upright, overline split off"""
    x0,x1=min(x for x,y in c),max(x for x,y in c); y0,y1=min(y for x,y in c),max(y for x,y in c)
    a=np.zeros((y1-y0+1,x1-x0+1),bool)
    for x,y in c: a[y-y0,x-x0]=1
    if a.shape[0]>=a.shape[1]: a=np.rot90(a,-1)
    return a
G=collections.Counter(); lab=[]; odd=collections.Counter()
for c in strips:
    a=text(c); h=a.shape[0]
    if h not in(6,7,8,9,10): odd[a.shape]+=1; continue
    ov=np.zeros(a.shape[1],bool)
    if h>=9: ov=a[0]; a=a[h-7:]
    elif h==8: a=a[1:]
    if a.shape[0]<7: a=np.vstack([np.zeros((7-a.shape[0],a.shape[1]),bool),a])
    col=a.any(0); i=0; g=[]
    while i<len(col):
        if not col[i]: i+=1; continue
        j=i
        while j<len(col) and col[j]: j+=1
        k=a[:,i:j]; key=(k.shape[1],k.tobytes()); G[key]+=1; g.append((key,bool(ov[i:j].any()))); i=j
    xs_=[x for x,y in c]; ys_=[y for x,y in c]; lab.append((g,min(xs_),min(ys_),max(xs_),max(ys_)))
print('labels',len(lab),'odd',odd.most_common(8),'glyphs',len(G))
pickle.dump((lab,G),open('build/'+C+'/lab.pkl','wb'))
from PIL import Image
ks=[k for k,_ in G.most_common()]
n=20; im=np.full(((len(ks)+n-1)//n*12,n*22),255,np.uint8)
for i,(w,b) in enumerate(ks):
    a=np.frombuffer(b,bool).reshape(7,w); y,x=i//n*12+2,i%n*22+2; im[y:y+7,x:x+min(w,20)]=np.where(a[:,:20],0,255)
Image.fromarray(im).resize((im.shape[1]*3,im.shape[0]*3),0).save('build/glyphs_'+C+'.png'); print(im.shape,[G[k] for k in ks])
# glyph shapes -> characters: read off the 5C77 sheet once, kept in tools/glyphs.txt
GF='tools/glyphs.txt'
cm={}
for l in open(GF) if os.path.exists(GF) else []:
    ch,w,h=l.split(); cm[(int(w),bytes.fromhex(h))]=ch
if not cm and C=='5c77':
    CH='_DAOTM+PIVE1RCNB7H0L'+'US243G*56WK8X9AFZJYB'+'V1D0234RI5+xK6CPOJET'+'7LWHSMXG-NF9-8_YU.?'
    cm=dict(zip(ks,CH)); open(GF,'w').write(''.join('%s %d %s\n'%(c,k[0],k[1].hex()) for k,c in cm.items()))
new=[k for k in ks if k not in cm]
print('unknown glyphs',len(new))
for k in new:
    print(G[k]); print('\n'.join(''.join('#' if v else '.' for v in r) for r in np.frombuffer(k[1],bool).reshape(7,k[0]))); cm[k]='?'

N={k:np.memmap('build/'+C+'/net_%s.bin'%k,dtype=np.uint32,mode='r',shape=(H,W)) for k in('m1','m2','po')}
res=collections.defaultdict(collections.Counter); none=0; f=open('build/'+C+'/names.txt','w')
for g,x0,y0,x1,y1 in lab:
    s=''; was=False
    for k,ov in g:
        if ov and not was and cm[k]!='_' : s+='/'
        was=ov and (cm[k]!='_' or was); s+=cm[k]
    s=s.replace('_/_','/_') if 0 else s
    c=collections.Counter()
    best=None
    order=('m2','m1') if y1-y0>=x1-x0 else ('m1','m2')
    for l in order+('po',):
        q=np.asarray(N[l][y0:y1+1,x0:x1+1]); q=q[q>2]
        if len(q)>30: best=collections.Counter(q.tolist()).most_common(1)[0][0]; break
    if best is None: none+=1; best=0
    res[s][best]+=1; f.write('%s %d %d %d %s\n'%(s,best,(x0+x1)//2,(y0+y1)//2,l))
print('names',len(res),'unplaced',none,'names on several nets',sum(len([b for b in v if b])>1 for v in res.values()))

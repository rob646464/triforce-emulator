import collections,sys
T=[tuple(map(int,l.split())) for l in open('build/5c77/trans.txt')]
ch=set();
for t in T: ch.add(t[1]);ch.add(t[2])
und=collections.defaultdict(list)
for t in T:
    if t[0] not in ch and t[0]>2: und[t[0]].append(t)
print(len(und)); 
c=collections.Counter(len(v) for v in und.values()); print(c)
for k,v in list(und.items())[40:75]: print(k,[(t[4],t[5],'P' if t[3] else 'N',t[1],t[2]) for t in v[:4]])
# density by area
g=collections.Counter((v[0][4]//1500,v[0][5]//1500) for v in und.values()); print(g.most_common(20))
# nets seen only as a channel end with a single connection and gating nothing
g=set(t[0] for t in T); one=collections.Counter()
for t in T: one[t[1]]+=1; one[t[2]]+=1
d=[x for x in one if one[x]==1 and x not in g and x>2]; print('dangling ends',len(d))
import numpy as np
po=np.load('build/5c77/polysilicon.npy',mmap_mode='r')
print('--- real undriven'); k2=0
names={}
for l in []: pass
col=collections.Counter()
for k,v in und.items():
    c='%08x'%int(po[v[0][5],v[0][4]]); col[c]+=1
    if c!='ffff00ff':
        print(k,c,len(v),[(t[4],t[5],'P' if t[3] else 'N') for t in v[:3]],end=' ; ')
print(); print(col)
# where is the third poly colour used
u=np.asarray(po[::4,::4]); ys,xs=np.nonzero(u==0xff651acb); print('cb1a65 regions',len(ys),xs[:5]*4,ys[:5]*4,xs.min()*4,xs.max()*4,ys.min()*4,ys.max()*4)

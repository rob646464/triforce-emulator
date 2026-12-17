"""Match transistors of the web 5C78 netlist with the extracted one by position and compare nets."""
import re,collections,sys,bisect
sys.path.insert(0,'tools'); from gates import load
# pad boxes in both coordinate systems -> affine map
names={}
for m in re.finditer(r"^\s*['\"]([^'\"]+)['\"]\s*:\s*(\d+)",open('data/visual5c78/nodenames.js').read(),re.M): names[m[1]]=int(m[2])
T2,N2,g2,p2=load('data/5c78x.net')
ours={int(l.split()[7]):list(map(int,l.split()[:4])) for l in open('build/5c78/pads.txt') if int(l.split()[5])>200000}
want={}
for k,n in names.items():
    k2={'/toumei':'/transparent'}.get(k,k)
    if k2 in N2 and N2[k2] in ours and k[0]!='_': want[n]=(k,N2[k2])
box={}
for l in open('data/visual5c78/segdefs.js'):
    m=re.match(r'\[(\d+),(\d+),(.*)\]',l.strip().rstrip(','))
    if not m or int(m[1]) not in want: continue
    c=list(map(int,m[3].split(','))); x=c[::2]; y=c[1::2]; a=(max(x)-min(x))*(max(y)-min(y)); q=(a,min(x),min(y),max(x),max(y)); n=int(m[1])
    if n not in box or q>box[n]: box[n]=q
X=[];Y=[]
for n,(k,o) in want.items():
    b=box[n]; a=ours[o]; X.append(((b[1]+b[3])/2,(a[0]+a[2])/2)); Y.append(((b[2]+b[4])/2,(a[1]+a[3])/2))
def fit(P):
    n=len(P); sx=sum(p[0] for p in P); sy=sum(p[1] for p in P); sxx=sum(p[0]**2 for p in P); sxy=sum(p[0]*p[1] for p in P)
    m=(n*sxy-sx*sy)/(n*sxx-sx*sx); c=(sy-m*sx)/n; return m,c,max(abs(m*p[0]+c-p[1]) for p in P)
fx,fy=fit(X),fit(Y); print(len(X),'pads, x',fx,'y',fy)
W=[]
for l in open('data/visual5c78/transdefs.js'):
    m=re.match(r"\['(t\d+)',(\d+),(\d+),(\d+),\[(\d+),(\d+),(\d+),(\d+)\].*(true|false)\]",l)
    if m: v=list(map(int,m.groups()[1:8])); W.append((m[1],v[0],v[1],v[2],fx[0]*(v[3]+v[4])/2+fx[1],fy[0]*(v[5]+v[6])/2+fy[1],m[9]=='true'))
O=[tuple(map(int,l.split())) for l in open('build/5c78/trans.txt')]
grid=collections.defaultdict(list)
for i,t in enumerate(O): grid[t[4]//16,t[5]//16].append(i)
pair=[]; un=[]
for w in W:
    b=None
    for gx in range(int(w[4])//16-1,int(w[4])//16+2):
        for gy in range(int(w[5])//16-1,int(w[5])//16+2):
            for i in grid[gx,gy]:
                d=abs(O[i][4]-w[4])+abs(O[i][5]-w[5])
                if O[i][3]==w[6] and d<8 and (b is None or d<b[0]): b=(d,i)
    if b: pair.append((w,b[1]))
    else: un.append(w)
mi={i for _,i in pair}; print('web',len(W),'ours',len(O),'matched',len(pair),len(mi),'web only',len(un),'ours only',len(O)-len(mi))
print('web only',[(w[0],round(w[4]),round(w[5])) for w in un[:8]]); print('ours only',[O[i] for i in range(len(O)) if i not in mi][:8])
# net correspondence by gates
f=collections.defaultdict(collections.Counter); r=collections.defaultdict(collections.Counter)
for w,i in pair:
    f[w[1]][O[i][0]]+=1; r[O[i][0]][w[1]]+=1
    a=set(w[2:4]);b=set(O[i][1:3])
    for rail,(x,y) in ((0,(1,1)),(1,(2,2))):
        if x in a and y in b: a.discard(x); b.discard(y)
    if len(a)==1 and len(b)==1: a=a.pop(); b=b.pop(); f[a][b]+=1; r[b][a]+=1
sp=[(k,v.most_common(4)) for k,v in f.items() if len(v)>1]; me=[(k,v.most_common(4)) for k,v in r.items() if len(v)>1]
print('web nets that are several of ours',len(sp)); [print('  ',x) for x in sp[:40]]
print('our nets that are several of web',len(me)); [print('  ',x) for x in me[:60]]
inv={v:k for k,v in N2.items()}; wi={v:k for k,v in names.items()}
c=open('build/5c78/webnames.txt','w')
for k,v in f.items():
    if k in wi and wi[k][0]=='_': c.write('%s %d\n'%(wi[k],v.most_common(1)[0][0]))

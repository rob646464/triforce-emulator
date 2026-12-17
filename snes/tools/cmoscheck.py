"""CMOS gates whose pull-up and pull-down networks use different inputs (missing wires in the tracing)."""
import sys,collections
sys.path.insert(0,'tools'); from gates import load
T,N,g,p=load(sys.argv[1]); inv={v:k for k,v in N.items()}; C=sys.argv[2]
pos=[l.split()[4:6] for l in open('build/%s/trans.txt'%C)]
D=collections.defaultdict(list); gt=collections.Counter()
for i,(a,c,d,w) in enumerate(T):
    gt[a]+=1
    if c!=d: D[c].append((i,d)); D[d].append((i,c))
invof={}
for n,L in D.items():      # plain inverters: output -> input
    if n>2 and len(L)>=2:
        s={(T[i][0],o,T[i][3]) for i,o in L if o in(g,p)}
        a={x for x,o,w in s if o==g and not w}; b={x for x,o,w in s if o==p and w}
        if len(a)==1 and a==b: invof[n]=next(iter(a))
def comp(x,y): return invof.get(x)==y or invof.get(y)==x or (x in invof and y in invof and (invof.get(invof[x])==invof[y] or invof.get(invof[y])==invof[x])) or (x in invof and invof[x]==invof.get(y))
def net(n,w,rail):
    """gates on w-type paths from n to rail through nets that gate nothing"""
    good=set(); st=[(n,frozenset(),(n,))]; k=0
    seen={}
    nodes={n}; q=[n]; hit=False; E=[]
    while q:
        x=q.pop()
        for i,o in D[x]:
            if T[i][3]!=w: continue
            E.append((x,o,T[i][0]))
            if o==rail: hit=True
            elif o not in(g,p) and not gt[o] and o not in nodes: nodes.add(o); q.append(o)
    # keep only edges on some path that reaches the rail without using other gating nets
    ok={rail}; ch=True
    while ch:
        ch=False
        for x,o,_ in E:
            if o in ok and x not in ok and x!=n: ok.add(x); ch=True
    return {a for x,o,a in E if o in ok and (x==n or x in ok)}
out=[]
for n in gt:
    if n<3 or n not in D: continue
    a=net(n,0,g)-{g,p}; b=net(n,1,p)-{g,p}
    if not a and not b: continue
    x=a-b; y=b-a
    for u in list(x):
        for v in list(y):
            if comp(u,v): x.discard(u); y.discard(v); break
    if x or y: out.append((n,x,y,len(a),len(b)))
nm=lambda k: inv.get(k,k)
cl=collections.Counter((len(x),len(y),a,b) for _,x,y,a,b in out); print(len(out),'of',len(gt)); print(cl.most_common(40))
for n,x,y,a,b in sorted(out,key=lambda q:(q[3],q[4])):
    print(nm(n),n,pos[D[n][0][0]],'N has',[nm(k) for k in x][:8],'P has',[nm(k) for k in y][:8],a,b)

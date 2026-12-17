"""Nets that gate something but cannot be pulled both ways (missing wires in the tracing)."""
import sys,collections
sys.path.insert(0,'tools'); from gates import Net
N=Net(sys.argv[1]); pos=[l.split() for l in open('build/5c77/trans.txt')] if '77' in sys.argv[1] else None
# reach: from each rail through channels (static: any gate)
def reach(rail):
    s={rail}; st=[rail]
    adj=collections.defaultdict(list)
    for a,c,d,w in N.T: adj[c].append(d); adj[d].append(c)
    while st:
        x=st.pop()
        for y in adj[x]:
            if y not in s and y not in(N.g,N.p): s.add(y); st.append(y)
    return s
R0,R1=reach(N.g),reach(N.p); out=[]
for n in set(N.gt)-{N.g,N.p}:
    if N.nm(n) in N.names and N.nm(n)[0]!='_': continue
    k=('' if n in R0 else 'no-GND ')+('' if n in R1 else 'no-VCC ')
    ty={N.T[i][3] for i,_ in N.ch[n]}
    if k or len(ty)==1: out.append((k+('N-only ' if ty=={0} else 'P-only ' if ty=={1} else ''),n))
# the other half: nets gating nothing, one type only, joining >=2 things
orph=[]
for n in N.ch:
    if n in N.gt or n in(N.g,N.p): continue
    ty={N.T[i][3] for i,_ in N.ch[n]}; ga={N.T[i][0] for i,_ in N.ch[n]}; nb={y for _,y in N.ch[n]}
    if len(N.ch[n])==1: orph.append(('single',n))
print(collections.Counter(k for k,_ in out)); 
for k,n in sorted(out,key=lambda z:(z[0],z[1])):
    i=N.gt[n][0]; print(k,N.nm(n),pos[i][4:6] if pos else '',len(N.ch[n]),'gates',len(N.gt[n]))
print('orphans',len(orph),[(n,pos[N.ch[n][0][0]][3:]) for _,n in orph[:40]] if pos else orph[:40])

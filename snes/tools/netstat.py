"""Structure summary of a .net file."""
import struct,collections,sys
d=open(sys.argv[1],'rb').read()
v,n,nt,g,p,m,nc=struct.unpack_from('<IIIIIBI',d,4);o=4+25+nc*4+n*10
L=collections.Counter();G=collections.Counter();P=collections.Counter();adj=collections.defaultdict(list);npG=npP=nG=nP=0;gates=set();lk=collections.Counter()
for i in range(nt):
    a,c1,c2,w=struct.unpack_from('<IIIB',d,o);o+=13;gates.add(a)
    rail={g,p}
    if c1 in rail and c2 in rail: continue
    if c2==g: npG+=w; nG+=1-w
    if c2==p: npP+=w; nP+=1-w
    if c2 in rail: (G if c2==g else P)[c1]+=1
    elif c1!=c2: lk[w]+=1;L[c1]+=1;L[c2]+=1;adj[c1].append(c2);adj[c2].append(c1)
print('links N/P',lk,L.most_common(12));print('gnd',G.most_common(5));print('pwr',P.most_common(5))
print('N->gnd',nG,'P->gnd',npG,'N->pwr',nP,'P->pwr',npP)
seen=set();sz=collections.Counter()
for s in set(adj)|set(G)|set(P):
    if s in seen: continue
    st=[s];seen.add(s);k=0
    while st:
        x=st.pop();k+=1
        for y in adj[x]:
            if y not in seen: seen.add(y);st.append(y)
    sz[k]+=1
print(sorted(sz.items()))
f=[x for x in gates if x not in seen and x not in (g,p)]
print('gates never driven',len(f),f[:60])

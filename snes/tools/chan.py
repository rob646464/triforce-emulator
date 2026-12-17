"""Raw channel neighbourhood: chan.py net node [depth]"""
import sys,struct
sys.path.insert(0,'tools'); from gates import Net
b=open(sys.argv[1],'rb').read(); N=Net(sys.argv[1]); i=b.rindex(b'GEOM')+4; g=struct.unpack('<%df'%len(N.T),b[i:])
n=N.names[sys.argv[2]] if sys.argv[2] in N.names else int(sys.argv[2]); d=int(sys.argv[3]) if len(sys.argv)>3 else 1
q=[(n,0)]; seen={n}
while q:
    x,l=q.pop(0); m={}
    for t,y in N.ch[x]: k=(N.nm(y),'P' if N.T[t][3] else 'N',N.nm(N.T[t][0])); m[k]=m.get(k,0)+g[t]; 
    print('  '*l+N.nm(x)+':',' '.join('%s-[%s %s %.1f]'%(k[0],k[1],k[2],w) for k,w in m.items())[:900])
    for t,y in N.ch[x]:
        if l<d and y not in seen and y>2: seen.add(y); q.append((y,l+1))

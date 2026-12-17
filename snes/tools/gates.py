"""Print nets of a .net file as logic. gates.py <net> <n or name> ... ; depth with -d N, fan-out with -f"""
import struct,sys,collections
def load(fn):
    b=open(fn,'rb').read(); v,n,nt,g,p,m,nc=struct.unpack_from('<IIIIIBI',b,4); o=4+25+nc*4+n*10
    T=[struct.unpack_from('<IIIB',b,o+13*i) for i in range(nt)]; o+=13*nt
    names={}; k,=struct.unpack_from('<I',b,o);o+=4
    for _ in range(k):
        l,=struct.unpack_from('<H',b,o);s=b[o+2:o+2+l].decode();x,=struct.unpack_from('<I',b,o+2+l);o+=6+l; names[s]=x
    return T,names,g,p
class Net:
    def __init__(s,fn):
        s.T,s.names,s.g,s.p=load(fn); s.id={v:k for k,v in s.names.items()}
        s.ch=collections.defaultdict(list); s.gt=collections.defaultdict(list)
        for i,(a,c,d,w) in enumerate(s.T):
            s.gt[a].append(i); s.ch[c].append((i,d)); s.ch[d].append((i,c))
        s.comp=set()
    def nm(s,n): return s.id.get(n,str(n))
    def paths(s,n,rail,w,lim=9):
        """conducting paths from n to a rail through transistors of one type (gates lists)"""
        out=set()
        def go(x,seen,gs):
            if len(gs)>lim or len(out)>40: return
            for i,y in s.ch[x]:
                a,_,_,ww=s.T[i]
                if ww!=w or y in seen: continue
                if y==rail: out.add(frozenset(gs+[a]))
                elif y!=s.g and y!=s.p: go(y,seen|{y},gs+[a])
        go(n,{n},[]); m=[q for q in out if not any(r<q for r in out)]
        return m
    def driven(s,n): w={(s.T[i][3],y) for i,y in s.ch[n]}; return w
    def describe(s,n):
        full={s.T[i][3] for i,_ in s.ch[n]}
        if not full: return 'UNDRIVEN'
        dn=s.paths(n,s.g,0); up=s.paths(n,s.p,1)
        f=lambda P,neg:' | '.join(sorted('&'.join(sorted((('!' if neg else '')+s.nm(q)) for q in p)) for p in P)) or '-'
        t='low when '+f(dn,0)+'  // high when '+f(up,1)
        tg=collections.defaultdict(set)
        for i,y in s.ch[n]:
            if y not in(s.g,s.p): tg[y].add(('P' if s.T[i][3] else 'N')+s.nm(s.T[i][0]))
        tgs=[ '%s<->%s'%(s.nm(y),','.join(sorted(v))) for y,v in tg.items() if len({q[0] for q in v})==2]
        return t+('  TG: '+'; '.join(tgs) if tgs else '')
    def fan(s,n):
        out=set()
        for i in s.gt[n]:
            # outputs of the component: nets gating something, reached from the transistor
            st=[x for x in s.T[i][1:3] if x not in(s.g,s.p)]; seen=set(st)
            while st:
                x=st.pop()
                if s.gt[x] or x in s.id: out.add(x); continue
                for j,y in s.ch[x]:
                    if y not in seen and y not in(s.g,s.p): seen.add(y); st.append(y)
        return out
if __name__=='__main__':
    N=Net(sys.argv[1]); d=0; a=sys.argv[2:]; fan=0
    if '-d' in a: i=a.index('-d'); d=int(a[i+1]); del a[i:i+2]
    if '-f' in a: a.remove('-f'); fan=1
    for x in a:
        n=N.names[x] if x in N.names else int(x); q=[(n,0)]; seen={n}
        while q:
            n,l=q.pop(0); print('  '*l+N.nm(n)+': '+N.describe(n)[:600])
            if fan or l==0: print('  '*l+'   -> '+' '.join(N.nm(y) for y in sorted(N.fan(n))))
            if l<d:
                for y in sorted(N.fan(n)) if fan else sorted({N.T[i][0] for i,_ in N.ch[n]}):
                    if y not in seen and y>2: seen.add(y); q.append((y,l+1))

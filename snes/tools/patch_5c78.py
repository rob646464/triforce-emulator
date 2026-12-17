"""Repair tracing gaps of the 5C78 layer images: patch_5c78.py in.net out.net
Nets are named by a transistor position (x, y) and g = its gate, d = its non-rail end, so
the list survives renumbering. Evidence for each repair is in the comment."""
import struct,sys
src,out=sys.argv[1:3]; D='build/5c78/'
T=[list(map(int,l.split())) for l in open(D+'trans.txt')]      # gate c1 c2 P x y
def net(x,y,k):
    t=[t for t in T if t[4]==x and t[5]==y]; assert len(t)==1,(x,y,len(t))
    if k=='g': return t[0][0]
    e=[n for n in t[0][1:3] if n>2]; assert len(e)==1,(x,y,e); return e[0]
J=[ # blanking input of the RGB decoders' low half = bit 2, whose buffer otherwise drives nothing
    ((2107,4641,'g'),(2408,4640,'d')),((3386,4641,'g'),(3687,4640,'d')),((4667,4641,'g'),(4968,4640,'d')),
    ((11083,4224,'g'),(11085,3942,'d')),     # offscreen_h clear: metal1 strip above the pad stops short
    ((3450,6995,'g'),(3455,6221,'g')),((3546,7007,'g'),(3546,6292,'g')),  # few-pixel gap in a vertical metal1 line
    ((9672,7362,'g'),(9701,7362,'d')),       # via1 not drawn
    ((9123,11578,'g'),(9151,10912,'d')),     # metal2 line stops short
    ] 
# three via2 drawn on the via1 layer
J+=[((11030,7359,'g'),(10903,7055,'g')),((12029,10932,'g'),(12289,11284,'d')),((10743,7355,'g'),(11016,7356,'d'))]
# two common lines of ten identical rows, gap at every row
for y in range(10): J+=[((3515,10095+394*y,'g'),(3515,14035,'g')),((4025,10095+394*y,'g'),(4025,14035,'g'))]
par=list(range(max(max(t[:3]) for t in T)+2))
def find(a):
    while par[a]!=a: a=par[a]
    return a
miss=[]
for a,b in J:
    try: p,q=find(net(*a)),find(net(*b))
    except AssertionError as e: miss.append((a,b,str(e))); continue
    if p==q: print('already joined',a,b); continue
    par[max(p,q)]=min(p,q)
print('not found',miss)
# decoder flip-flop drawn with master and slave outputs on one wire; siblings keep them apart,
# and the slave output is the undriven input of the next stage
A=net(9655,13369,'d'); new=net(9893,13436,'g')
for t in T:
    if (t[4],t[5]) in {(9655,13369),(9558,13381),(9671,13383),(9574,13395)}:
        assert A in t[1:3]; t[1:3]=[new if n==A else n for n in t[1:3]]
for t in T: t[:3]=[find(n) for n in t[:3]]
# The analog RGB output node (hundreds of DAC transistors) cannot be simulated as a switch: cut it
import collections
cnt=collections.Counter(n for t in T for n in t[1:3] if n>2)
for n,k in cnt.items():
    if k>300:
        print('cut analog node',n,'with',k,'transistors',sorted({t[5]//500*500 for t in T if n in t[1:3]}))
        for t in T:
            if n in t[1:3]: t[1:3]=[2,2]
b=bytearray(open(src,'rb').read()); v,n,nt,g,p,m,nc=struct.unpack_from('<IIIIIBI',b,4); o=29+nc*4+n*10; assert nt==len(T)
W=struct.unpack_from('<III',b,o)
for i,t in enumerate(T): struct.pack_into('<III',b,o+13*i,t[0],*((t[2],t[1]) if t[1]<3 else t[1:3]))
open(out,'wb').write(b)
r=[l.split() for l in open(D+'names.txt')]
open(D+'names_p.txt','w').write(''.join('%s %d %s\n'%(q[0],find(int(q[1])),' '.join(q[2:])) for q in r))
r=[l.split() for l in open('data/5c78_webnames.txt')]      # web netlist names, matched by position with tools/cmp5c78.py
open(D+'webnames_p.txt','w').write(''.join('%s %d\n'%(q[0],find(int(q[1]))) for q in r))

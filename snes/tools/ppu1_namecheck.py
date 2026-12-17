import collections,sys
sys.path.insert(0,'tools'); from gates import Net
N=Net('data/5c77.net'); R=collections.defaultdict(lambda:collections.defaultdict(list))
for l in open('build/5c77/names.txt'):
    s,n,x,y,ly=l.split(); R[s][int(n)].append((int(x),int(y),ly))
ok=bad=0
for s,n in N.names.items():
    q=s.upper().lstrip('/')
    if q in R:
        near=[k for k in R[q]]
        if n in near: ok+=1
        else: bad+=1; print('pin mismatch',s,n,dict(R[q]))
print('pins agreeing with printed label',ok,'bad',bad)
for s in sorted(R):
    v={k:p for k,p in R[s].items() if k>2}
    if len(v)>1:
        t=sorted(v.items(),key=lambda z:-len(z[1]))
        print(s,' | '.join('%d x%d @%s%s'%(k,len(p),p[0][:2],p[0][2]) for k,p in t[:5]))

import os,sys,glob,subprocess,concurrent.futures as cf
from PIL import Image
import numpy as np
R='hwtests/peterlemon/repo'; O='build/hw/pl'
roms=[]
for d,_,fs in os.walk(R):
    if '.git' in d: continue
    for f in fs:
        if f.endswith('.sfc'): roms.append((os.path.join(d,f),os.path.join(d,f[:-4]+'.png')))
def go(x):
    r,p=x; n=os.path.basename(r)[:-4]; o=f'{O}/{n}'
    a=subprocess.run([os.path.abspath('build/run.exe'),r,'600',o,'-e','10'],capture_output=True,text=True)
    if a.returncode: return (n,'RUNFAIL '+a.stdout.strip(),None)
    if not os.path.exists(p): return (n,'nopng',None)
    q=Image.open(p).convert('RGB'); best=None
    for b in glob.glob(glob.escape(o)+'_*.bmp'):
        i=Image.open(b)
        for h in (448,480,478,462):
            c=i.crop((0,0,512,h)); m=c.resize(q.size,0) if q.size[0]<=512 else c.resize(q.size,0)
            A=np.asarray(m,int)>>3; B=np.asarray(q,int)>>3
            for dy in (0,1,-1,2,-2):
                D=np.abs(np.roll(A,dy,0)-B).max(2); k=float((D[4:-4]>1).mean()*100)
                if best is None or k<best[0]: best=(k,b,h,dy)
    return (n,q.size,best)
with cf.ThreadPoolExecutor(12) as e: res=list(e.map(go,roms))
res.sort(key=lambda t:-(t[2][0] if t[2] else 999))
for n,s,b in res: print(n,s,b)

"""Crops with one net highlighted (black): args out.png size scale x,y,net ... (net 0 = whatever poly is at x,y)"""
import numpy as np,sys
from PIL import Image
C=sys.argv.pop(1)
H,W=np.load('build/'+C+'/metal1.npy',mmap_mode='r').shape
out,w,s=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); ims=[]
N={k:np.memmap('build/'+C+'/net_%s.bin'%k,dtype=np.uint32,mode='r',shape=(H,W)) for k in('m1','m2','po','df')}
for p in sys.argv[4:]:
    X,Y,n=map(int,p.split(',')); x,y=max(0,X-w//2),max(0,Y-w//2)
    if not n: n=int(N['po'][Y,X])
    im=np.full((w,w,3),255.)
    for l,a in (('diffusion',.5),('polysilicon',.6),('metal1',.35),('metal2',.35),('vias1',1),('vias2',1)):
        v=np.load('build/'+C+'/%s.npy'%l,mmap_mode='r')[y:y+w,x:x+w]; m=(v>>24)>=128; c=np.stack([v&255,v>>8&255,v>>16&255],-1).astype(float)
        if l=='vias2': c[...]=[0,0,255]
        if l=='metal2': c[...]=[0,200,255]
        im[m]=im[m]*(1-a)+c[m]*a
        k={'diffusion':'df','polysilicon':'po','metal1':'m1','metal2':'m2'}.get(l)
        if k: q=N[k][y:y+w,x:x+w]==n; im[q]=[0,0,0] if k[0]!='m' else im[q]*.4+[90,0,0]*np.array(k=='m2')
    ims.append(np.pad(im,((2,2),(2,2),(0,0))))
    for k in N:
        q=N[k][max(0,Y-1200):Y+1200,max(0,X-1200):X+1200]==n; yy,xx=np.nonzero(q)
        if len(yy): print(n,k,'x',xx.min()+max(0,X-1200),xx.max()+max(0,X-1200),'y',yy.min()+max(0,Y-1200),yy.max()+max(0,Y-1200))
n=(len(ims)+1)//2
while len(ims)<2*n: ims.append(ims[0]*0)
r=np.vstack([np.hstack(ims[:n]),np.hstack(ims[n:])]).astype(np.uint8)
Image.fromarray(r).resize((r.shape[1]*s,r.shape[0]*s),0).save(out)

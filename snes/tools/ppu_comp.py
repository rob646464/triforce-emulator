"""Composite crops: args out.png size scale x,y x,y ..."""
import numpy as np,sys
C=sys.argv.pop(1)
from PIL import Image
out,w,s=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); ims=[]
def get(l,x,y):
    v=np.array(np.load('build/'+C+'/%s.npy'%l,mmap_mode='r')[max(0,y):y+w,max(0,x):x+w]).copy(); return v
for p in sys.argv[4:]:
    x,y=map(int,p.split(',')); x-=w//2; y-=w//2
    im=np.full((w,w,3),255.)
    for l,a in (('diffusion',.9),('polysilicon',.85),('metal1',.45),('metal2',.35),('vias1',1),('vias2',1)):
        v=get(l,x,y); m=(v>>24)>=128; c=np.stack([v&255,v>>8&255,v>>16&255],-1).astype(float)
        if l=='vias2': c[...]=[0,0,255]
        if l=='metal2': c[...]=[0,200,255]
        im[m]=im[m]*(1-a)+c[m]*a
    ims.append(np.pad(im,((2,2),(2,2),(0,0))))
n=(len(ims)+1)//2
while len(ims)<2*n: ims.append(ims[0]*0)
r=np.vstack([np.hstack(ims[:n]),np.hstack(ims[n:])]).astype(np.uint8)
Image.fromarray(r).resize((r.shape[1]*s,r.shape[0]*s),0).save(out)

"""Crop of the original layer drawing: args chip x y width scale out.png. Left: all layers, right: polysilicon + diffusion only."""
import sys; import numpy as np; from PIL import Image; Image.MAX_IMAGE_PIXELS=None
C,x,y,w,s,out=sys.argv[1],*map(int,sys.argv[2:6]),sys.argv[6]; d='data/snes-ppu-docs/%s/layers/%s-'%(C,C)
box=(x-w//2,y-w//2,x+w//2,y+w//2); L={l:np.asarray(Image.open(d+l+'.png').convert('RGBA').crop(box)).astype(float) for l in('diffusion','polysilicon','metal1','metal2','vias1','vias2')}
def mix(ls):
    im=np.full((w//2*2,w//2*2,3),255.)
    for l,a in ls:
        m=L[l][...,3]>=128; c=L[l][...,:3].copy()
        if l=='metal2': c[...]=[0,200,255]
        if l=='vias2': c[...]=[0,0,255]
        im[m]=im[m]*(1-a)+c[m]*a
    return im
r=np.hstack([mix([('diffusion',.5),('polysilicon',.7),('metal1',.35),('metal2',.3),('vias1',1),('vias2',1)]),np.zeros((w//2*2,4,3)),mix([('diffusion',.5),('polysilicon',1),('vias1',1)])]).astype(np.uint8)
Image.fromarray(r).resize((r.shape[1]*s,r.shape[0]*s),0).save(out)
p=L['polysilicon']; m=p[...,3]>=128; u,c=np.unique(p[m].astype(int),axis=0,return_counts=True); print([(tuple(a),int(b)) for a,b in zip(u,c)])

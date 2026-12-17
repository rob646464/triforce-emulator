"""Reduce the 5C77 layer PNGs to masks; print the colours used by each layer."""
import numpy as np, collections, sys, os
from PIL import Image
Image.MAX_IMAGE_PIXELS=None
C=sys.argv.pop(1)   # 5c77 or 5c78
D='data/snes-ppu-docs/%s/layers/%s-%%s.png'%(C,C)
os.makedirs('build/'+C,exist_ok=True)
for l in sys.argv[1:] or ['diffusion','polysilicon','transistors','vias1','metal1','vias2','metal2','labels']:
    a=np.asarray(Image.open(D%l)); v=a.view(np.uint32)[...,0]
    u,c=np.unique(v,return_counts=True)
    o=np.argsort(-c)[:12]
    print(l,len(u),[('%08x'%u[i],int(c[i])) for i in o],flush=True)
    np.save('build/%s/%s.npy'%(C,l),v)

import numpy as np,sys
from PIL import Image
x,y,w,s=map(int,sys.argv[1:5]); out=sys.argv[5]
L=['diffusion','polysilicon','transistors','vias1','metal1','vias2','metal2','labels']
t=[]
for l in L:
    v=np.array(np.load('build/5c77/%s.npy'%l,mmap_mode='r')[y:y+w,x:x+w]).copy(order='C')
    a=v.view(np.uint8).reshape(w,w,4).astype(int)
    bg=np.full((w,w,3),255); m=a[...,3:]==255
    t.append(np.pad(np.where(m,a[...,:3],bg).astype(np.uint8),((2,2),(2,2),(0,0))))
im=np.vstack([np.hstack(t[:4]),np.hstack(t[4:])])
Image.fromarray(im).resize((im.shape[1]*s,im.shape[0]*s),0).save(out)

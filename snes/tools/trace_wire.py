"""Follow one wire through the raw drawing. args: chip x y layer(polysilicon|metal1|metal2) halfwidth [out.png]
Lists every segment (layer, box) in the order reached, and the contacts down to diffusion with the diffusion colour."""
import sys,collections; import numpy as np; from PIL import Image; Image.MAX_IMAGE_PIXELS=None
C,x,y,l0,h=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]),sys.argv[4],int(sys.argv[5]); d='data/snes-ppu-docs/%s/layers/%s-'%(C,C)
A={}
for l in('diffusion','polysilicon','metal1','metal2','vias1','vias2'):
    im=Image.open(d+l+'.png'); W,H=im.size; box=(max(0,x-h),max(0,y-h),min(W,x+h),min(H,y+h)); A[l]=np.asarray(im.convert('RGBA').crop(box))
ox,oy=box[:2]; M={l:a[...,3]>=128 for l,a in A.items()}; hh,ww=M['metal1'].shape; seen={l:np.zeros((hh,ww),bool) for l in M}
def seg(l,sx,sy):
    q=[(sy,sx)]; seen[l][sy,sx]=True; pts=[]; col=A[l][sy,sx,:3].copy()
    while q:
        b,a=q.pop(); pts.append((b,a))
        for v,u in((b+1,a),(b-1,a),(b,a+1),(b,a-1)):
            if 0<=v<hh and 0<=u<ww and M[l][v,u] and not seen[l][v,u] and (l!='diffusion' or (A[l][v,u,:3]==col).all()): seen[l][v,u]=True; q.append((v,u))
    return np.array(pts),col
Q=collections.deque([(l0,x-ox,y-oy,'start')]); n=0
while Q and n<400:
    l,sx,sy,why=Q.popleft()
    if seen[l][sy,sx] or not M[l][sy,sx]: continue
    p,c=seg(l,sx,sy); n+=1
    print(n,l,'x',p[:,1].min()+ox,p[:,1].max()+ox,'y',p[:,0].min()+oy,p[:,0].max()+oy,'px',len(p),'colour %02x%02x%02x'%tuple(c),'from',why)
    if l=='diffusion': continue
    for vl,others in(('vias1',('diffusion','polysilicon','metal1')),('vias2',('metal1','metal2'))):
        if l not in others: continue
        for b,a in p[M[vl][p[:,0],p[:,1]]]:
            for o in others:
                if o!=l and M[o][b,a] and not seen[o][b,a] and not(o=='diffusion' and M['polysilicon'][b,a]): Q.append((o,a,b,'%s %d (%d,%d)'%(vl,n,a+ox,b+oy)))

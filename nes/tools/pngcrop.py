import sys, zlib, struct
def read(p):
    d=open(p,'rb').read(); i=8; idat=b''; w=h=0
    while i<len(d):
        n=struct.unpack('>I',d[i:i+4])[0]; t=d[i+4:i+8]; c=d[i+8:i+8+n]
        if t==b'IHDR': w,h=struct.unpack('>II',c[:8])
        if t==b'IDAT': idat+=c
        i+=12+n
    raw=zlib.decompress(idat); s=w*3+1
    return w,h,[raw[y*s+1:(y+1)*s] for y in range(h)]
def write(p,w,h,rows):
    raw=b''.join(b'\x00'+r for r in rows)
    ch=lambda t,b: struct.pack('>I',len(b))+t+b+struct.pack('>I',zlib.crc32(t+b)&0xffffffff)
    open(p,'wb').write(b'\x89PNG\r\n\x1a\n'+ch(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+ch(b'IDAT',zlib.compress(raw))+ch(b'IEND',b''))
src,dst,x,y,cw,chh,scale=sys.argv[1],sys.argv[2],*map(int,sys.argv[3:8])
w,h,rows=read(src)
out=[]
for yy in range(y,y+chh):
    r=rows[yy][x*3:(x+cw)*3]
    r=b''.join(r[i:i+3]*scale for i in range(0,len(r),3))
    out+= [r]*scale
write(dst,cw*scale,chh*scale,out)

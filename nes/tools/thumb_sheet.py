# Contact sheet of mass_boot thumbnails.
#   thumb_sheet.py <out.png> <thumb.png>...   (6 per row; prints the index)
import sys, zlib, struct
out, fs = sys.argv[1], sys.argv[2:]
def readpng(p):
    d=open(p,'rb').read(); i=8; idat=b''
    while i<len(d):
        n=struct.unpack('>I',d[i:i+4])[0]; t=d[i+4:i+8]
        if t==b'IHDR': w,h=struct.unpack('>II',d[i+8:i+16])
        if t==b'IDAT': idat+=d[i+8:i+8+n]
        i+=12+n
    raw=zlib.decompress(idat)
    return w,h,[raw[y*(w*3+1)+1:(y+1)*(w*3+1)] for y in range(h)]
W,H,C=128,120,6
R=max(1,(len(fs)+C-1)//C)
img=[bytearray(W*C*3) for _ in range(H*R)]
for k,f in enumerate(fs):
    w,h,rows=readpng(f); x0=(k%C)*W; y0=(k//C)*H
    for y in range(h): img[y0+y][x0*3:(x0+w)*3]=rows[y]
    print(k, f.split('/')[-1])
raw=b''.join(b'\x00'+bytes(r) for r in img)
def chunk(t,d): return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
open(out,'wb').write(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',W*C,H*R,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw,9))+chunk(b'IEND',b''))

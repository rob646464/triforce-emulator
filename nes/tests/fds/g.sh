# g.sh fds frames out presses... (shots every 100 frames from $S0)
r=$1 n=$2 o=$3; shift 3; a=""; L=""; for ((i=S0;i<n;i+=ST)); do a="$a --shot $i:build/fdsw/t$i.ppm"; L="$L $i"; done
for p in "$@"; do a="$a --press $p"; done
timeout 500 build/fdsw/run.exe $r $n $a $X | tail -${T:-60}
python -c "
import sys
from PIL import Image
I=[Image.open('build/fdsw/t%s.ppm'%i) for i in sys.argv[1:]]
o=Image.new('RGB',(256*4,240*((len(I)+3)//4)));[o.paste(x,(256*(k%4),240*(k//4))) for k,x in enumerate(I)];o.save('build/fdsw/a.png')" $L; rm build/fdsw/t*.ppm

# Writes a list of ROM paths whose mapper is in the given set.
#   pick_roms.py <dir> <mappers comma list|all> <out.txt> [max per mapper]
import os, sys, collections
d, ms, out = sys.argv[1], sys.argv[2], sys.argv[3]
mx = int(sys.argv[4]) if len(sys.argv) > 4 else 10**9
want = None if ms == 'all' else set(int(x) for x in ms.split(','))
per = collections.Counter(); res = []
for n in sorted(os.listdir(d)):
    if not n.lower().endswith('.nes'): continue
    with open(os.path.join(d, n), 'rb') as f: h = f.read(16)
    if h[:4] != b'NES\x1a': continue
    m = (h[6] >> 4) | (h[7] & 0xF0)
    if (h[7] & 0x0C) == 0x08: m |= (h[8] & 0x0F) << 8
    if want is not None and m not in want: continue
    if per[m] >= mx: continue
    per[m] += 1; res.append(d + "/" + n)
open(out, 'w', encoding='utf-8').write('\n'.join(res) + '\n')
print(len(res), dict(per))

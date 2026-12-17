# Histogram of iNES/NES 2.0 mapper numbers in a ROM folder, split by
# licensed vs (Unl)/(Pirate)/(Aftermarket)/homebrew name tags.
import os, sys, collections
d = sys.argv[1]
supported = set(int(x) for x in sys.argv[2].split(',')) if len(sys.argv) > 2 else set()
cnt = collections.Counter(); lic = collections.Counter()
for n in os.listdir(d):
    if not n.lower().endswith('.nes'): continue
    with open(os.path.join(d, n), 'rb') as f: h = f.read(16)
    if h[:4] != b'NES\x1a': cnt['bad'] += 1; continue
    m = (h[6] >> 4) | (h[7] & 0xF0)
    if (h[7] & 0x0C) == 0x08: m |= (h[8] & 0x0F) << 8
    cnt[m] += 1
    if not any(t in n for t in ('(Unl)', '(Pirate)', '(Aftermarket)', 'Homebrew')): lic[m] += 1
for m, c in sorted(cnt.items(), key=lambda x: -x[1]):
    print(f"{m}\t{c}\tlicensed={lic[m]}\t{'OK' if m in supported else ''}")

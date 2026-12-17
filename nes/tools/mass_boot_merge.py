# Replace rows of a mass_boot TSV with rows (same name) from a re-run.
#   mass_boot_merge.py <base.tsv> <patch.tsv> <out.tsv>
import sys
def rows(p):
    with open(p, encoding='utf-8') as f: lines = f.read().splitlines()
    return lines[0], {l.split('\t', 1)[0]: l for l in lines[1:] if l}
h, base = rows(sys.argv[1]); _, patch = rows(sys.argv[2])
n = 0
for k, v in patch.items():
    if k in base: base[k] = v; n += 1
with open(sys.argv[3], 'w', encoding='utf-8', newline='\n') as f:
    f.write(h + '\n')
    for k in sorted(base): f.write(base[k] + '\n')
print(f'replaced {n} of {len(patch)} rows')

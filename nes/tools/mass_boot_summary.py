# Summarise mass_boot TSVs: status counts overall and by mapper; optional
# before/after comparison.
#   mass_boot_summary.py <after.tsv> [before.tsv]
import sys, csv, collections
def load(p):
    rows = {}
    with open(p, encoding='utf-8') as f:
        for r in csv.DictReader(f, delimiter='\t'): rows[r['name']] = r
    return rows
a = load(sys.argv[1]); b = load(sys.argv[2]) if len(sys.argv) > 2 else None
def mapper_of(r, other=None):
    m = r['mapper']
    if m == '-1' and other is not None and other.get(r['name']): m = other[r['name']]['mapper']
    if m == '-1':
        d = r['detail']
        if d.startswith('unsupported mapper '): m = d.split()[-1]
    return m
st = ['ok', 'static', 'blank', 'hang', 'jam', 'load']
def counts(rows):
    c = collections.Counter(r['status'] for r in rows.values()); return c
ca = counts(a)
print('after :', ' '.join(f'{s}={ca[s]}' for s in st), 'total', len(a))
if b:
    cb = counts(b)
    print('before:', ' '.join(f'{s}={cb[s]}' for s in st), 'total', len(b))
bym = collections.defaultdict(collections.Counter)
for r in a.values(): bym[mapper_of(r, b)][r['status']] += 1
print('\nmapper ' + ' '.join(f'{s:>6}' for s in st) + '  (after)')
for m in sorted(bym, key=lambda m: -sum(bym[m].values())):
    c = bym[m]
    if c['ok'] == sum(c.values()) and len(sys.argv) < 4: continue
    print(f'{m:>6} ' + ' '.join(f'{c[s]:>6}' for s in st))
if b:
    ch = collections.Counter()
    for n, r in a.items():
        if n in b and b[n]['status'] != r['status']: ch[(b[n]['status'], r['status'])] += 1
    print('\ntransitions before->after:')
    for (x, y), n in sorted(ch.items(), key=lambda t: -t[1]): print(f'  {x:>6} -> {y:<6} {n}')
    reg = sorted(n for n, r in a.items() if n in b and b[n]['status'] in ('ok', 'static') and r['status'] not in ('ok', 'static'))
    if reg:
        print('\nregressions (ok/static before):')
        for n in reg: print(f"  {b[n]['status']:>6} -> {a[n]['status']:<6} {n}  {a[n]['detail']}")

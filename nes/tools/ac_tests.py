#!/usr/bin/env python3
"""Extract AccuracyCoin's page/test/result-address table from its source.
Writes data/accuracycoin_tests.txt: one line per test: page index, result address (hex), name."""
import re, sys
src = open(sys.argv[1], encoding='latin-1').read().splitlines()
syms = {}
for l in src:
    m = re.match(r'^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*\$([0-9A-Fa-f]+)', l)
    if m: syms[m.group(1)] = int(m.group(2), 16)
pages = []
i = next(k for k, l in enumerate(src) if l.startswith('TableTable:'))
for l in src[i+1:]:
    if l.startswith('EndTableTable'): break
    m = re.search(r'\.word\s+(\w+)', l)
    if m: pages.append(m.group(1))
out = []
for p, suite in enumerate(pages):
    k = next(j for j, l in enumerate(src) if l.startswith(suite + ':'))
    for l in src[k+1:]:
        l2 = l.split(';')[0].strip()
        if l2.startswith('.byte $FF') or l2 == '.byte $FF': break
        m = re.match(r'(table|tblf\d)\s+"([^"]*)"(.*)', l2)
        if not m: continue
        fields = [f.strip() for f in m.group(3).split(',')]
        res = fields[-2]
        addr = syms.get(res)
        if addr is None: print('unresolved', res, file=sys.stderr); continue
        out.append(f'{p} {addr:04X} {m.group(2)}')
open(sys.argv[2], 'w').write('\n'.join(out) + '\n')
print(len(pages), 'pages,', len(out), 'tests')

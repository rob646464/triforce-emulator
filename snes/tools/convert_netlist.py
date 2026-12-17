#!/usr/bin/env python3
"""Convert a Visual2A03 / Visual2C02 netlist (segdefs.js, transdefs.js,
nodenames.js) into the compact binary format read by src/switch/netlist.cpp.

Semantics follow the reference wires.js exactly:
  * node pullup flag comes from segdefs ('+' marks a depletion pullup)
  * node area = sum of polygon areas of its segments (shoelace, as wires.js)
    except gnd, and pwr (which gets no area)
  * transistor c1/c2 are swapped so that gnd/pwr is always c2

Usage: convert_netlist.py <dir> <out.net> <float_mode> [conflict nodes...]
  float_mode: 'anyhigh' (2A03 chipsim) or 'area' (2C02 and 5C78 chipsim)

The per-transistor flag is 'weak' in the NMOS netlists and 'P-channel' in the 5C78 one.
"""
import re
import struct
import sys
import os


def strip_comments(text):
    out = []
    for line in text.splitlines():
        # remove // comments that are not inside quotes (netlists never put // in strings)
        idx = line.find('//')
        if idx >= 0:
            line = line[:idx]
        out.append(line)
    return '\n'.join(out)


def parse_segdefs(text):
    segs = []
    for m in re.finditer(r'\[([^\[\]]*)\]', strip_comments(text)):
        parts = [p.strip() for p in m.group(1).split(',') if p.strip()]
        if len(parts) < 4:
            continue
        node = int(parts[0])
        if len(parts) & 1:          # NMOS netlists: [node, pull, layer, coords...]
            pull = parts[1].strip("'\"")
            layer, rest = int(parts[2]), parts[3:]
        else:                       # CMOS netlists (5C78): no pull field
            pull, layer, rest = '-', int(parts[1]), parts[2:]
        coords = [int(p) for p in rest]
        segs.append((node, pull, layer, coords))
    return segs


def geom(s):
    """W / L from the visual6502 geometry field [width1, width2, length, segments, area]"""
    if not s:
        return 1.0
    v = [float(x) for x in s.split(',')]
    return (v[0] + v[1]) / 2 / max(v[2], 1)


def parse_transdefs(text):
    trans = []
    # Formats seen: [name,g,c1,c2,[bb]] / [name,g,c1,c2,[bb],[geom]] / [...,[geom],weak]
    pat = re.compile(r"\[\s*'([^']*)'\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*\[[^\]]*\]\s*"
                     r"(?:,\s*\[([^\]]*)\]\s*)?(?:,\s*(true|false)\s*)?\]")
    for m in pat.finditer(strip_comments(text)):
        trans.append((m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)), m.group(6) == 'true', geom(m.group(5))))
    return trans


def parse_nodenames(text):
    names = {}
    pat = re.compile(r"^\s*('([^']*)'|\"([^\"]*)\"|([A-Za-z0-9_+/#\-.]+))\s*:\s*(\d+)", re.M)
    for m in pat.finditer(strip_comments(text)):
        name = m.group(2) or m.group(3) or m.group(4)
        names[name] = int(m.group(5))
    return names


def main():
    d, out, float_mode = sys.argv[1], sys.argv[2], sys.argv[3]
    cut = {int(x[4:]) for x in sys.argv[4:] if x.startswith('cut=')}   # drop channels touching these (analog) nodes
    conflicts = [int(x) for x in sys.argv[4:] if '=' not in x]
    segs = parse_segdefs(open(os.path.join(d, 'segdefs.js')).read())
    trans = parse_transdefs(open(os.path.join(d, 'transdefs.js')).read())
    names = parse_nodenames(open(os.path.join(d, 'nodenames.js')).read())
    ngnd, npwr = names['gnd'], names['pwr']

    maxnode = max(max(s[0] for s in segs), max(max(t[1], t[2], t[3]) for t in trans), max(names.values()))
    n = maxnode + 1
    exists = [False] * n
    pullup = [False] * n
    area = [0] * n
    for node, pull, layer, c in segs:
        if not exists[node]:
            exists[node] = True
            pullup[node] = (pull == '+')   # first segment decides, as wires.js
        if node == ngnd:
            continue
        if node == npwr:
            continue
        a = c[-2] * c[1] - c[0] * c[-1]
        for j in range(0, len(c) - 2, 2):
            a += c[j] * c[j + 3] - c[j + 2] * c[j + 1]
        area[node] += abs(a)

    tl = []
    for name, g, c1, c2, weak, wl in trans:
        if c1 in cut or c2 in cut:
            continue
        if c1 == ngnd:
            c1, c2 = c2, ngnd
        if c1 == npwr:
            c1, c2 = c2, npwr
        for x in (g, c1, c2):
            exists[x] = True
        tl.append((g, c1, c2, 1 if weak else 0, wl))

    # split=old:t1,t2,...  move these transistors' ends from node <old> to a new
    # node (undoes a short in the source netlist)
    for a in sys.argv[4:]:
        if a.startswith('split='):
            old, ts = a[6:].split(':')
            ids = {t[0]: i for i, t in enumerate(t for t in trans if t[2] not in cut and t[3] not in cut)}
            for t in ts.split(','):
                g, c1, c2, w, wl = tl[ids[t]]
                assert int(old) in (c1, c2)
                tl[ids[t]] = (g, n if c1 == int(old) else c1, n if c2 == int(old) else c2, w, wl)
            exists.append(True); pullup.append(False); area.append(area[int(old)] // 2)
            n += 1
    with open(out, 'wb') as f:
        f.write(b'NETL')
        f.write(struct.pack('<IIIIIB', 1, n, len(tl), ngnd, npwr, 1 if float_mode == 'area' else 0))
        f.write(struct.pack('<I', len(conflicts)))
        for c in conflicts:
            f.write(struct.pack('<I', c))
        for i in range(n):
            f.write(struct.pack('<BBQ', 1 if exists[i] else 0, 1 if pullup[i] else 0, area[i]))
        for g, c1, c2, w, _ in tl:
            f.write(struct.pack('<IIIB', g, c1, c2, w))
        f.write(struct.pack('<I', len(names)))
        for name, node in sorted(names.items()):
            b = name.encode()
            f.write(struct.pack('<H', len(b)))
            f.write(b)
            f.write(struct.pack('<I', node))
        f.write(b'GEOM')
        for t in tl:
            f.write(struct.pack('<f', t[4]))
    print(f'{out}: {n} nodes, {len(tl)} transistors, {len(names)} names, gnd={ngnd} pwr={npwr}, '
          f'weak/P-channel={sum(t[3] for t in tl)}')


if __name__ == '__main__':
    main()

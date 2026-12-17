"""Copy the box art (or title screen) each ROM in the user's folders will use.

  python tools/pick_library_art.py <thumbs checkout> <library tsv> <rom dir> <ext> <out art dir>
Mirrors the lookup in src/frontend/library.cpp: exact No-Intro name, then the
same game from the closest region, then the title screen.
"""
import os, re, shutil, sys, zlib

thumbs, tsv, romdir, ext, out = sys.argv[1:6]
rows, bycrc = {}, {}
for l in open(tsv, encoding="utf-8"):
    if l.startswith("#"): continue
    f = l.rstrip("\n").split("\t")
    rows[f[0]] = f
    for c in f[1:3]:
        if c: bycrc.setdefault(c, f[0])

def thumb(n): return re.sub(r'[&*/:`<>?\|"]', "_", n) + ".png"
def base(n): return re.split(r" [(\[]", n)[0].strip().lower()
def region(n):
    m = re.search(r" \(([^)]*)\)", n); return m.group(1) if m else ""
def rank(n, want):
    r = region(n[:-4])
    if r == want: return 0
    for i, k in enumerate(["USA", "World", "Europe", "Japan"]):
        if k in r: return i + 1
    return 5

box = os.listdir(os.path.join(thumbs, "Named_Boxarts"))
titles = set(os.listdir(os.path.join(thumbs, "Named_Titles")))
boxset = set(box)
bybase = {}
for b in box: bybase.setdefault(base(b[:-4]), []).append(b)

picked = set(); kinds = {"exact": 0, "variant": 0, "title": 0, "none": 0}
for root, _, files in os.walk(romdir):
    for fn in files:
        if not fn.lower().endswith(ext): continue
        name = fn[:-len(ext)]
        if name not in rows:
            data = open(os.path.join(root, fn), "rb").read()
            cands = ["%08X" % zlib.crc32(data)]
            if data[:4] in (b"NES\x1a", b"FDS\x1a"): cands.append("%08X" % zlib.crc32(data[16:]))
            for c in cands:
                if c in bycrc: name = bycrc[c]; break
        t = thumb(name)
        if t in boxset:
            picked.add(("Named_Boxarts", t)); kinds["exact"] += 1
        elif base(name) in bybase:
            want = region(name)
            best = min(bybase[base(name)], key=lambda b: (rank(b, want), len(b)))
            picked.add(("Named_Boxarts", best)); kinds["variant"] += 1
        elif t in titles:
            picked.add(("Named_Titles", t)); kinds["title"] += 1
        else:
            kinds["none"] += 1

size = 0
for sub, f in picked:
    src = os.path.join(thumbs, sub, f); dst = os.path.join(out, sub, f)
    # git symlinks check out on Windows as small text files naming the target
    for _ in range(4):
        if os.path.getsize(src) >= 512: break
        tgt = open(src, "rb").read().decode("utf-8", "replace").strip()
        nxt = os.path.normpath(os.path.join(os.path.dirname(src), tgt))
        if not os.path.exists(nxt): break
        src = nxt
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst); size += os.path.getsize(dst)
print(kinds, len(picked), "images,", round(size / 2**20), "MiB")

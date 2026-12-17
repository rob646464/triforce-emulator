"""Build the game library database from libretro-database metadata.

  python tools/build_library_db.py <libretro-database checkout> <out dir> [wikipedia dir]

Writes <out>/nes.tsv and <out>/fds.tsv, one game per line:
  name  crc  crc_headerless  year  month  publisher  developer  genre  players  day
Release dates missing from libretro are filled from Wikipedia's game lists
(see wiki_dates.py), per region of the dump.
`name` is the No-Intro name (the user's ROM file names), `crc` the CRC32 of the
file as No-Intro ships it (headered .nes / unheadered .fds), `crc_headerless`
the CRC32 without the iNES header (for re-headered dumps).
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wiki_dates  # noqa: E402

SYSTEMS = {"nes": "Nintendo - Nintendo Entertainment System",
           "fds": "Nintendo - Family Computer Disk System"}
FIELDS = ["releaseyear", "releasemonth", "publisher", "developer", "genre", "maxusers"]

GAME_RE = re.compile(r"^game \($(.*?)^\)", re.M | re.S)
KV_RE = re.compile(r'^\s*(\w+) "((?:[^"\\]|\\.)*)"', re.M)
ROM_RE = re.compile(r'^\s*rom \((.*)\)\s*$', re.M)
ROM_KV = re.compile(r'(\w+) (?:"([^"]*)"|(\S+))')


def games(path):
    if not os.path.exists(path):
        return
    text = open(path, encoding="utf-8", errors="replace").read()
    for m in GAME_RE.finditer(text):
        body = m.group(1)
        kv = {k: v for k, v in KV_RE.findall(body)}
        roms = []
        for r in ROM_RE.findall(body):
            d = {}
            for k, q, u in ROM_KV.findall(r):
                d[k] = q if q else u
            roms.append(d)
        yield kv, roms


def apply_wiki(entries, wiki_games):
    index = {}
    for g in wiki_games:
        for t, reg in g["titles"]:
            index.setdefault(wiki_dates.norm(t), g)
    stats = {"filled": 0, "refined": 0}
    for e in entries.values():
        title = e["name"].split(" (")[0]
        g = index.get(wiki_dates.norm(title))
        if g is None:
            continue
        regs = wiki_dates.regions_for(e["name"])
        dates = [g["dates"][r] for r in regs if r in g["dates"]]
        if not dates and "ANY" in g["dates"] and set(g["dates"]) <= {"ANY", "JP"}:
            dates = [g["dates"]["ANY"]]           # unlicensed / single-date lists
        if dates:
            y, m, d = min(dates, key=lambda t: (t[0], t[1] or 13, t[2] or 32))
            # Wikipedia's per-region dates are sourced (Famitsu, Nintendo Power...):
            # they win whenever they are at least month-precise; a bare year only
            # fills a gap.
            if not e.get("releaseyear"):
                stats["filled"] += 1
            elif m and (e["releaseyear"], e.get("releasemonth", "")) != (str(y), str(m)):
                stats["corrected"] = stats.get("corrected", 0) + 1
            elif m:
                stats["refined"] += 1
            if m or not e.get("releaseyear"):
                e["releaseyear"], e["releasemonth"], e["releaseday"] = str(y), str(m or ""), str(d or "")
        regs = regs or ["NA"]
        if not e.get("publisher"):
            e["publisher"] = wiki_dates.pick_region(g["publisher"], regs)
        if not e.get("developer"):
            e["developer"] = wiki_dates.pick_region(g["developer"], regs)
    return stats


def build(db, system, wiki=None):
    base = SYSTEMS[system]
    entries = {}   # name -> dict
    by_crc = {}
    for kv, roms in games(os.path.join(db, "metadat", "no-intro", base + ".dat")):
        name = kv.get("name")
        if not name:
            continue
        e = entries.setdefault(name, {"name": name, "crc": "", "crc_unh": ""})
        for r in roms:
            crc = r.get("crc", "").upper()
            if r.get("name", "").lower().endswith(".unh"):
                e["crc_unh"] = crc
            elif crc and not e["crc"]:
                e["crc"] = crc
            if crc:
                by_crc[crc] = e
    for field in FIELDS:
        for kv, roms in games(os.path.join(db, "metadat", field, base + ".dat")):
            val = kv.get(field, "").strip()
            if not val:
                continue
            target = None
            for r in roms:
                target = by_crc.get(r.get("crc", "").upper())
                if target:
                    break
            if target is None:
                target = entries.get(kv.get("comment", ""))
            if target is not None:
                target[field] = val
    if wiki:
        print(system, "wikipedia:", apply_wiki(entries, wiki))
    # Variants of one game (revisions, re-releases) share developer/publisher/genre;
    # release dates are only shared between dumps of the same region.
    groups = {}
    for e in entries.values():
        groups.setdefault(base_title(e["name"]), []).append(e)
    for members in groups.values():
        for e in members:
            reg = region(e["name"])
            for field in ("publisher", "developer", "genre", "maxusers"):
                if not e.get(field):
                    src = [m for m in members if m.get(field)]
                    src.sort(key=lambda m: (region(m["name"]) != reg, len(m["name"])))
                    if src:
                        e[field] = src[0][field]
            if not e.get("releaseyear"):
                src = [m for m in members if m.get("releaseyear") and region(m["name"]) == reg]
                src.sort(key=lambda m: (not m.get("releasemonth"), len(m["name"])))
                if src:
                    e["releaseyear"] = src[0]["releaseyear"]
                    e["releasemonth"] = src[0].get("releasemonth", "")
                    e["releaseday"] = src[0].get("releaseday", "")
    return sorted(entries.values(), key=lambda e: e["name"].lower())


def base_title(name):
    return name.split(" (")[0].strip().lower()


def region(name):
    m = re.search(r"\(([^)]*)\)", name)
    return m.group(1) if m else ""


def clean(s):
    return s.replace("\t", " ").replace("\n", " ")


def main():
    db, out = sys.argv[1], sys.argv[2]
    wiki = {}
    if len(sys.argv) > 3:
        w = sys.argv[3]
        cart = wiki_dates.parse(open(os.path.join(w, "List_of_Nintendo_Entertainment_System_games.wiki"), encoding="utf-8").read())
        disk = wiki_dates.parse(open(os.path.join(w, "fds.wiki"), encoding="utf-8").read(), "JP")
        wiki = {"nes": cart, "fds": disk + cart}
    os.makedirs(out, exist_ok=True)
    for system in SYSTEMS:
        rows = build(db, system, wiki.get(system))
        with open(os.path.join(out, system + ".tsv"), "w", encoding="utf-8", newline="\n") as f:
            f.write("# name\tcrc\tcrc_headerless\tyear\tmonth\tpublisher\tdeveloper\tgenre\tplayers\tday\n")
            for e in rows:
                f.write("\t".join(clean(e.get(k, "")) for k in
                                  ["name", "crc", "crc_unh", "releaseyear", "releasemonth",
                                   "publisher", "developer", "genre", "maxusers", "releaseday"]) + "\n")
        dated = sum(1 for e in rows if e.get("releaseyear"))
        pub = sum(1 for e in rows if e.get("publisher"))
        print(f"{system}: {len(rows)} games, {dated} with release year, {pub} with publisher")


if __name__ == "__main__":
    main()

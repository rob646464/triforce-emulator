"""Parse Wikipedia's NES/Famicom/FDS game lists (raw wikitext) into release data.

Used by build_library_db.py. Each entry:
  {"titles": [(title, region or None)], "dates": {"JP"|"NA"|"PAL"|"ANY": (y, m, d)},
   "developer": [(name, region or None)], "publisher": [...]}
"""
import re
import unicodedata

MACRONS = {"ā": "aa", "ī": "ii", "ū": "uu", "ē": "ee", "ō": "ou",
           "Ā": "Aa", "Ī": "Ii", "Ū": "Uu", "Ē": "Ee", "Ō": "Ou"}


def norm(title):
    """Comparable key: romanized like No-Intro, no articles, no punctuation."""
    t = "".join(MACRONS.get(c, c) for c in title)
    t = unicodedata.normalize("NFKD", t)
    t = "".join(c for c in t if not unicodedata.combining(c)).lower()
    t = t.replace("&", " and ")
    t = re.sub(r",\s*(the|a|an)\b", " ", t)
    t = re.sub(r"^(the|a|an)\s+", "", t)
    return re.sub(r"[^a-z0-9]", "", t)


def strip_markup(s):
    s = re.sub(r"<!--.*?-->", "", s, flags=re.S)
    s = re.sub(r"<ref[^>]*/>", "", s)
    s = re.sub(r"<ref[^>]*>.*?</ref>", "", s, flags=re.S)
    s = re.sub(r"\{\{efn[^{}]*(\{\{[^{}]*\}\}[^{}]*)*\}\}", "", s)
    s = re.sub(r"\{\{(?:nihongo|nihongo foot|Nihongo)\|([^|{}]*)[^{}]*\}\}", r"\1", s)
    s = re.sub(r"\{\{(?:vgy|Vgy)\|(\d{4})\}\}", r"\1", s)
    s = re.sub(r"\[\[[^|\]]*\|([^\]]*)\]\]", r"\1", s)
    s = re.sub(r"\[\[([^\]]*)\]\]", r"\1", s)
    s = re.sub(r"'{2,}", "", s)
    return s


def parse_date(cell):
    m = re.search(r"\{\{dts\|(\d{4})(?:\|(\d{1,2}))?(?:\|(\d{1,2}))?", cell)
    if m:
        return (int(m.group(1)), int(m.group(2) or 0), int(m.group(3) or 0))
    if "Unreleased" in cell:
        return None
    m = re.search(r"\b(19[789]\d|20[0-3]\d)\b", strip_markup(cell))
    return (int(m.group(1)), 0, 0) if m else None


def split_regioned(cell):
    """'A<sup>JP</sup><br />B<sup>NA/PAL</sup>' -> [('A', 'JP'), ('B', 'NA/PAL')]"""
    out = []
    for part in re.split(r"<br\s*/?>|\n", cell):
        reg = None
        m = re.search(r"<sup>([^<]*)</sup>", part)
        if m:
            reg = m.group(1).strip()
            part = part[:m.start()] + part[m.end():]
        part = re.sub(r"<[^>]+>", "", strip_markup(part)).strip(" ,;")
        if part:
            out.append((part, reg))
    return out


def cell_value(raw):
    """Drop a leading attribute block ('data-sort-value=x |')."""
    depth = 0
    for i, c in enumerate(raw):
        if raw.startswith("[[", i) or raw.startswith("{{", i):
            depth += 1
        elif raw.startswith("]]", i) or raw.startswith("}}", i):
            depth -= 1
        elif c == "|" and depth == 0 and not raw.startswith("||", i):
            head = raw[:i]
            if "=" in head and "[[" not in head and "{{" not in head:
                return raw[i + 1:]
            return raw
    return raw


def tables(text):
    for m in re.finditer(r"^\{\|(.*?)^\|\}", text, re.M | re.S):
        yield m.group(0)


def rows(table):
    for chunk in re.split(r"^\|-.*$", table, flags=re.M):
        cells, header = [], []
        for line in chunk.split("\n"):
            if line.startswith("{|") or line.startswith("|}") or line.startswith("|+"):
                continue
            if line.startswith("!"):
                header += [h.strip() for h in re.split(r"!!", line[1:])]
            elif line.startswith("|"):
                cells += [cell_value(c.strip()) for c in re.split(r"\|\|", line[1:])]
            elif cells:
                cells[-1] += "\n" + line
        yield header, cells


def columns(header_rows):
    """Map column index -> role from the table's header rows."""
    names = []
    for h in header_rows:
        for c in h:
            c = cell_value(c)
            c = re.sub(r"<ref.*", "", c, flags=re.S)
            c = re.sub(r"<[^>]+>", "", c).strip().lower()
            names.append(c)
    roles = []
    for n in names:
        if n.startswith("title"): roles.append("title")
        elif n.startswith("developer"): roles.append("developer")
        elif n.startswith("publisher"): roles.append("publisher")
        elif n.startswith("first released"): roles.append("first")
        elif n.startswith("release date") and any(x in names for x in ("jp", "na", "pal")): continue
        elif n.startswith("release date") or n == "year": roles.append("ANY")
        elif n in ("jp", "na", "pal"): roles.append(n.upper())
        elif n.startswith("country"): roles.append("country")
        else: roles.append("other")
    return roles


def parse(text, default_region=None):
    games = []
    for table in tables(text):
        if "unreleased" in table[:200]:
            continue
        hdr, roles = [], None
        for header, cells in rows(table):
            if header:
                hdr.append(header)
                continue
            if not cells:
                continue
            if roles is None:
                roles = columns(hdr)
                if "title" not in roles:
                    break
            g = {"titles": [], "dates": {}, "developer": [], "publisher": []}
            for role, cell in zip(roles, cells):
                if role == "title":
                    g["titles"] = split_regioned(cell)
                elif role in ("developer", "publisher"):
                    g[role] = split_regioned(cell)
                elif role in ("JP", "NA", "PAL", "ANY"):
                    d = parse_date(cell)
                    if d:
                        g["dates"][role] = d
            if default_region and "ANY" in g["dates"]:
                g["dates"].setdefault(default_region, g["dates"]["ANY"])
            if g["titles"]:
                games.append(g)
    return games


def regions_for(nointro_name):
    """Which Wikipedia date columns apply to a No-Intro region tag."""
    m = re.search(r"\(([^)]*)\)", nointro_name)
    tag = m.group(1) if m else ""
    out = []
    for part in tag.split(","):
        p = part.strip()
        if p == "Japan": out.append("JP")
        elif p in ("USA", "Canada"): out.append("NA")
        elif p in ("Europe", "Australia", "UK", "Germany", "France", "Spain", "Italy", "Sweden",
                   "Netherlands", "Scandinavia"): out.append("PAL")
        elif p == "World": out += ["JP", "NA", "PAL"]
    return out


def pick_region(values, regions):
    """values: [(name, 'JP' / 'NA/PAL' / None)] -> best name for these regions."""
    if not values:
        return ""
    for name, reg in values:
        if reg and any(r in reg for r in regions):
            return name
    for name, reg in values:
        if not reg:
            return name
    return values[0][0]

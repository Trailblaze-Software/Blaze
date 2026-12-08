#!/usr/bin/env python3
"""Check the bundled ISOM 2017-2 and ISSprOM 2019-2 sets against their Revision 6
(January 2024) and the IOF Printing and Colour Definitions Revision 4.

    python3 scripts/omapper/check_symbol_sets.py [assets/omapper]

The sets in assets/omapper are edited directly, in Mapper or as XML: run this
after every change. Each check cites the errata row (ISOM pp. 41-43), section
3.8 drawing or spec text it verifies. The descriptions are compared with the
spec PDFs, which are downloaded once (to scripts/omapper/.cache) and read with
pdftotext. Exit status 1 if any check fails."""

from __future__ import annotations

import functools
import hashlib
import html
import math
import re
import subprocess
import sys
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

NS = "{http://openorienteering.org/apps/mapper/xml/v2}"


# --------------------------------------------------------------------------
# The specs (Revision 6), whose text the symbol descriptions must match. The
# IOF site refuses scripted downloads; these are Orienteering Austria's copies,
# pinned by checksum. Reading them needs pdftotext (poppler-utils). The colour
# definitions (read by pcd_table) are the IOF's InDesign export of Revision 4
# as mirrored by o-maps.spb.ru.
# --------------------------------------------------------------------------
SPEC_PDFS = {
    "ISOM": (
        "https://www.orienteeringaustria.at/wp-content/uploads/2025/01/" "IOF-ISOM-2017-2-Revision-6-January-2024.pdf",
        "8766dae234e991e8f7c1a92b07d2fb40ca60a8bf8c209cbf6720eb39b54ec3f2",
    ),
    "ISSprOM": (
        "https://www.orienteeringaustria.at/wp-content/uploads/2025/01/"
        "IOF-ISSprOM-2019-2-Revision-6-January-2024.pdf",
        "2c811fbba178f26b1c117f79cf0b32d648e40cf28f9d24451fb65cf0abcf59bb",
    ),
    "PCD": (  # IOF Map Specifications - Printing and Colour Definitions, Revision 4 (September 2024)
        "https://o-maps.spb.ru/rules/iof_printing_rev_4_2024_omaps.pdf",
        "67527e94c967ee7776ed28626ebb0a40345ea5834a4985d2fc12ed9f3b936abd",
    ),
}


def fetch_spec(which: str, cache: Path) -> Path:
    url, sha256 = SPEC_PDFS[which]
    dest = cache / "specs" / url.rsplit("/", 1)[1]
    if not dest.exists():
        dest.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(url) as r:
            dest.write_bytes(r.read())
    if hashlib.sha256(dest.read_bytes()).hexdigest() != sha256:
        raise ValueError(f"{dest}: not the pinned {which} PDF")
    return dest


# "308 Marsh (A)" in 12.7 pt (text 12.5 pt); ISSprOM's 715 lacks the "(P)".
SPEC_HEADING = re.compile(r"^(\d{3}(?:\.\d+)?)\s+([A-Z].*?)\s*(?:\(([PLAT](?:,\s*[PLAT])*)\))?$")
SECTION_HEADING = re.compile(r"^\d+(\.\d+)*\.? +[A-Z]")  # 3.4 Vegetation


def spec_texts(pdf: Path) -> dict[str, tuple[str, str]]:
    """{code: (name, text)} of every symbol entry of an IOF spec: the body text
    in the right-hand column under its heading, up to the next heading, without
    the drawing's labels (smaller type, left of the column) or the "Colour:" line.
    Paragraphs are separated by newlines."""
    return {
        code: (name, "\n".join(x for x in (re.sub(r"\s*Colour:.*$", "", x) for x in paras) if x))
        for code, (name, paras) in _spec_entries(pdf).items()
    }


def spec_colours(pdf: Path) -> dict[str, str | None]:
    """{code: the text of its "Colour:" line, e.g. "brown." or None} of an IOF spec."""
    out = {}
    for code, (_, paras) in _spec_entries(pdf).items():
        m = re.search(r"Colour:\s*(.*)$", " ".join(paras))
        out[code] = m.group(1).strip() if m else None
    return out


@functools.cache
def _spec_entries(pdf: Path) -> dict[str, tuple[str, list[str]]]:
    """{code: (name, paragraphs)} for spec_texts and spec_colours."""
    try:
        out = subprocess.run(["pdftotext", "-bbox", str(pdf), "-"], capture_output=True, text=True, check=True).stdout
    except FileNotFoundError:
        raise SystemExit("pdftotext not found: install poppler-utils") from None
    found: dict[str, tuple[str, list[tuple[str, bool]]]] = {}
    cur = None
    for page in re.finditer(r'<page width="([\d.]+)" height="([\d.]+)">(.*?)</page>', out, re.S):
        width = float(page.group(1))
        words = [
            (float(a), float(b), float(c), float(d), html.unescape(w))
            for a, b, c, d, w in re.findall(
                r'xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)">([^<]*)<', page.group(3)
            )
        ]
        # Section headings ("3.2 Rock and boulders", 14 pt) start in the left
        # margin and end the symbol before them.
        big = sorted(w for w in words if w[3] - w[1] > 13.5)
        breaks = [
            w[1]
            for w in big
            if w[0] < width * 0.25 and SECTION_HEADING.match(" ".join(x[4] for x in big if abs(x[1] - w[1]) < 1.5))
        ]
        # Body text is 12.5 pt high (labels 9.8, section headings 14.2) and right
        # of the drawings.
        words = [w for w in words if 11 < w[3] - w[1] < 13.5 and w[0] > width * 0.25]

        def lines_of(ws):
            lines: list[list[tuple[float, float, float, float, str]]] = []
            for w in sorted(ws, key=lambda w: (w[1], w[0])):
                for line in lines:
                    if abs(line[0][1] - w[1]) < 1.5:  # cross-references in italics sit 0.3 pt lower
                        line.append(w)
                        break
                else:
                    lines.append([w])
            return [
                (
                    ln[0][1],
                    min(w[0] for w in ln),
                    max(w[2] for w in ln),
                    " ".join(w[4] for w in sorted(ln)),
                    max(w[3] - w[1] for w in ln),
                )
                for ln in lines
            ]

        lines = lines_of(words)
        if not lines:
            cur = None if breaks else cur
            continue
        starts = [round(x0) for _, x0, _, _, _ in lines]
        col = max(set(starts), key=starts.count) - 1  # the text column: where most lines start
        lines = lines_of([w for w in words if w[0] >= col])  # without big labels left of it
        right = max(x1 for _, _, x1, _, _ in lines)
        for y, x0, x1, text, height in lines:
            if any(b < y for b in breaks):
                breaks = [b for b in breaks if b >= y]
                cur = None
            if x0 > col + 25 or re.fullmatch(r"\d+", text):  # off the column; page number
                continue
            m = SPEC_HEADING.match(text)
            if m and (m.group(3) or height > 12.65):
                cur = None if m.group(1) in found else m.group(1)
                if cur:
                    found[cur] = (m.group(2), [])
            elif SECTION_HEADING.match(text):
                cur = None
            elif cur:
                found[cur][1].append((text, x1 < right - 15))  # a short line may end a paragraph
        if breaks:  # a section starts below the last line of text
            cur = None
    res: dict[str, tuple[str, list[str]]] = {}
    for code, (name, lines_) in found.items():
        paras, p = [], ""
        for text, short in lines_:
            if text.startswith("•") and p:
                paras.append(p)
                p = ""
            if p.endswith("-") and p[-2:-1].isalpha() and text[:1].islower():
                p = p[:-1] + text  # hyphenated word
            else:
                p = f"{p} {text}".strip()
            if short and p.endswith((".", ":")):
                paras.append(p)
                p = ""
        paras.append(p)
        res[code] = (name, paras)
    return res


def _norm(t: str) -> str:
    return re.sub(r"[^a-z0-9]", "", t.lower())


def sentences(t: str) -> list[str]:
    return [s for s in re.split(r"(?<=[.!?\]])\s+(?=[A-Z\[<•-])", " ".join(t.split())) if _norm(s)]


# Mapper's notes on using a symbol: kept in the descriptions, though not spec text.
USAGE_NOTE = re.compile(r"^(<b>)?(Use this symbol|Note:|\[Editors? note)")


SPEC_COLUMNS = ("ISOM", "ISSprOM", "ISSkiOM", "ISMTBOM")


def pcd_table(pdf: Path) -> dict[str, list[tuple[str, tuple[float, ...]]]]:
    """Section 6 "Colour order" of IOF Printing and Colour Definitions: {spec column:
    [(colour name, CMYK)] in the table's order} for the colours ticked in it."""
    out = subprocess.run(["pdftotext", "-bbox", str(pdf), "-"], capture_output=True, text=True, check=True).stdout
    table: dict[str, list[tuple[str, tuple[float, ...]]]] = {k: [] for k in SPEC_COLUMNS}
    for page in re.findall(r"<page [^>]*>(.*?)</page>", out, re.S):
        words = [
            (float(x0), float(y0), float(x1), html.unescape(w))
            for x0, y0, x1, w in re.findall(
                r'xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="[\d.]+">([^<]*)<', page
            )
        ]
        heads = {w: (x0 + x1) / 2 for x0, _, x1, w in words if w in SPEC_COLUMNS}
        c_col = [x0 for x0, _, _, w in words if w == "C"]
        if len(heads) < len(SPEC_COLUMNS) or not c_col:
            continue
        rows: list[list[tuple[float, float, float, str]]] = []
        for w in sorted(words, key=lambda w: (w[1], w[0])):
            row = next((r for r in rows if abs(r[0][1] - w[1]) < 2), None)
            row.append(w) if row else rows.append([w])
        for row in rows:
            name = " ".join(w for x0, _, x1, w in sorted(row) if x1 < c_col[0] - 2)
            cmyk = [w for x0, _, _, w in sorted(row) if c_col[0] - 10 < x0 < min(heads.values()) - 10]
            ticks = [x0 for x0, _, _, w in row if w == "ü"]  # Wingdings check mark
            if len(cmyk) != 4 or not all(v.isdigit() for v in cmyk):
                continue
            for x in ticks:
                col = min(heads, key=lambda k: abs(heads[k] - x))
                table[col].append((name.replace("levles", "levels"), tuple(float(v) for v in cmyk)))
    if min(len(v) for v in table.values()) < 10:
        raise SystemExit(f"{pdf}: colour order table not found")
    return table


ISOM_SYMBOLS = {  # code: (name, type), every symbol heading of ISOM 2017-2 Rev 6 (pp. 14-39)
    "101": ("Contour", "L"),
    "102": ("Index contour", "L, T"),
    "103": ("Form line", "L"),
    "104": ("Earth bank", "L"),
    "105.1": ("Earth wall", "L"),
    "105.2": ("Retaining earth wall", "L"),
    "106": ("Ruined earth wall", "L"),
    "107": ("Erosion gully", "L"),
    "108": ("Small erosion gully", "L"),
    "109": ("Small knoll", "P"),
    "110": ("Small elongated knoll", "P"),
    "111": ("Small depression", "P"),
    "112": ("Pit", "P"),
    "113": ("Broken ground", "A"),
    "114": ("Very broken ground", "A"),
    "115": ("Prominent landform feature", "P"),
    "201": ("Impassable cliff", "L"),
    "202": ("Cliff", "L"),
    "203.1": ("Rocky pit or cave", "P"),
    "203.2": ("Dangerous pit", "P"),
    "204": ("Boulder", "P"),
    "205": ("Large boulder", "P"),
    "206": ("Gigantic boulder or rock pillar", "A"),
    "207": ("Boulder cluster", "P"),
    "208": ("Boulder field", "A"),
    "209": ("Dense boulder field", "A"),
    "210": ("Stony ground, slow running", "A"),
    "211": ("Stony ground, walk", "A"),
    "212": ("Stony ground, fight", "A"),
    "213": ("Sandy ground", "A"),
    "214": ("Bare rock", "A"),
    "215": ("Trench", "L"),
    "301": ("Uncrossable body of water", "A"),
    "302": ("Shallow body of water", "A"),
    "303": ("Waterhole", "P"),
    "304": ("Crossable watercourse", "L"),
    "305": ("Small crossable watercourse", "L"),
    "306": ("Minor/seasonal water channel", "L"),
    "307": ("Uncrossable marsh", "A"),
    "308": ("Marsh", "A"),
    "309": ("Narrow marsh", "L"),
    "310": ("Indistinct marsh", "A"),
    "311": ("Well, fountain or water tank", "P"),
    "312": ("Spring", "P"),
    "313": ("Prominent water feature", "P"),
    "401": ("Open land", "A"),
    "402": ("Open land with scattered trees", "A"),
    "403": ("Rough open land", "A"),
    "404": ("Rough open land with scattered trees", "A"),
    "405": ("Forest", "A"),
    "406": ("Vegetation: slow running", "A"),
    "407": ("Vegetation, slow running, good visibility", "A"),
    "408": ("Vegetation: walk", "A"),
    "409": ("Vegetation: walk, good visibility", "A"),
    "410": ("Vegetation: fight", "A"),
    "412": ("Cultivated land", "A"),
    "413": ("Orchard", "A"),
    "414": ("Vineyard or similar", "A"),
    "415": ("Distinct cultivation boundary", "L"),
    "416": ("Distinct vegetation boundary", "L"),
    "417": ("Prominent large tree", "P"),
    "418": ("Prominent bush or tree", "P"),
    "419": ("Prominent vegetation feature", "P"),
    "501": ("Paved area", "A"),
    "502": ("Wide road", "L"),
    "503": ("Road", "L"),
    "504": ("Vehicle track", "L"),
    "505": ("Footpath", "L"),
    "506": ("Small footpath", "L"),
    "507": ("Less distinct small footpath", "L"),
    "508": ("Narrow ride or linear trace through the terrain", "L"),
    "509": ("Railway", "L"),
    "510": ("Power line, cableway or skilift", "L, P"),
    "511": ("Major power line", "L, P"),
    "512": ("Bridge / tunnel", "L, P"),
    "513.1": ("Wall", "L"),
    "513.2": ("Retaining wall", "L"),
    "514": ("Ruined wall", "L"),
    "515": ("Impassable wall", "L"),
    "516": ("Fence", "L"),
    "517": ("Ruined fence", "L"),
    "518": ("Impassable fence", "L"),
    "519": ("Crossing point", "P"),
    "520": ("Area that shall not be entered", "A"),
    "521": ("Building", "A"),
    "522": ("Canopy", "A"),
    "523": ("Ruin", "L"),
    "524": ("High tower", "P"),
    "525": ("Small tower", "P"),
    "526": ("Cairn", "P"),
    "527": ("Fodder rack", "P"),
    "528": ("Prominent line feature", "L"),
    "529": ("Prominent uncrossable line feature", "L"),
    "530": ("Prominent man-made feature - ring", "P"),
    "531": ("Prominent man-made feature - x", "P"),
    "532": ("Stairway", "L"),
    "601": ("Magnetic north line", "L"),
    "602": ("Registration mark", "P"),
    "603": ("Spot height", "P, T"),
    "701": ("Start", "P"),
    "702": ("Map issue point", "P"),
    "703": ("Control point", "P"),
    "704": ("Control number", "T"),
    "705": ("Course line", "L"),
    "706": ("Finish", "P"),
    "707": ("Marked route", "L"),
    "708": ("Out-of-bounds boundary", "L"),
    "709": ("Out-of-bounds area", "A"),
    "710": ("Crossing point", "L"),
    "711": ("Out-of-bounds route", "L"),
    "712": ("First aid post", "P"),
    "713": ("Refreshment point", "P"),
    "715": ("Continuing point after map exchange", "P"),
}


ISSPROM_SYMBOLS = {  # code: (name, type), every symbol heading of ISSprOM 2019-2 Rev 6 (pp. 8-29)
    "101": ("Contour", "L"),
    "102": ("Index contour", "L, T"),
    "103": ("Form line", "L"),
    "104": ("Earth bank", "L"),
    "105.1": ("Small earth wall", "L"),
    "105.2": ("Retaining earth wall seen only from one side", "L"),
    "107": ("Erosion gully", "L"),
    "108": ("Small erosion gully", "L"),
    "109": ("Small knoll", "P"),
    "110": ("Small elongated knoll", "P"),
    "111": ("Small depression", "P"),
    "112": ("Pit or hole", "P"),
    "113": ("Broken ground", "A"),
    "115": ("Prominent landform feature", "P"),
    "201": ("Uncrossable cliff", "L"),
    "202": ("Passable rock face", "L"),
    "203": ("Rocky pit or cave", "P"),
    "204": ("Boulder", "P"),
    "205": ("Large boulder", "P"),
    "206": ("Gigantic boulder or rock pillar", "A"),
    "207": ("Boulder cluster", "P"),
    "208": ("Boulder field", "A"),
    "210": ("Stony ground", "A"),
    "213": ("Open sandy ground", "A"),
    "214": ("Bare rock", "A"),
    "301": ("Uncrossable body of water", "A"),
    "302": ("Shallow body of water", "A"),
    "303": ("Waterhole", "P"),
    "305": ("Small crossable watercourse", "L"),
    "306": ("Minor / seasonal watercourse", "L"),
    "307": ("Uncrossable marsh", "A"),
    "308": ("Marsh", "A"),
    "309": ("Narrow marsh", "L"),
    "310": ("Indistinct marsh", "A"),
    "311": ("Small fountain or well", "P"),
    "312": ("Spring", "P"),
    "313": ("Prominent water feature", "P"),
    "401": ("Open land", "A"),
    "402": ("Open land with scattered trees", "A"),
    "403": ("Rough open land", "A"),
    "404": ("Rough open land with scattered trees", "A"),
    "405": ("Forest", "A"),
    "406": ("Vegetation: slow running", "A"),
    "407": ("Vegetation: slow running, good visibility", "A"),
    "408": ("Vegetation: walk", "A"),
    "409": ("Vegetation: walk, good visibility", "A"),
    "410": ("Vegetation: fight", "A"),
    "411": ("Uncrossable vegetation", "A"),
    "412": ("Cultivated land", "A"),
    "413": ("Orchard", "A"),
    "414": ("Vineyard or similar", "A"),
    "415": ("Distinct cultivation boundary", "L"),
    "416": ("Distinct vegetation boundary", "L"),
    "417": ("Prominent large tree", "P"),
    "418": ("Prominent bush or small tree", "P"),
    "419": ("Prominent vegetation feature", "P"),
    "501": ("Paved area", "A"),
    "501.1": ("Step or edge of paved area", "L"),
    "501.2": ("Step or edge of paved area at lower level", "L"),
    "501.3": ("Paved area with scattered trees", "A"),
    "505": ("Unpaved footpath or track", "L"),
    "506": ("Small unpaved footpath or track", "L"),
    "507": ("Less distinct small path", "L"),
    "508": ("Narrow ride", "L"),
    "509.1": ("Railway", "L"),
    "509.2": ("Tramway", "L"),
    "510": ("Power line, cableway or ski lift", "L"),
    "511": ("Major power line", "L"),
    "512.1": ("Bridge or tunnel entrance", "L"),
    "512.2": ("Underpass or tunnel", "L"),
    "512.3": ("Area runnable at lower level", "A"),
    "513.1": ("Passable wall", "L"),
    "513.2": ("Passable retaining wall", "L"),
    "515": ("Uncrossable wall", "L"),
    "516": ("Passable fence or railing", "L"),
    "518": ("Uncrossable fence or railing", "L"),
    "519": ("Crossing point (optional)", "P"),
    "520": ("Area that shall not be entered", "A"),
    "521": ("Building", "A"),
    "522": ("Canopy", "A"),
    "522.1": ("Pillar", "P"),
    "524": ("High tower", "P"),
    "525": ("Small tower", "P"),
    "526": ("Cairn, memorial, sculpture, small monument or boundary stone", "P"),
    "527": ("Fodder rack", "P"),
    "528": ("Prominent line feature", "L"),
    "529": ("Prominent uncrossable line feature", "L"),
    "530": ("Prominent man-made feature – ring", "P"),
    "531": ("Prominent man-made feature – x", "P"),
    "532": ("Stairway", "L"),
    "533": ("Area with obstacles", "A"),
    "601": ("Magnetic north line", "L"),
    "701": ("Start", "P"),
    "702": ("Map issue point", "P"),
    "703": ("Control point", "P"),
    "704": ("Control number", "T"),
    "705": ("Course line", "L"),
    "706": ("Finish", "P"),
    "707": ("Marked route", "L"),
    "708": ("Out-of-bounds boundary", "L"),
    "709": ("Out-of-bounds area", "A"),
    "710.1": ("Crossing point", "P"),
    "710.2": ("Crossing section", "L"),
    "714": ("Temporary construction or closed area", "A"),
    "715": ("Continuing point after map exchange", "P"),
}


def need(v, what):
    if v is None:
        raise SystemExit(f"not a Mapper symbol set: missing {what}")
    return v


class Set:
    def __init__(self, path):
        self.root = need(ET.parse(path).getroot(), "root")
        colours = need(self.root.find(NS + "colors"), "<colors>")
        self.colours: list[tuple[str, tuple[float, ...]]] = [
            (need(c.get("name"), "colour name"), tuple(round(float(need(c.get(x), x)) * 100, 1) for x in "cmyk"))
            for c in colours.findall(NS + "color")
        ]
        self.syms: dict[str, ET.Element] = {}
        for s in need(self.root.find(f"{NS}barrier/{NS}symbols"), "<symbols>"):
            code = need(s.get("code"), "symbol code")
            if code in self.syms:
                raise SystemExit(f"duplicate symbol code {code} in {path}")
            self.syms[code] = s

    def name(self, code: str) -> str:
        return need(self.syms[code].get("name"), "symbol name")

    def mm(self, v):  # a length in this set -> mm, to the µm
        return round(int(v) / 1000, 3)

    def colour_names(self, code):
        out = set()
        for e in self.syms[code].iter():
            for a in ("color", "inner_color", "outer_color"):
                v = e.get(a)
                if v is not None and int(v) >= 0:
                    out.add(self.colours[int(v)][0])
        return out

    def widths(self, code, tag="line_symbol", attr="line_width"):
        return sorted({self.mm(e.get(attr)) for e in self.syms[code].iter(NS + tag) if e.get(attr)})

    def first(self, code, tag, attr):
        return next(self.syms[code].iter(NS + tag)).get(attr)


def near(a, b, tol=0.0005):  # mm; the sets are in whole µm
    return abs(a - b) <= tol


def _path(obj: ET.Element) -> list[tuple[list[tuple[float, float]], bool]]:
    """An object's coordinates as polylines (Béziers sampled) with a closed flag."""
    cs = need(obj.find(NS + "coords"), "<coords>")
    pts: list[tuple[float, float, int]] = []
    if cs.text and cs.text.strip():
        for p in cs.text.split(";"):
            f = p.split()
            if len(f) >= 2:
                pts.append((int(f[0]), int(f[1]), int(f[2]) if len(f) > 2 else 0))
    else:
        pts = [
            (int(need(c.get("x"), "x")), int(need(c.get("y"), "y")), int(c.get("flags", "0")))
            for c in cs.iter(NS + "coord")
        ]
    out, cur, i = [], [], 0
    while i < len(pts):
        x, y, f = pts[i]
        if not cur or cur[-1] != (x, y):
            cur.append((x, y))
        if f & 1 and i + 3 < len(pts):  # cubic Bézier; its end point may start the next one
            lo, hi = i + 1, i + 4
            (x1, y1, _), (x2, y2, _), (x3, y3, _) = pts[lo:hi]
            for n in range(1, 65):
                t = n / 64
                a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t**3
                cur.append((a * x + b * x1 + c * x2 + d * x3, a * y + b * y1 + c * y2 + d * y3))
            i += 3
            continue
        if f & 16:
            out.append((cur, bool(f & 2)))
            cur = []
        i += 1
    if cur:
        out.append((cur, False))
    return out


def ink_box(s: Set, sym: ET.Element) -> tuple[float, float, float, float]:
    """Exact extent (left, top, right, bottom; mm at the set's base scale, y
    down, from the symbol's origin) of a point symbol's non-white ink: line
    widths, flat/round caps, mitre/round joins (Qt's mitre limit) included."""
    xs: list[float] = []
    ys: list[float] = []

    def add(x, y):
        xs.append(x)
        ys.append(y)

    def disc(x, y, r):
        for dx, dy in ((r, 0), (-r, 0), (0, r), (0, -r)):
            add(x + dx, y + dy)

    def white(c):
        return int(c) < 0 or s.colours[int(c)][0].lower().startswith("white")

    def point(p: ET.Element, ox=0.0, oy=0.0):
        r, w = int(p.get("inner_radius", "0")), int(p.get("outer_width", "0"))
        if not white(p.get("inner_color", "-1")) and r:
            disc(ox, oy, r)
        if not white(p.get("outer_color", "-1")) and w:
            disc(ox, oy, r + w)
        for el in p.findall(NS + "element"):
            sub = need(el.find(NS + "symbol"), "element symbol")[0]
            paths = _path(need(el.find(NS + "object"), "element object"))
            tag = sub.tag.replace(NS, "")
            if tag == "point_symbol":
                point(sub, ox + paths[0][0][0][0], oy + paths[0][0][0][1])
            elif tag == "area_symbol" and not white(sub.get("inner_color", "-1")):
                for pl, _ in paths:
                    for x, y in pl:
                        add(ox + x, oy + y)
            elif tag == "line_symbol" and not white(sub.get("color", "-1")):
                h = int(need(sub.get("line_width"), "line_width")) / 2
                cap, join = sub.get("cap_style", "0"), sub.get("join_style", "1")
                for pl, closed in paths:
                    pl = [(ox + x, oy + y) for x, y in pl]
                    if closed and pl[0] == pl[-1]:
                        pl = pl[:-1]
                    n = len(pl)
                    segs = [(pl[k], pl[(k + 1) % n]) for k in range(n if closed else n - 1)]
                    normals = []
                    for (x0, y0), (x1, y1) in segs:
                        L = math.hypot(x1 - x0, y1 - y0) or 1
                        nx, ny = -(y1 - y0) / L * h, (x1 - x0) / L * h
                        normals.append((nx, ny))
                        for px, py in ((x0, y0), (x1, y1)):
                            add(px + nx, py + ny)
                            add(px - nx, py - ny)
                    ends = [] if closed else [0, n - 1]
                    if cap == "1":  # round
                        for k in ends:
                            disc(*pl[k], h)
                    joints = range(n) if closed else range(1, n - 1)
                    for k in joints:
                        (ax, ay), (bx, by) = normals[k - 1], normals[k % len(normals)]
                        if join == "2":  # round
                            disc(*pl[k], h)
                        elif join == "1":  # mitre, Qt's limit (2 x half width; 60° corners just fit)
                            mx, my = ax + bx, ay + by
                            m = math.hypot(mx, my)
                            if m > 1e-9:
                                cos = m / (2 * h)
                                if 1 / cos <= 2.01:
                                    for sgn in (1, -1):
                                        add(pl[k][0] + sgn * mx / m * h / cos, pl[k][1] + sgn * my / m * h / cos)

    point(need(sym.find(NS + "point_symbol"), "point_symbol"))
    u = 1000
    return (-min(xs) / u, -min(ys) / u, max(xs) / u, max(ys) / u)


def drawn_box(s: Set, c, page: str, code: str, w=None, h=None, top=None, bottom=None, tol=0.002):
    """Check a point symbol against its measured drawing: outer measure (OM)
    width / height, and where the centre of gravity is (top or bottom edge)."""
    if code not in s.syms:
        c(f"{page} {code} present", False)
        return
    left, t, right, b = ink_box(s, s.syms[code])
    got = {"w": right + left, "h": b + t, "top": t, "bottom": b}
    want = {k: v for k, v in (("w", w), ("h", h), ("top", top), ("bottom", bottom)) if v is not None}
    c(
        f"{page} {code} drawing: " + ", ".join(f"{k} {v}" for k, v in want.items()),
        all(near(got[k], v, tol) for k, v in want.items()) and near(left, right),
        {k: round(got[k], 3) for k in want} | {"left/right": (round(left, 3), round(right, 3))},
    )


def common_checks(s: Set, c):
    # Pylons: 510's bar and the mast squares keep their size at bends; 511's bar
    # scales with the bend (as the two lines spread) and overhangs the lines'
    # outer edges by 0.3 mm (OM): ISOM p. 32, ISSprOM p. 22 (drawn at a bend).
    single, double, overhang = [], [], {}
    for k, e in s.syms.items():
        for ls in e.iter(NS + "line_symbol"):
            dash = ls.find(NS + "dash_symbol")
            if dash is None:
                continue
            border = ls.find(f"{NS}borders/{NS}border")
            if border is None:
                if ls.get("scale_dash_symbol") != "false":
                    single.append(k)
                continue
            if ls.get("scale_dash_symbol") == "false":
                double.append(k)
            edge = (
                int(need(ls.get("line_width"), "w")) / 2
                + int(need(border.get("shift"), "shift"))
                + int(need(border.get("width"), "width")) / 2
            )
            for obj in dash.iter(NS + "object"):
                pts = [p for ring, _ in _path(obj) for p in ring]
                if len(pts) == 2 and all(x == 0 for x, _ in pts):
                    overhang[k] = s.mm(max(abs(y) for _, y in pts) - edge)
    c("510 bars, mast squares, 799 controls keep their size at bends", not single, single)
    c("511 bars scale at bends to span both lines", not double, double)
    c("511 bars overhang the lines by 0.3 mm (OM)", overhang and all(near(v, 0.3) for v in overhang.values()), overhang)
    hidden = [k for k, e in s.syms.items() if e.get("is_hidden") == "true"]
    c("no hidden symbols (course symbols shown)", not hidden, hidden)
    uncut = [
        k
        for k, e in s.syms.items()
        if k.startswith(("402", "404"))
        for p in e.iter(NS + "pattern")
        if p.get("no_clipping")
    ]
    c("402/404 dots cut at the area edge (ISSprOM p. 16 drawing)", not uncut, uncut)
    c("no Mapper logo (999)", "999" not in s.syms)
    if "799" in s.syms:  # start and finish as 701 and 706
        st = s.syms["799"].find(f"{NS}line_symbol/{NS}start_symbol/{NS}symbol")
        tri = max(
            (_path(need(e.find(NS + "object"), "object"))[0][0] for e in need(st, "start").iter(NS + "element")),
            key=len,
        )
        xs = [s.mm(x) for x, _ in tri]
        ys = [s.mm(y) for _, y in tri]
        side = max(ys) - min(ys)
        c(
            "799 start triangle as 701 (side CC), centred on the start",
            near(sum(xs[:3]) / 3, 0, 0.003) and (near(side, 6.0, 0.003) or near(side, 7.0, 0.003)),
            (xs, ys),
        )
    c(
        "799 Simple Orienteering Course kept, lower purple",
        "799" in s.syms and s.colour_names("799") == {"Lower purple for course overprint"},
        s.colour_names("799") if "799" in s.syms else "missing",
    )
    in_parts = [o for p in s.root.iter(NS + "parts") for o in p.iter(NS + "object")]
    c("example map emptied", not in_parts, len(in_parts))


# Mapper symbol type -> spec type letters it can carry (16 = combined)
TYPE_LETTERS = {"1": {"P"}, "2": {"L"}, "4": {"A"}, "8": {"T"}, "16": {"A", "L"}}


def coverage_checks(s: Set, spec: dict, c):
    """Every spec symbol is in the set (as its code or Mapper's sub-codes of it,
    e.g. ISOM 601.1-601.4), of the right kind and name; every set symbol is a
    spec symbol or a variant of one."""

    def family(code):
        return [k for k in s.syms if k == code or k.startswith(code + ".")]

    missing = [f"{k} {v[0]}" for k, v in spec.items() if not family(k)]
    c("every spec symbol present", not missing, missing)

    def parent(code):
        parts = code.split(".")
        return next((".".join(parts[:n]) for n in range(len(parts), 0, -1) if ".".join(parts[:n]) in spec), None)

    stray = [k for k in s.syms if parent(k) is None and k != "799"]  # 799: Mapper's quick course
    c("every symbol belongs to a spec symbol", not stray, stray)
    wrong_type = [
        (k, s.syms[k].get("type"), t)
        for k, (_, t) in spec.items()
        if k in s.syms
        and t
        and not TYPE_LETTERS[need(s.syms[k].get("type"), "type")] & {x.strip() for x in t.split(",")}
    ]
    c("spec symbol types (P/L/A/T)", not wrong_type, wrong_type)

    def norm(x):
        return re.sub(r"[^a-z0-9]", "", x.lower().replace("–", "-"))

    wrong = {k: (s.name(k), v) for k, (v, _) in spec.items() if k in s.syms and not norm(s.name(k)).startswith(norm(v))}
    c("spec symbol names", not wrong, wrong)


def description_checks(s: Set, spec: dict, texts: dict) -> list:
    """Descriptions are the spec's own text (Revision 6 PDF): each symbol's
    description ends with its spec entry's text (a variant's with its spec
    symbol's); anything before it is a Mapper usage note or other spec text."""
    R = []
    lost = [k for k in spec if not texts.get(k, ("", ""))[1]]
    R.append(("PDF: text found for every spec symbol", not lost, lost))
    names = {k: (texts[k][0], v[0]) for k, v in spec.items() if k in texts and _norm(texts[k][0]) != _norm(v[0])}
    R.append(("PDF: headings match the symbol table", not names, names))
    everything = _norm(" ".join(text for _, text in texts.values()))
    wrong, extra = [], []
    for code, e in s.syms.items():
        desc = (e.findtext(NS + "description") or "").strip()
        base = code
        while base and base not in texts:
            base = base.rsplit(".", 1)[0] if "." in base else ""
        if not base or not desc:
            continue
        text = texts[base][1]
        if not desc.endswith(text):
            wrong.append(code)
        extra += [
            (code, x)
            for x in sentences(desc[: len(desc) - len(text)])
            if not USAGE_NOTE.match(x) and _norm(x) not in everything
        ]
    R.append(("descriptions are the Rev 6 text", not wrong, wrong))
    R.append(("no other text than usage notes and spec text", not extra, extra))
    return R


def colour_checks(s: Set, pcd, allowed_extra=frozenset()) -> list:
    """The colour table against the IOF one (PCD Rev 4, section 6)."""
    R = []

    def c(row: str, ok: object, detail: object = "") -> None:
        R.append((row, bool(ok), detail))

    names = [n for n, _ in s.colours]
    order = [names.index(n) for n, _ in pcd if n in names]
    c("PCD rev 4: all IOF colours present", all(n in names for n, _ in pcd), [n for n, _ in pcd if n not in names])
    c("PCD rev 4: IOF colours in IOF order", order == sorted(order))
    bad = [
        (n, dict(s.colours)[n], v) for n, v in pcd if n in names and dict(s.colours)[n] != tuple(float(x) for x in v)
    ]
    c("PCD rev 4: CMYK values", not bad, bad)
    extra = [n for n in names if n not in dict(pcd) and n not in allowed_extra]
    c("PCD rev 4: only marked extras besides IOF colours", all("(extra)" in n for n in extra), extra)
    return R


COLOUR_WORD = re.compile(
    r"(upper purple|lower purple|dark green|olive green|purple|white|black|blue|brown|green|yellow)(?:\s+(\d+)\s*%)?"
    r"|(\d+)\s*%"
)


def colour_word(name: str) -> str:
    """A set colour as the spec text names it: "Green 60% area symbols" -> "green 60%"."""
    n = name.lower().replace("black for cultivated", "black 100% for cultivated")
    m = need(COLOUR_WORD.match(n), f"colour {name}")
    word, pct = m.group(1), m.group(2)
    return word if pct in (None, "100") else f"{word} {pct}%"


def statement_words(text: str) -> set[str]:
    """The colours of a "Colour:" line: "blue 100% or 70% for dominant areas" ->
    {"blue", "blue 70%"}; "yellow + green 50%" also allows olive green, its CMYK mix."""
    out, last = set(), None
    for word, pct, bare in COLOUR_WORD.findall(text.lower()):
        if word:
            last = word.split()[-1] if word.endswith("purple") else word
            out.add(word if pct in ("", "100") else f"{word} {pct}%")
            if word.endswith("purple"):
                out.add("purple")
        elif last and bare != "100":
            out.add(f"{last} {bare}%")
    if "purple" in out and not out & {"upper purple", "lower purple"}:
        out |= {"upper purple", "lower purple"}
    if {"yellow", "green 50%"} <= out:
        out.add("olive green")
    return out


# Colours a symbol uses that its "Colour:" line does not list, but its text does.
COLOURS_FROM_TEXT = {
    "ISOM": {
        "301.3": ({"blue 70%"}, "Dominant areas of water may be shown with 70% colour"),
        "406.1": ({"white"}, "a regular pattern of white stripes is left in the screen"),
        "408.1": ({"white"}, "a regular pattern of white / green 30% stripes"),
        "410.1": ({"white"}, "a regular pattern of white / green 30% / green 60% stripes"),
        "508.3": ({"green 30%"}, "Green 30%: slow running"),
        "508.4": ({"green 60%"}, "Green 60%: walk"),
        "520.1": ({"black"}, "bounded by a black boundary line"),
    },
    "ISSprOM": {
        "105.2": ({"brown"}, "no Colour: line in the spec; brown as 105.1"),
        "406.1": ({"white"}, "a regular pattern of white stripes is left in the screen"),
        "408.1": ({"white"}, "a regular pattern of white / green 30% stripes"),
        "410.1": ({"white"}, "a regular pattern of white / green 30% / green 60% stripes"),
        "408.2": ({"green 30%"}, "a regular pattern of white / green 30% stripes"),
        "509.1.3": ({"olive green"}, "the forbidden area ... with symbol Area that shall not be entered (520)"),
        "512.3.1": ({"upper purple"}, "replaced with colour 100% upper purple within striped area"),
        "520.1": ({"black"}, "The area shall always be delineated by a boundary line"),
    },
}


def colour_use_checks(s: Set, statements: dict, from_text: dict) -> list:
    """Every symbol's colours against its spec symbol's "Colour:" line, and the
    IOF colour for its kind: point symbols in the point-symbol colours, lines in
    the road infill and areas in the paved-area brown, the road-outline black for
    roads and paved areas only."""
    R = []
    names = [n for n, _ in s.colours]
    wrong = []
    for code, sym in s.syms.items():
        base = code
        while base and base not in statements:
            base = base.rsplit(".", 1)[0] if "." in base else ""
        if not base:
            continue  # 799, Mapper's own
        allowed = statement_words(statements[base] or "") | from_text.get(code, (set(), ""))[0]
        used = {colour_word(n) for n in s.colour_names(code)}
        if not used <= allowed:
            wrong.append((code, sorted(used - allowed), statements[base]))
    R.append(('colours as the spec\'s "Colour:" line (or text)', not wrong, wrong))

    kind = []
    point_colours = {n for n in names if n.endswith(" point symbols")}
    for code, sym in s.syms.items():
        point = sym.get("type") in ("1", "8")
        for n in s.colour_names(code):
            sibling = any(n != p and n.split()[:2] == p.split()[:2] and n.endswith("symbols") for p in point_colours)
            if point and sibling:
                kind.append((code, n, "point symbol in a line/area colour"))
            if not point and n in point_colours:
                kind.append((code, n, "line/area symbol in a point colour"))
            if n == "Black 100% for road outline" and not code.startswith(("501", "502", "505")):
                kind.append((code, n, "not a road or paved area"))
        for e in sym.iter():
            tag = e.tag.removeprefix(NS)
            own = [e.get(a) for a in ("color", "inner_color")] + [
                b.get("color") for b in e.findall(NS + "borders/" + NS + "border")
            ]
            own += [p.get("color") for p in e.findall(NS + "pattern") if p.get("type") == "1"]
            for v in own:
                n = names[int(v)] if v is not None and int(v) >= 0 else ""
                if tag == "line_symbol" and (
                    n.endswith(" for paved area") or n.endswith("area symbols") and n.startswith("Dark green")
                ):
                    kind.append((code, n, "line in an area colour"))
                if tag == "area_symbol" and (n.endswith(" for road infill") or n == "Dark green line symbols"):
                    kind.append((code, n, "area in a line colour"))
    R.append(("IOF colour for the symbol kind (point/line/area, road/paved area)", not kind, kind))
    return R


def ys(s: Set, code: str) -> list[float]:
    """|y| of every coordinate of a symbol, mm at the spec's scale ([] if missing)."""
    if code not in s.syms:
        return []
    return sorted({round(abs(y) / 1000, 3) for _, y in all_coords(s.syms[code])})


def ticks(s: Set, code: str) -> list[tuple[float, float]]:
    """(angle to the line in degrees, length in mm) of the slanted ticks drawn
    by a line symbol's parts (mid, start, end and dash symbols)."""
    out = []
    for el in s.syms[code].iter(NS + "element"):
        if el.find(f"{NS}symbol/{NS}line_symbol") is None:
            continue
        pts = all_coords(need(el.find(NS + "object"), "object"))
        for a, b in zip(pts, pts[1:]):
            dx, dy = (b[0] - a[0]) / 1000, (b[1] - a[1]) / 1000
            if dx and dy:
                out.append((round(math.degrees(math.atan2(abs(dy), abs(dx))), 1), math.hypot(dx, dy)))
    return out


def checks(s: Set):
    R = []

    def c(row: str, ok: object, detail: object = "") -> None:
        R.append((row, bool(ok), detail))

    def has(code):
        ok = code in s.syms
        c(f"{code} present", ok)
        return ok

    def named(code, name):
        c(
            f"{code} named {name!r}",
            has(code) and s.syms[code].get("name") == name,
            s.syms.get(code, {}).get("name") if code in s.syms else None,
        )

    def width(row, code, w, tag="line_symbol", attr="line_width"):
        c(
            row,
            code in s.syms and any(near(x, w) for x in s.widths(code, tag, attr)),
            s.widths(code, tag, attr) if code in s.syms else "missing",
        )

    def uses(row, code, colour):
        c(row, code in s.syms and colour in s.colour_names(code), s.colour_names(code) if code in s.syms else "missing")

    def only(row, code, colours):
        c(
            row,
            code in s.syms and s.colour_names(code) == set(colours),
            s.colour_names(code) if code in s.syms else "missing",
        )

    # ISOM errata, 20.01.2020
    width("20.01.2020 415 line 0.14 -> 0.10 mm", "415", 0.10)
    only("20.01.2020/2024 214 black 35%", "214", {"Black 35% area symbols"})
    for code in ("701", "703", "704", "705", "706", "708", "710", "712", "713", "715"):
        only(f"3.7 / 2020 {code} lower purple", code, {"Lower purple for course overprint"})
    for code in ("702", "707", "709", "711"):
        only(f"3.7 / 2020 {code} upper purple", code, {"Upper purple for course overprint"})
    # 23.01.2022
    only("23.01.2022 416 green implementation dark green", "416.1", {"Dark green for forest edges"})
    named("513.1", "Wall")
    c("23.01.2022 513 renumbered (no plain 513)", "513" not in s.syms)
    only("23.01.2022 521 large building black 50%", "521.3", {"Black 50% for large buildings"})
    only("521 building black", "521", {"Black 100%"})
    width("23.01.2022 601 blue north line 0.12 mm", "601.3", 0.12)
    width("23.01.2022 601 blue north line pattern 0.12 mm", "601.4", 0.12, "pattern")
    width("23.01.2022 709 cross hatch 0.2 mm", "709", 0.2, "pattern")
    width("23.01.2022 709 cross hatch gap 1.2 mm", "709", 1.2, "pattern", "line_spacing")
    c("23.01.2022 709 minimum 3 x 3 mm", near(s.mm(s.first("709", "area_symbol", "min_area")), 9.0))
    # 16.09.2022
    named("206", "Gigantic boulder or rock pillar")
    c("16.09.2022 206 minimum area 0.3 mm²", near(s.mm(s.first("206", "area_symbol", "min_area")), 0.3))
    # 20.01.2024
    width("20.01.2024 104 line 0.18 -> 0.25 mm", "104", 0.25)
    tags = [
        p.split()[1] for e in s.syms["104"].iter(NS + "coords") for p in (e.text or "").split(";") if len(p.split()) > 1
    ]
    c("3.8 104 tags 0.40 mm beyond the line edge", near(max(abs(int(t)) for t in tags) / 1000, 0.125 + 0.4), tags)
    named("105.1", "Earth wall")
    c("20.01.2024 105 renumbered (no plain 105)", "105" not in s.syms)
    named("105.2", "Retaining earth wall")
    width("3.8 105.2 line 0.18 mm", "105.2", 0.18)
    first_pt = (next(s.syms["105.2"].iter(NS + "coords")).text or "").split(";")[0].split()
    c(
        "3.8 105.2 half dots ø0.45 shifted 0.07, every 1.0 mm",
        near(s.mm(first_pt[0]), 0.225)
        and near(s.mm(first_pt[1]), 0.07)
        and near(s.mm(s.first("105.2", "line_symbol", "segment_length")), 1.0),
        first_pt,
    )
    uses("105.2 brown", "105.2", "Brown 100% line symbols")
    named("203.1", "Rocky pit or cave")
    named("203.2", "Dangerous pit")
    p = next(s.syms["203.2"].iter(NS + "point_symbol"))
    c(
        "p.20 203.2 ring 0.35 mm, OM 0.9 mm",
        near(s.mm(p.get("outer_width")), 0.35)
        and near(2 * s.mm(p.get("inner_radius")) + 2 * s.mm(p.get("outer_width")), 0.9),
    )
    only("p.20 203.2 black and white", "203.2", {"Black 100%", "White over green and brown"})
    width("20.01.2024 301 bank line 0.12 mm", "301.4", 0.12)
    width("20.01.2024 307 outline 0.12 mm", "307.2", 0.12)
    width("20.01.2024 308 minimum graphic 0.12 mm", "308.1", 0.12)
    named("513.2", "Retaining wall")
    width("3.8 513.2 line 0.14 mm", "513.2", 0.14)
    c("20.01.2024 513.2 minimum length 1.4 mm", near(s.mm(s.first("513.2", "line_symbol", "minimum_length")), 1.4))
    for code in ("520.2", "520.3"):
        c(f"20.01.2024 520 alternative graphic removed ({code})", code not in s.syms)
    not_spec = [k for k in ("104.9", "201.2", "201.9", "202.9", "203.9", "411", "502.1") if k in s.syms]
    c("no ISOM2000 / first-edition ISOM 2017 leftovers", not not_spec, not_spec)
    common_checks(s, c)
    only("520 yellow + green 50% (olive green)", "520", {"Olive green"})
    named("715", "Continuing point after map exchange")
    p = next(s.syms["715"].iter(NS + "point_symbol"))
    c(
        "p.39 715 ø5.0 mm (CC), 0.35 mm",
        near(2 * s.mm(p.get("inner_radius")) + s.mm(p.get("outer_width")), 5.0)
        and near(s.mm(p.get("outer_width")), 0.35),
    )
    # Other spec values (ISOM 2017-2 Rev 6 text / omap-rs #15 audit)
    width("410 minimum width 0.25 mm", "410.4", 0.25)
    width("501 bordered with 0.1 mm", "501.2", 0.10)
    only("501 paved area brown 50% (paved area colour)", "501.1", {"Brown 50% for paved area"})
    p = next(s.syms["418"].iter(NS + "point_symbol"))
    c(
        "p.29 418 ø0.6 with 0.2 mm white dot",
        near(s.mm(p.get("inner_radius")), 0.1) and near(s.mm(p.get("outer_width")), 0.2),
    )
    named("508", "Narrow ride or linear trace through the terrain")
    rail = {e.get("color"): e for e in s.syms["509"].iter(NS + "line_symbol")}
    cn = {s.colours[int(need(k, "color"))][0]: e for k, e in rail.items()}
    c(
        "p.32 509 black 0.45 mm under white dashes 0.25 x 1.0 every 2.5 mm",
        set(cn) == {"Black 100%", "White for railroad"}
        and near(s.mm(cn["Black 100%"].get("line_width")), 0.45)
        and near(s.mm(cn["White for railroad"].get("line_width")), 0.25)
        and near(s.mm(cn["White for railroad"].get("dash_length")), 1.0)
        and near(s.mm(cn["White for railroad"].get("break_length")), 1.5)
        and cn["Black 100%"].find(NS + "borders") is None,
        {k: v.attrib.get("line_width") for k, v in cn.items()},
    )
    named("529", "Prominent uncrossable line feature")
    # Vegetation colours (the regression in Mapper PR #2524)
    for code, col in (
        ("405", "White over green and brown"),
        ("406", "Green 30% area symbols"),
        ("408", "Green 60% area symbols"),
        ("410", "Green 100% area symbols"),
        ("401", "Yellow 100% area symbols"),
        ("403", "Yellow 50% area symbols"),
    ):
        only(f"{code} colour", code, {col})
    for code in ("101", "102", "103"):
        only(f"{code} brown line", code, {"Brown 100% line symbols"})
    for code in ("532", "532.1"):
        c(
            f"p.36 {code} stairway black, nothing between the lines",
            s.colour_names(code) == {"Black 100%"} and s.first(code, "line_symbol", "color") == "-1",
            s.colour_names(code),
        )
    coverage_checks(s, ISOM_SYMBOLS, c)
    # Audit fixes (symbol pages)
    for code, mm2 in (
        ("214", 1.0),
        ("405", 0.303),
        ("404", 6.25),
        ("404.1", 6.25),
        ("414.1", 4.0),
        ("522.1", 0.36),
        ("501.1", 1.0),
    ):
        c(f"{code} minimum area {mm2} mm²", near(s.mm(s.first(code, "area_symbol", "min_area")), mm2))
    # 710: 3.0 mm overall = path of at least 1.0 mm + a 1.0 mm curve at each end
    for code, ml in (("215", 1.0), ("711", 6.0), ("710", 1.0)):
        c(f"{code} minimum length {ml} mm", near(s.mm(s.first(code, "line_symbol", "minimum_length")), ml))
    c("501 combined: bounding line 0.1 mm", s.widths("501") == [0.1], s.widths("501"))
    c("704 font Arial", next(s.syms["704"].iter(NS + "font")).get("family") == "Arial")
    c(
        "p.34 523.2 small ruins as a solid 0.16 mm line",
        "523.2" in s.syms
        and s.first("523.2", "line_symbol", "dashed") is None
        and near(s.mm(s.first("523.2", "line_symbol", "line_width")), 0.16),
    )
    for code in ("401.1", "402.2", "402.3"):
        uses(f"{code} yellow 75% option", code, "Yellow 75% area symbols")
    b = s.syms["710"].find(f"{NS}line_symbol/{NS}borders/{NS}border")
    ls = s.syms["710"].find(NS + "line_symbol")
    c(
        "p.38 710 line: two 0.35 mm lines 0.6 mm apart (IM)",
        s.syms["710"].get("type") == "2"
        and b is not None
        and ls is not None
        and near(s.mm(need(b.get("width"), "w")), 0.35)
        and near(
            s.mm(need(ls.get("line_width"), "lw"))
            + 2 * s.mm(need(b.get("shift"), "shift"))
            - s.mm(need(b.get("width"), "w")),
            0.6,
        ),
    )
    caps = {
        code: [ls.get("cap_style", "0") for ls in s.syms[code].iter(NS + "line_symbol")]
        for code in ("201", "201.1", "202", "202.1", "202.2", "202.3")
    }
    c("p.19 202 cliff without tags: round line ends", caps["202"] == ["1"] and caps["202.1"] == ["1"], caps)
    c(
        "p.19 201 and tagged 202: square ends",
        all(v[0] == "0" for k, v in caps.items() if k not in ("202", "202.1")),
        caps,
    )
    for code in ("106", "514", "517"):
        c(
            f"{code} dashes 2.0 mm (CC) with 0.35 mm gaps: 1.65 + 0.35",
            near(s.mm(s.first(code, "line_symbol", "dash_length")), 1.65)
            and near(s.mm(s.first(code, "line_symbol", "break_length")), 0.35),
        )
    # Outer measures and centres of gravity measured on the drawings: 3.8 (10x)
    # and, for course symbols, 3.7 (at 1:15 000). 701's 6.0 mm is centre to
    # centre: 6.0 + 0.35 * sqrt(3) outside.
    for code, kw in (
        ("109", dict(w=0.5, h=0.5)),
        ("110", dict(w=0.4, h=0.8)),
        ("111", dict(w=0.8, bottom=0.197)),
        ("112", dict(w=0.7, h=0.8, bottom=0.498)),
        ("303", dict(w=0.7, h=0.8, bottom=0.498)),
        ("115", dict(w=0.9)),
        ("203.1", dict(w=0.7, h=0.8, bottom=0.489)),
        ("204", dict(w=0.4)),
        ("205", dict(w=0.6)),
        ("207", dict(w=0.8)),
        ("311", dict(w=0.8, h=0.8)),
        ("312", dict(w=0.9, bottom=0.216)),
        ("417", dict(w=0.9, h=0.9)),
        ("418", dict(w=0.6)),
        ("419", dict(w=0.9, h=0.9)),
        ("524", dict(w=1.4, h=1.4)),
        ("525", dict(w=1.0, h=1.0, top=0.308)),
        ("526", dict(w=0.8, h=0.8)),
        ("527", dict(w=0.9, h=0.9, top=0.354)),
        ("530", dict(w=0.8)),
        ("531", dict(w=0.8, h=0.8)),
        ("701", dict(w=6.0 + 0.35 * 3**0.5)),
        ("702", dict(w=2.5, h=0.6)),
        ("703", dict(w=5.35)),
        ("706", dict(w=6.35)),
        ("711.1", dict(w=2.37, tol=0.02)),
        ("712", dict(w=4.0, h=4.0)),
        ("713", dict(w=3.5, h=3.5, bottom=1.879)),
        ("715", dict(w=5.35)),
    ):
        drawn_box(s, c, "3.7/3.8", code, **kw)
    # Audit against the drawings (3.8 at 10x) and text
    for code, line, mm in (("101.1", 0.14, 0.4), ("102.2", 0.25, 0.4), ("103.1", 0.1, 0.4)):
        c(
            f"p.14-15 {code} slope line {mm} mm (OM) beyond the line",
            ys(s, code)[-1:] == [round(line / 2 + mm, 3)],
            ys(s, code),
        )
    c("3.8 202 tags 0.40 mm beyond the 0.25 mm line", set(ys(s, "202.2")) <= {0.0, 0.525}, ys(s, "202.2"))
    c(
        "p.19 202 without tags: min. 0.65 mm (OM), round ends",
        near(s.mm(s.first("202", "line_symbol", "minimum_length")), 0.4)
        and near(max(abs(x) for x, _ in all_coords(s.syms["202.1"])) / 1000, 0.2),
    )
    c("105.1 minimum length 1.4 mm", near(s.mm(s.first("105.1", "line_symbol", "minimum_length")), 1.4))
    for code, angle, line in (("512", 60, 0.18), ("516", 60, 0.14), ("517", 60, 0.14), ("518", 60, 0.25)):
        t = ticks(s, code)
        c(
            f"{code} ticks at {angle}°, 0.4 mm beyond the {line} mm line",
            t
            and all(abs(a - angle) < 0.2 and near(n - line / 2 / math.sin(math.radians(a)), 0.4, 0.003) for a, n in t),
            t,
        )
    c("p.32 512.2 footbridge 1.3 mm (0.5 mm past a 0.3 mm stream)", ys(s, "512.2")[-1:] == [0.65], ys(s, "512.2"))
    width("406 minimum width 0.4 mm (406.2)", "406.2", 0.4)
    width("408 minimum width 0.3 mm (408.3)", "408.3", 0.3)
    for code, mm2 in (("408", 0.49), ("408.1", 0.49), ("408.2", 0.49), ("410", 0.303)) + tuple(
        (k, 0.303) for k in ("410.1", "410.2", "410.3")
    ):
        c(f"{code} minimum area {mm2} mm²", near(s.mm(s.first(code, "area_symbol", "min_area")), mm2))
    return R


def checks_issprom(s: Set):
    R = []

    def c(row: str, ok: object, detail: object = "") -> None:
        R.append((row, bool(ok), detail))

    common_checks(s, c)
    coverage_checks(s, ISSPROM_SYMBOLS, c)
    names = [n for e in s.root.iter(NS + "symbol") if (n := e.get("name"))]  # nested parts too
    junk = [n for n in names if n != n.strip() or re.search(r"\((?:[LAPT])\)?$|\r|&#13;", n)]
    c("no layout leftovers in names", not junk, junk)

    def only(row, code, colours):
        c(
            row,
            code in s.syms and s.colour_names(code) == set(colours),
            s.colour_names(code) if code in s.syms else "missing",
        )

    def width(row, code, w, tag="line_symbol", attr="line_width"):
        c(
            row,
            code in s.syms and any(near(x, w) for x in s.widths(code, tag, attr)),
            s.widths(code, tag, attr) if code in s.syms else "missing",
        )

    def point(code):
        return next(s.syms[code].iter(NS + "point_symbol"))

    # Errata pp. 32-34 (dates as in the table)
    width("01.02.2024 105.1 line 0.27 mm", "105.1", 0.27)
    c(
        "01.02.2024 105.1 dot ø0.7 mm",
        any(near(s.mm(p.get("inner_radius")), 0.35) for p in s.syms["105.1"].iter(NS + "point_symbol")),
    )
    width("01.02.2024 105.2 new, line 0.27 mm", "105.2", 0.27)
    c(
        "01.02.2024 113 dots ø0.3 mm",
        any(near(s.mm(p.get("inner_radius")), 0.15) for p in s.syms["113"].iter(NS + "point_symbol")),
    )
    c(
        "01.02.2024 210 dots ø0.25 mm",
        any(near(s.mm(p.get("inner_radius")), 0.125) for p in s.syms["210"].iter(NS + "point_symbol")),
    )
    only("01.02.2024 214 black 35%", "214", {"Black 35% area symbols"})
    c(
        "01.02.2024 404 dots ø0.7 mm",
        any(near(s.mm(p.get("inner_radius")), 0.35) for p in s.syms["404"].iter(NS + "point_symbol")),
    )
    only("02.01.2022 410 green", "410", {"Green 100% area symbols"})
    width("02.01.2022 410 minimum width 0.25 mm", "410.2", 0.25)
    only("02.01.2022 411 new, dark green", "411", {"Dark green area symbols"})
    width("411 hedge 0.4 mm", "411.1", 0.4)
    width("01.02.2024 415 line 0.10 -> 0.15 mm", "415", 0.15)
    p = point("417")
    c(
        "02.01.2022 417 ø1.2 (white mask 1.4) mm",
        near(2 * s.mm(p.get("inner_radius")) + 2 * s.mm(p.get("outer_width")), 1.2),
    )
    c(
        "02.01.2022 501.2 new (step at lower level)",
        "501.2" in s.syms and s.name("501.2").startswith("Step or edge of paved area at lower level"),
    )
    only("501 light traffic brown 30%", "501", {"Brown 30% for paved area"})
    width("02.01.2022 505 edge lines 0.12 mm", "505", 0.12, "border", "width")
    rail = {s.colours[int(need(e.get("color"), "color"))][0]: e for e in s.syms["509.1"].iter(NS + "line_symbol")}
    c(
        "509.1 railway: black 0.45 mm, white dashes 0.25 x 1.0 / 1.5 mm",
        near(s.mm(rail["Black 100%"].get("line_width")), 0.45)
        and near(s.mm(rail["White for railroad"].get("line_width")), 0.25)
        and near(s.mm(rail["White for railroad"].get("dash_length")), 1.0)
        and near(s.mm(rail["White for railroad"].get("break_length")), 1.5),
    )
    width("01.02.2024 509.2 tramway 0.08 mm", "509.2", 0.08, "border", "width")
    only("01.02.2024 509.2 tramway black 100%", "509.2", {"Black 100%"})
    only("512.3 white stripes", "512.3", {"White stripes for area passable at two levels"})
    only(
        "p.23 512.3 over 709: 100% upper purple in the striped area",
        "512.3.1",
        {"White stripes for area passable at two levels", "Upper purple for course overprint"},
    )
    c("16.09.2022 515 minimum length 1 mm", near(s.mm(s.first("515", "line_symbol", "minimum_length")), 1.0))
    only("02.01.2022 521 large building black 50%", "521.3", {"Black 50% for large buildings"})
    only("01.02.2024 533 new, black 50%", "533", {"Black 50% for large buildings"})
    width("01.02.2024 709 bounding line 0.4 mm", "709.1", 0.4)
    width("02.01.2022 709 cross hatch 0.2 mm", "709", 0.2, "pattern")
    width("01.02.2024 710.1 line 0.5 mm", "710.1", 0.5)
    p = point("715")
    c(
        "p.29 715 ø6.0 mm (CC), 0.35 mm",
        near(2 * s.mm(p.get("inner_radius")) + s.mm(p.get("outer_width")), 6.0)
        and near(s.mm(p.get("outer_width")), 0.35),
    )
    only("715 lower purple", "715", {"Lower purple for course overprint"})
    for code, col in (
        ("405", "White over green and brown"),
        ("406", "Green 30% area symbols"),
        ("408", "Green 60% area symbols"),
        ("401", "Yellow 100% area symbols"),
        ("403", "Yellow 50% area symbols"),
        ("101", "Brown 100%"),
    ):
        only(f"{code} colour", code, {col})

    # Audit fixes (symbol pages)
    def cc(code, idx=0):  # course circle diameter, centre to centre
        p = list(s.syms[code].iter(NS + "point_symbol"))[idx]
        return 2 * s.mm(p.get("inner_radius")) + s.mm(p.get("outer_width"))

    c("p.28 703 ø6.0 mm (CC)", near(cc("703"), 6.0), cc("703"))
    c("p.28 706 ø5.0 / ø7.0 mm (CC)", sorted([round(cc("706", 0), 3), round(cc("706", 1), 3)]) == [5.0, 7.0])
    c("p.28 707 dashes 2.0 / 0.5 mm", near(s.mm(s.first("707", "line_symbol", "break_length")), 0.5))
    c("01.02.2024 513.2 minimum length 1.4 mm", near(s.mm(s.first("513.2", "line_symbol", "minimum_length")), 1.4))
    width("p.15 310 lines 0.12 mm", "310", 0.12)
    only("302 outline in line colour", "302.1", {"Blue 100% point and line symbols"})
    for code, mm2 in (
        ("206", 0.75),
        ("301.3", 0.5),
        ("301.4", 0.5),
        ("402", 6.25),
        ("404", 6.25),
        ("501.3", 6.25),
        ("405", 0.3),
        ("414", 4.0),
        ("414.1", 4.0),
        ("520", 0.25),
    ):
        c(f"{code} minimum area {mm2} mm²", near(s.mm(s.first(code, "area_symbol", "min_area")), mm2))
    c(
        "714 minimum area 0.25 mm²",
        any(near(s.mm(e.get("min_area")), 0.25) for e in s.syms["714"].iter(NS + "area_symbol")),
    )
    c("510 minimum length 3.75 mm", near(s.mm(s.first("510", "line_symbol", "minimum_length")), 3.75))
    c(
        "207.1 enlarged 120%",
        "207.1" in s.syms
        and near(
            s.mm(s.first("207.1", "point_symbol", "inner_radius")),
            1.2 * s.mm(s.first("207", "point_symbol", "inner_radius")),
        ),
    )
    b = s.syms["710.2"].find(f"{NS}line_symbol/{NS}borders/{NS}border")
    ls = s.syms["710.2"].find(NS + "line_symbol")
    c(
        "p.29 710.2 two 0.35 mm lines 1.5 mm apart (CC), upper purple",
        b is not None
        and ls is not None
        and near(s.mm(need(b.get("width"), "w")), 0.35)
        and near(s.mm(need(ls.get("line_width"), "lw")) + 2 * s.mm(need(b.get("shift"), "s")), 1.5)
        and s.colour_names("710.2") == {"Upper purple for course overprint"},
    )
    only("p.18 408.2 walk with green 30% stripes", "408.2", {"Green 30% area symbols", "Green 60% area symbols"})
    only("410.3 slow running stripes (green 30%)", "410.3", {"Green 30% area symbols", "Green 100% area symbols"})
    only("410.4 walk stripes (green 60%)", "410.4", {"Green 60% area symbols", "Green 100% area symbols"})
    only("401.1 yellow 75% option", "401.1", {"Yellow 75% area symbols"})
    for code in ("532", "532.1", "532.8", "532.9"):
        c(
            f"p.27 {code} stairway black, nothing between the lines",
            s.colour_names(code) == {"Black 100%"} and s.first(code, "line_symbol", "color") == "-1",
            s.colour_names(code),
        )
    # 202: "For passable rock faces shown without tags the end of the line must be
    # rounded" (p. 12); 201 and tagged 202 square.
    caps = {code: s.first(code, "line_symbol", "cap_style") for code in ("201", "202", "202.1", "202.3")}
    c("p.12 202 rock face without tags: round ends", caps["202.1"] == "1" and caps["202.3"] == "1", caps)
    c("p.11-12 201, 202 with tags: square ends", all(caps[k] == "0" for k in ("201", "202")), caps)
    c("202.4 flat-ended top line removed (202.1 for rock faces without tags)", "202.4" not in s.syms)
    only("p.22 512.1.1 single bridge triangle, black", "512.1.1", {"Black 100%"})
    c(
        "512.1.1 is a rotatable point",
        "512.1.1" in s.syms
        and s.syms["512.1.1"].get("type") == "1"
        and s.first("512.1.1", "point_symbol", "rotatable") == "true",
    )
    drawn_box(s, c, "4.8", "512.1.1", w=0.7, h=0.606, top=0.606, bottom=0.0)  # equilateral, sides 0.7
    # Outer measures and centres of gravity measured on the drawings: 4.8 (10x)
    # and, for course symbols, 4.7 (at 1:4 000). 701's 7.0 mm is centre to
    # centre. 527's box is the centre lines (arm ends 1.5 mm apart, apex to stem
    # end 1.5 mm), centre 0.59 mm below the apex.
    for code, kw in (
        ("109", dict(w=0.75, h=0.75)),
        ("110", dict(w=0.6, h=1.2)),
        ("111", dict(w=1.2, bottom=0.296)),
        ("312", dict(w=1.2, bottom=0.296)),
        ("112", dict(w=1.1, h=1.25, bottom=0.778)),
        ("203", dict(w=1.1, h=1.25, bottom=0.778)),
        ("303", dict(w=1.1, h=1.25, bottom=0.778)),
        ("115", dict(w=1.35)),
        ("204", dict(w=0.6)),
        ("205", dict(w=0.9)),
        ("207", dict(w=1.2)),
        ("311", dict(w=0.9, h=0.9)),
        ("417", dict(w=1.2, h=1.2)),
        ("418", dict(w=0.8)),
        ("419", dict(w=1.2, h=1.2)),
        ("524", dict(w=2.1, h=2.1)),
        ("525", dict(w=1.5, h=1.5, top=0.462)),
        ("526", dict(w=1.0, h=1.0)),
        ("527", dict(w=1.5 + 0.22 * 0.5, top=0.59 + 0.11 / 0.866, bottom=0.91)),
        ("530", dict(w=1.0)),
        ("531", dict(w=1.2, h=1.2)),
        ("701", dict(w=7.0 + 0.35 * 3**0.5)),
        ("702", dict(w=2.5, h=0.6)),
        ("703", dict(w=6.35)),
        ("706", dict(w=7.35)),
        ("715", dict(w=6.35)),
    ):
        drawn_box(s, c, "4.7/4.8", code, **kw)
    # Audit against the drawings (4.8 at 10x) and text
    p = next(s.syms["105.1.1"].iter(NS + "point_symbol"))
    c(
        "105.1.1 minimum size: ø0.7 dot, 0.27 mm line (as 105.1)",
        any(e.get("inner_radius") == "350" for e in s.syms["105.1.1"].iter(NS + "point_symbol"))
        and s.widths("105.1.1") == [0.27],
        (p.get("inner_radius"), s.widths("105.1.1")),
    )
    c("107.1 0.37 mm wide (as 107)", max(abs(x) for x, _ in all_coords(s.syms["107.1"])) == 185)
    c("202.1 minimum 1.1 mm (OM) with round ends", near(s.mm(s.first("202.1", "line_symbol", "minimum_length")), 0.8))
    for code, fill in (("408.1", "Green 60% area symbols"), ("410.1", "Green 100% area symbols")):
        a = s.syms[code].find(NS + "area_symbol")
        stripes = need(a, "area").find(NS + "pattern")
        c(
            f"{code} white 0.4 mm stripes over the screen",
            s.colours[int(need(need(a, "area").get("inner_color"), "fill"))][0] == fill
            and stripes is not None
            and s.colours[int(need(stripes.get("color"), "c"))][0] == "White over green and brown"
            and near(s.mm(need(stripes.get("line_width"), "w")), 0.4),
        )
    for code, mm2 in (("408.1", 0.5), ("408.2", 0.5), ("410.1", 0.3), ("410.3", 0.3), ("410.4", 0.3), ("533", 4.063)):
        c(f"{code} minimum area {mm2} mm²", near(s.mm(s.first(code, "area_symbol", "min_area")), mm2))
    for code in ("414", "414.1"):
        pats = s.syms[code].findall(f"{NS}area_symbol/{NS}pattern")
        c(
            f"p.19 {code} rows offset by half the repeat",
            near(s.mm(need(pats[1].get("offset_along_line"), "o")) * 2, s.mm(need(pats[1].get("point_distance"), "d"))),
        )
    for code in ("501.4", "501.4.4"):
        width(f"501 minimum width 0.35 mm (IM): {code}", code, 0.35)
    for code in ("512.1", "512.1.1"):
        pts = sorted({(x, y) for x, y in all_coords(s.syms[code])})
        sides = sorted(round(math.dist(pts[i], pts[(i + 1) % 3]) / 1000, 3) for i in range(3)) if len(pts) == 3 else pts
        c(f"4.8 {code} equilateral triangles, sides 0.7 mm", sides == [0.7, 0.7, 0.7], sides)
    c(
        "p.22 512.1 triangles side by side (every 0.7 mm)",
        near(s.mm(s.first("512.1", "line_symbol", "segment_length")), 0.7),
    )
    for code in ("532", "532.1", "532.8", "532.9"):
        ls = need(s.syms[code].find(NS + "line_symbol"), "line")
        b = need(ls.find(f"{NS}borders/{NS}border"), "border")
        c(
            f"{code} stairway: borders inside the named width",
            near(s.mm(need(b.get("shift"), "s")), s.mm(need(b.get("width"), "w")) / 2),
        )
    c("714.1 minimum size 0.5 mm (OM)", max(abs(x) for x, _ in all_coords(s.syms["714.1"])) == 200)
    return R


def all_coords(e: ET.Element) -> list[tuple[int, int]]:
    """Every coordinate under element e (0.001 mm), in either of Mapper's notations."""
    out = []
    for cs in e.iter(NS + "coords"):
        if cs.text and cs.text.strip():
            out += [(int(v.split()[0]), int(v.split()[1])) for v in cs.text.split(";") if v.strip()]
        out += [(int(need(c.get("x"), "x")), int(need(c.get("y"), "y"))) for c in cs.iter(NS + "coord")]
    return out


def pattern_items(s: Set, code: str):
    """(cell width, cell height, [element paths], [their centres in the cell]) of a
    symbol's point pattern, in mm at the spec's scale; a triangle's centre is its centroid."""
    p = next(e for e in s.syms[code].iter(NS + "pattern") if e.get("type") == "2")
    k = 1000
    w, h = int(need(p.get("point_distance"), "dx")) / k, int(need(p.get("line_spacing"), "dy")) / k
    sym = need(p.find(f"{NS}symbol/{NS}point_symbol"), "pattern symbol")
    paths = [[(x / k, y / k) for x, y in all_coords(e)] for e in sym.findall(NS + "element")]
    centres = [(sum(x for x, _ in p[:3]) / len(p[:3]) % w, sum(y for _, y in p[:3]) / len(p[:3]) % h) for p in paths]
    return w, h, paths, centres


NEIGHBOURS = re.compile(r"(maximum|minimum) centre to centre distance between neighbouring \w+ is ([\d.]+) mm")
DENSITY = re.compile(r"Density: ([\d.]+)\s*-\s*([\d.]+) \w+ / mm²")
# Triangle sides (mm) of the boulder field symbols: ISOM p. 21 / 3.8, ISSprOM p. 13 / 4.8.
TRIANGLES = {
    "ISOM": {"208": (0.5, 0.6, 0.8), "208.1": (0.5, 0.6, 0.8), "209": (0.5, 0.6, 0.8)},
    "ISSprOM": {"208": (0.6, 0.72, 0.96), "208.1": (0.6, 0.72, 0.96)},
}


def largest_hole(w: float, h: float, centres: list) -> float:
    """Radius (mm) of the largest empty circle of the tiled centres (in the cell):
    every point of a coarse grid that could be within reach of the maximum, climbed
    uphill. Within 0.003 mm of the exact (Voronoi) value, never above it."""
    pts = [(x + i * w, y + j * h) for x, y in centres for i in (-1, 0, 1) for j in (-1, 0, 1)]

    def gap(px: float, py: float) -> float:
        return min(math.hypot(px - x, py - y) for x, y in pts)

    step = 0.05
    coarse = [
        (gap(i * step, j * step), i * step, j * step) for i in range(round(w / step)) for j in range(round(h / step))
    ]
    top = max(g for g, _, _ in coarse)
    best = top
    for g, x, y in coarse:
        if g < top - step / math.sqrt(2):  # the gap moves at most 1:1 with position
            continue
        s = step / 2
        while s > 0.0005:
            for dx, dy in ((s, 0), (-s, 0), (0, s), (0, -s), (s, s), (s, -s), (-s, s), (-s, -s)):
                v = gap(x + dx, y + dy)
                if v > g:
                    x, y, g = x + dx, y + dy, v
                    break
            else:
                s /= 2
        best = max(best, g)
    return best


# Largest hole of Mapper's own random patterns (ISOM: upstream master, ISSprOM:
# PR #2504) by largest_hole(), times the square root of the density to make it
# relative to the dot spacing. The sets' patterns must be at least as even: the
# spec's maximum spacing, read as a limit on every gap, could only be met by a
# regular grid, which "randomly" rules out.
MAPPER_HOLES = {
    "ISOM": {"113": 0.736, "208": 0.748, "209": 0.745, "210": 0.749, "211": 0.805, "212": 0.738},
    "ISSprOM": {"208": 0.748},
}


def segment_gap(a, b, c, d) -> float:
    """Distance between segments ab and cd (0 if they cross)."""

    def cross(o, p, q):
        return (p[0] - o[0]) * (q[1] - o[1]) - (p[1] - o[1]) * (q[0] - o[0])

    if cross(a, b, c) * cross(a, b, d) < 0 and cross(c, d, a) * cross(c, d, b) < 0:
        return 0.0

    def point(p, u, v):
        dx, dy = v[0] - u[0], v[1] - u[1]
        t = max(0.0, min(1.0, ((p[0] - u[0]) * dx + (p[1] - u[1]) * dy) / (dx * dx + dy * dy)))
        return math.hypot(p[0] - u[0] - t * dx, p[1] - u[1] - t * dy)

    return min(point(a, c, d), point(b, c, d), point(c, a, b), point(d, a, b))


def triangle_gap(p: list, q: list) -> float:
    """Distance between two triangles (0 if they touch or one holds a corner of the other)."""

    def inside(pt, t):
        s = [
            (t[(i + 1) % 3][0] - t[i][0]) * (pt[1] - t[i][1]) - (t[(i + 1) % 3][1] - t[i][1]) * (pt[0] - t[i][0])
            for i in range(3)
        ]
        return all(v >= 0 for v in s) or all(v <= 0 for v in s)

    if any(inside(v, q) for v in p) or any(inside(v, p) for v in q):
        return 0.0
    return min(segment_gap(p[i], p[(i + 1) % 3], q[j], q[(j + 1) % 3]) for i in range(3) for j in range(3))


def hole_checks(s: Set, holes: dict) -> list:
    """Holes no larger than Mapper's; triangles of a pattern clear of each other."""
    R = []
    for code, limit in holes.items():
        w, h, items, centres = pattern_items(s, code)
        hole = largest_hole(w, h, centres)
        got = hole * math.sqrt(len(centres) / (w * h))
        R.append(
            (
                f"{code} pattern: holes, relative to the dot spacing, no larger than Mapper's ({limit})",
                got <= limit,
                f"{got:.3f} ({hole:.3f} mm)",
            )
        )
        tris = [it[:3] for it in items if len(it) >= 3]
        if tris:
            gap = min(
                triangle_gap(p, [(x + i * w, y + j * h) for x, y in q])
                for m, p in enumerate(tris)
                for n, q in enumerate(tris)
                for i in (-1, 0, 1)
                for j in (-1, 0, 1)
                if (n, i, j) != (m, 0, 0)
            )
            R.append((f"{code} pattern: triangles at least 0.05 mm apart", gap >= 0.05, f"{gap:.3f} mm"))
    return R


def pattern_checks(s: Set, texts: dict, triangles: dict) -> list:
    """Dot and triangle patterns against the spec text's neighbour distances and
    densities (nearest neighbour of each item, the pattern tiled), and triangle sides."""
    R = []
    for code, (_, text) in texts.items():
        limits = {m.group(1): float(m.group(2)) for m in NEIGHBOURS.finditer(text)}
        dens = DENSITY.search(text)
        if not limits and not dens:
            continue
        w, h, items, centres = pattern_items(s, code)
        nn = [
            min(
                math.hypot(a[0] - b[0] - i * w, a[1] - b[1] - j * h)
                for n, b in enumerate(centres)
                for i in (-1, 0, 1)
                for j in (-1, 0, 1)
                if (n, i, j) != (m, 0, 0)
            )
            for m, a in enumerate(centres)
        ]
        density = len(items) / (w * h)
        ok = (
            min(nn) >= limits.get("minimum", 0) - 0.001
            and max(nn) <= limits.get("maximum", 9) + 0.001
            and (not dens or float(dens.group(1)) <= density <= float(dens.group(2)))
        )
        R.append(
            (
                f"{code} pattern: neighbours {limits}, density {dens.group(0) if dens else '-'} (spec text)",
                ok,
                f"nearest {min(nn):.3f}-{max(nn):.3f} mm, {density:.2f} / mm²",
            )
        )
    for code, sides in triangles.items():
        paths = (
            pattern_items(s, code)[2]
            if s.syms[code].get("type") == "4"
            else [[(x / 1000, y / 1000) for x, y in all_coords(s.syms[code])]]
        )
        got = sorted(
            {tuple(sorted(round(math.dist(p[i], p[(i + 1) % 3]), 3) for i in range(3))) for p in paths if len(p) >= 3}
        )
        R.append(
            (  # vertices are whole µm: sides within 3 µm
                f"{code} triangles {sides} mm",
                all(all(near(a, b, 0.003) for a, b in zip(g, sides)) for g in got) and got,
                got,
            )
        )
    return R


NORTH = re.compile(r"orien\w+ to (?:the )?north", re.I)


def north_checks(s: Set, texts: dict) -> list:
    """Symbols the spec orientates to north cannot be rotated (point, pattern or
    text), apart from caves with a distinct entrance, which point into the cave."""
    north = {c for c, (_, t) in texts.items() if NORTH.search(t)}
    rotatable = []
    for code, sym in s.syms.items():
        base = code
        while base and base not in texts:
            base = base.rsplit(".", 1)[0] if "." in base else ""
        if base not in north or "entrance" in s.name(code):
            continue
        top = {"1": "point_symbol", "4": "area_symbol", "8": "text_symbol"}.get(need(sym.get("type"), "type"))
        e = sym.find(NS + top) if top else None
        if e is not None and (
            e.get("rotatable") == "true" or any(p.get("rotatable") == "true" for p in e.findall(NS + "pattern"))
        ):
            rotatable.append(code)
    return [(f"north-orientated symbols not rotatable ({len(north)} in the spec text)", not rotatable, rotatable)]


def main():
    d = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / "assets" / "omapper")
    cache = Path(__file__).resolve().parent / ".cache"
    texts = {w: spec_texts(fetch_spec(w, cache)) for w in ("ISOM", "ISSprOM")}
    statements = {w: spec_colours(fetch_spec(w, cache)) for w in ("ISOM", "ISSprOM")}
    pcd = pcd_table(fetch_spec("PCD", cache))
    # Yellow 75%: not ticked for ISSprOM in the IOF table, but its 401 allows it.
    extras = {"ISOM": frozenset(), "ISSprOM": frozenset({"Yellow 75% area symbols"})}
    failed = 0
    for name, fn, spec in (
        ("ISOM 2017-2_15000.omap", checks, "ISOM"),
        ("ISSprOM 2019-2_4000.omap", checks_issprom, "ISSprOM"),
    ):
        s = Set(d / name)
        R = (
            colour_checks(s, pcd[spec], extras[spec])
            + colour_use_checks(s, statements[spec], COLOURS_FROM_TEXT[spec])
            + fn(s)
            + pattern_checks(s, texts[spec], TRIANGLES[spec])
            + hole_checks(s, MAPPER_HOLES[spec])
            + north_checks(s, texts[spec])
            + description_checks(s, ISOM_SYMBOLS if spec == "ISOM" else ISSPROM_SYMBOLS, texts[spec])
        )
        bad = [r for r in R if not r[1]]
        failed += len(bad)
        print(f"{name}: {len(R) - len(bad)}/{len(R)} checks pass")
        for row, ok, detail in bad:
            print(f"  FAIL {row}  {detail}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

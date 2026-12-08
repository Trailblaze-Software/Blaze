#!/usr/bin/env python3
"""Build the OpenOrienteering Mapper symbol sets bundled in assets/omapper/.

    python3 scripts/omapper/build_symbol_sets.py [--out assets/omapper] [--cache DIR]

Outputs
  ISOM 2017-2_15000.omap   ISOM 2017-2, Revision 6 (January 2024)
  ISOM 2017-2_10000.omap   the same, enlarged 150 % for 1:10 000 (ISOM 2.4)
  ISSprOM 2019-2_4000.omap ISSprOM 2019-2, Revision 6 (January 2024)
with the colours of IOF Map Specifications - Printing and Colour Definitions,
Revision 4 (September 2024).

Only symbols of the specification are kept (plus Mapper's variants of them,
e.g. minimum-size forms), all visible, course planning symbols included.

Sources (downloaded at pinned commits, all GPL-3.0):
  * ISOM: OpenOrienteering Mapper's ISOM 2017-2 1:15 000 set (master). Every
    change below is applied explicitly and cites the row of the ISOM Rev 6
    errata (pp. 41-43) or the spec section it implements. The geometry of the
    four symbols added since 2022 (105.2, 513.2, 715) is taken from Mapper
    PR #2524 and checked against ISOM section 3.8; that PR's colour table is
    NOT used, as it assigns wrong colours to most vegetation symbols.
  * ISSprOM: Mapper PR #2504 (a complete ISSprOM 2019-2 set), with the fixes
    listed in fix_issprom().
  * Symbol descriptions: the text of the ISOM / ISSprOM Revision 6 PDFs,
    extracted with pdftotext (poppler-utils) by spec_texts().

The 1:10 000 set is generated from the 1:15 000 one with Mapper's own rules
(lengths x1.5, areas x2.25), so the two cannot drift apart.
"""

from __future__ import annotations

import argparse
import copy
import functools
import hashlib
import html
import math
import re
import subprocess
import sys
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Callable

NS = "http://openorienteering.org/apps/mapper/xml/v2"
ET.register_namespace("", NS)


def q(tag: str) -> str:
    return f"{{{NS}}}{tag}"


def child(e: ET.Element, *tags: str) -> ET.Element:
    """The element e/tag/...; a missing one means the input is not a Mapper symbol set."""
    for t in tags:
        found = e.find(q(t))
        if found is None:
            raise ValueError(f"<{e.tag}> has no <{t}>")
        e = found
    return e


def root_of(tree: ET.ElementTree[ET.Element]) -> ET.Element:
    root = tree.getroot()
    if root is None:
        raise ValueError("empty XML document")
    return root


def attr(e: ET.Element, name: str) -> str:
    v = e.get(name)
    if v is None:
        raise ValueError(f"<{e.tag}> has no {name}=")
    return v


MAPPER = "https://raw.githubusercontent.com/OpenOrienteering/mapper"
# Mapper master, last change to the symbol sets (2025-05-17).
UPSTREAM_SHA = "eae21b05851495923ac245fdf4b89cf575df38ce"
# PR #2524 "ISOM 2017-2 update" (lpechacek), head commit.
PR2524_SHA = "e07a2b8b79aa8db49d6c58ba5eab838c2cfaae44"
# PR #2504 "Symbol set and upgrade crt for ISSprOM 2019-2 (2024)" (mfbehrens).
PR2504_SHA = "221444fc7400d7b18db41438aeaf78e0fb99ea4f"


def fetch(sha: str, path: str, cache: Path) -> Path:
    dest = cache / sha[:12] / path
    if not dest.exists():
        dest.parent.mkdir(parents=True, exist_ok=True)
        url = f"{MAPPER}/{sha}/{urllib.parse.quote(path)}"
        with urllib.request.urlopen(url) as r:
            dest.write_bytes(r.read())
    return dest


# --------------------------------------------------------------------------
# Symbol descriptions: the text of the specs themselves (Revision 6). The IOF
# site refuses scripted downloads; these are Orienteering Austria's copies,
# pinned by checksum. Reading them needs pdftotext (poppler-utils). The colour
# definitions (read by check_symbol_sets.py) are the IOF's InDesign export of
# Revision 4 as mirrored by o-maps.spb.ru.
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


# Mapper's notes on using a symbol, which are not spec text but worth keeping.
USAGE_NOTE = re.compile(r"^(<b>)?(Use this symbol|Note:|\[Editors? note)")


def spec_descriptions(root: ET.Element, spec: dict[str, tuple[str, str]]) -> None:
    """Each symbol's description becomes its spec entry's text (a variant's,
    e.g. 202.1, that of its spec symbol, 202), after Mapper's usage notes and any
    of its old sentences that are still spec text. Older wording is dropped."""
    everything = _norm(" ".join(text for _, text in spec.values()))
    for s in symbols_of(root).findall(q("symbol")):
        d = s.find(q("description"))
        base = s.get("code") or ""
        while base and base not in spec:
            base = base.rsplit(".", 1)[0] if "." in base else ""
        if d is None or not (d.text or "").strip() or not base:
            continue  # helpers without text; 799
        text = spec[base][1]
        keep = [
            x
            for x in sentences(d.text or "")
            if USAGE_NOTE.match(x) or (_norm(x) in everything and _norm(x) not in _norm(text))
        ]
        d.text = "\n".join([*keep, text])


# --------------------------------------------------------------------------
# Colours: IOF Printing and Colour Definitions Rev 4, p. 6 (ISOM / ISSprOM
# columns), in its order (top = printed last). "(extra)" colours are not in
# the IOF table: ISOM 508 draws a narrow ride on "a slightly thicker line of
# yellow, green 30% or green 60% as background", which must lie above the
# green it crosses, and no IOF colour of those tints does. Spot definitions
# keep Mapper's spot-colour printing working; the CMYK values are the IOF ones.
# --------------------------------------------------------------------------
PURPLE, BLACK, BLUE, BROWN, GREEN, YELLOW = "PURPLE", "BLACK", "BLUE", "BROWN", "GREEN", "YELLOW"

# (name, (c, m, y, k) in %, spot: named spot colour or [(factor, base spot)], knockout)
ISOM_COLOURS = [
    ("Upper purple for course overprint", (35, 85, 0, 0), PURPLE, True),
    ("White for railroad", (0, 0, 0, 0), [(0, BLACK)], True),
    ("Black 100%", (0, 0, 0, 100), BLACK, False),
    ("Blue 100% point symbols", (100, 0, 0, 0), BLUE, False),
    ("Brown 100% point symbols", (25, 75, 100, 0), BROWN, False),
    ("Green 100% point symbols", (80, 0, 100, 0), GREEN, False),
    ("Blue 100% line symbols", (100, 0, 0, 0), [(1, BLUE)], False),
    ("Dark green for forest edges", (100, 0, 80, 30), [(1, GREEN), (0.3, BLACK)], False),
    ("Brown 100% line symbols", (25, 75, 100, 0), [(1, BROWN)], False),
    ("Lower purple for course overprint", (35, 85, 0, 0), [(1, PURPLE)], False),
    ("Brown 50% for road infill", (10, 35, 50, 0), [(0.5, BROWN)], True),
    ("Black 100% for road outline", (0, 0, 0, 100), [(1, BLACK)], False),
    ("Black 50% for large buildings", (0, 0, 0, 50), [(0.5, BLACK)], False),
    ("Black 20% for canopy", (0, 0, 0, 20), [(0.2, BLACK)], False),
    ("Blue 100% area symbols", (100, 0, 0, 0), [(1, BLUE)], False),
    ("Blue 70% area symbols", (70, 0, 0, 0), [(0.7, BLUE)], False),
    ("Blue 50% area symbols", (50, 0, 0, 0), [(0.5, BLUE)], False),
    ("Yellow 100% for narrow ride (extra)", (0, 27, 79, 0), [(1, YELLOW)], False),
    ("Green 60% for narrow ride (extra)", (48, 0, 60, 0), [(0.6, GREEN)], False),
    ("Green 30% for narrow ride (extra)", (24, 0, 30, 0), [(0.3, GREEN)], False),
    ("White over green and brown", (0, 0, 0, 0), [(0, GREEN)], True),
    ("Brown 50% for paved area", (10, 35, 50, 0), [(0.5, BROWN)], False),
    ("Olive green", (38, 27, 100, 0), [(0.5, GREEN), (1, YELLOW)], False),
    ("Green 100% area symbols", (80, 0, 100, 0), [(1, GREEN)], False),
    ("Green 60% area symbols", (48, 0, 60, 0), [(0.6, GREEN)], False),
    ("Green 30% area symbols", (24, 0, 30, 0), [(0.3, GREEN)], False),
    ("Black 35% area symbols", (0, 0, 0, 35), [(0.35, BLACK)], False),
    ("White over Yellow", (0, 0, 0, 0), [(0, YELLOW)], True),
    ("Black for cultivated land and sandy ground", (0, 0, 0, 100), [(1, BLACK)], False),
    ("Yellow 100% area symbols", (0, 27, 79, 0), YELLOW, False),
    ("Yellow 75% area symbols", (0, 20, 59, 0), [(0.75, YELLOW)], False),
    ("Yellow 50% area symbols", (0, 14, 40, 0), [(0.5, YELLOW)], False),
]

# Mapper master colour name -> IOF colour name. "point/line" splits by the
# symbol type: point and text symbols take the point-symbol colour.
SPLIT = "split"
MASTER_TO_IOF = {
    "Purple for course overprint": "Upper purple for course overprint",
    "White for course overprint": None,  # deleted for ISOM 2017-2 (PCD errata 16.09.2022); unused
    "Black 100%": "Black 100%",
    "Green 100%": "Green 100% point symbols",
    "White for railway": "White for railroad",
    "Blue 100%": (SPLIT, "Blue 100% point symbols", "Blue 100% line symbols"),
    "Brown 100%": (SPLIT, "Brown 100% point symbols", "Brown 100% line symbols"),
    "Purple for track symbols": "Lower purple for course overprint",
    "Black below purple for track symbols": "Black 100%",
    "Black 65%": "Black 50% for large buildings",  # ISOM errata 23.01.2022 (521)
    "Black 20%": "Black 20% for canopy",
    "Upper brown 50%": "Brown 50% for road infill",
    "Black below upper brown 50%": "Black 100% for road outline",
    "Lower brown 50%": "Brown 50% for paved area",
    "Black below lower brown 50%": "Black 100% for road outline",
    "Blue 100% for area features": "Blue 100% area symbols",
    "Blue 70%": "Blue 70% area symbols",
    "Blue 50%": "Blue 50% area symbols",
    "OpenOrienteering Orange": None,  # Mapper logo only; the logo (999) is removed
    "Yellow 100% for narrow ride": "Yellow 100% for narrow ride (extra)",
    "Green 60% for narrow ride": "Green 60% for narrow ride (extra)",
    "Green 30% for narrow ride": "Green 30% for narrow ride (extra)",
    "White over green": "White over green and brown",
    "Yellow 100%/Green 50%": "Olive green",  # 520: yellow + green 50% = olive green in CMYK
    "Black 25% (Grey)": "Black 35% area symbols",  # ISOM errata 20.01.2024 (214)
    "Green 100%/Black 50%": "Dark green for forest edges",  # ISOM errata 23.01.2022 (416)
    "Green 100% for area features": "Green 100% area symbols",
    "Green 60%": "Green 60% area symbols",
    "Green 30%": "Green 30% area symbols",
    "Green 100% for undergrowth": "Green 100% area symbols",  # 407, 409, 413, 414
    "White over yellow": "White over Yellow",
    "Black for open land": "Black for cultivated land and sandy ground",
    "Yellow": "Yellow 100% area symbols",
    "Yellow 100% for area features": "Yellow 100% area symbols",
    "Yellow 50%": "Yellow 50% area symbols",
}

# ISOM section 3.7: these course symbols are lower purple (Mapper: one purple).
LOWER_PURPLE = {"701", "703", "704", "705", "706", "708", "710", "712", "713", "715", "799"}


def colour_element(priority: int, name: str, cmyk, spot, knockout: bool, index: dict) -> ET.Element:
    c, m, y, k = (v / 100 for v in cmyk)

    def fmt(v):
        return f"{v:.4g}"

    e = ET.Element(
        q("color"),
        {"priority": str(priority), "name": name, "c": fmt(c), "m": fmt(m), "y": fmt(y), "k": fmt(k), "opacity": "1"},
    )
    sp = ET.SubElement(e, q("spotcolors"), {"knockout": "true"} if knockout else {})
    if isinstance(spot, str):
        ET.SubElement(sp, q("namedcolor")).text = spot
    else:
        for factor, base in spot:
            ET.SubElement(sp, q("component"), {"factor": fmt(factor), "spotcolor": str(index[base])})
    ET.SubElement(e, q("cmyk"), {"method": "custom"})
    r, g, b = ((1 - c) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k))
    ET.SubElement(e, q("rgb"), {"method": "cmyk", "r": fmt(r), "g": fmt(g), "b": fmt(b)})
    return e


def rebuild_colours(root: ET.Element, table, old_to_new, symbol_overrides) -> None:
    """Replace the colour table and remap every colour reference in the symbols.
    old_to_new(old_name, symbol_type, code) -> new name."""
    colors = child(root, "colors")
    old = [attr(c, "name") for c in colors.findall(q("color"))]
    names = [n for n, *_ in table]
    new_index = {n: i for i, n in enumerate(names)}
    spot_base = {spot: i for i, (n, _, spot, _) in enumerate(table) if isinstance(spot, str)}
    for c in list(colors):
        colors.remove(c)
    for i, (n, cmyk, spot, ko) in enumerate(table):
        colors.append(colour_element(i, n, cmyk, spot, ko, spot_base))
    colors.set("count", str(len(table)))

    for s in symbols_of(root):
        code, typ = attr(s, "code"), int(attr(s, "type"))
        for e in s.iter():
            for key in ("color", "inner_color", "outer_color"):
                v = e.get(key)
                if v is None or int(v) < 0:  # -1: none; -900: Mapper's registration colour
                    continue
                target = symbol_overrides.get(code) or old_to_new(old[int(v)], typ, code)
                if target is None:
                    raise ValueError(f"symbol {code} uses colour {old[int(v)]!r}, which has no IOF equivalent")
                e.set(key, str(new_index[target]))


def isom_colour_map(old_name: str, typ: int, code: str):
    target = MASTER_TO_IOF[old_name]
    if isinstance(target, tuple):
        _, point, line = target
        return point if typ in (1, 8) else line
    if target == "Upper purple for course overprint" and code in LOWER_PURPLE:
        return "Lower purple for course overprint"
    if code.startswith("501") and target == "Brown 50% for road infill":
        return "Brown 50% for paved area"  # Mapper's 501.1 uses its road brown
    if code == "502.2" and target == "Brown 50% for paved area":
        return "Brown 50% for road infill"  # Mapper's outer carriageway fill (a road)
    return target


# --------------------------------------------------------------------------
# Symbol helpers
# --------------------------------------------------------------------------
def symbols_of(root: ET.Element) -> ET.Element:
    return child(root, "barrier", "symbols")


def sym(root, code: str) -> ET.Element:
    for s in symbols_of(root):
        if s.get("code") == code:
            return s
    raise KeyError(code)


def set_attr(root, code, tag, attr, old, new):
    """Change attr on every <tag> in symbol `code` whose value is `old` (asserted)."""
    hits = [e for e in sym(root, code).iter(q(tag)) if e.get(attr) == str(old)]
    if not hits:
        raise ValueError(f"{code}: no <{tag} {attr}={old}>")
    for e in hits:
        e.set(attr, str(new))


def set_top(root, code, tag, attr, new):
    """Set attr on the first <tag> of symbol `code` (the symbol's own definition)."""
    e = next(sym(root, code).iter(q(tag)))
    e.set(attr, str(new))


def rename(root, code, name, new_code=None):
    s = sym(root, code)
    s.set("name", name)
    if new_code:
        s.set("code", new_code)


def insert_after(root, after_code: str, new: ET.Element) -> None:
    """Insert a symbol; ids are made sequential afterwards by renumber_ids()."""
    syms = symbols_of(root)
    ids = [int(attr(s, "id")) for s in syms]
    new.set("id", str(max(ids) + 1))
    kids = list(syms)
    pos = next(i for i, s in enumerate(kids) if s.get("code") == after_code)
    syms.insert(pos + 1, new)
    syms.set("count", str(len(list(syms))))


# Not in the specifications: Mapper's logo (999). Mapper's other extra, 799
# Simple Orienteering Course (start + course line + finish in one symbol, for
# quick training courses), is kept on request; it draws course symbols only.
MAPPER_EXTRAS = ("999",)
# In Mapper's ISOM 2017-2 set but not in ISOM 2017-2: ISOM2000 leftovers,
# 411 of the first ISOM 2017 edition, and 520's striped alternative, which
# Rev 6 deleted (20.01.2024).
ISOM_NOT_IN_SPEC = ("104.9", "201.2", "201.9", "202.9", "203.9", "411", "502.1", "520.2", "520.3")


def only_spec_symbols(root: ET.Element, drop: tuple[str, ...]) -> None:
    """Remove symbols that are not part of the specification, empty Mapper's
    example map (its objects include the logo; blaze writes its own objects
    into <parts>) and show every remaining symbol, course symbols included."""
    syms = symbols_of(root)
    gone = {attr(s, "id") for s in syms if attr(s, "code") in drop}
    found = {attr(s, "code") for s in syms if attr(s, "code") in drop}
    if found != set(drop):
        raise ValueError(f"expected to remove {sorted(drop)}, found {sorted(found)}")
    for s in syms:
        for part in s.iter(q("part")):
            if part.get("symbol") in gone:
                raise ValueError(f"{attr(s, 'code')} is built from a removed symbol")
    for s in list(syms):
        if attr(s, "code") in drop:
            syms.remove(s)
    syms.set("count", str(len(list(syms))))
    parts = child(root, "barrier", "parts")
    for p in list(parts):
        parts.remove(p)
    ET.SubElement(ET.SubElement(parts, q("part"), {"name": "default part"}), q("objects"), {"count": "0"})
    parts.set("count", "1")
    parts.set("current", "0")
    for s in syms:
        s.attrib.pop("is_hidden", None)


def renumber_ids(root) -> None:
    """Mapper requires symbol ids 0..n-1 in file order (it crashes otherwise).
    Remap combined-symbol parts and the objects of the example map."""
    syms = symbols_of(root)
    remap = {s.get("id"): str(i) for i, s in enumerate(syms)}
    for i, s in enumerate(syms):
        s.set("id", str(i))
        for part in s.iter(q("part")):
            ref = part.get("symbol")
            if ref is not None:
                part.set("symbol", remap[ref])
    for obj in root.iter(q("object")):
        ref = obj.get("symbol")
        if ref is not None:
            obj.set("symbol", remap[ref])


def borrowed(pr_root, code_in_pr: str, code: str, name: str, colours: dict, description: str) -> ET.Element:
    """Copy a symbol from PR #2524, renumbered and with colours mapped by name."""
    pr_cols = [attr(c, "name") for c in child(pr_root, "colors").findall(q("color"))]
    s = copy.deepcopy(sym(pr_root, code_in_pr))
    s.set("code", code)
    s.set("name", name)
    s.attrib.pop("is_hidden", None)  # all symbols are shown (see only_spec_symbols)
    for e in s.iter():
        for key in ("color", "inner_color", "outer_color"):
            v = e.get(key)
            if v is not None and int(v) >= 0:
                e.set(key, str(colours[pr_cols[int(v)]]))
    d = s.find(q("description"))
    if d is None:
        d = ET.Element(q("description"))
        s.insert(0, d)
    d.text = description
    return s


def recoloured(s: ET.Element, code: str, name: str, old: int, new: int) -> ET.Element:
    """A copy of symbol s whose area fill is colour `new` instead of `old`."""
    c = copy.deepcopy(s)
    c.set("code", code)
    c.set("name", name)
    fill = next(c.iter(q("area_symbol")))
    if fill.get("inner_color") != str(old):
        raise ValueError(f"{attr(s, 'code')}: fill is not colour {old}")
    fill.set("inner_color", str(new))
    return c


def enlarged(s: ET.Element, code: str, name: str, k: float) -> ET.Element:
    """A copy of point symbol s with its geometry scaled by k (e.g. 120 %)."""
    c = copy.deepcopy(s)
    c.set("code", code)
    c.set("name", name)
    for p in c.iter(q("point_symbol")):
        p.set("inner_radius", str(round(int(attr(p, "inner_radius")) * k)))
    for co in c.iter(q("coord")):  # expanded coordinates (.xmap)
        if co.get("x") is not None:
            co.set("x", str(round(int(attr(co, "x")) * k)))
            co.set("y", str(round(int(attr(co, "y")) * k)))
    for cs in c.iter(q("coords")):  # compact coordinates
        if cs.text and cs.text.strip():
            pts = []
            for p in cs.text.split(";"):
                v = p.split()
                if len(v) >= 2:
                    v[0], v[1] = str(round(int(v[0]) * k)), str(round(int(v[1]) * k))
                pts.append(" ".join(v))
            cs.text = ";".join(pts)
    return c


_LINE = (
    'join_style="1" cap_style="0" segment_length="4000" end_length="0" show_at_least_one_symbol="true" '
    'minimum_mid_symbol_count="0" minimum_mid_symbol_count_when_closed="0" dash_length="4000" '
    'break_length="1000" dashes_in_group="1" in_group_break_length="500" mid_symbols_per_spot="1" '
    'mid_symbol_distance="0"'
)


def coord_points(cs: ET.Element) -> list[tuple[int, int]]:
    """The points of a <coords>, in either of Mapper's notations."""
    if cs.findall(q("coord")):
        return [(int(attr(c, "x")), int(attr(c, "y"))) for c in cs.findall(q("coord"))]
    return [(int(p.split()[0]), int(p.split()[1])) for p in (cs.text or "").split(";") if p.strip()]


def is_bar(cs: ET.Element) -> bool:
    pts = coord_points(cs)
    return len(pts) == 2 and all(x == 0 for x, _ in pts)


PYLON_OVERHANG = 300  # 511: the bar reaches 0.3 mm (OM) past the lines' outer edges


def pylon_dash_symbols(root: ET.Element) -> None:
    """Pylons at the dash points of power lines, as drawn in the specs (ISSprOM
    p. 22 includes a bend):
    * 511: the bar across the double line overhangs the lines' outer edges by
      0.3 mm (OM), also at a bend, where it lies along the bisector. Mapper
      scales a dash symbol by the bend's mitre factor, as it spreads the two
      lines (both capped at 2x), so the bar keeps spanning them; being a uniform
      scale it also thickens the bar (1.41x at a right angle).
    * 510's bar on a single line, the 0.8 mm mast squares (511.2 / ISSprOM
      511.1) and 799's controls keep their size: no scaling."""
    for ls in root.iter(q("line_symbol")):
        dash = ls.find(q("dash_symbol"))
        if dash is None:
            continue
        border = ls.find(f"{q('borders')}/{q('border')}")
        if border is None:
            ls.set("scale_dash_symbol", "false")
            continue
        ls.attrib.pop("scale_dash_symbol", None)
        half = int(attr(ls, "line_width")) // 2 + int(attr(border, "shift")) + int(attr(border, "width")) // 2
        h = half + PYLON_OVERHANG
        for cs in dash.iter(q("coords")):
            if is_bar(cs):
                for c in list(cs):
                    cs.remove(c)
                cs.text = f"0 {-h};0 {h};"
                cs.set("count", "2")


def mast_squares_apart(root: ET.Element, code: str, line_code: str) -> None:
    """Make `code` (a double line whose pylons are a bar plus a mast square) the
    combination of `line_code` (the same line, bars only) and a private line of
    unscaled squares, as Mapper's ISOM 511.2: the bar scales at bends, the
    square keeps its size."""
    s = sym(root, code)
    ls = copy.deepcopy(child(s, "line_symbol"))
    ls.set("line_width", "0")
    ls.set("color", "-1")
    borders = ls.find(q("borders"))
    if borders is not None:
        ls.remove(borders)
    ps = child(ls, "dash_symbol", "symbol", "point_symbol")
    for el in ps.findall(q("element")):
        if is_bar(child(el, "object", "coords")):
            ps.remove(el)  # comes with line_code
    ps.set("elements", str(len(ps.findall(q("element")))))
    new = ET.Element(q("symbol"), {"type": "16", "id": s.get("id", "0"), "code": code, "name": attr(s, "name")})
    d = s.find(q("description"))
    if d is not None:
        new.append(d)
    comb = ET.SubElement(new, q("combined_symbol"), {"parts": "2"})
    ET.SubElement(comb, q("part"), {"symbol": attr(sym(root, line_code), "id")})
    part = ET.SubElement(comb, q("part"), {"private": "true"})
    inner = ET.SubElement(part, q("symbol"), {"type": "2", "code": "", "name": "Mast squares"})
    inner.append(ls)
    syms = symbols_of(root)
    syms.insert(list(syms).index(s), new)
    syms.remove(s)


def simple_course_start(root: ET.Element, side: int) -> None:
    """799 Simple Orienteering Course: its start triangle as 701 (side `side`
    centre to centre, centred on the line's first point, pointing along the line),
    with the short stub joining its tip to the course line."""
    start = child(sym(root, "799"), "line_symbol", "start_symbol", "symbol", "point_symbol")
    els = start.findall(q("element"))
    h = side * math.sqrt(3) / 2
    tip = round(2 * h / 3)
    paths = [
        f"{tip - 73} 0;{tip + 427} 0;",
        f"{-round(h / 3)} {side // 2};{tip} 0;{-round(h / 3)} {-side // 2};{-round(h / 3)} {side // 2} 18;",
    ]
    for el, pts in zip(els, paths):
        cs = child(el, "object", "coords")
        for c in list(cs):
            cs.remove(c)
        cs.text = pts
        cs.set("count", str(pts.count(";")))
    # The course line is 1.2 mm segments starting end_length - 0.6 mm from each
    # end: start it where the triangle's 0.35 mm outline covers it (inner tip)
    # and end it at the finish's outer ring, not 3.05 mm from both.
    ls = child(sym(root, "799"), "line_symbol")
    end = child(ls, "end_symbol", "symbol", "point_symbol")
    ring = int(attr(end, "inner_radius")) + int(attr(end, "outer_width")) // 2
    ls.set("end_length", str(max(ring, tip - 350) + 600))
    d = child(sym(root, "799"), "description")
    d.text = re.sub(r"\s*The purple line will extend a bit into the finish symbol\.[^.]*\.", "", d.text or "").strip()


def edit_coords(s: ET.Element, fn: Callable[[int, int], tuple[float, float]]) -> None:
    """Map every coordinate of symbol `s` through fn(x, y) (0.001 mm, y down),
    in both of Mapper's coordinate formats."""
    for cs in s.iter(q("coords")):
        if cs.text and cs.text.strip():
            pts = []
            for p in cs.text.split(";"):
                v = p.split()
                if len(v) >= 2:
                    x, y = fn(int(v[0]), int(v[1]))
                    v[0], v[1] = str(round(x)), str(round(y))
                pts.append(" ".join(v))
            cs.text = ";".join(pts)
        for c in cs.iter(q("coord")):
            x, y = fn(int(attr(c, "x")), int(attr(c, "y")))
            c.set("x", str(round(x)))
            c.set("y", str(round(y)))


def set_element_coords(s: ET.Element, index: int, pts: str) -> None:
    """Replace the path of element `index` of point symbol `s` ("x y [flags];...")."""
    cs = child(child(s, "point_symbol").findall(q("element"))[index], "object", "coords")
    for c in list(cs):
        cs.remove(c)
    cs.text = pts
    cs.set("count", str(pts.count(";")))


def bezier_ellipse(cx: int, cy: int, a: int, b: int) -> str:
    """Closed ellipse as four cubic Bézier curves, starting at the top."""
    k = 0.5523
    p = [
        (0, -b),
        (k * a, -b),
        (a, -k * b),
        (a, 0),
        (a, k * b),
        (k * a, b),
        (0, b),
        (-k * a, b),
        (-a, k * b),
        (-a, 0),
        (-a, -k * b),
        (-k * a, -b),
        (0, -b),
    ]
    flags = {0: " 1", 3: " 1", 6: " 1", 9: " 1", 12: " 18"}
    return "".join(f"{round(cx + x)} {round(cy + y)}{flags.get(i, '')};" for i, (x, y) in enumerate(p))


def crossing_point_line(
    colour: int,
    code: str = "710",
    name: str = "Crossing point",
    half_cc: int = 475,
    minimum_length: int = 1000,
    description: str | None = None,
) -> ET.Element:
    """Two 0.35 mm lines `2 * half_cc` apart (CC), as long as the crossing,
    continuing at each end into a 1.0 mm curve 0.275 mm outwards: ISOM 710
    (0.6 mm IM, at least 3.0 mm, p. 38) and ISSprOM 710.2 (1.5 mm CC, p. 29).
    The curves extend beyond the path's ends (Mapper draws no borders on a
    line with start/end offsets, and borders under the curves would fork)."""

    def flare(sign_x: int) -> str:  # -1: before the start, +1: after the end
        els = ""
        for sy in (1, -1):
            pts = [(0, half_cc), (300, half_cc), (600, half_cc + 45), (1000, half_cc + 275)]
            c = ";".join(f"{sign_x * x} {sy * y}" + (" 1" if i == 0 else "") for i, (x, y) in enumerate(pts)) + ";"
            els += (
                f'<element><symbol type="2" code=""><line_symbol color="{colour}" line_width="350" '
                f'minimum_length="0" start_offset="0" end_offset="0" {_LINE}/></symbol>'
                f'<object type="1"><coords count="4">{c}</coords>'
                f'<pattern rotation="0"><coord x="0" y="0"/></pattern></object></element>'
            )
        return (
            f'<symbol type="1" code="" name="{"Start" if sign_x > 0 else "End"} symbol">'
            f'<point_symbol rotatable="true" inner_radius="1000" inner_color="-1" outer_width="0" '
            f'outer_color="-1" elements="2">{els}</point_symbol></symbol>'
        )

    description = description or (
        "A crossing point, for instance through or over a wall or fence, across a road or railway, through a "
        "tunnel or out-of-bounds area, or over an uncrossable boundary is drawn on the map with two lines curving "
        "outwards. The lines shall reflect the length of the crossing. Minimum length: 3.0 mm."
    )
    xml = (
        f'<symbol xmlns="{NS}" type="2" id="0" code="{code}" name="{name}">'
        f"<description>{description}</description>"
        f'<line_symbol color="-1" line_width="{2 * half_cc - 350}" minimum_length="{minimum_length}" '
        f'start_offset="0" end_offset="0" {_LINE}>'
        f"<start_symbol>{flare(-1)}</start_symbol><end_symbol>{flare(1)}</end_symbol>"
        f'<borders><border color="{colour}" width="350" shift="175"/></borders></line_symbol></symbol>'
    )
    return ET.fromstring(xml)


# --------------------------------------------------------------------------
# ISOM 2017-2 Revision 6
# --------------------------------------------------------------------------
# ISOM dot and triangle patterns (0.001 mm, one cell of a periodic tiling),
# meeting the spec's neighbour distances and densities (113: 0.5-0.6 mm, 3-4
# dots / mm²; 208: 0.75-1.2 mm, 0.8-1 / mm²; 209: at most 0.6 mm, 2-3 / mm²;
# 210: 0.45-0.6 mm, 3-4; 211: 0.32-0.4 mm, 6-8; 212: 0.25-0.32 mm, 10-12),
# each dot's nearest neighbour within them. Mapper's random patterns break them
# (113: neighbours 0.43 mm apart; 209: up to 0.64 mm; 210-212 slightly too
# close) and its triangles are not 8:6:5. Read for every gap between dots, the
# maximum can only be met by a regular grid, which the text rules out
# ("randomly"), so instead no hole is larger, relative to the dot spacing, than
# in Mapper's pattern. Generated once: 208-212 by Lloyd relaxation of random
# points on the periodic cell, taking the most irregular step within those
# limits; 113, whose 0.5-0.6 mm band relaxation turns into a grid, by letting
# 0.5 mm discs jostle at random (a hard-disk Monte Carlo) and taking the most
# irregular arrangement within them. The triangles are then turned at random
# until none is closer than 0.15 mm (208) / 0.05 mm (209) to another;
# check_symbol_sets.py checks the results. Triangles: (x, y, angle in mrad) of
# TRIANGLE_8_6_5 about its centre of gravity.
ISOM_PATTERNS: dict[str, dict] = {
    "113": {
        "cell": (2000, 2000),
        "dots": [
            (46, 318),
            (1270, 325),
            (744, 454),
            (1648, 679),
            (252, 798),
            (916, 945),
            (1888, 1165),
            (1380, 1207),
            (584, 1400),
            (124, 1632),
            (1145, 1667),
            (1629, 1840),
            (615, 1910),
        ],
    },
    "208": {
        "cell": (3000, 3330),
        "triangles": [
            (337, 290, 33),
            (2261, 336, 1886),
            (1089, 1084, 5160),
            (2773, 1316, 5008),
            (1796, 1725, 1415),
            (828, 2206, 3928),
            (2985, 2508, 5489),
            (2062, 2601, 5637),
            (1287, 3286, 4874),
        ],
    },
    "209": {
        "cell": (2000, 2000),
        "triangles": [
            (1417, 80, 389),
            (592, 178, 6032),
            (124, 532, 5099),
            (1084, 586, 2868),
            (1661, 644, 3563),
            (778, 984, 2128),
            (1622, 1187, 3937),
            (381, 1325, 2939),
            (1083, 1605, 1134),
            (9, 1772, 3230),
        ],
    },
    "210": {
        "cell": (2000, 2000),
        "dots": [
            (508, 307),
            (4, 313),
            (1530, 387),
            (1031, 569),
            (98, 782),
            (1507, 922),
            (638, 960),
            (103, 1271),
            (1055, 1326),
            (1603, 1438),
            (522, 1600),
            (10, 1839),
            (1392, 1898),
            (903, 1958),
        ],
    },
    "211": {
        "cell": (2000, 2000),
        "dots": [
            (1087, 37),
            (1819, 58),
            (269, 127),
            (1454, 216),
            (593, 379),
            (959, 395),
            (1802, 425),
            (207, 493),
            (1347, 567),
            (1883, 759),
            (994, 798),
            (270, 822),
            (638, 863),
            (1526, 892),
            (1203, 1114),
            (1876, 1130),
            (307, 1150),
            (860, 1271),
            (1503, 1338),
            (562, 1412),
            (81, 1443),
            (1094, 1587),
            (1727, 1621),
            (400, 1730),
            (51, 1807),
            (1423, 1818),
            (728, 1896),
        ],
    },
    "212": {
        "cell": (2000, 2000),
        "dots": [
            (1164, 32),
            (1932, 65),
            (688, 99),
            (1500, 145),
            (407, 167),
            (938, 250),
            (116, 285),
            (1747, 294),
            (1220, 322),
            (402, 438),
            (687, 448),
            (1476, 456),
            (1903, 512),
            (954, 591),
            (165, 612),
            (1216, 622),
            (1641, 668),
            (467, 730),
            (759, 817),
            (1900, 820),
            (1373, 835),
            (201, 905),
            (1082, 949),
            (1614, 988),
            (510, 1046),
            (1869, 1123),
            (836, 1143),
            (141, 1157),
            (1364, 1161),
            (1113, 1312),
            (350, 1317),
            (1654, 1326),
            (624, 1372),
            (28, 1424),
            (1370, 1479),
            (902, 1506),
            (1794, 1583),
            (323, 1608),
            (1550, 1669),
            (661, 1676),
            (1149, 1690),
            (21, 1742),
            (483, 1874),
            (896, 1877),
            (1394, 1879),
            (1718, 1908),
            (204, 1949),
        ],
    },
}
# 208.1: sides 0.8, 0.6 and 0.5 mm, about its centre of gravity.
TRIANGLE_8_6_5 = [(124.67, 377.0), (124.67, -423.0), (-249.33, 46.0)]


def scaled_pattern(pattern: dict, k: float) -> dict:
    """An ISOM_PATTERNS entry enlarged by k (ISSprOM 208: 120 %)."""
    out = {"cell": tuple(round(v * k) for v in pattern["cell"]), "scale": pattern.get("scale", 1.0) * k}
    if "dots" in pattern:
        out["dots"] = [(round(x * k), round(y * k)) for x, y in pattern["dots"]]
    else:
        out["triangles"] = [(round(x * k), round(y * k), a) for x, y, a in pattern["triangles"]]
    return out


def set_pattern(s: ET.Element, pattern: dict) -> None:
    """Replace the elements of area symbol s's point pattern with `pattern`'s
    dots or triangles, each a copy of the pattern's first element."""
    p = next(e for e in s.iter(q("pattern")) if e.get("type") == "2")
    w, h = pattern["cell"]
    p.attrib.update(point_distance=str(w), line_spacing=str(h), line_offset="0", offset_along_line="0")
    ps = child(p, "symbol", "point_symbol")
    elements = ps.findall(q("element"))
    template = copy.deepcopy(elements[0])
    for e in elements:
        ps.remove(e)
    if "dots" in pattern:
        paths = [f"{x} {y};" for x, y in pattern["dots"]]
    else:
        k = pattern.get("scale", 1.0)
        paths = []
        for x, y, a in pattern["triangles"]:
            c, sn = math.cos(a / 1000), math.sin(a / 1000)
            v = [(round(x + k * (u * c - w_ * sn)), round(y + k * (u * sn + w_ * c))) for u, w_ in TRIANGLE_8_6_5]
            paths.append("".join(f"{px} {py};" for px, py in v) + f"{v[0][0]} {v[0][1]} 18;")
    for path in paths:
        e = copy.deepcopy(template)
        cs = child(e, "object", "coords")
        for c in list(cs):
            cs.remove(c)
        cs.text = path
        cs.set("count", str(path.count(";")))
        ps.append(e)
    ps.set("elements", str(len(paths)))


def build_isom(master_path: Path, pr_path: Path, spec_pdf: Path) -> ET.ElementTree[ET.Element]:
    tree = ET.parse(master_path)
    root = root_of(tree)
    pr_root = root_of(ET.parse(pr_path))

    only_spec_symbols(root, ISOM_NOT_IN_SPEC + MAPPER_EXTRAS)
    rebuild_colours(root, ISOM_COLOURS, isom_colour_map, {})
    ci = {n: i for i, (n, *_) in enumerate(ISOM_COLOURS)}
    pr_to_new = {  # PR #2524 colour names used by the borrowed symbols
        "Brown 100% line symbols": ci["Brown 100% line symbols"],
        "Black 100%": ci["Black 100%"],
        "Lower purple for course overprint": ci["Lower purple for course overprint"],
    }

    # --- Landforms -------------------------------------------------------
    # 104 Earth bank: line 0.18 -> 0.25 mm (errata 20.01.2024). Tags stay
    # 0.40 mm past the line edge (3.8): tag ends move from 490 to 525.
    for code in ("104", "104.1", "104.2"):
        set_attr(root, code, "line_symbol", "line_width", 180, 250)
    for code in ("104", "104.1"):
        for c in sym(root, code).iter(q("coords")):
            c.text = re.sub(r"(-?)490\b", r"\g<1>525", c.text or "")
    # 105 Earth wall -> 105.1 (errata 20.01.2024).
    rename(root, "105", "Earth wall", "105.1")
    # 105.2 Retaining earth wall (new, 20.01.2024): 0.18 line, half dots
    # ø0.45 every 1.0 mm, shifted 0.07 mm (3.8). Geometry from PR #2524.
    insert_after(
        root,
        "105.1",
        borrowed(
            pr_root,
            "105.200",
            "105.2",
            "Retaining earth wall",
            pr_to_new,
            "A retaining earth wall is an abrupt change in ground level which can be clearly distinguished "
            "from its surroundings used for minor peat edges and cultivation terraces. If such a feature is "
            "higher than 1 m, it should be drawn with the symbol Earth bank (104). Minimum height: 0.5 m, "
            "minimum length (isolated): 1.4 mm.",
        ),
    )
    set_top(root, "105.2", "line_symbol", "minimum_length", 1400)
    # 107: minimum length 1.15 mm; 108: two dots (0.7 mm) (spec text).
    set_top(root, "107", "line_symbol", "minimum_length", 1150)
    set_top(root, "108", "line_symbol", "minimum_length", 700)

    # --- Rock and boulders -----------------------------------------------
    # 203 Rocky pit or cave -> 203.1 (20.01.2024). Mapper's variant with a
    # distinct entrance stays available as 203.1.1.
    rename(root, "203.1", "Rocky pit or cave")
    rename(root, "203.2", "Rocky pit or cave, with a distinct entrance", "203.1.1")
    # 203.2 Dangerous pit (new): black ring 0.35 mm, 0.9 mm outer measure,
    # white centre ("Colour: black, white", p. 20).
    pit = ET.Element(q("symbol"), {"type": "1", "id": "0", "code": "203.2", "name": "Dangerous pit"})
    ET.SubElement(pit, q("description")).text = (
        "A highly dangerous pit, vertical shaft or abyss where a fall into the pit could cause severe "
        "injury or death. It is strongly recommended not to use such a feature as a control point. "
        "Footprint: 13.5 m diameter."
    )
    ET.SubElement(
        pit,
        q("point_symbol"),
        {
            "inner_radius": "100",
            "inner_color": str(ci["White over green and brown"]),
            "outer_width": "350",
            "outer_color": str(ci["Black 100%"]),
            "elements": "0",
        },
    )
    insert_after(root, "203.1.1", pit)
    # 206: name; minimum area 0.3 mm² (2022 / spec text).
    rename(root, "206", "Gigantic boulder or rock pillar")
    set_top(root, "206", "area_symbol", "min_area", 300)

    # --- Water and marsh -------------------------------------------------
    # 301/307 bank line and outline 0.18 -> 0.12 (20.01.2024).
    set_attr(root, "301.4", "line_symbol", "line_width", 180, 120)
    set_attr(root, "307.2", "line_symbol", "line_width", 180, 120)
    # 308 minimum graphic 0.10 -> 0.12 (20.01.2024); minimum area 0.5 x 0.4 mm.
    set_attr(root, "308.1", "line_symbol", "line_width", 100, 120)
    set_top(root, "308", "area_symbol", "min_area", 200)
    # Minimum areas (spec text): 301 0.55² mm, 302 0.7² (inside) / 0.55² (full colour).
    set_top(root, "301.1", "area_symbol", "min_area", 303)
    set_top(root, "301.3", "area_symbol", "min_area", 303)
    set_top(root, "302.1", "area_symbol", "min_area", 490)
    set_top(root, "302.5", "area_symbol", "min_area", 303)
    # 309 Narrow marsh: two dots (0.7 mm).
    set_top(root, "309", "line_symbol", "minimum_length", 700)

    # --- Vegetation ------------------------------------------------------
    set_top(root, "401", "area_symbol", "min_area", 303)  # 0.55 x 0.55 mm
    set_attr(root, "410.4", "line_symbol", "line_width", 350, 250)  # minimum width 0.25 mm
    set_attr(root, "415", "line_symbol", "line_width", 140, 100)  # 20.01.2020
    set_top(root, "416", "line_symbol", "minimum_length", 2000)  # 5 dots (2.0 mm)
    # 418: green dot ø0.6 with a 0.2 mm white dot (spec p. 29).
    set_attr(root, "418", "point_symbol", "inner_radius", 50, 100)

    # --- Man-made features -----------------------------------------------
    set_attr(root, "501.2", "line_symbol", "line_width", 140, 100)  # bordered with 0.1 mm
    set_top(root, "501.1", "area_symbol", "min_area", 1000)  # 1 x 1 mm
    # 501.2 on its own in the road-outline black, as inside 501, so a road joining
    # the paved area covers it either way (Mapper: the black above purple).
    set_top(root, "501.2", "line_symbol", "color", ci["Black 100% for road outline"])
    rename(root, "508", "Narrow ride or linear trace through the terrain")
    # Private parts: Mapper's names carry its old colours and codes.
    for top, names in (
        ("501", {"501.1": ("501.1", "Paved area, fill"), "501.2": ("501.2", "Paved area, bounding line")}),
        (
            "502.2",
            {
                "501.1": ("502.2.1", "Road with two carriageways, outer part"),
                "501.2": ("502.2.2", "Road with two carriageways, inner part"),
            },
        ),
        ("508.2", {"508.4.1": ("508.2.1", "White background")}),
        ("508.3", {"508.2.1": ("508.3.1", "Green 30% background")}),
        ("508.4", {"508.3.1": ("508.4.1", "Green 60% background")}),
    ):
        for part in sym(root, top).iter(q("part")):
            s = part.find(q("symbol"))
            if s is None:  # a reference to a symbol of the set (508)
                continue
            code, name = names[attr(s, "code")]
            s.set("code", code)
            s.set("name", name)
    # 532 Stairway: "Colour: black." (p. 36), where symbols with white say so
    # (203.2, 417, 509). Mapper fills it white over green, hiding what is
    # under the steps; nothing between the lines here.
    for code in ("532", "532.1"):
        set_top(root, code, "line_symbol", "color", -1)
    # 509 Railway (p. 32): black, 0.35 mm between the 0.1 mm edges (0.45 mm
    # overall), white dashes 1.0 mm every 2.5 mm. IOF colour order puts white
    # above black, so draw it as Mapper PR #2524 does: a solid black 0.45 mm
    # line with 0.25 mm white dashes on top (Mapper's version was white with
    # black dashes and borders, which the new order would hide).
    dashes, base = (child(p, "symbol", "line_symbol") for p in sym(root, "509").iter(q("part")))
    dashes.set("color", str(ci["White for railroad"]))
    dashes.attrib.update(line_width="250", dash_length="1000", break_length="1500")
    base.set("color", str(ci["Black 100%"]))
    base.set("line_width", "450")
    base.attrib.pop("dashed", None)
    base.remove(child(base, "borders"))
    for p in sym(root, "509").iter(q("part")):
        s = child(p, "symbol")
        s.set(
            "name",
            {"509.0.1": "Railway helper: inner white dashes", "509.0.2": "Railway helper: black line"}[attr(s, "code")],
        )
    # 513 Wall -> 513.1 (23.01.2022); 513.2 Retaining wall (new): 0.14 line,
    # half dots ø0.40 every 1.0 mm shifted 0.05 mm, minimum length 1.4 mm (3.8,
    # 20.01.2024). PR #2524 draws the line 0.16 mm; corrected here.
    rename(root, "513", "Wall", "513.1")
    wall = borrowed(
        pr_root,
        "513.200",
        "513.2",
        "Retaining wall",
        pr_to_new,
        "A retaining wall. Minimum height: 0.5 m. Minimum length (isolated): 1.4 mm.",
    )
    next(wall.iter(q("line_symbol"))).set("line_width", "140")
    for a in ("dash_length", "break_length", "in_group_break_length"):  # not dashed; tidy PR leftovers
        next(wall.iter(q("line_symbol"))).set(
            a, {"dash_length": "4000", "break_length": "1000", "in_group_break_length": "500"}[a]
        )
    insert_after(root, "513.1", wall)
    set_top(root, "520", "area_symbol", "min_area", 1000)  # 1 x 1 mm
    set_top(root, "521", "area_symbol", "min_area", 250)  # 0.5 x 0.5 mm
    set_top(root, "521.3", "area_symbol", "min_area", 25000)  # dark grey only above 75 x 75 m
    rename(root, "529", "Prominent uncrossable line feature")

    # --- Technical symbols -------------------------------------------------
    # 601 blue north lines 0.18 -> 0.12 (23.01.2022).
    set_attr(root, "601.3", "line_symbol", "line_width", 180, 120)
    set_attr(root, "601.4", "pattern", "line_width", 180, 120)

    # --- Course planning -----------------------------------------------------
    # 709: hatch 0.25 -> 0.2 mm, gap 0.8 -> 1.2 mm, minimum 3 x 3 mm (23.01.2022).
    set_attr(root, "709", "pattern", "line_width", 250, 200)
    set_attr(root, "709", "pattern", "line_spacing", 800, 1200)
    set_top(root, "709", "area_symbol", "min_area", 9000)
    # 715 Continuing point after map exchange (new, 20.01.2024): ø5.0 mm (CC)
    # circle with a triangle, 0.35 mm, lower purple. Geometry from PR #2524.
    cont = borrowed(
        pr_root,
        "715",
        "715",
        "Continuing point after map exchange",
        pr_to_new,
        "Symbol marking the continuation of the course after the map flip or the map exchange. "
        "The triangle points in the direction of the following control.",
    )
    last_7xx = [attr(s, "code") for s in symbols_of(root) if attr(s, "code").startswith("71")][-1]
    insert_after(root, last_7xx, cont)

    # --- Audit against the symbol pages (minimum sizes, fonts, options) --------
    set_top(root, "214", "area_symbol", "min_area", 1000)  # 1 x 1 mm
    set_top(root, "215", "line_symbol", "minimum_length", 1000)  # 1 mm
    # 405: openings may be 0.7 x 0.7 mm inside 408; Mapper's minimum area only
    # warns, so it is the smallest legal size.
    set_top(root, "405", "area_symbol", "min_area", 490)
    for code in ("404", "404.1"):
        set_top(root, code, "area_symbol", "min_area", 6250)  # 2.5 x 2.5 mm
    set_top(root, "414.1", "area_symbol", "min_area", 4000)  # 2 x 2 mm, as 414
    set_top(root, "522.1", "area_symbol", "min_area", 360)  # 0.6 x 0.6 mm
    set_top(root, "711", "line_symbol", "minimum_length", 6000)  # 2 symbols (6 mm)
    # 501 Paved area: the combined symbol's own parts too (0.1 mm line, 1 x 1 mm).
    set_attr(root, "501", "line_symbol", "line_width", 140, 100)
    set_attr(root, "501", "area_symbol", "min_area", 500, 1000)
    # 704: "Font: Arial, 4.0 mm" (Mapper's 5.588 mm font size gives 4.0 mm digits).
    next(sym(root, "704").iter(q("font"))).set("family", "Arial")
    # 401/402: "yellow (or yellow 75%)".
    yellow, y75 = ci["Yellow 100% area symbols"], ci["Yellow 75% area symbols"]
    for base, new, after, name in (
        ("401", "401.1", "401", "Open land, yellow 75%"),
        ("402", "402.2", "402.1", "Open land with scattered trees, yellow 75%"),
        ("402.1", "402.3", "402.2", "Open land with scattered bushes (green dots), yellow 75%"),
    ):
        insert_after(root, after, recoloured(sym(root, base), new, name, yellow, y75))
    # 523: "Ruins that are so small that they cannot be drawn to scale may be
    # represented using a solid line" (p. 34).
    solid = copy.deepcopy(sym(root, "523"))
    solid.set("code", "523.2")
    solid.set("name", "Ruin, solid line (small ruins)")
    next(solid.iter(q("line_symbol"))).attrib.pop("dashed")
    insert_after(root, "523.1", solid)
    # 710 Crossing point is a line symbol (L): "two lines curving outwards. The
    # lines shall reflect the length of the crossing." 0.35 mm lines 0.6 mm
    # apart (IM), at least 3.0 mm (p. 38). Mapper's 710 is a fixed-size point.
    syms = symbols_of(root)
    old = sym(root, "710")
    syms.insert(list(syms).index(old), crossing_point_line(ci["Lower purple for course overprint"]))
    syms.remove(old)

    # --- Measured against the drawings (3.7 is at 1:15 000, 3.8 at 10x) --------
    # 701: the 6.0 mm side is centre to centre (the 1:15 000 drawing measures
    # 5.97 mm between the line centres, as ISSprOM's 7.0 mm does); Mapper's
    # triangle is 6.0 mm outside, 5.39 mm centre to centre.
    set_element_coords(sym(root, "701"), 0, "-3000 1732;0 -3464;3000 1732;-3000 1732 18;")
    # 112, 303: 0.7 x 0.8 mm, centre 0.498 mm above the tip (3.8); Mapper's tip
    # is 0.489 mm (203's value), 0.79 mm high. Inner tip keeps the 0.18 mm arms.
    for code in ("112", "303"):
        set_element_coords(sym(root, code), 0, "154 -302;350 -302;0 498;-350 -302;-154 -302;0 49;154 -302 2;")
    # 525: 1.0 x 1.0 mm (OM), centre 0.308 mm below the top (3.8); Mapper's is
    # 0.99 mm high, centre 0.388 mm down.
    set_element_coords(sym(root, "525"), 0, "0 -228;0 692;")
    set_element_coords(sym(root, "525"), 1, "-500 -228;500 -228;")
    # 527: 0.9 x 0.9 mm (OM), centre 0.354 mm below the apex (3.8); Mapper's
    # apex is 0.012 mm too high (0.912 mm overall).
    set_element_coords(sym(root, "527"), 0, "0 -262;0 546;")
    set_element_coords(sym(root, "527"), 1, "-410 -25;0 -262;410 -25;")
    # 202 Cliff without tags: "Ends of the base line must be rounded if no tags
    # appear" (p. 19); Mapper's are flat. (201: "rounded or square", left square.)
    for code in ("202", "202.1"):
        set_top(root, code, "line_symbol", "cap_style", 1)
    # 106, 514, 517: "2.0 (CC)" is dash + gap: 1.65 mm dashes, 0.35 mm gaps
    # (the 1:7 500 drawings measure 1.651 / 0.349); Mapper's dashes are 2.0 mm.
    for code in ("106", "514", "517"):
        set_top(root, code, "line_symbol", "dash_length", 1650)

    # --- Full audit against the drawings and text (labels are map mm) ---------
    # Ticks: the labelled length is the part beyond the line's edge (3.8: 104,
    # 201, 202, 518, 528, 529), as Mapper draws most of them.
    # 103: slope line 0.4 mm (OM) beyond the 0.1 mm form line (Mapper: 0.42).
    edit_coords(sym(root, "103.1"), lambda x, y: (x, -450 if y == -470 else y))
    # 102: the drawing has a slope line on the index contour too (0.14 mm,
    # 0.4 mm beyond the 0.25 mm line); Mapper has none.
    slope = copy.deepcopy(sym(root, "101.1"))
    slope.set("code", "102.2")
    slope.set("name", "Slope line, index contour")
    child(slope, "description").text = "Use this symbol for slope lines on index contours."
    edit_coords(slope, lambda x, y: (x, -525 if y == -470 else y))
    insert_after(root, "102.1", slope)
    # 202 with tags: tags 0.4 mm beyond the line (3.8); Mapper's inner ones 0.375.
    edit_coords(sym(root, "202.2"), lambda x, y: (x, 525 if y == 500 else y))
    # 202 without tags: "min. 0.65 (OM)" with round ends (p. 19): 0.4 mm of line.
    set_top(root, "202", "line_symbol", "minimum_length", 400)
    edit_coords(sym(root, "202.1"), lambda x, y: (200 if x == 300 else -200 if x == -300 else x, y))
    # 105.1: "Minimum length: 1.4 mm" (Mapper: none).
    set_top(root, "105.1", "line_symbol", "minimum_length", 1400)
    # 512: end ticks at 60° (p. 32), 0.4 mm beyond the 0.18 mm line; Mapper's
    # are at 55°. 512.2 footbridge: 0.5 mm (OM) past each side of a 0.3 mm
    # watercourse, 1.3 mm long (Mapper: 1.25).
    for code in ("512", "512.1"):
        edit_coords(sym(root, code), lambda x, y: (x - 48 * (x > 0) + 48 * (x < 0), y) if y == -436 else (x, y))
    edit_coords(sym(root, "512.2"), lambda x, y: (x, 650 if y == 625 else -650 if y == -625 else y))
    # 516, 517: ticks at 60°, 0.40 mm beyond the 0.14 mm line (3.8), as 518;
    # Mapper's reach 0.42.
    for code in ("516", "517"):
        edit_coords(sym(root, code), lambda x, y: (240, 416) if (x, y) == (250, 433) else (x, y))
    # Minimum areas: 405 openings may be 0.55 x 0.55 mm inside 410 (p. 27);
    # the 408 and 410 variants as their spec symbols (0.7 x 0.7, 0.55 x 0.55).
    set_top(root, "405", "area_symbol", "min_area", 303)
    for code in ("408", "408.1", "408.2"):
        set_top(root, code, "area_symbol", "min_area", 490)
    for code in ("410", "410.1", "410.2", "410.3"):
        set_top(root, code, "area_symbol", "min_area", 303)
    # 406 / 408 "Minimum width: 0.4 mm / 0.3 mm": line symbols for them, as
    # Mapper has for 410 (410.4).
    for code, after, name, colour, width in (
        ("406.2", "406.1", "Vegetation: slow running, minimum width", "Green 30% area symbols", 400),
        ("408.3", "408.2", "Vegetation: walk, minimum width", "Green 60% area symbols", 300),
    ):
        narrow = copy.deepcopy(sym(root, "410.4"))
        narrow.set("code", code)
        narrow.set("name", name)
        child(narrow, "description").text = "Use this symbol for areas at the minimum width."
        ls = child(narrow, "line_symbol")
        ls.set("color", str(ci[colour]))
        ls.set("line_width", str(width))
        insert_after(root, after, narrow)
    # Dot and triangle patterns: the spec's neighbour distances and densities
    # (113, 208-212); Mapper's patterns put dots too close.
    for code, pattern in ISOM_PATTERNS.items():
        set_pattern(sym(root, code), pattern)
    # 419: green X 0.9 x 0.9 mm (OM) (3.8); Mapper's is 0.907. The 0.36 mm
    # white mask (0.09 mm all round) keeps its line ends at ±0.45 mm.
    edit_coords(sym(root, "419"), lambda x, y: (x * 386 / 390, y * 386 / 390) if abs(x) == 390 else (x, y))
    # 713 Refreshment point (3.8): cup 3.5 x 3.5 mm (OM), 0.4 mm lines, rim
    # 1.1 mm (OM) high, sides tapering to a rounded 2.1 mm base, centre
    # 1.879 mm above the bottom. Mapper's cup is 3.08 x 3.78 mm.
    cup = sym(root, "713")
    # The outline is fitted to the drawing (within 0.03 mm).
    set_element_coords(cup, 0, "-1550 -1071;-878 1500;")
    set_element_coords(cup, 1, "1550 -1071;878 1500;")
    set_element_coords(cup, 2, bezier_ellipse(0, -1071, 1550, 350))
    set_element_coords(cup, 3, "-878 1500 1;-836 1660;-500 1679;0 1679 1;500 1679;836 1660;878 1500;")

    spec_descriptions(root, spec_texts(spec_pdf))
    simple_course_start(root, 6000)  # as 701 (6.0 mm CC)
    pylon_dash_symbols(root)
    renumber_ids(root)
    child(root, "notes").text = (
        "ISOM 2017-2 Revision 6 (January 2024), colours per IOF Printing and Colour "
        "Definitions Revision 4 (September 2024). Built by blaze "
        "(scripts/omapper/build_symbol_sets.py) from OpenOrienteering Mapper " + UPSTREAM_SHA[:10] + "."
    )
    return tree


# --------------------------------------------------------------------------
# 1:15 000 -> 1:10 000 (ISOM 2.4: enlarged 150 %), as Mapper's generator does
# --------------------------------------------------------------------------
LENGTHS = {
    "line_symbol": (
        "line_width",
        "minimum_length",
        "start_offset",
        "end_offset",
        "segment_length",
        "end_length",
        "dash_length",
        "break_length",
        "in_group_break_length",
        "mid_symbol_distance",
        "pointed_cap_length",
    ),
    "border": ("width", "shift", "dash_length", "break_length"),
    "pattern": ("line_spacing", "line_offset", "offset_along_line", "line_width", "point_distance"),
    "point_symbol": ("inner_radius", "outer_width"),
    "font": ("size",),
    "text": ("character_spacing",),
    "framing": ("line_half_width", "shadow_x_offset", "shadow_y_offset"),
    "line_below": ("width", "distance"),
}
COUNTS = {"line_symbol": ("minimum_mid_symbol_count", "minimum_mid_symbol_count_when_closed")}
NOT_SCALED = {"602", "999"}  # registration mark, Mapper logo


def scaled(tree: ET.ElementTree[ET.Element], k: float, scale: int) -> ET.ElementTree[ET.Element]:
    tree = copy.deepcopy(tree)
    root = root_of(tree)

    def rnd(v):
        return int(math.floor(v + 0.5))

    for s in symbols_of(root):
        if s.get("code") in NOT_SCALED:
            continue
        for e in s.iter():
            tag = e.tag.split("}")[1]
            for a in LENGTHS.get(tag, ()):
                if a in e.attrib:
                    e.set(a, str(rnd(int(attr(e, a)) * k)))
            for a in COUNTS.get(tag, ()):
                if a in e.attrib:
                    e.set(a, str(rnd(int(attr(e, a)) * k)))
            if tag == "area_symbol" and "min_area" in e.attrib:
                e.set("min_area", str(rnd(int(attr(e, "min_area")) * k * k)))
            if tag == "coords" and e.text:
                pts = []
                for p in e.text.split(";"):
                    v = p.split()
                    if len(v) >= 2:
                        v[0], v[1] = str(rnd(int(v[0]) * k)), str(rnd(int(v[1]) * k))
                    pts.append(" ".join(v))
                e.text = ";".join(pts)
    child(root, "georeferencing").set("scale", str(scale))
    return tree


# --------------------------------------------------------------------------
# ISSprOM 2019-2 Revision 6 (from PR #2504)
# --------------------------------------------------------------------------
# IOF Printing and Colour Definitions Rev 4, p. 6, ISSprOM column, in order.
# ("levles" in the IOF table is spelled "levels" here.)
ISSPROM_COLOURS = [
    ("Upper purple for course overprint", (35, 85, 0, 0), PURPLE, True),
    ("White for course overprint", (0, 0, 0, 0), [(0, BLACK)], True),
    ("Purple 50% area symbol", (18, 43, 0, 0), [(0.5, PURPLE)], False),
    ("White for railroad", (0, 0, 0, 0), [(0, BLACK)], True),
    ("Black 100%", (0, 0, 0, 100), BLACK, False),
    ("Green 100% point symbols", (80, 0, 100, 0), GREEN, False),
    ("Lower purple for course overprint", (35, 85, 0, 0), [(1, PURPLE)], False),
    ("Dark green line symbols", (100, 0, 80, 30), [(1, GREEN), (0.3, BLACK)], False),
    ("Blue 100% point and line symbols", (100, 0, 0, 0), BLUE, False),
    ("Brown 100%", (25, 75, 100, 0), BROWN, False),
    ("White stripes for area passable at two levels", (0, 0, 0, 0), [(0, BLACK)], True),
    ("Brown 50% for road infill", (10, 35, 50, 0), [(0.5, BROWN)], True),
    ("Brown 30% for road infill", (6, 23, 33, 0), [(0.3, BROWN)], True),
    ("Black 100% for road outline", (0, 0, 0, 100), [(1, BLACK)], False),
    ("Black 50% for large buildings", (0, 0, 0, 50), [(0.5, BLACK)], False),
    ("Black 20% for canopy", (0, 0, 0, 20), [(0.2, BLACK)], False),
    ("Blue 100% area symbols", (100, 0, 0, 0), [(1, BLUE)], False),
    ("Blue 70% area symbols", (70, 0, 0, 0), [(0.7, BLUE)], False),
    ("Blue 50% area symbols", (50, 0, 0, 0), [(0.5, BLUE)], False),
    ("Blue 30% area symbols", (30, 0, 0, 0), [(0.3, BLUE)], False),
    ("White over green and brown", (0, 0, 0, 0), [(0, GREEN)], True),
    ("Brown 50% for paved area", (10, 35, 50, 0), [(0.5, BROWN)], False),
    ("Brown 30% for paved area", (6, 23, 33, 0), [(0.3, BROWN)], False),
    ("Olive green", (38, 27, 100, 0), [(0.5, GREEN), (1, YELLOW)], False),
    ("Dark green area symbols", (100, 0, 80, 30), [(1, GREEN), (0.3, BLACK)], False),
    ("Green 100% area symbols", (80, 0, 100, 0), [(1, GREEN)], False),
    ("Green 60% area symbols", (48, 0, 60, 0), [(0.6, GREEN)], False),
    ("Green 30% area symbols", (24, 0, 30, 0), [(0.3, GREEN)], False),
    ("Black 35% area symbols", (0, 0, 0, 35), [(0.35, BLACK)], False),
    ("White over Yellow", (0, 0, 0, 0), [(0, YELLOW)], True),
    ("Black for cultivated land and sandy ground", (0, 0, 0, 100), [(1, BLACK)], False),
    ("Yellow 100% area symbols", (0, 27, 79, 0), YELLOW, False),
    # Not ticked for ISSprOM in the IOF table, but ISSprOM 401 allows it
    # (errata 01.02.2024); same colour as ISOM's.
    ("Yellow 75% area symbols", (0, 20, 59, 0), [(0.75, YELLOW)], False),
    ("Yellow 50% area symbols", (0, 14, 40, 0), [(0.5, YELLOW)], False),
]

PR2504_TO_IOF = {
    "Dark green line symbols ISSprOM": "Dark green line symbols",
    "Black 50% for large buildings and tramway": "Black 50% for large buildings",
    "Yellow 100% + Green 50%": "Olive green",
    "dev Green100% above Yellow (ISOM 407 & 409)": "Green 100% area symbols",
    "Black 30% area symbols": None,  # unused
    "White over yellow": "White over Yellow",
    # Mapper logo colours: the logo (999) is removed.
    "Mapper Logo Orange": None,
    "Mapper Logo Blue 50%": None,
    "Mapper Logo Black": None,
    "Mapper Logo Black 25%": None,
}


def fix_issprom(path: Path, spec_pdf: Path) -> ET.ElementTree[ET.Element]:
    tree = ET.parse(path)
    root = root_of(tree)
    iof = {n for n, *_ in ISSPROM_COLOURS}
    only_spec_symbols(root, MAPPER_EXTRAS)
    rebuild_colours(root, ISSPROM_COLOURS, lambda old, typ, code: old if old in iof else PR2504_TO_IOF[old], {})
    ci = {n: i for i, (n, *_) in enumerate(ISSPROM_COLOURS)}

    # Names: drop the PR's layout leftovers ("(L)", "(A", "&#13;", padding).
    for s in root.iter(q("symbol")):  # nested parts of combined symbols too
        if s.get("name") is None:
            continue
        n = re.sub(r"\s*\((?:[LAPT](?:, *[LAPT])*\)?)?\s*$", "", attr(s, "name").replace("\r", ""))
        s.set("name", n.strip())
    for code, name in (
        ("513.2", "Passable retaining wall"),
        ("510", "Power line, cableway or ski lift"),
        ("512.3", "Area runnable at lower level"),
    ):
        sym(root, code).set("name", name)

    # Unique codes (Mapper and blaze look symbols up by code).
    def recode(code, name, new):
        s = next(s for s in symbols_of(root) if s.get("code") == code and s.get("name") == name)
        s.set("code", new)

    recode("105.1", "Earth wall, minimum size", "105.1.1")
    recode("202.4", "Small vertical passable rock face, minimum size", "202.3")
    # The PR's other 202.4, a flat-ended top line for hand-placed tags (202.5), is
    # dropped: use 202 (tags) or 202.1 (no tags, rounded ends as the spec requires).
    syms_ = symbols_of(root)
    syms_.remove(
        next(
            s
            for s in syms_
            if s.get("code") == "202.4" and s.get("name", "").startswith("Passable rock face, top line")
        )
    )
    syms_.set("count", str(len(list(syms_))))
    recode("210.1", "Stony ground, single dot", "210.2")
    recode("410.1", "Vegetation: fight, minimum width", "410.2")
    # Spec codes for the base symbols of 501 and 505.
    recode("501.0", "Paved area, light traffic", "501")
    recode("505.1", "Unpaved footpath or track, footprint: 1.4 m", "505")

    # 509.1 Railway (p. 21, as ISOM): 0.1 mm edges 0.35 mm apart (CC), i.e. a
    # 0.45 mm black line with 0.25 mm white dashes 1.0 mm long, 1.5 mm apart.
    for ls in sym(root, "509.1").iter(q("line_symbol")):
        name = ISSPROM_COLOURS[int(attr(ls, "color"))][0]
        ls.set("line_width", {"Black 100%": "450", "White for railroad": "250"}[name])

    # 715 (p. 29): ø6.0 mm (CC) circle, 0.35 mm, with the triangle of ISOM's
    # 715 scaled to it (the PR draws a 6.35 mm circle).
    p = next(sym(root, "715").iter(q("point_symbol")))
    p.set("inner_radius", str(3000 - 175))
    k = 3000 / 2500
    tri = [(-2003, 1155), (0, -2311), (2003, 1155), (-2003, 1155)]
    obj = next(sym(root, "715").iter(q("object")))
    coords = list(obj.iter(q("coord")))
    for c, (x, y) in zip(coords, tri):
        c.set("x", str(round(x * k)))
        c.set("y", str(round(y * k)))
    container = child(obj, "coords")
    n_tri = len(tri)
    for c in list(container)[n_tri:]:  # the PR closes the triangle with a stray (0, 0)
        container.remove(c)
    container.set("count", str(len(tri)))
    list(container)[-1].set("flags", "18")

    # --- Audit against the symbol pages -------------------------------------
    # Course circles are given centre to centre (p. 28); the PR uses the
    # diameter as Mapper's inner radius, drawing them 0.35 mm too big.
    next(sym(root, "703").iter(q("point_symbol"))).set("inner_radius", str(3000 - 175))  # ø6.0 (CC)
    set_attr(root, "706", "point_symbol", "inner_radius", 2500, 2500 - 175)  # ø5.0 (CC)
    set_attr(root, "706", "point_symbol", "inner_radius", 3500, 3500 - 175)  # ø7.0 (CC)
    set_top(root, "707", "line_symbol", "break_length", 500)  # dashes 2.0 / 0.5 mm
    # 513.2: minimum length 2.4 -> 1.4 mm (errata 01.02.2024).
    set_top(root, "513.2", "line_symbol", "minimum_length", 1400)
    # 310: lines 0.12 mm (p. 15).
    set_attr(root, "310", "line_symbol", "line_width", 100, 120)
    # 302: the outline is a line symbol colour.
    next(sym(root, "302.1").iter(q("line_symbol"))).set("color", str(ci["Blue 100% point and line symbols"]))
    # Minimum sizes from the spec text.
    set_top(root, "206", "area_symbol", "min_area", 750)  # 0.75 mm²
    for code in ("301.3", "301.4"):
        set_top(root, code, "area_symbol", "min_area", 500)  # 0.5 mm² (inside)
    for code in ("402", "402.1", "404", "404.1", "501.3", "501.3.1"):
        set_top(root, code, "area_symbol", "min_area", 6250)  # 6.25 mm²
    # 405: openings may be 0.3 mm² inside 410; Mapper's minimum only warns.
    set_top(root, "405", "area_symbol", "min_area", 300)
    for code in ("414", "414.1"):
        set_top(root, code, "area_symbol", "min_area", 4000)  # 4 mm²
    set_top(root, "510", "line_symbol", "minimum_length", 3750)  # 3.75 mm
    set_top(root, "520", "area_symbol", "min_area", 250)  # 0.25 mm²
    set_attr(root, "714", "area_symbol", "min_area", 500, 250)  # 0.25 mm²
    # 532 Stairway: "Colour: black." (p. 27), where symbols with white say so;
    # the PR fills it brown. Nothing between the lines, as in ISOM.
    for code in ("532", "532.1", "532.8", "532.9"):
        set_top(root, code, "line_symbol", "color", -1)
    # 501.4.4 and 505 (the 1.4 / 1.6 mm paths): fill in the road-infill brown like
    # the wider ones; the PR's paved-area brown lies below green and blue areas,
    # so the path's fill vanished wherever it crossed them.
    for code, brown in (("501.4.4", "Brown 50% for road infill"), ("505", "Brown 30% for road infill")):
        set_top(root, code, "line_symbol", "color", ci[brown])
    # 509.2 Tramway: "Colour: black." Black 100%, not the road-outline black the
    # PR uses, which a path's infill covers where it crosses the tramway.
    for b in sym(root, "509.2").iter(q("border")):
        b.set("color", str(ci["Black 100%"]))
    # 512.3 over 709: "replaced with colour 100% upper purple within striped area"
    # (p. 23). Upper purple between the area's own white stripes (the PR: lower
    # purple and the course-overprint white).
    stripes, purple = sym(root, "512.3.1").iter(q("pattern"))
    stripes.set("color", str(ci["White stripes for area passable at two levels"]))
    purple.set("color", str(ci["Upper purple for course overprint"]))
    # 207: "permitted to enlarge this symbol by 20% (edge length 1.44 mm)".
    insert_after(root, "207", enlarged(sym(root, "207"), "207.1", "Boulder cluster, large", 1.2))
    # 410: "green / green 60% / green 30%" (errata 01.02.2024): better running in
    # one direction shown with white, green 30% or green 60% stripes.
    sym(root, "410.1").set("name", "Vegetation: fight, normal running in one direction")
    for new, after, name, colour in (
        ("410.3", "410.2", "Vegetation: fight, slow running in one direction", "Green 30% area symbols"),
        ("410.4", "410.3", "Vegetation: fight, walk in one direction", "Green 60% area symbols"),
    ):
        insert_after(root, after, recoloured(sym(root, "410.1"), new, name, -1, ci[colour]))
    # 408: "a regular pattern of white / green 30% stripes is left in the screen to
    # show the direction of better running" (p. 18); the PR has only white.
    insert_after(
        root,
        "408.1",
        recoloured(
            sym(root, "408.1"),
            "408.2",
            "Vegetation: walk, slow running in one direction",
            -1,
            ci["Green 30% area symbols"],
        ),
    )
    # 512.1: equilateral triangles of side 0.7 mm (4.8, p. 30: 0.606 mm high),
    # side by side every 0.7 mm (p. 22). The PR's are 0.7 mm high, every 0.65 mm,
    # so they overlap.
    edit_coords(sym(root, "512.1"), lambda x, y: (x, -606 if y == -700 else y))
    set_top(root, "512.1", "line_symbol", "segment_length", 700)
    # "Minimum: one triangle in complex situation" (p. 22): the line's triangle
    # as a point for a single one, its origin on the base like the line's.
    tri = ET.Element(
        q("symbol"), {"type": "1", "id": "0", "code": "512.1.1", "name": "Bridge or tunnel entrance, single triangle"}
    )
    ET.SubElement(tri, q("description")).text = (
        "Use this symbol for a single triangle, on the edge and pointing away from the passage."
    )
    tri.append(copy.deepcopy(child(sym(root, "512.1"), "line_symbol", "mid_symbol", "symbol", "point_symbol")))
    insert_after(root, "512.1", tri)
    # 710.2 Crossing section (L): two 0.35 mm lines 1.5 mm apart curving outwards
    # (p. 29), upper purple; the PR draws one side only.
    old = sym(root, "710.2")
    syms_ = symbols_of(root)
    syms_.insert(
        list(syms_).index(old),
        crossing_point_line(
            ci["Upper purple for course overprint"],
            "710.2",
            "Crossing section",
            750,
            1000,
            "A crossing section through or over a building, wall or fence, or across a road or railway or through a "
            "tunnel or an out-of-bounds area is drawn on the map as a linear object, according to the plan shape.",
        ),
    )
    syms_.remove(old)
    # 402: the dots are cut at the area's edge (as the drawing, p. 16, and 402.1,
    # 404, 404.1); the PR keeps whole dots whose centre is inside.
    for pat in child(sym(root, "402"), "area_symbol").iter(q("pattern")):
        pat.attrib.pop("no_clipping", None)
    # 401: "If yellow coloured areas become dominant, a screen (75% instead of
    # full yellow) may be used" (errata 01.02.2024).
    insert_after(
        root,
        "401",
        recoloured(
            sym(root, "401"),
            "401.1",
            "Open land, yellow 75%",
            ci["Yellow 100% area symbols"],
            ci["Yellow 75% area symbols"],
        ),
    )

    # --- Measured against the precise drawings (4.8, 10x) ---------------------
    # 115: sides 1.35 mm (OM) with 0.25 mm lines, i.e. 0.917 mm centre to centre;
    # the PR's are 0.746 (1.18 mm outside).
    edit_coords(sym(root, "115"), lambda x, y: (x * 917 / 746, y * 917 / 746))
    # 111, 312: centre 0.296 mm above the bottom; the PR's is 0.465.
    for code in ("111", "312"):
        edit_coords(sym(root, code), lambda x, y: (x, y - 169))
    # 112, 203, 303: 1.1 x 1.25 mm, centre 0.778 mm above the tip; the PR's is
    # 1.092 mm wide with the centre 0.841 mm up (203.1 is the inverted variant).
    for code, dy in (("112", -63), ("203", -63), ("303", -63), ("203.1", 63)):
        edit_coords(sym(root, code), lambda x, y, dy=dy: (x * 1100 / 1092, y + dy))
    # 525: 1.5 x 1.5 mm (OM), centre 0.462 mm below the top; the PR's is
    # 1.61 mm high, centre 0.492 mm down.
    edit_coords(sym(root, "525"), lambda x, y: (x, {-382: -352, 1118: 1038}.get(y, y)))
    # 527: arms end 1.5 mm apart and the stem 1.5 mm below the apex (centre
    # lines), centre 0.59 mm below the apex; the PR's centre is 0.481 down.
    edit_coords(sym(root, "527"), lambda x, y: (x, y - 109))

    # --- Full audit against the drawings and text (labels are map mm) ---------
    # 105.1.1 (minimum size): the 105.1 dot (ø0.7) and line (0.27); the PR has
    # ø0.6 and 0.21. 107.1: 0.37 mm wide like 107 (the PR: 0.36).
    set_attr(root, "105.1.1", "point_symbol", "inner_radius", 300, 350)
    set_attr(root, "105.1.1", "line_symbol", "line_width", 210, 270)
    edit_coords(sym(root, "107.1"), lambda x, y: (185 if x == 180 else -185 if x == -180 else x, y))
    # 202.1 (round ends): 1.1 mm (OM) like 202.3, its minimum size: 0.8 mm of line.
    set_top(root, "202.1", "line_symbol", "minimum_length", 800)
    # 408.1 / 410.1: white stripes over the screen as 406.1 and ISOM (the PR
    # leaves gaps, which show whatever lies below), at the spec symbols'
    # minimum areas (408: 0.5, 410: 0.3 mm²).
    for code, colour in (("408.1", "Green 60% area symbols"), ("410.1", "Green 100% area symbols")):
        a = child(sym(root, code), "area_symbol")
        a.set("inner_color", str(ci[colour]))
        p = child(a, "pattern")
        p.set("color", str(ci["White over green and brown"]))
        p.set("line_width", "400")
    for code, mm2 in (("408.1", 500), ("408.2", 500), ("410.1", 300), ("410.3", 300), ("410.4", 300)):
        set_top(root, code, "area_symbol", "min_area", mm2)
    # 414: alternate rows offset by half the 2.9 mm repeat (p. 19); the PR: 1.0.
    for code in ("414", "414.1"):
        sym(root, code).findall(f"{q('area_symbol')}/{q('pattern')}")[1].set("offset_along_line", "1450")
    # 501 "Minimum width: 0.35 mm (IM)": the narrowest paved path lines (the PR:
    # 0.4 mm, footprint 1.6 m).
    for code, traffic in (("501.4", "light"), ("501.4.4", "heavy")):
        set_top(root, code, "line_symbol", "line_width", 350)
        sym(root, code).set("name", f"Paved footpath or track, {traffic} traffic, footprint: 1.4 m, minimum width")
    # 532 at 2, 3 and 4 m: the borders inside the width as 532 (1.6 m); the PR
    # centres them on its edges, 0.1 mm narrower than named.
    for code in ("532.1", "532.8", "532.9"):
        for b in sym(root, code).iter(q("border")):
            b.set("shift", "50")
    # 533 "Minimum area: 65 m²" is 4.06 mm² at 1:4 000 (the PR: 4.0).
    set_top(root, "533", "area_symbol", "min_area", 4063)
    # 704: "The numbers are orientated to north."
    for code in ("704", "704.1"):
        child(sym(root, code), "text_symbol").attrib.pop("rotatable", None)
    # 714.1 (minimum size): "Minimum width: 0.5 mm" outside (the PR: 0.8 mm).
    edit_coords(sym(root, "714.1"), lambda x, y: (x * 200 / 350, y * 200 / 350))
    # 208: triangles of 0.6, 0.72 and 0.96 mm (p. 13, 4.8), ISOM's pattern
    # enlarged 120 % (the PR's triangles are Mapper's ISOM ones enlarged).
    set_pattern(sym(root, "208"), scaled_pattern(ISOM_PATTERNS["208"], 1.2))

    spec_descriptions(root, spec_texts(spec_pdf))
    # 511.1: 511 with 0.8 mm mast squares (p. 22); split so only the bar scales at bends.
    mast_squares_apart(root, "511.1", "511")
    simple_course_start(root, 7000)  # as 701 (7.0 mm CC); the PR's is 1 mm behind the start point
    pylon_dash_symbols(root)
    renumber_ids(root)
    child(root, "notes").text = (
        "ISSprOM 2019-2 Revision 6 (January 2024), colours per IOF Printing and Colour Definitions "
        "Revision 4 (September 2024). Built by blaze (scripts/omapper/build_symbol_sets.py) from "
        "OpenOrienteering Mapper pull request #2504 (" + PR2504_SHA[:10] + ")."
    )
    symbols_of(root).set("id", "ISSprOM 2019-2")
    return tree


def write(tree: ET.ElementTree[ET.Element], path: Path) -> None:
    ET.indent(tree, space="", level=0)
    path.parent.mkdir(parents=True, exist_ok=True)
    tree.write(path, encoding="UTF-8", xml_declaration=True)
    with path.open("ab") as f:  # end with a newline, as the end-of-file-fixer hook expects
        f.write(b"\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    here = Path(__file__).resolve().parent
    ap.add_argument("--out", type=Path, default=here.parents[1] / "assets" / "omapper")
    ap.add_argument("--cache", type=Path, default=here / ".cache")
    a = ap.parse_args()

    master = fetch(UPSTREAM_SHA, "symbol sets/15000/ISOM 2017-2_15000.omap", a.cache)
    pr_isom = fetch(PR2524_SHA, "symbol sets/15000/ISOM 2017-2_15000.omap", a.cache)
    isom = build_isom(master, pr_isom, fetch_spec("ISOM", a.cache))
    write(isom, a.out / "ISOM 2017-2_15000.omap")
    write(scaled(isom, 1.5, 10000), a.out / "ISOM 2017-2_10000.omap")
    issprom = fix_issprom(
        fetch(PR2504_SHA, "symbol sets/4000/ISSprOM 2024_4000.xmap", a.cache), fetch_spec("ISSprOM", a.cache)
    )
    write(issprom, a.out / "ISSprOM 2019-2_4000.omap")
    print("wrote ISOM 2017-2 (1:15 000, 1:10 000) and ISSprOM 2019-2 (1:4 000) to", a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

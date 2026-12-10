#!/usr/bin/env python3
"""Build ui/font_ui.h: the UI typeface (Light / Regular / Medium) as subset TrueType blobs for stb_truetype.

    python3 tools/make_ui_font.py                       # Saira (default), downloads from github.com/google/fonts
    python3 tools/make_ui_font.py --family titillium    # Titillium Web, the alternative that was compared
    python3 tools/make_ui_font.py --src DIR             # use local copies instead of downloading

Needs fontTools (pip install fonttools). What it does to each face:
  * Saira ships as a variable font; it is pinned to wdth=90 (BMW Type's narrower set) and wght=300/400/500.
  * Subset to Basic Latin + Latin-1 (°, ·, accents) + dashes, quotes, bullet, ellipsis, minus. No hinting.
  * Tabular figures: the 'tnum' digit glyphs are exposed at U+E030..U+E039 so the renderer can pick them
    per style (clock, temperatures) without a shaping engine. Fonts whose default digits are already
    tabular map those code points to the default digits.
  * Kerning: GPOS pair kerning is flattened into a legacy 'kern' table (format 0) because stb_truetype
    does not follow GPOS extension lookups. GSUB/GPOS/GDEF are then dropped.
"""
import argparse
import io
import os
import sys
import tempfile
import urllib.request

from fontTools import subset
from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0
from fontTools.varLib import instancer

GF = "https://raw.githubusercontent.com/google/fonts/main/ofl"
FAMILIES = {
    "saira": {
        "name": "Saira",
        "files": {"vf": "saira/Saira%5Bwdth,wght%5D.ttf", "license": "saira/OFL.txt"},
        "faces": [("light", "vf", 300), ("regular", "vf", 400), ("medium", "vf", 500)],
        "wdth": 90,  # BMW Type's proportions: "Favourites" width/cap-height 6.2 vs 6.9 at wdth 100
    },
    "titillium": {
        "name": "Titillium Web",
        "files": {
            "light": "titilliumweb/TitilliumWeb-Light.ttf",
            "regular": "titilliumweb/TitilliumWeb-Regular.ttf",
            "semibold": "titilliumweb/TitilliumWeb-SemiBold.ttf",
            "license": "titilliumweb/OFL.txt",
        },
        "faces": [("light", "light", None), ("regular", "regular", None), ("medium", "semibold", None)],
    },
}

TNUM_BASE = 0xE030
UNICODES = (list(range(0x20, 0x7F)) + list(range(0xA0, 0x100))
            + [0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x2212])


def fetch(rel, dest):
    path = os.path.join(dest, rel.split("/")[-1].replace("%5B", "[").replace("%5D", "]"))
    if not os.path.exists(path):
        print(f"  fetching {rel}", file=sys.stderr)
        urllib.request.urlretrieve(f"{GF}/{rel}", path)
    return path


def tnum_map(font):
    """Default digit glyph -> tabular digit glyph, from the GSUB 'tnum' feature."""
    cmap = font.getBestCmap()
    digits = {cmap[ord(c)]: c for c in "0123456789"}
    out = {}
    if "GSUB" not in font:
        return out
    gsub = font["GSUB"].table
    idx = {i for fr in gsub.FeatureList.FeatureRecord if fr.FeatureTag == "tnum" for i in fr.Feature.LookupListIndex}
    for i in sorted(idx):
        lk = gsub.LookupList.Lookup[i]
        for st in lk.SubTable:
            if lk.LookupType == 7:
                st = st.ExtSubTable
            for src, dst in getattr(st, "mapping", {}).items():
                if src in digits and src not in out:
                    out[src] = dst
    return out


def add_tabular_codepoints(font):
    cmap = font.getBestCmap()
    tn = tnum_map(font)
    adv = font["hmtx"].metrics
    widths = {adv[cmap[ord(c)]][0] for c in "0123456789"}
    for d in range(10):
        g = cmap[ord(str(d))]
        target = tn.get(g, g)
        if target == g and len(widths) > 1:
            raise SystemExit("proportional digits and no 'tnum' feature: cannot build tabular figures")
        for t in font["cmap"].tables:
            if t.isUnicode():
                t.cmap[TNUM_BASE + d] = target


def flatten_kerning(font):
    """All GPOS pair-adjustment x-advances for the glyphs in the font, first match wins per pair."""
    if "GPOS" not in font:
        return {}
    gpos = font["GPOS"].table
    idx = {i for fr in gpos.FeatureList.FeatureRecord if fr.FeatureTag == "kern" for i in fr.Feature.LookupListIndex}
    subtables = []
    for i in sorted(idx):
        lk = gpos.LookupList.Lookup[i]
        for st in lk.SubTable:
            if lk.LookupType == 9:
                st = st.ExtSubTable
            if getattr(st, "LookupType", 2) == 2 or lk.LookupType in (2, 9):
                subtables.append(st)
    glyphs = font.getGlyphOrder()
    kern = {}
    for st in subtables:
        cov = set(st.Coverage.glyphs)
        if st.Format == 1:
            for g1, ps in zip(st.Coverage.glyphs, st.PairSet):
                for pv in ps.PairValueRecord:
                    v = getattr(pv.Value1, "XAdvance", 0) if pv.Value1 else 0
                    kern.setdefault((g1, pv.SecondGlyph), v)
        elif st.Format == 2:
            c1 = st.ClassDef1.classDefs if st.ClassDef1 else {}
            c2 = st.ClassDef2.classDefs if st.ClassDef2 else {}
            for g1 in cov:
                rec = st.Class1Record[c1.get(g1, 0)]
                for g2 in glyphs:
                    r2 = rec.Class2Record[c2.get(g2, 0)]
                    v = getattr(r2.Value1, "XAdvance", 0) if r2.Value1 else 0
                    kern.setdefault((g1, g2), v)
    return {k: v for k, v in kern.items() if v}


def build_face(path, wght, wdth=100):
    font = TTFont(path)
    if "fvar" in font:
        font = instancer.instantiateVariableFont(font, {"wght": wght, "wdth": wdth}, static=True)
    add_tabular_codepoints(font)
    opts = subset.Options()
    opts.layout_features = ["kern"]
    opts.hinting = False
    opts.name_IDs = [0, 1, 2, 4, 6]
    opts.notdef_outline = True
    opts.glyph_names = False
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=UNICODES + list(range(TNUM_BASE, TNUM_BASE + 10)))
    sub.subset(font)

    cmap = font.getBestCmap()
    tabular_only = {cmap[TNUM_BASE + d] for d in range(10)} - {cmap[ord(str(d))] for d in range(10)}
    pairs = {k: v for k, v in flatten_kerning(font).items() if k[0] not in tabular_only and k[1] not in tabular_only}
    for tag in ("GPOS", "GSUB", "GDEF", "kern"):
        if tag in font:
            del font[tag]
    if pairs:
        kt = newTable("kern")
        kt.version = 0
        st = KernTable_format_0()
        st.version, st.coverage, st.format, st.tupleIndex = 0, 1, 0, None
        st.kernTable = pairs
        kt.kernTables = [st]
        font["kern"] = kt
    buf = io.BytesIO()
    font.save(buf)
    return buf.getvalue(), len(pairs)


def c_array(name, data):
    lines = [f"static const unsigned char {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 20):
        lines.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 20]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--family", choices=sorted(FAMILIES), default="saira")
    ap.add_argument("--src", help="directory holding the source .ttf/OFL.txt (default: download)")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "ui", "font_ui.h"))
    ap.add_argument("--license-out", default=os.path.join(os.path.dirname(__file__), "..", "ui", "fonts"))
    a = ap.parse_args()
    fam = FAMILIES[a.family]
    src = a.src or tempfile.mkdtemp(prefix="uifont-")
    paths = {k: fetch(v, src) for k, v in fam["files"].items()}

    blobs = []
    for face, key, wght in fam["faces"]:
        data, npairs = build_face(paths[key], wght, fam.get("wdth", 100))
        blobs.append((face, data))
        print(f"  {fam['name']} {face}: {len(data)} bytes, {npairs} kern pairs", file=sys.stderr)

    guard = "FONT_UI_H"
    out = [f"#ifndef {guard}", f"#define {guard}",
           f"/* {fam['name']} Light / Regular / Medium, SIL Open Font License 1.1 (ui/fonts/).",
           " * Generated by tools/make_ui_font.py: Latin subset, tabular digits at U+E030..U+E039,",
           " * GPOS kerning flattened to a 'kern' table. Do not edit. */",
           f'#define FONT_UI_FAMILY "{fam["name"]}"',
           f"#define FONT_UI_TNUM_BASE 0x{TNUM_BASE:X}"]
    for face, data in blobs:
        out.append(c_array(f"font_ui_{face}", data))
    out.append("#endif")
    with open(a.out, "w") as f:
        f.write("\n".join(out) + "\n")
    os.makedirs(a.license_out, exist_ok=True)
    lic = os.path.join(a.license_out, f"OFL-{fam['name'].replace(' ', '')}.txt")
    with open(paths["license"], "rb") as fi, open(lic, "wb") as fo:
        fo.write(fi.read())
    print(f"wrote {os.path.normpath(a.out)} ({sum(len(d) for _, d in blobs)} font bytes) and {os.path.normpath(lic)}",
          file=sys.stderr)


if __name__ == "__main__":
    main()

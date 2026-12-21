#!/usr/bin/env python3
"""Builds ui-core/fonts/NotoFallback-Subset.ttf: the glyphs Barlow lacks, for player names (Greek, Cyrillic, symbols, kana).

python ui-core/tools/make_fallback_font.py <source-dir>

<source-dir> holds the unmodified OFL fonts (names as in notofonts.github.io and noto-cjk):
  NotoSans-Regular.ttf, NotoSansSymbols-Regular.ttf, NotoSansSymbols2-Regular.ttf, NotoSansJP.ttf (variable, Subset/),
  and from google/fonts ofl/ (variable, saved without the axes in the name): NotoSansHebrew.ttf, NotoSansThai.ttf,
  NotoSansDevanagari.ttf
The result is one static font, the codepoints of RANGES only, no hinting and no layout tables. The same ranges are
`kFallbackRanges` (up to 1.0.3) and `kFallbackRangesExtra` (1.0.4) in src/ui_style.cpp; tests/ui_core_tests.cpp checks
that the font has what the lists promise.
"""
import os
import sys

from fontTools import subset
from fontTools.merge import Merger
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

# (first, last) per source, in the order of priority: a codepoint comes from the first font that has it.
# 1.0.4: Latin Extended-A/B (the few letters Barlow lacks, such as kra and L with middle dot), IPA, modifier letters,
# phonetic extensions, super/subscripts, Latin Extended-C/D ("fancy" nicknames)
LATIN_GREEK_CYRILLIC = [(0x0100, 0x02FF), (0x0370, 0x052F), (0x1D00, 0x1DBF), (0x1E00, 0x1EFF), (0x2000, 0x206F),
                        (0x2070, 0x209F), (0x20A0, 0x20CF), (0x2100, 0x214F), (0x2C60, 0x2C7F), (0xA720, 0xA7FF)]
SYMBOLS = [(0x2190, 0x21FF), (0x25A0, 0x25FF), (0x2600, 0x26FF), (0x2700, 0x27BF)]
KANA = [(0x3000, 0x30FF), (0x31F0, 0x31FF), (0xFF01, 0xFF5E), (0xFF61, 0xFF9F)]
# 1.0.4: letters players put in names for their shapes (sampled TMX replay nicknames: each in ~15 % of the names)
HEBREW = [(0x0590, 0x05FF)]
THAI = [(0x0E00, 0x0E7F)]
DEVANAGARI = [(0x0900, 0x097F)]
SOURCES = [("NotoSans-Regular.ttf", LATIN_GREEK_CYRILLIC), ("NotoSansSymbols-Regular.ttf", SYMBOLS),
           ("NotoSansSymbols2-Regular.ttf", SYMBOLS), ("NotoSansJP.ttf", KANA + SYMBOLS), ("NotoSansHebrew.ttf", HEBREW),
           ("NotoSansThai.ttf", THAI), ("NotoSansDevanagari.ttf", DEVANAGARI)]


def cut(src, ranges, out):
    font = TTFont(src)
    if "fvar" in font:
        # Regular, every other axis (width) at its default
        axes = {a.axisTag: (400 if a.axisTag == "wght" else a.defaultValue) for a in font["fvar"].axes}
        font = instancer.instantiateVariableFont(font, axes)
    opts = subset.Options()
    opts.layout_features = []
    opts.hinting = False
    opts.notdef_outline = False
    opts.name_IDs = [0, 1, 2, 3, 4, 5, 6, 13, 14]
    opts.drop_tables += ["DSIG", "GDEF", "GPOS", "GSUB", "MATH", "kern", "vhea", "vmtx", "VORG"]
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=[c for a, b in ranges for c in range(a, b + 1)])
    sub.subset(font)
    font.save(out)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    src = sys.argv[1]
    here = os.path.dirname(os.path.abspath(__file__))
    dest = os.path.join(here, "..", "fonts", "NotoFallback-Subset.ttf")
    tmp = []
    for name, ranges in SOURCES:
        out = os.path.join(src, "cut-" + name)
        cut(os.path.join(src, name), ranges, out)
        tmp.append(out)
    merged = Merger().merge(tmp)
    merged["name"].setName("Noto Fallback Subset", 1, 3, 1, 0x409)
    merged["name"].setName("Noto Fallback Subset", 4, 3, 1, 0x409)
    merged["name"].setName("NotoFallbackSubset", 6, 3, 1, 0x409)
    merged.save(dest)
    cmap = merged.getBestCmap()
    print(dest, os.path.getsize(dest), "bytes,", len(cmap), "codepoints")
    for p in tmp:
        os.remove(p)


if __name__ == "__main__":
    main()

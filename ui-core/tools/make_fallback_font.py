#!/usr/bin/env python3
"""Builds ui-core/fonts/NotoFallback-Subset.ttf: the glyphs Barlow lacks, for player names (Greek, Cyrillic, symbols, kana).

python ui-core/tools/make_fallback_font.py <source-dir>

<source-dir> holds the unmodified OFL fonts (names as in notofonts.github.io and noto-cjk):
  NotoSans-Regular.ttf, NotoSansSymbols-Regular.ttf, NotoSansSymbols2-Regular.ttf, NotoSansJP.ttf (variable, Subset/)
The result is one static font, the codepoints of RANGES only, no hinting and no layout tables. The same ranges are
`kFallbackRanges` in src/ui_style.cpp; tests/ui_core_tests.cpp checks that the font has what the list promises.
"""
import os
import sys

from fontTools import subset
from fontTools.merge import Merger
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

# (first, last) per source, in the order of priority: a codepoint comes from the first font that has it.
LATIN_GREEK_CYRILLIC = [(0x0370, 0x052F), (0x1E00, 0x1EFF), (0x2000, 0x206F), (0x20A0, 0x20CF), (0x2100, 0x214F)]
SYMBOLS = [(0x2190, 0x21FF), (0x25A0, 0x25FF), (0x2600, 0x26FF), (0x2700, 0x27BF)]
KANA = [(0x3000, 0x30FF), (0x31F0, 0x31FF), (0xFF01, 0xFF5E)]
SOURCES = [("NotoSans-Regular.ttf", LATIN_GREEK_CYRILLIC), ("NotoSansSymbols-Regular.ttf", SYMBOLS),
           ("NotoSansSymbols2-Regular.ttf", SYMBOLS), ("NotoSansJP.ttf", KANA + SYMBOLS)]


def cut(src, ranges, out):
    font = TTFont(src)
    if "fvar" in font:
        font = instancer.instantiateVariableFont(font, {"wght": 400})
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

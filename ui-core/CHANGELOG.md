# Changelog

## 1.0.2

- Player names: the fonts now take Latin Extended-B, Vietnamese and the rest of what Barlow has (before: Latin-1 and
  a few punctuation signs, so "?" for letters like the stroked l or D). Greek, Cyrillic, symbols (stars, suits, arrows)
  and kana come from the new `fonts/NotoFallback-Subset.ttf`, merged behind the body, bold and small fonts of every
  theme. The Exchange and Classic themes (Segoe UI) get Greek and Cyrillic from the system font as well.
  Atlas in the Stadium theme at scale 1: 1024 x 2048 before, 2048 x 2048 now (2 MB to 4 MB as one byte per pixel).
  Without the file nothing breaks: those glyphs stay missing.
- New `ui::setProductLabel(label)` / `productLabel()`: the host's name in the footer ("Horizon Client 0.3.1") and
  the first row of About. Default `Horizon Client`.
- Hosts that supply bundled fonts through `setBundledFontReader` add `NotoFallback-Subset.ttf` (Horizon: RCDATA 126).
- `fonts/OFL-Noto.txt`, `tools/make_fallback_font.py`; font tests in `tests/ui_core_tests.cpp`.

## 1.0.1

- `ui::setProductName`; MIT licence file; `tools/vendor.py` works across drives.

## 1.0.0

- The plugin UI frame moved out of the host into `ui-core/`.

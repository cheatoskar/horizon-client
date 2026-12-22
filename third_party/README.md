# Vendored code

| Folder | What | Version | Licence |
|---|---|---|---|
| `imgui/` | Dear ImGui core + `backends/imgui_impl_dx9`, `imgui_impl_win32`. One change in `imgui_impl_dx9.cpp`: the font texture is made in the managed pool (see the comment there) | 1.91.5 (same as TM Vibrant Shaders) | MIT, `imgui/LICENSE.txt` |
| `../ui-core/fonts/lucide-subset.ttf` | Lucide icon subset, built by `tools/make_icon_font.py` from lucide-static 1.62.0 | 1.62.0 | ISC, `ui-core/fonts/LICENSE-Lucide.txt` (a few icons derived from Feather: MIT, same file) |
| `stb/` | `stb_image.h` (PNG only) for the logo and icons | 2.30 | public domain or MIT (licence at the end of the file) |
| `../ui-core/fonts/` | Barlow (Regular, Medium, SemiBold) and Barlow Condensed (Bold, ExtraBold Italic), the Stadium theme fonts, built into host.dll (`src/host/host.rc` 121-125). Downloaded from the official https://github.com/google/fonts repo (`ofl/barlow`, `ofl/barlowcondensed`, branch main, 2026-11-25), not modified; SHA-256 in `ui-core/fonts/SHA256SUMS` | 2017 Barlow Project | SIL OFL 1.1, `ui-core/fonts/OFL-Barlow.txt` |
| `angelscript/` | AngelScript library (`include/`, `source/`) and the add-ons `scriptarray`, `scriptbuilder`, `scriptstdstring` (+ `_utils`), `scriptmath` (without `scriptmathcomplex`), for the Horizon Scripts plugin (`plugins/scripts`). One change, in `source/as_callfunc_x64_gcc.cpp` (below). | 2.38.0 | zlib, `angelscript/LICENSE.txt` |

AngelScript source: the official SDK zip `angelscript_2.38.0.zip` from https://www.angelcode.com/angelscript/downloads.html
(SHA-256 `b33b5dbcda10317ef67d628353d83246984ce6fcac102d4dc2aed121eba52e6f`, zip dated 2025-08-08; the same release is
tag `2.38.0` in the official SVN, https://svn.code.sf.net/p/angelscript/code/tags/2.38.0/). Copied from `sdk/angelscript/`
and `sdk/add_on/`; the other add-ons, samples, docs and project files are left out. Built as a static library by
`plugins/scripts/build_plugin.cmd` (`/W3`, its warnings are not ours; our code includes its headers as external).
For the 64-bit targets (OpenTMF) two assembler files of the same zip are copied too, unchanged:
`source/as_callfunc_x64_msvc_asm.asm` (Windows x64, MASM) and `source/as_callfunc_arm64_gcc.S` (Android and Linux arm64).
`angelscript/CMakeLists.txt` builds the library with them (see `plugins/scripts/CMakeLists.txt`); Windows x86 does not
need either. Linux x86_64 uses `as_callfunc_x64_gcc.cpp` (inline assembler, already here). For Android the CMake
build compiles `scriptstdstring.cpp` with `-UANDROID` (an `#endif` in the wrong place in 2.38.0; the file is not edited).

My one change to AngelScript (marked "Horizon change" in `source/as_callfunc_x64_gcc.cpp`; keep it when updating): the
native call for x86-64 gcc/clang extends `bool`, 8-bit and 16-bit arguments to 32 bits (`ExtendSmallArg`). 2.38.0 passes
the raw 32-bit stack slot, whose upper bytes can be anything, and clang's callees rely on them (`sdk/opentmf/README.md`,
"The clang crash"). Worth reporting upstream.

Copied from my legacy-randomizer repo (MIT), commit 7482627, not edited here (update by copying again):

| Folder | What |
|---|---|
| `src/reflect/` | runtime reflection (CMwClassInfo / SMwParamInfo by class and member name) |
| `src/gamectl/` | game control: play a map file, back to the menu, game state, current map |
| `src/core/gbx.*` | GBX header reader used by gamectl |

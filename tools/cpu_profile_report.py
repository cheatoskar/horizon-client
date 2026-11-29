"""Turns a Horizon Performance "CPU profile" into a table of game functions.

    python tools/cpu_profile_report.py <...>_cpuprofile_samples.csv [--bin DIR] [--top 30]

Input: the three files the CPU profile button writes into <Horizon data>\\performance\\bench\\
(<stamp>_cpuprofile.json, .csv and _samples.csv). Only _samples.csv and the .json are read here.

Names: TmForever.exe offsets become function names from Nadeo's map file of TMNF
(DIR/tmnf/TmForever.map, DIR = $TM_RE_BIN or ~/tools/tm-re/bin; nothing of it is shipped with the plugin).
TMUF has no map: its addresses are matched to TMNF code by masked bytes (relocations and call/jump
targets left out, searched within +-64 KB, unique hits only; the method of port_address.py, the other
way round) and then named from the TMNF map. Addresses that match nowhere stay "TMUF VA xxxxxxxx".

Two tables:
  - "Where the main thread is": the function the instruction pointer was in (self time).
  - "Game function, including what it calls": each sample is given to the first TmForever.exe frame on
    its stack, so time inside d3d9.dll, the driver or another mod lands on the game function that called it.
The same for the frames longer than the spike limit (50 ms). "ms per frame" = share x average frame time.
"""
import argparse
import csv
import json
import os
import struct
import sys
from bisect import bisect_right
from collections import Counter
from pathlib import Path

TMNF_TIMESTAMP = "4d431494"
DEFAULT_BIN = Path(os.environ.get("TM_RE_BIN", Path.home() / "tools" / "tm-re" / "bin"))


# ------------------------------------------------------------------ the TMNF map

def load_map(path):
    """Nadeo's MSVC map: ' 0001:00001234  ?Name@@...  00402234 f  Obj.obj' -> sorted [(va, name)]."""
    out = []
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            parts = line.split()
            if len(parts) < 3 or ":" not in parts[0]:
                continue
            seg, _, off = parts[0].partition(":")
            if seg != "0001":
                continue
            try:
                va = int(parts[2], 16)
            except ValueError:
                continue
            if va >= 0x400000:
                out.append((va, parts[1]))
    out.sort()
    return out


def demangle(name):
    """Readable enough without undname: '?Update@CSceneEngine@@QAEXXZ' -> 'CSceneEngine::Update'."""
    if not name.startswith("?"):
        return name.lstrip("_")
    body = name[1:].split("@@")[0]
    parts = [p for p in body.split("@") if p]
    if not parts:
        return name
    if parts[0].startswith("?0") or parts[0].startswith("?1"):  # constructor / destructor: ??0Class@@ / ??1Class@@
        cls = "::".join(reversed([parts[0][2:]] + parts[1:]))
        last = cls.split("::")[-1]
        return f"{cls}::{'~' if parts[0][1] == '1' else ''}{last}"
    if parts[0].startswith("?"):  # operators: keep the raw name
        return name
    return "::".join(reversed(parts))


class MapNames:
    def __init__(self, entries):
        self.vas = [e[0] for e in entries]
        self.names = [e[1] for e in entries]

    def name(self, va):
        i = bisect_right(self.vas, va) - 1
        if i < 0 or va - self.vas[i] > 0x10000:
            return None
        return demangle(self.names[i])


# ------------------------------------------------------------------ TMUF -> TMNF by masked code bytes

class Pe:
    def __init__(self, path):
        self.data = Path(path).read_bytes()
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        nsec = struct.unpack_from("<H", self.data, pe + 6)[0]
        opt = struct.unpack_from("<H", self.data, pe + 20)[0]
        self.base = struct.unpack_from("<I", self.data, pe + 24 + 28)[0]
        reloc_rva, reloc_size = struct.unpack_from("<II", self.data, pe + 24 + 96 + 5 * 8)
        self.sections = []
        for i in range(nsec):
            s = pe + 24 + opt + i * 40
            vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", self.data, s + 8)
            self.sections.append((vaddr, max(vsize, rsize), raddr, rsize))
        self.relocs = set()
        off = self.rva_to_off(reloc_rva) if reloc_size else None
        end = off + reloc_size if off is not None else 0
        while off is not None and off < end:
            page, size = struct.unpack_from("<II", self.data, off)
            if size == 0:
                break
            for j in range((size - 8) // 2):
                entry = struct.unpack_from("<H", self.data, off + 8 + j * 2)[0]
                if entry >> 12 == 3:
                    self.relocs.add(self.base + page + (entry & 0xFFF))
            off += size

    def rva_to_off(self, rva):
        for vaddr, vsize, raddr, rsize in self.sections:
            if vaddr <= rva < vaddr + vsize and rva - vaddr < rsize:
                return raddr + rva - vaddr
        return None

    def off_to_va(self, off):
        for vaddr, vsize, raddr, rsize in self.sections:
            if raddr <= off < raddr + rsize:
                return self.base + vaddr + off - raddr
        return None

    def masked(self, va, n):
        off = self.rva_to_off(va - self.base)
        if off is None:
            return None, None
        raw = bytes(self.data[off:off + n])
        mask = bytearray(b"\xff" * len(raw))
        for i in range(len(raw)):
            for k in range(4):  # a relocated dword covering this byte
                if va + i - k in self.relocs:
                    mask[i] = 0
        for i in range(len(raw) - 4):
            if raw[i] in (0xE8, 0xE9) and mask[i]:
                mask[i + 1:i + 5] = b"\0\0\0\0"
        return raw, bytes(mask)

    def find(self, raw, mask, near, radius=0x10000):
        """Unique masked match near `near`: anchored on the longest unmasked run, then checked byte by byte."""
        best, start = (0, 0), None
        for i, m in enumerate(mask + b"\0"):
            if m and start is None:
                start = i
            elif not m and start is not None:
                if i - start > best[1] - best[0]:
                    best = (start, i)
                start = None
        if best[1] - best[0] < 4:
            return []
        anchor = raw[best[0]:best[1]]
        lo = self.rva_to_off(max(near - radius, self.base) - self.base) or 0
        hi = min(self.rva_to_off(near + radius - self.base) or len(self.data), len(self.data))
        hits, pos = [], lo
        while True:
            j = self.data.find(anchor, pos, hi)
            if j < 0:
                break
            off = j - best[0]
            d = self.data
            if off >= 0 and all((d[off + i] & mask[i]) == (raw[i] & mask[i]) for i in range(len(raw))):
                va = self.off_to_va(off)
                if va is not None:
                    hits.append(va)
            pos = j + 1
            if len(hits) > 1:
                break
        return hits


class TmufToTmnf:
    def __init__(self, tmuf_exe, tmnf_exe):
        self.uf = Pe(tmuf_exe)
        self.nf = Pe(tmnf_exe)
        self.cache = {}

    def tmnf_va(self, va):
        """TMUF VA -> TMNF VA of the same instruction, or None."""
        if va in self.cache:
            return self.cache[va]
        found = None
        for back in (0, 8, 16, 24, 32, 48):  # the window may start before the address (short functions, padding)
            raw, mask = self.uf.masked(va - back, 32)
            if not raw:
                break
            hits = self.nf.find(raw, mask, va - back)
            if len(hits) == 1:
                found = hits[0] + back
                break
        self.cache[va] = found
        return found


# ------------------------------------------------------------------ the report

def read_samples(path):
    with open(path, newline="", encoding="utf-8") as f:
        r = csv.reader(f)
        head = next(r)
        ncall = (len(head) - 4) // 2
        for row in r:
            if len(row) < 4:
                continue
            frames = [(row[2], row[3])]
            for i in range(ncall):
                m, o = row[4 + 2 * i], row[5 + 2 * i]
                if m:
                    frames.append((m, o))
            yield float(row[0]), float(row[1] or 0), frames


class Namer:
    def __init__(self, exe_timestamp, bin_dir):
        self.tmnf = exe_timestamp.lower() == TMNF_TIMESTAMP
        self.map = None
        self.port = None
        self.notes = []
        mp = bin_dir / "tmnf" / "TmForever.map"
        if mp.exists():
            self.map = MapNames(load_map(mp))
        else:
            self.notes.append(f"no map at {mp}: exe functions shown as addresses")
        if not self.tmnf and self.map:
            uf, nf = bin_dir / "tmuf" / "TmForever.exe", bin_dir / "tmnf" / "TmForever.exe"
            if uf.exists() and nf.exists():
                self.port = TmufToTmnf(uf, nf)
            else:
                self.notes.append("TMUF without both exes: exe functions shown as addresses")
        self.cache = {}
        self.matched = self.unmatched = 0

    def exe_function(self, offset_hex):
        """The function name (grouped per function); unnamed addresses by 256-byte range."""
        va = 0x400000 + int(offset_hex, 16)
        if va in self.cache:
            return self.cache[va]
        name = None
        if self.tmnf and self.map:
            name = self.map.name(va)
            label = name if name else f"VA {va & ~0xff:08x}"
        elif self.port:
            nf = self.port.tmnf_va(va)
            name = self.map.name(nf) if nf else None
            if name:
                self.matched += 1
            else:
                self.unmatched += 1
            label = name if name else f"TMUF VA {va & ~0xff:08x} (no TMNF match)"
        else:
            label = f"VA {va & ~0xff:08x}"
        self.cache[va] = label
        return label


def is_exe(module):
    return module.lower().endswith(".exe")


# Windows, Direct3D and the graphics drivers: time in them belongs to whoever called them
SYSTEM = {"ntdll.dll", "kernel32.dll", "kernelbase.dll", "user32.dll", "win32u.dll", "gdi32.dll", "gdi32full.dll", "d3d9.dll",
          "d3d9on12.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll", "dxgi.dll", "msvcrt.dll", "ucrtbase.dll", "vcruntime140.dll",
          "msvcp140.dll", "combase.dll", "ole32.dll", "rpcrt4.dll", "advapi32.dll", "sechost.dll", "ws2_32.dll", "wininet.dll",
          "winmm.dll", "dsound.dll", "openal32.dll", "wrap_oal.dll", "d3dcompiler_47.dll", "d3dcompiler_43.dll", "d3dx9_30.dll",
          "d3dx9_43.dll", "dinput8.dll", "xinput1_3.dll", "xinput1_4.dll", "(no module)"}
DRIVER_PREFIXES = ("nvd3dum", "nvwgf", "nvldumd", "nvgpucomp", "aticfx", "atiumd", "amdxx", "amdihk", "igdumd", "igd9", "igdusc", "igc32",
                   "intelcontrol", "vulkan")


def is_system(module):
    m = module.lower()
    return m in SYSTEM or m.startswith(DRIVER_PREFIXES)


def owner_of(frames, namer):
    """The first frame that is not Windows/Direct3D/driver: a mod (TMVS, Horizon, KimMod...) or the game function."""
    for fm, fo in frames:
        if is_system(fm):
            continue
        return (namer.exe_function(fo), fm) if is_exe(fm) else (fm, fm)
    m = frames[0][0]
    return (m, m)


def build(samples, namer, avg_frame_ms, top, spike_ms=50.0):
    self_c, incl_c, spike_c, owner_c = Counter(), Counter(), Counter(), Counter()
    total = spikes = 0
    for _, frame_ms, frames in samples:
        total += 1
        m, o = frames[0]
        key_self = (namer.exe_function(o), m) if is_exe(m) else (m, m)
        self_c[key_self] += 1
        owner = next(((namer.exe_function(fo), fm) for fm, fo in frames if is_exe(fm)), None)
        key_incl = owner if owner else (m, m)
        incl_c[key_incl] += 1
        owner_c[owner_of(frames, namer)] += 1
        if frame_ms > spike_ms:
            spikes += 1
            spike_c[key_incl] += 1

    def table(title, counter, n_all, ms_base):
        lines = [title, "", f"{'function':<70} {'module':<22} {'% main':>7} {'ms/frame':>9}", "-" * 111]
        for (fn, mod), n in counter.most_common(top):
            pct = 100.0 * n / n_all if n_all else 0.0
            lines.append(f"{fn[:70]:<70} {mod[:22]:<22} {pct:7.1f} {pct / 100.0 * ms_base:9.2f}")
        return lines + [""]

    out = [f"{total} samples, average frame {avg_frame_ms:.1f} ms", ""]
    out += table("Where the main thread is (self)", self_c, total, avg_frame_ms)
    out += table("Game function, including what it calls (d3d9, driver, mods)", incl_c, total, avg_frame_ms)
    out += table("Mod or game function that asked for it (Windows, Direct3D and the driver given to their caller)", owner_c, total,
                 avg_frame_ms)
    if spikes:
        out += table(f"Frames over {spike_ms:.0f} ms ({spikes} samples), by game function", spike_c, spikes, avg_frame_ms)
    out += namer.notes
    if namer.port:
        out.append(f"TMUF: names through TMNF code, {namer.matched} of {namer.matched + namer.unmatched} addresses matched")
    return "\n".join(out) + "\n"


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("samples")
    ap.add_argument("--bin", default=str(DEFAULT_BIN))
    ap.add_argument("--top", type=int, default=30)
    a = ap.parse_args(argv)
    sp = Path(a.samples)
    stem = sp.name[: -len("_samples.csv")] if sp.name.endswith("_samples.csv") else sp.stem
    meta_path = sp.with_name(stem + ".json")
    meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}
    frames, seconds = meta.get("frames", 0), meta.get("seconds", 0)
    avg = seconds * 1000.0 / frames if frames else 0.0
    namer = Namer(str(meta.get("exe_timestamp", "")), Path(a.bin))
    text = build(list(read_samples(sp)), namer, avg, a.top, float(meta.get("spike_ms", 50)))
    sys.stdout.write(text)
    sp.with_name(stem + "_report.txt").write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

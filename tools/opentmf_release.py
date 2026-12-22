"""The release of the OpenTMF packages: one GitHub release per version, with the Horizon files and the OpenTMF ZIPs.

The same file is in horizon-client and legacy-randomizer (tools/); what differs is in packaging/opentmf/release.json.

    python tools/opentmf_release.py check
        the version is the same everywhere (sources, plugin.json files)
    python tools/opentmf_release.py pack --from windows-x64=<dir> [--from linux-x64=<dir> ...] --out <dir>
        <id>-<version>-<platform>.zip for every plugin, each one checked, and SHA256SUMS.txt.
        <dir> has one folder per plugin, or is the folder of the only plugin
    python tools/opentmf_release.py draft
        my PC, after the Horizon build: creates the DRAFT release with the Horizon files and starts the workflow
        "opentmf" with "attach", which adds the OpenTMF ZIPs
    python tools/opentmf_release.py attach --packages <dir> --commit <sha> [--publish]
        the workflow: adds the ZIPs to the draft, one SHA256SUMS.txt for all files, downloads everything again and
        checks it. --publish also publishes it

Everything goes into a draft first, on purpose: TM Horizon's hub looks at published releases only, and it does not
look again at a ZIP it has refused once (for example because SHA256SUMS.txt came a minute later).
draft and attach need the GitHub CLI (gh).
"""
import argparse
import fnmatch
import glob
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join("packaging", "opentmf", "release.json")
PLATFORMS = ("windows-x64", "linux-x64", "android-arm64")
EXPORTS = {"otmf_plugin_info", "otmf_plugin_init"}
SUMS = "SHA256SUMS.txt"
ZIP_TIME = (2026, 1, 1, 0, 0, 0)  # fixed: the same input gives the same ZIP
VERSION_RX = re.compile(r"\d+\.\d+\.\d+")


class Refused(Exception):
    """Something is not right; nothing after it runs."""


def need(ok, text):
    if not ok:
        raise Refused(text)


# ---------------------------------------------------------------- the repo

def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8-sig") as f:
        return f.read()


def load_config(root):
    return json.loads(read(root, CONFIG))


def release_version(root, cfg):
    m = re.search(cfg["version"]["pattern"], read(root, cfg["version"]["file"]))
    need(m, "no version in %s" % cfg["version"]["file"])
    need(VERSION_RX.fullmatch(m.group(1)), "%s is not a plain x.y.z version" % m.group(1))
    return m.group(1)


def check_repo(root, cfg):
    """{plugin id: version}, after checking every place that names a version."""
    release_version(root, cfg)
    out = {}
    for pid, p in cfg["plugins"].items():
        meta = json.loads(read(root, p["manifest"]))
        version = meta.get("version", "")
        need(meta.get("id") == pid, "%s: id is %s, not %s" % (p["manifest"], meta.get("id"), pid))
        need(VERSION_RX.fullmatch(version), "%s: version %r is not x.y.z" % (p["manifest"], version))
        for place in p["also"]:
            m = re.search(place["pattern"], read(root, place["file"]))
            need(m, "%s: no version found (%s)" % (place["file"], place["pattern"]))
            need(m.group(1) == version, "%s says %s, %s says %s" % (place["file"], m.group(1), p["manifest"], version))
        out[pid] = version
    return out


# ---------------------------------------------------------------- libraries

def elf_info(data):
    """(machine, exported names, has a symbol table, smallest alignment of the loaded parts)"""
    need(data[:6] == b"\x7fELF\x02\x01", "not a 64-bit ELF library")
    machine = struct.unpack_from("<H", data, 18)[0]
    phoff, shoff = struct.unpack_from("<QQ", data, 32)
    phsize, phnum, shsize, shnum = struct.unpack_from("<HHHH", data, 54)
    align = min(struct.unpack_from("<Q", data, phoff + i * phsize + 48)[0] for i in range(phnum)
                if struct.unpack_from("<I", data, phoff + i * phsize)[0] == 1)
    names, symtab = set(), False
    for i in range(shnum):
        at = shoff + i * shsize
        kind = struct.unpack_from("<I", data, at + 4)[0]
        symtab = symtab or kind == 2
        if kind != 11:  # .dynsym
            continue
        off, size, link = struct.unpack_from("<QQI", data, at + 24)
        strings = struct.unpack_from("<Q", data, shoff + link * shsize + 24)[0]
        for sym in range(off, off + size, 24):
            name, info, _, section = struct.unpack_from("<IBBH", data, sym)
            if section != 0 and section < 0xFF00 and info >> 4 in (1, 2):  # defined here, global or weak
                start = strings + name
                names.add(data[start:data.index(b"\0", start)].decode("ascii"))
    return machine, names, symtab, align


def pe_info(data):
    """(machine, exported names)"""
    need(data[:2] == b"MZ", "not a Windows DLL")
    pe = struct.unpack_from("<I", data, 60)[0]
    need(data[pe:pe + 4] == b"PE\0\0", "not a Windows DLL")
    machine, sections = struct.unpack_from("<HH", data, pe + 4)
    opt = pe + 24
    need(struct.unpack_from("<H", data, opt)[0] == 0x20B, "not a 64-bit DLL")
    table = opt + struct.unpack_from("<H", data, pe + 20)[0]

    def at(rva):
        for i in range(sections):
            size, va, raw_size, raw = struct.unpack_from("<IIII", data, table + i * 40 + 8)
            if va <= rva < va + max(size, raw_size):
                return rva - va + raw
        raise Refused("broken DLL")

    exports = struct.unpack_from("<I", data, opt + 112)[0]
    names = set()
    if exports:
        d = at(exports)
        count = struct.unpack_from("<I", data, d + 24)[0]
        table_of_names = at(struct.unpack_from("<I", data, d + 32)[0]) if count else 0
        for i in range(count):
            start = at(struct.unpack_from("<I", data, table_of_names + i * 4)[0])
            names.add(data[start:data.index(b"\0", start)].decode("ascii"))
    return machine, names


def check_library(data, platform, version):
    if platform == "windows-x64":
        machine, names = pe_info(data)
        need(machine == 0x8664, "not built for x64")
    else:
        machine, names, symtab, align = elf_info(data)
        need(machine == {"linux-x64": 62, "android-arm64": 183}[platform], "not built for %s" % platform)
        need(not symtab, "not stripped (-s)")
        need(platform != "android-arm64" or align >= 0x4000, "not aligned for 16 KB pages")
    need(names == EXPORTS, "exports %s, not only %s" % (sorted(names)[:6], sorted(EXPORTS)))
    need(version.encode() in data, "does not contain its version %s: an old build?" % version)


# ---------------------------------------------------------------- packages

def check_package(path):
    """What the hub and OpenTMF's installer want of a ZIP (tm-hub-mono, sources/opentmf.ts)."""
    name = os.path.basename(path)
    m = re.fullmatch(r"([a-z0-9][a-z0-9-]*?)-(\d+\.\d+\.\d+)-(%s)\.zip" % "|".join(PLATFORMS), name)
    need(m, "%s: not <id>-<version>-<platform>.zip" % name)
    pid, version, platform = m.groups()
    try:
        with zipfile.ZipFile(path) as z:
            files = {i.filename: z.read(i) for i in z.infolist()}
        need("plugin.json" in files, "no plugin.json at the top")
        meta = json.loads(files["plugin.json"].decode("utf-8"))
        need(meta.get("id") == pid, "plugin.json has id %s" % meta.get("id"))
        need(meta.get("version") == version, "plugin.json has version %s" % meta.get("version"))
        need(meta.get("kind") == "native", "kind is not native")
        need(type(meta.get("abi")) is int and meta["abi"] >= 1, "no abi")
        need("opentmf" in meta.get("games", []), "games has no opentmf")
        need(VERSION_RX.fullmatch(meta.get("min_host", "")), "min_host is not x.y.z")
        library = meta.get("binaries", {}).get(platform)
        need(library in files, "no library for %s" % platform)
        icon = files.get(meta.get("icon"))
        need(icon and icon[:8] == b"\x89PNG\r\n\x1a\n", "no PNG icon")
        need(len(icon) <= 1 << 20 and max(struct.unpack_from(">II", icon, 16)) <= 1024, "icon too large")
        check_library(files[library], platform, version)
    except Refused as e:
        raise Refused("%s: %s" % (name, e))


def write_package(folder, path, platform, texts):
    with open(os.path.join(folder, "plugin.json"), encoding="utf-8") as f:
        meta = json.load(f)
    files = dict(texts)
    for n in ("plugin.json", meta["icon"], meta["binaries"][platform]):
        need(os.path.isfile(os.path.join(folder, n)), "%s: %s is missing" % (folder, n))
        with open(os.path.join(folder, n), "rb") as f:
            files[n] = f.read()
    files["plugin.json"] = files["plugin.json"].replace(b"\r\n", b"\n")
    with zipfile.ZipFile(path, "w") as z:
        for n in sorted(files):
            info = zipfile.ZipInfo(n, ZIP_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            z.writestr(info, files[n], compresslevel=9)


def pack(root, cfg, sources, out):
    versions = check_repo(root, cfg)
    texts = {}
    for name, rel in cfg["texts"].items():
        text = read(root, rel).replace("@VERSION@", release_version(root, cfg))
        texts[name] = text.replace("{VERSION}", release_version(root, cfg)).encode("utf-8")
    os.makedirs(out, exist_ok=True)
    need(not os.listdir(out), "%s is not empty" % out)
    made = []
    for platform, folder in sources.items():
        need(platform in PLATFORMS, "unknown platform %s" % platform)
        for pid, version in versions.items():
            one = os.path.join(folder, pid)
            if len(versions) == 1 and not os.path.isdir(one):
                one = folder
            need(os.path.isfile(os.path.join(one, "plugin.json")), "no build of %s for %s in %s" % (pid, platform, folder))
            path = os.path.join(out, "%s-%s-%s.zip" % (pid, version, platform))
            write_package(one, path, platform, texts)
            check_package(path)
            made.append(path)
    write_sums(os.path.join(out, SUMS), {os.path.basename(p): sha256(p) for p in made})
    return made


# ---------------------------------------------------------------- checksums

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def read_sums(path):
    """{file name: sha256}, from "hash  name" or "hash *name" """
    out = {}
    with open(path, encoding="utf-8-sig") as f:
        for line in f.read().splitlines():
            if not line.strip():
                continue
            m = re.fullmatch(r"([0-9a-fA-F]{64}) [ *](.+)", line)
            need(m, "%s: cannot read %r" % (path, line))
            need(m.group(2) not in out, "%s names %s twice" % (path, m.group(2)))
            out[m.group(2)] = m.group(1).lower()
    return out


def write_sums(path, sums):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for name in sorted(sums):
            f.write("%s *%s\n" % (sums[name], name))


def check_sums(folder, sums):
    for name, digest in sums.items():
        path = os.path.join(folder, name)
        need(os.path.isfile(path), "%s is in %s but not there" % (name, SUMS))
        need(sha256(path) == digest, "%s does not match %s" % (name, SUMS))
    for name in os.listdir(folder):
        need(not name.endswith(".zip") or name in sums, "%s is not in %s" % (name, SUMS))


# ---------------------------------------------------------------- the release

def run(*cmd):
    """stdout of a program, or None when it failed (its message is printed)."""
    r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8")
    if r.returncode:
        print(r.stderr.strip(), file=sys.stderr)
        return None
    return r.stdout


def gh(*args):
    out = run("gh", *args)
    need(out is not None, "gh %s failed" % " ".join(args[:2]))
    return out


def attach(root, cfg, packages, commit, publish):
    version = release_version(root, cfg)
    tag, repo = "v" + version, cfg["repo"]
    ours = {n: sha256(os.path.join(packages, n)) for n in os.listdir(packages) if n.endswith(".zip")}
    want = {"%s-%s-%s.zip" % (pid, v, p) for pid, v in check_repo(root, cfg).items() for p in PLATFORMS}
    need(set(ours) == want, "packages: missing %s, too many %s" % (sorted(want - set(ours)), sorted(set(ours) - want)))
    for n in ours:
        check_package(os.path.join(packages, n))

    release = json.loads(gh("release", "view", tag, "-R", repo, "--json", "isDraft,targetCommitish,assets,url"))
    need(release["isDraft"], "%s is already published: nothing was changed" % tag)
    target = release["targetCommitish"]
    need(not re.fullmatch(r"[0-9a-f]{40}", target) or target == commit,
         "the draft was made from commit %s, this is %s" % (target, commit))
    assets = {a["name"] for a in release["assets"]}
    for pattern in cfg["files"]:
        pattern = os.path.basename(pattern.replace("{version}", version))
        need(fnmatch.filter(assets, pattern), "the draft has no %s: run \"opentmf_release.py draft\" first" % pattern)
    need(SUMS in assets, "the draft has no %s" % SUMS)

    with tempfile.TemporaryDirectory() as tmp:
        gh("release", "download", tag, "-R", repo, "-p", SUMS, "-D", tmp)
        sums = read_sums(os.path.join(tmp, SUMS))
        sums.update(ours)
        write_sums(os.path.join(tmp, SUMS), sums)
        gh("release", "upload", tag, "-R", repo, "--clobber", os.path.join(tmp, SUMS),
           *[os.path.join(packages, n) for n in sorted(ours)])
    with tempfile.TemporaryDirectory() as tmp:  # what is really there now
        gh("release", "download", tag, "-R", repo, "-D", tmp)
        check_sums(tmp, read_sums(os.path.join(tmp, SUMS)))
    gh("release", "edit", tag, "-R", repo, "--target", commit)
    if publish:
        gh("release", "edit", tag, "-R", repo, "--draft=false", "--latest")
    print("%s: %d OpenTMF packages added and checked, %s\n%s"
          % (tag, len(ours), "published" if publish else "still a draft: press Publish release", release["url"]))


def draft(root, cfg):
    version = release_version(root, cfg)
    check_repo(root, cfg)
    tag, repo = "v" + version, cfg["repo"]
    need(run("git", "status", "--porcelain", "--untracked-files=no") == "", "there are uncommitted changes")
    need(run("git", "fetch", "-q", "origin", "main") is not None, "git fetch failed")
    commit = run("git", "rev-parse", "HEAD").strip()
    need(commit == run("git", "rev-parse", "origin/main").strip(), "this is not origin/main: merge the release first")
    need(run("gh", "release", "view", tag, "-R", repo) is None, "there is a release %s already" % tag)
    for rel in cfg["names_version"]:
        need(version in read(root, rel), "%s does not name %s" % (rel, version))

    files = []
    for pattern in cfg["files"]:
        found = sorted(glob.glob(os.path.join(root, pattern.replace("{version}", version))))
        need(found, "no %s: build the release first" % pattern.replace("{version}", version))
        files += found
    sums_path = os.path.join(root, cfg["sums"].replace("{version}", version))
    sums = read_sums(sums_path)
    by_name = {os.path.basename(f): f for f in files}
    for name, digest in sums.items():
        need(name in by_name and sha256(by_name[name]) == digest, "%s does not match %s" % (name, sums_path))
    for name in by_name:
        need(not name.endswith(".zip") or name in sums, "%s is not in %s" % (name, sums_path))
    notes = os.path.join(root, cfg["notes"].replace("{version}", version))
    need(version in read(root, notes), "%s does not name %s" % (notes, version))

    gh("release", "create", tag, "-R", repo, "--draft", "--target", commit, "--title",
       cfg["title"].replace("{version}", version), "--notes-file", notes, *files, sums_path)
    gh("workflow", "run", "opentmf.yml", "-R", repo, "--ref", "main", "-f", "attach=true")
    print("draft %s made; the workflow \"opentmf\" adds the OpenTMF packages now" % tag)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("check")
    sub.add_parser("draft")
    p = sub.add_parser("pack")
    p.add_argument("--from", dest="sources", action="append", required=True, metavar="PLATFORM=DIR")
    p.add_argument("--out", required=True)
    p = sub.add_parser("attach")
    p.add_argument("--packages", required=True)
    p.add_argument("--commit", required=True)
    p.add_argument("--publish", action="store_true")
    a = ap.parse_args(argv)
    cfg = load_config(ROOT)
    try:
        if a.cmd == "check":
            print("release %s, plugins %s" % (release_version(ROOT, cfg), check_repo(ROOT, cfg)))
        elif a.cmd == "pack":
            for path in pack(ROOT, cfg, dict(s.split("=", 1) for s in a.sources), a.out):
                print("%s  %s" % (sha256(path), path))
        elif a.cmd == "attach":
            attach(ROOT, cfg, a.packages, a.commit, a.publish)
        else:
            draft(ROOT, cfg)
    except Refused as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

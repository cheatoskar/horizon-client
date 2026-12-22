"""Tests of tools/opentmf_release.py: python -I tools/test_opentmf_release.py

No network and no real library: a made-up repo, tiny ELF and PE files, and a GitHub release that is a dict."""
import json
import os
import shutil
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import opentmf_release as rel  # noqa: E402

SHA = "a" * 40
PNG = b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", 64, 64) + b"\0" * 9


def elf(machine, names=("otmf_plugin_info", "otmf_plugin_init"), version="1.2.3", symtab=False, align=0x4000):
    """One loaded part, .dynsym (with an import that must not count), .dynstr."""
    strings, symbols = b"\0", b"\0" * 24
    for n, section in [(n, 1) for n in names] + [("malloc", 0)]:
        symbols += struct.pack("<IBBHQQ", len(strings), 0x12, 0, section, 0, 0)
        strings += n.encode() + b"\0"
    strings += version.encode() + b"\0"
    at = 64 + 56
    sections = [(0, 0, 0, 0), (11, at, len(symbols), 2), (3, at + len(symbols), len(strings), 0)]
    if symtab:
        sections.append((2, 0, 0, 2))
    head = b"\x7fELF\x02\x01\x01" + b"\0" * 9
    head += struct.pack("<HHIQQQIHHHHHH", 3, machine, 1, 0, 64, at + len(symbols + strings), 0, 64, 56, 1, 64, len(sections), 0)
    load = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, 0, 0, align)
    table = b"".join(struct.pack("<IIQQQQIIQQ", 0, kind, 0, 0, off, size, link, 0, 0, 24) for kind, off, size, link in sections)
    return head + load + symbols + strings + table


def dll(names=("otmf_plugin_info", "otmf_plugin_init"), version="1.2.3", machine=0x8664):
    """One section at 0x1000 (file 0x200) that starts with the export table."""
    base, strings, offsets = 0x1000, b"", []
    for n in names:
        offsets.append(base + 40 + 4 * len(names) + len(strings))
        strings += n.encode() + b"\0"
    body = struct.pack("<IIHHIIIIIII", 0, 0, 0, 0, 0, 1, len(names), len(names), 0, base + 40, 0)
    body += b"".join(struct.pack("<I", o) for o in offsets) + strings + version.encode() + b"\0"
    opt = struct.pack("<H", 0x20B) + b"\0" * 110 + struct.pack("<II", base, len(body)) + b"\0" * 120
    pe = b"PE\0\0" + struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, len(opt), 0) + opt
    pe += b".rdata\0\0" + struct.pack("<IIII", len(body), base, len(body), 0x200) + b"\0" * 16
    return (b"MZ" + b"\0" * 58 + struct.pack("<I", 64) + pe).ljust(0x200, b"\0") + body


LIBS = {"windows-x64": ("one.dll", dll()), "linux-x64": ("libone.so", elf(62)), "android-arm64": ("libone.so", elf(183))}


def put(root, name, data):
    path = os.path.join(root, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode("utf-8"))
    return path


class Base(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.root)
        self.meta = {"id": "one", "version": "1.2.3", "kind": "native", "abi": 1, "min_host": "0.4.0", "games": ["opentmf"],
                     "icon": "icon.png", "binaries": {p: n for p, (n, _) in LIBS.items()}}
        self.cfg = {"repo": "me/mod", "title": "Mod {version}", "version": {"file": "v.h", "pattern": 'VERSION "([^"]+)"'},
                    "plugins": {"one": {"manifest": "plugin.json", "also": [{"file": "one.cpp", "pattern": 'kVersion = "([^"]+)"'}]}},
                    "texts": {"LICENSE.txt": "LICENSE"}, "files": ["dist/Mod-{version}-*.zip"], "sums": "dist/SHA256SUMS.txt",
                    "notes": "notes.md", "names_version": []}
        put(self.root, "v.h", '#define VERSION "2.0.0"')
        put(self.root, "one.cpp", 'kVersion = "1.2.3"')
        put(self.root, "LICENSE", "Mod @VERSION@")
        self.write_meta()
        for platform, (name, data) in LIBS.items():
            put(self.root, "builds/%s/one/%s" % (platform, name), data)
            put(self.root, "builds/%s/one/one.lib" % platform, b"not shipped")
            put(self.root, "builds/%s/one/icon.png" % platform, PNG)

    def write_meta(self):
        put(self.root, "plugin.json", json.dumps(self.meta))
        for platform in LIBS:
            put(self.root, "builds/%s/one/plugin.json" % platform, json.dumps(self.meta))

    def pack(self, out="packages"):
        sources = {p: os.path.join(self.root, "builds", p) for p in LIBS}
        out = os.path.join(self.root, out)
        rel.pack(self.root, self.cfg, sources, out)
        return out

    def refused(self, text, fn, *args):
        with self.assertRaises(rel.Refused) as e:
            fn(*args)
        self.assertIn(text, str(e.exception))


class Pack(Base):
    def test_names_content_and_sums(self):
        out = self.pack()
        self.assertEqual(sorted(os.listdir(out)), ["SHA256SUMS.txt"] + ["one-1.2.3-%s.zip" % p for p in sorted(LIBS)])
        with zipfile.ZipFile(os.path.join(out, "one-1.2.3-linux-x64.zip")) as z:
            self.assertEqual(z.namelist(), ["LICENSE.txt", "icon.png", "libone.so", "plugin.json"])
            self.assertEqual(z.read("LICENSE.txt"), b"Mod 2.0.0")
        rel.check_sums(out, rel.read_sums(os.path.join(out, "SHA256SUMS.txt")))

    def test_same_input_same_zip(self):
        a, b = self.pack("a"), self.pack("b")
        self.assertEqual(rel.read_sums(os.path.join(a, rel.SUMS)), rel.read_sums(os.path.join(b, rel.SUMS)))

    def test_only_plugin_without_its_folder(self):
        sources = {"windows-x64": os.path.join(self.root, "builds", "windows-x64", "one")}
        self.assertEqual(len(rel.pack(self.root, self.cfg, sources, os.path.join(self.root, "o"))), 1)

    def test_version_differs(self):
        put(self.root, "one.cpp", 'kVersion = "1.2.2"')
        self.refused("one.cpp says 1.2.2", self.pack)

    def test_not_a_plain_version(self):
        self.meta["version"] = "1.2.3-rc.1"
        self.write_meta()
        self.refused("not x.y.z", self.pack)

    def test_old_library(self):
        put(self.root, "builds/linux-x64/one/libone.so", elf(62, version="1.2.2"))
        self.refused("an old build", self.pack)

    def test_wrong_libraries(self):
        for platform, name, data, text in (
                ("linux-x64", "libone.so", elf(183), "not built for linux-x64"),
                ("linux-x64", "libone.so", elf(62, symtab=True), "not stripped"),
                ("linux-x64", "libone.so", elf(62, names=("otmf_plugin_info", "otmf_plugin_init", "_Znwm")), "exports"),
                ("android-arm64", "libone.so", elf(183, align=0x1000), "16 KB"),
                ("windows-x64", "one.dll", dll(machine=0x14C), "not built for x64"),
                ("windows-x64", "one.dll", dll(names=("otmf_plugin_info",)), "exports"),
                ("windows-x64", "one.dll", elf(62), "not a Windows DLL")):
            with self.subTest(text=text, platform=platform):
                path = put(self.root, "builds/%s/one/%s" % (platform, name), data)
                self.refused(text, self.pack, "out-" + text.replace(" ", "-"))
                put(self.root, os.path.relpath(path, self.root), LIBS[platform][1])

    def test_manifest_the_hub_refuses(self):
        for key, value, text in (("games", ["eswc"], "no opentmf"), ("abi", 0, "no abi"), ("min_host", "0.4", "min_host"),
                                 ("kind", "script", "not native")):
            with self.subTest(key=key):
                old = self.meta[key]
                self.meta[key] = value
                self.write_meta()
                self.refused(text, self.pack, "out-" + key)
                self.meta[key] = old


class FakeGitHub:
    """gh, as far as attach and draft use it."""

    def __init__(self, files=None, draft=True, target="main"):
        self.files, self.draft, self.target, self.calls = files, draft, target, []
        self.spoil = None

    def __call__(self, *args):
        self.calls.append(args)
        what, rest = args[:2], list(args[3:])
        if what == ("release", "view"):
            rel.need(self.files is not None, "gh release view failed")
            return json.dumps({"isDraft": self.draft, "targetCommitish": self.target, "url": "u",
                               "assets": [{"name": n} for n in self.files]})
        if what == ("release", "download"):
            only = rest[rest.index("-p") + 1] if "-p" in rest else None
            for n, data in self.files.items():
                if only in (None, n):
                    put(rest[rest.index("-D") + 1], n, data)
        if what == ("release", "upload"):
            for path in rest[rest.index("--clobber") + 1:]:
                with open(path, "rb") as f:
                    self.files[os.path.basename(path)] = f.read()
            if self.spoil:
                self.files[self.spoil] += b"x"
        if what == ("release", "edit"):
            if "--target" in rest:
                self.target = rest[rest.index("--target") + 1]
            self.draft = self.draft and "--draft=false" not in rest
        return ""


class Release(Base):
    def setUp(self):
        super().setUp()
        self.addCleanup(setattr, rel, "gh", rel.gh)
        self.addCleanup(setattr, rel, "run", rel.run)
        zip_path = put(self.root, "dist/Mod-2.0.0-Game.zip", b"horizon")
        self.old_sum = "%s *Mod-2.0.0-Game.zip\n" % rel.sha256(zip_path)
        put(self.root, "dist/SHA256SUMS.txt", self.old_sum)
        put(self.root, "notes.md", "New in 2.0.0")

    def attach(self, github, publish=False, commit=SHA):
        rel.gh = github
        out = self.pack()
        rel.attach(self.root, self.cfg, out, commit, publish)

    def horizon_files(self):
        return {"Mod-2.0.0-Game.zip": b"horizon", "SHA256SUMS.txt": self.old_sum.encode()}

    def test_attach_keeps_the_horizon_sums(self):
        g = FakeGitHub(self.horizon_files())
        self.attach(g)
        self.assertEqual(len(g.files), 5)
        lines = g.files["SHA256SUMS.txt"].decode().splitlines()
        self.assertEqual(len(lines), 4)
        self.assertIn(self.old_sum.strip(), lines)
        self.assertTrue(g.draft)
        self.assertEqual(g.target, SHA)

    def test_attach_again_and_publish(self):
        g = FakeGitHub(self.horizon_files())
        self.attach(g)
        shutil.rmtree(os.path.join(self.root, "packages"))
        self.attach(g, publish=True)
        self.assertEqual(len(g.files["SHA256SUMS.txt"].decode().splitlines()), 4)
        self.assertFalse(g.draft)

    def test_published_release_stays_as_it_is(self):
        g = FakeGitHub(self.horizon_files(), draft=False)
        self.refused("already published", self.attach, g)
        self.assertEqual([c[1] for c in g.calls], ["view"])

    def test_no_horizon_files_yet(self):
        self.refused("the draft has no Mod-2.0.0-*.zip", self.attach, FakeGitHub({"SHA256SUMS.txt": b""}))

    def test_draft_of_another_commit(self):
        self.refused("made from commit", self.attach, FakeGitHub(self.horizon_files(), target="b" * 40))

    def test_missing_platform(self):
        rel.gh = FakeGitHub(self.horizon_files())
        out = self.pack()
        os.remove(os.path.join(out, "one-1.2.3-android-arm64.zip"))
        self.refused("missing ['one-1.2.3-android-arm64.zip']", rel.attach, self.root, self.cfg, out, SHA, False)

    def test_a_broken_upload_is_not_published(self):
        g = FakeGitHub(self.horizon_files())
        g.spoil = "one-1.2.3-linux-x64.zip"
        self.refused("does not match", self.attach, g, True)
        self.assertTrue(g.draft)

    def draft(self, status="", head=SHA, there=None):
        answers = {"status": status, "fetch": "", "rev-parse": head + "\n", "release": there}
        rel.run = lambda *cmd: SHA + "\n" if cmd[-1] == "origin/main" and cmd[1] == "rev-parse" else answers[cmd[1]]
        rel.gh = FakeGitHub({})
        rel.draft(self.root, self.cfg)
        return rel.gh.calls

    def test_draft(self):
        create, start = self.draft()
        self.assertEqual(create[:6], ("release", "create", "v2.0.0", "-R", "me/mod", "--draft"))
        self.assertEqual([os.path.basename(a) for a in create[-2:]], ["Mod-2.0.0-Game.zip", "SHA256SUMS.txt"])
        self.assertEqual(start[:3], ("workflow", "run", "opentmf.yml"))

    def test_draft_refused(self):
        self.refused("uncommitted", self.draft, " M a.cpp")
        self.refused("not origin/main", self.draft, "", "b" * 40)
        self.refused("a release v2.0.0 already", self.draft, "", SHA, "draft")
        put(self.root, "dist/Mod-2.0.0-Game.zip", b"built again")
        self.refused("does not match", self.draft)
        put(self.root, "dist/Mod-2.0.0-Game.zip", b"horizon")
        self.cfg["names_version"] = ["LICENSE"]
        self.refused("LICENSE does not name 2.0.0", self.draft)


if __name__ == "__main__":
    unittest.main()

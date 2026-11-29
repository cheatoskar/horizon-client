"""Tests of tools/modloader_index.py: python -I tools/test_modloader_index.py [--live]

--live also compares the key sets with TM Vibrant Shaders' published index.json (network)."""
import functools
import hashlib
import http.server
import json
import os
import sys
import tempfile
import threading
import unittest
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import modloader_index as mi  # noqa: E402
import package  # noqa: E402

LIVE = "--live" in sys.argv


def fake_version(root, version):
    d = os.path.join(root, "Horizon Host", version.split("-")[0])
    os.makedirs(os.path.join(d, "plugins", "wr-hunter"))
    open(os.path.join(d, "description.yaml"), "w", encoding="utf-8").write(package.fill(os.path.join("tmloader", "version.yaml"), version))
    open(os.path.join(d, "HorizonHost.dll"), "wb").write(b"MZ" + version.encode())
    open(os.path.join(d, "plugins", "wr-hunter", "wr-hunter.dll"), "wb").write(b"MZ")
    return d


class ModloaderIndex(unittest.TestCase):
    def test_build_keeps_versions_and_zip_layout(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "modloader")
            mi.build(out, "0.3.3", fake_version(os.path.join(tmp, "a"), "0.3.3"))
            doc = mi.build(out, "0.3.4", fake_version(os.path.join(tmp, "b"), "0.3.4"), changelog="- 0.3.4: test")
            self.assertEqual(mi.check(doc), [])
            p = doc["products"]["Horizon Host"]
            self.assertEqual(p["name"], "Horizon Client")
            self.assertEqual(sorted(p["versions"]), ["0.3.3", "0.3.4"])
            v = p["versions"]["0.3.4"]
            self.assertEqual(v["executable"], "HorizonHost.dll")
            self.assertEqual(v["dependencies"], [{"id": "CoreMod", "version": "^1.0.1"}])
            self.assertEqual(v["changelog"], "- 0.3.4: test")
            self.assertTrue("0.3.3" in p["versions"]["0.3.3"]["changelog"])
            self.assertEqual(v["download_link"], mi.BASE_URL + "files/0.3.4/Horizon-Client-0.3.4-TMLoader.zip")
            z = os.path.join(out, "files", "0.3.4", "Horizon-Client-0.3.4-TMLoader.zip")
            self.assertEqual(hashlib.sha256(open(z, "rb").read()).hexdigest(), v["hash_sha256"])
            names = zipfile.ZipFile(z).namelist()
            # the version folder's content at the root, no description.yaml (TMLoader writes it from the index)
            self.assertIn("HorizonHost.dll", names)
            self.assertIn("plugins/wr-hunter/wr-hunter.dll", names)
            self.assertNotIn("description.yaml", names)
            self.assertFalse(any(n.startswith("Horizon Host/") for n in names))

            # served like GitHub Pages: index.json and the zip come back with the listed sha256
            handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=tmp)
            handler.log_message = lambda *a: None
            srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
            threading.Thread(target=srv.serve_forever, daemon=True).start()
            try:
                base = "http://127.0.0.1:%d/modloader/" % srv.server_address[1]
                served = json.loads(urllib.request.urlopen(base + "index.json").read())
                self.assertEqual(served, doc)
                link = served["products"]["Horizon Host"]["versions"]["0.3.4"]["download_link"].replace(mi.BASE_URL, base)
                self.assertEqual(hashlib.sha256(urllib.request.urlopen(link).read()).hexdigest(), v["hash_sha256"])
            finally:
                srv.shutdown()

    def test_check_finds_problems(self):
        self.assertTrue(mi.check({"api": 2, "game": "TmForever", "products": {}}))
        bad = {"api": 1, "game": "TmForever", "products": {"X": {"name": "X", "versions": {"1": {"executable": "x.dll"}}}}}
        errs = mi.check(bad)
        self.assertTrue(any("hash_sha256 missing" in e for e in errs) and any("author missing" in e for e in errs))

    @unittest.skipUnless(LIVE, "--live: compares with TMVS's published index")
    def test_same_keys_as_tmvs(self):
        tmvs = json.loads(urllib.request.urlopen("https://cheatoskar.github.io/TM-Vibrant-Shaders/modloader/index.json", timeout=20).read())
        self.assertEqual(mi.check(tmvs), [])
        p = next(iter(tmvs["products"].values()))
        v = next(iter(p["versions"].values()))
        self.assertTrue(set(mi.PRODUCT_KEYS) <= set(p) and set(mi.VERSION_KEYS) == set(v), (sorted(p), sorted(v)))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])

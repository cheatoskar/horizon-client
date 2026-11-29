"""TMLoader update server for Horizon Client (api 1, like TM Vibrant Shaders' modloader/index.json).

Run after `build.cmd package`. Writes into <out> (the modloader\\ folder of the GitHub Pages site of
cheatoskar/horizon-client, https://cheatoskar.github.io/horizon-client/modloader/):

  index.json                                   every version so far (an existing index.json is kept and the new
                                               version added or replaced)
  icon.png                                     the product icon
  files/<version>/Horizon-Client-<version>-TMLoader.zip
                                               the version folder's content at the zip root (HorizonHost.dll,
                                               plugins\\, modules.json, ...): TMLoader unpacks it into
                                               products\\Horizon Host\\<version>\\ and writes description.yaml
                                               itself from the index, so the zip has none (TMVS's zip: the DLL only)

The product key stays "Horizon Host" (the folder of existing installs, their settings and logs); the name shown
is "Horizon Client".

  python tools/modloader_index.py --out <pages repo>/modloader [--version 0.3.4] [--changelog notes.txt]
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import package  # noqa: E402  (zip_dir, host_version, paths)

PRODUCT = "Horizon Host"
BASE_URL = "https://cheatoskar.github.io/horizon-client/modloader/"
ICON = os.path.join(package.ROOT, "assets", "mark.png")
# what TMLoader and TM Horizon's modindex.rs read from a version entry
VERSION_KEYS = ("executable", "dependencies", "download_link", "hash_sha256", "changelog")
PRODUCT_KEYS = ("name", "author", "type", "description", "icon_link", "homepage", "versions")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def yaml_value(text, key):
    """The value of a top-level "key: value" line of the packaging yaml files ('' quotes removed)."""
    for line in text.splitlines():
        if line.startswith(key + ":"):
            v = line[len(key) + 1:].strip()
            if len(v) >= 2 and v[0] == v[-1] and v[0] in "'\"":
                v = v[1:-1].replace("''", "'")
            return v
    return ""


def yaml_dependencies(text):
    deps, cur, inside = [], None, False
    for line in text.splitlines():
        if line.startswith("dependencies:"):
            inside = True
            continue
        if inside and line and not line.startswith(" "):
            break
        s = line.strip()
        if not inside or not s:
            continue
        if s.startswith("- "):
            cur = {}
            deps.append(cur)
            s = s[2:]
        if ":" in s and cur is not None:
            k, v = s.split(":", 1)
            cur[k.strip()] = v.strip().strip("'\"")
    return deps


def build(out, version, version_dir, changelog=None, base_url=BASE_URL):
    """Adds `version` (from the TMLoader version folder `version_dir`) to the server in `out`. Returns the index."""
    desc = open(os.path.join(package.PACK, "tmloader", "description.yaml"), encoding="utf-8").read()
    ver_yaml = open(os.path.join(version_dir, "description.yaml"), encoding="utf-8").read()
    files = os.path.join(out, "files", version)
    os.makedirs(files, exist_ok=True)
    zip_name = "Horizon-Client-%s-TMLoader.zip" % version
    zip_path = os.path.join(files, zip_name)
    with tempfile.TemporaryDirectory() as tmp:
        stage = os.path.join(tmp, "v")
        shutil.copytree(version_dir, stage, ignore=shutil.ignore_patterns("description.yaml"))
        package.zip_dir(stage, zip_path)
    if os.path.exists(ICON):
        shutil.copy2(ICON, os.path.join(out, "icon.png"))
    index_path = os.path.join(out, "index.json")
    doc = {"api": 1, "game": "TmForever", "products": {}}
    if os.path.exists(index_path):
        doc = json.load(open(index_path, encoding="utf-8"))
    old = doc.setdefault("products", {}).get(PRODUCT, {})
    product = {
        "name": yaml_value(desc, "name") or "Horizon Client",
        "author": yaml_value(desc, "author") or "cheatoskar",
        "type": yaml_value(desc, "type") or "modification",
        "description": yaml_value(desc, "description"),
        "icon_link": base_url + "icon.png",
        "homepage": "https://github.com/cheatoskar/horizon-client",
        "versions": dict(old.get("versions", {})),
    }
    product["versions"][version] = {
        "executable": yaml_value(ver_yaml, "executable") or "HorizonHost.dll",
        "dependencies": yaml_dependencies(ver_yaml),
        "download_link": "%sfiles/%s/%s" % (base_url, version, zip_name),
        "hash_sha256": sha256(zip_path),
        "changelog": changelog if changelog is not None else yaml_value(ver_yaml, "changelog"),
    }
    doc["api"] = 1
    doc["game"] = "TmForever"
    doc["products"][PRODUCT] = product
    with open(index_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=2, ensure_ascii=False)
        f.write("\n")
    return doc


def check(doc):
    """Problems with the shape TMLoader and TM Horizon's modindex.rs read ([] = fine)."""
    errs = []
    if doc.get("api") != 1 or doc.get("game") != "TmForever":
        errs.append("api 1 and game TmForever expected")
    products = doc.get("products")
    if not isinstance(products, dict) or not products:
        return errs + ["no products"]
    for pid, p in products.items():
        for k in PRODUCT_KEYS:
            if k not in p:
                errs.append("%s: %s missing" % (pid, k))
        for v, e in (p.get("versions") or {}).items():
            for k in VERSION_KEYS:
                if k not in e:
                    errs.append("%s %s: %s missing" % (pid, v, k))
            if len(str(e.get("hash_sha256", ""))) != 64:
                errs.append("%s %s: hash_sha256 is not a sha256" % (pid, v))
            if not str(e.get("download_link", "")).startswith("https://"):
                errs.append("%s %s: download_link is not https" % (pid, v))
            if not isinstance(e.get("dependencies"), list) or any(not d.get("id") for d in e.get("dependencies", [])):
                errs.append("%s %s: dependencies must be a list of {id, version}" % (pid, v))
    return errs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="the modloader folder of the Pages site")
    ap.add_argument("--version", default=package.host_version())
    ap.add_argument("--changelog", help="text file with the changelog for this version (default: version.yaml's line)")
    ap.add_argument("--base-url", default=BASE_URL)
    a = ap.parse_args()
    folder = os.path.join(package.DIST, "tmloader", PRODUCT, a.version.split("-")[0])
    if not os.path.isfile(os.path.join(folder, "HorizonHost.dll")):
        sys.exit("no %s - run build.cmd package first" % folder)
    text = open(a.changelog, encoding="utf-8").read().strip() if a.changelog else None
    doc = build(a.out, a.version, folder, text, a.base_url)
    errs = check(doc)
    for e in errs:
        print("problem:", e)
    v = doc["products"][PRODUCT]["versions"][a.version]
    print("%s %s: %s (sha256 %s), %d versions in index.json" % (PRODUCT, a.version, v["download_link"], v["hash_sha256"],
                                                                len(doc["products"][PRODUCT]["versions"])))
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())

"""Copies horizon-ui-core into another project (OpenTMF: crates/.../third_party/horizon-ui-core).

    python -I ui-core/tools/vendor.py <dest> [--with-imgui]

Writes <dest>/ with include/, src/, fonts/, tests/, CMakeLists.txt, LICENSE, VERSION, README.md, the two ABI headers in
abi/ (horizon_plugin.h, horizon_imgui.h: the HorizonStyle and HZ_ICON_* the library uses) and VENDORED.txt (the
horizon-client commit and the tag it came from). --with-imgui also copies Dear ImGui 1.91.5 (core files, MIT) to
third_party/imgui/; without it the host passes its own (HORIZON_UI_IMGUI_DIR or a target named imgui).
<dest> is emptied first, so nothing stale stays. Nothing else is changed.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CORE = os.path.dirname(HERE)
REPO = os.path.dirname(CORE)


def git(*args):
    try:
        return subprocess.run(["git", "-C", REPO, *args], capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1:
        print(__doc__)
        return 2
    dest = os.path.abspath(args[0])
    if os.path.commonpath([dest, REPO]) == REPO and not dest.startswith(os.path.join(REPO, "build")):
        print("refusing to vendor into this repo itself:", dest)
        return 2
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    os.makedirs(dest)
    for d in ("include", "src", "fonts", "tests"):
        shutil.copytree(os.path.join(CORE, d), os.path.join(dest, d))
    for f in ("CMakeLists.txt", "LICENSE", "VERSION", "README.md"):
        shutil.copy2(os.path.join(CORE, f), os.path.join(dest, f))
    os.makedirs(os.path.join(dest, "abi"))
    for f in ("horizon_plugin.h", "horizon_imgui.h"):
        shutil.copy2(os.path.join(REPO, "include", f), os.path.join(dest, "abi", f))
    if "--with-imgui" in sys.argv:
        src = os.path.join(REPO, "third_party", "imgui")
        out = os.path.join(dest, "third_party", "imgui")
        os.makedirs(out)
        for f in os.listdir(src):
            if f.endswith((".cpp", ".h")) or f == "LICENSE.txt":
                shutil.copy2(os.path.join(src, f), os.path.join(out, f))
    commit = git("rev-parse", "HEAD") or "unknown"
    tag = git("describe", "--tags", "--exact-match", "--match", "ui-core-v*", "HEAD") or "(no ui-core tag on this commit)"
    dirty = " (with local changes)" if git("status", "--porcelain", "--", "ui-core", "include") else ""
    with open(os.path.join(dest, "VENDORED.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("horizon-ui-core, copied by ui-core/tools/vendor.py\n")
        f.write(f"from horizon-client commit {commit}{dirty}\n")
        f.write(f"tag {tag}\n")
        f.write("Do not edit here: change it in horizon-client and copy again.\n")
    print("vendored to", dest, "from", commit[:10], tag, dirty)
    return 0


if __name__ == "__main__":
    sys.exit(main())

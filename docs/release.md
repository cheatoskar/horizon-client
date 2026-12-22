# How I make a release

One GitHub release per version. It has the Horizon files (TM Horizon, by hand, TMLoader) and the packages for OpenTMF.
The Horizon files are built on my PC, because that is the build I tested in the games. GitHub builds the OpenTMF packages.

## Before

1. New version in `src/host/host.h` (both lines), `tests/host_test.cpp` and `README.md`. A changed plugin gets a new version in its
   source, its `plugin.json` and its `opentmf/plugin.json`; `python tools/opentmf_release.py check` tells when they differ.
   OpenTMF only sees a plugin's own version: without a new one nobody gets the update.
2. `CHANGELOG.md` and `packaging/RELEASE-NOTES.md` (the text of the release page).
3. `build.cmd package`, `tests\run_tests.cmd`, test in the games.
4. TMLoader update server: `python tools/modloader_index.py --out modloader --changelog notes.txt`. It adds the version to
   `modloader/index.json` (older ones stay) and writes `modloader/files/<version>/`. Commit it on the release branch.
   `python -I tools/test_modloader_index.py --live` checks the format against TM Vibrant Shaders' published index.
5. If `ui-core/VERSION` is new: when everything of step 3 has passed, tag the commit it was tested on (`ui-core-vX.Y.Z`) and push the
   tag before any pull request that names it runs. OpenTMF copies `ui-core/` from the tag, TM Vibrant Shaders' workflow checks out a tag
   (`HORIZON_CLIENT_REF`). Merge the pull request here with a merge commit, not a squash, so the tagged commit stays in `main`.
6. Pull request. The workflow "opentmf" has to be green. Merge. From then on TMLoader offers the version.

## The release

1. On `main`, with the build of step 3 still in `dist\`:

   ```
   python tools/opentmf_release.py draft
   ```

   It checks versions, checksums and that this is `origin/main`, makes a **draft** release with the Horizon files, and starts the
   workflow "opentmf" with "attach". That one builds and tests the OpenTMF packages again, puts them into the draft with one
   `SHA256SUMS.txt` for everything, downloads all files again and checks them.
2. When the workflow is green: open the draft on GitHub and press **Publish release**.

If the workflow fails, the draft stays a draft. Fix it, delete the draft if the fix needs a new commit, and start again.
"Run workflow" with "attach" repeats only the OpenTMF part; with "publish" it also publishes.

Do not add OpenTMF ZIPs to a published release by hand. TM Horizon's hub reads published releases only, and it remembers a ZIP it
has refused (for example because `SHA256SUMS.txt` did not name it yet) and does not try again.

## After

TM Horizon's hub looks for new releases every 20 minutes and puts the OpenTMF packages into its signed index; OpenTMF reads
that index and updates the plugins. A package has to be `<id>-<version>-<platform>.zip` with `plugin.json` at the top, and
its version has to be in the file name, in `plugin.json` and in the library. `tools/opentmf_release.py pack` checks all of it.

The Legacy Randomizer's bundles contain Horizon Client: release Horizon Client first.

## Packages on my PC

```
sdk\opentmf\plugins\build_opentmf.cmd
python tools/opentmf_release.py pack --from windows-x64=build\otmf-x64\out --from android-arm64=build\otmf-android\out --out build\packages
```

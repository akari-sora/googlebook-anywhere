# Contributing

[繁體中文](CONTRIBUTING.md) | **English**

This is a translation of [CONTRIBUTING.md](CONTRIBUTING.md). If the two differ, the Chinese text is the reference.

What this project needs most is **test results from other machines**. Reporting a machine, reporting a bug and sending a change all count as contributions.

## Where to report

- Issues and merge requests go to GitLab: <https://gitlab.com/aa22396584/googlebook-anywhere>.
- `akari-sora/googlebook-anywhere` on GitHub is a read-only mirror and takes no issues; a pull request opened there is not merged, so open a merge request on GitLab instead.

## Good first tasks

Five things that nobody has done yet. Open an issue that says which one you take.

1. **Try the browser module in Chrome on Linux.** Follow its [quick start](../web/README.md#quick-start). Report the system, the Chrome version, the graphics card, and whether the desktop appears.
2. **Build the browser module on macOS or on an x86-64 computer.** `web/run.sh --build --check` builds and checks everything, without Google's file. Report whether it ends without an error, and how long it took.
3. **Try touch in the browser module.** It is implemented, and nobody has tested it. You need Chrome on a computer with a touch screen.
4. **Make the issue templates bilingual.** The two files in [`.gitlab/issue_templates/`](../.gitlab/issue_templates/) are in Chinese only.
5. **Translate [HOW-IT-WORKS.md](HOW-IT-WORKS.md) into English**, as `docs/HOW-IT-WORKS.en.md`. `tests/stick/docs-links-test.py` checks that the two match.

## Where things are

| Module | Directories |
|---|---|
| PC | `install/`, `base/`, `builder/`, `profiles/`, `tools/`, `tests/` ([what each one holds](PC.en.md#repo-layout)) |
| Browser | [`web/`](../web/README.md), `tests/web/` |
| Mac | [`mac/`](../mac/README.md), `tests/mac/` |
| Tablet | [`tablet/`](../tablet/README.md): only its page, the code is not in this repo yet |
| All | `docs/`, `showcase/` (pictures and clips, and the scripts that made them) |

## Reporting a machine or a bug

1. Before installing, boot any live Linux on the target machine and run `bash install/gbos-probe.sh --out gbos-probe`. It only reads `/sys` and `/proc`, does not touch disks and does not read serial numbers.
2. Once Googlebook boots, run `install/gbos-report.sh` on the computer you build on, and paste `summary.md` into the issue or attach it.
3. Choose a template when you open the issue: `new-machine` for a new machine, `bug` for something broken. The templates are in Chinese; answers in English are fine.

```sh
bash install/gbos-probe.sh --out gbos-probe
install/gbos-report.sh --out gbos-report
install/gbos-report.sh --adb --probe gbos-probe --out gbos-report
```

The report has no model name and no BIOS version, so type those two yourself. Do **not** paste serial numbers, MAC addresses, account names, SSIDs or IP addresses into an issue; read a raw log yourself before you paste it. What the report contains is described in the [PC manual](PC.en.md#report-your-machine).

## How to write down a result

The documents of this project state only what there is evidence for. Reports and documentation changes follow the same rules:

- **Say which image it was**: the profile, the version or build number, the date, and whether it booted from USB or from the internal disk.
- **Keep hardware and QEMU apart.** Reaching the setup wizard in QEMU does not mean a real machine boots.
- **Say who tested it.** Tested by the maintainers, reported by a user (with the issue number), or changed in code and tested by nobody are three different things. For the last one write "not yet tested on hardware", or `implemented, not verified on <machine>`.
- **Do not infer support from similar hardware.** Another SKU of the same CPU generation or the same mainboard family counts only after it has been tested itself.
- **A recognized device is not a working feature.** A bound driver means only that the driver is bound.
- A failure is just as useful: which boot entry, which screen it stopped at, and whether there was serial output.

## Sending a change

1. Branch from `main` and open a merge request on GitLab.
2. Write the commit message as one line of English that says what the commit changes, for example `fix: set the CX34 DMIC count only when GBOS_CX34_AUDIO=1`. The `fix:`, `feat:` and `docs:` prefixes are optional.
3. Run the tests below before you send it. CI runs the same ones.

```sh
shellcheck -S warning $(git ls-files '*.sh')
for f in $(git ls-files '*.py'); do python3 -m py_compile "$f"; done
tests/builder/run.sh
tests/install/run.sh
tests/install/install-sh-test.sh
tests/install/kano-check-test.sh
python3 tests/probe/probe-test.py
python3 -I tests/stick/run_make_maint_test.py
python3 -I tests/stick/docs-links-test.py
python3 -I tests/stick/website-test.py
```

The tests need bash, python3 (with PyYAML), busybox, mtools, zstd, lz4, lzop, erofs-utils, shellcheck, gdisk and openssl. For the full list and what each test covers, see ["Tests" in the PC manual](PC.en.md#developers). `tests/harness/run.sh` refuses to run as root. The CI containers have no loop devices, so the fake-disk cases of `tests/install/run.sh` only really run on a Linux development machine.

### Changes to code that writes disks

`install/write-usb.sh`, `install/gbos-update.py` and the installer under `install/stick/` all write disks, and a wrong target is someone's data gone.

- Every safeguard needs a test that turns red when the safeguard is removed. `tests/update/mutate.py` removes each protection listed for `gbos-update.py`, one at a time, and checks that the self-test really fails; when you add a protection, add an entry to `MUTATIONS` in `mutate.py`.
- When you change a refusal condition, change its refusal test with it, and say in the merge request which cases you actually ran.
- If a write path has not been run on hardware, say so in the description.

### Changes to the safety rules

From the Android side, nothing may write to the AP SPI flash, the EC, Cr50, touch/PD/retimer firmware or EFI variables. Read [SAFETY.en.md](SAFETY.en.md) before you touch `profiles/_safety.toml`, the block list of any profile, or `GBOS_EC`. Allowing one more module needs an audit record first that says which commands it cannot send.

### Changes to documentation

- The front page (`README*.md`), the pages of the browser, Mac and tablet modules (`web/README*.md`, `web/BUILD*.md`, `mac/README*.md`, `tablet/README*.md`) and the benchmarks (`docs/BENCHMARKS*.md`) exist in English, Traditional Chinese, Simplified Chinese and Japanese. Change all four together; the English one is the reference. A measured number belongs on the benchmarks page, with its conditions; the other pages only quote it. `tests/stick/docs-links-test.py` fails when one is missing or when headings, commands, pictures, tables or links differ.
- Some documents under `docs/` come as a pair, `X.md` (Chinese) and `X.en.md` (English); change both. The Chinese one is the reference. `tests/stick/docs-links-test.py` checks that the heading levels and code blocks of a pair match, and that every relative link and heading anchor resolves.
- The [website](https://akari-sora.github.io/googlebook-anywhere/) is made from these pages: `python3 -I website/build.py OUT` writes it into the folder `OUT`, and `tests/stick/website-test.py` checks the result. Markdown that `website/markdown.py` does not know stops the build and names the file and the line.
- Some sentences are pinned by tests (`tests/stick/docs-story-test.py` and others). When a test says a sentence is missing, that sentence usually has to stay; change the test only when the behaviour really changed.
- The notes of the current version are in [`docs/RELEASE-NOTES.md`](RELEASE-NOTES.md); before a release, the draft of the next version stands there. Its format is strict; see [the release rules](MAINTAINING.en.md). The notes of earlier versions are in [`docs/RELEASE-HISTORY.md`](RELEASE-HISTORY.md).

## What must not go into the repo

- Any Google file: the recovery image, anything extracted from it, or a built image. The scripts download and check it on the user's own computer.
- Personal data: serial numbers, MAC addresses, account names, host names, home directory paths.
- Binary files, with two exceptions: PNG screenshots under `docs/images/`, which must pass `tools/release/png-ok.py` (no text or EXIF chunks), and the pictures and clips of the front pages under `showcase/`. Those show real runs only, name their conditions in the caption, carry no metadata, and show no account, host name, address or private file.

## License

This project is licensed under GPL-3.0-or-later; see [LICENSE](../LICENSE). Notices for third-party components are in `builder/noota/THIRD-PARTY-NOTICES.txt`, `tools/mesa/NOTICES.txt` and `tools/minigbm/NOTICES.txt`. The letters in the pictures under `showcase/` are drawn from fonts under the SIL Open Font License.

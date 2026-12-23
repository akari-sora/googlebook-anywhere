# Upgrade (keep data)

[繁體中文](UPGRADE.md) | **English**

This is a translation of [UPGRADE.md](UPGRADE.md). If the two differ, the Chinese text is the reference.

After installation, there are two kinds of new version:

- **A new version of this project**, with the Google build unchanged, for example added drivers or changed boot parameters.
- **A new Google build** (a new lapis recovery zip).

Both use the same update method: `/data` (apps, files, Google account) is expected to be kept, and no firmware is touched; you need to confirm the actual retention result yourself. If it fails partway, the original version can usually still boot.
The only exception is when the ESP cannot hold both the old and the new set of boot files and `--without-fallback` was added: see "The ESP cannot hold two versions" below.

## How to find out whether there is a new version

Google's OTA signature may still pass, but the update presumably cannot complete, and it would compete for the slot with this project's update tool. The v0.3.0 image stops `update_engine` at startup; on 2026-10-29, after the KANO keep-data update to 16658739, it read back as stopped at 65 minutes of uptime, which does not prove that it never started during the whole time; how the setup wizard/GMS reacts on a fresh installation is still unverified. App updates from the Play Store are not affected by this restriction. To check for a new version, run this on the build computer:

```sh
install/check-updates.py [--json]   # --hint is only for install.sh / update.sh; --json and --hint cannot be used together
```

It reads only two small public JSON documents, downloads no image, sends no cookies or token, has only `googlebook-anywhere-check-updates` as its User-Agent, and times out after 10 seconds:

- **Google**: `https://dl.google.com/dl/edgedl/device/recovery/production_recovery.json` (the recovery index noted in `base/builds/16452207.sh`); it looks for the entry whose `target` is `lapis-user`, and when the build number at the start of `buildidentifier` is newer than the pinned one (`GBOS_LAPIS_BUILD`, default 16452207), it prints `newer Google build available: <new> (pinned <old>)`. A new build can be built only after this project adds `base/builds/<build>.sh` (see "Supporting a new Google build").
- **This project**: the GitLab Releases API (`https://gitlab.com/api/v4/projects/aa22396584%2Fgooglebook-anywhere/releases`, public, no token needed); it takes the largest `vX.Y.Z` `tag_name` whose `upcoming_release` is not true and compares it with line 1 of this checkout's [`docs/RELEASE-NOTES.md`](RELEASE-NOTES.md). When there is a new version it prints `newer release available: <new> (this checkout <old>)`; run `git pull` first, then update.

Both formats were confirmed against real responses on 2026-10-23. When the network is down or the format is wrong, it prints `could not check`, and the exit code is still 0.

Before `update.sh` starts building, and in the final summary of `install.sh`, `check-updates.py --hint` is called: it prints one `NOTE (...)` line only when there is a new version, prints nothing otherwise, and does not make the install or the update fail. `--no-update-check` or `GBOS_NO_UPDATE_CHECK=1` skips it (offline builds; these two only take effect for `install.sh`/`update.sh` run directly, and `docker-install.sh` does not forward this option or this environment variable); when `CI` is set, `--hint` prints nothing.

## How it works: two slots

The image already has Android's A/B structure:

- dynamic partitions inside super: `system_a`/`system_b`, `vendor_a`/`vendor_b`, and so on;
- physical partitions: `boot_a`/`boot_b`, `vbmeta_a`/`vbmeta_b`, and so on.

The released image fills only slot a. `install/gbos-update.py` writes the new version into **the slot that is not booted by default**, and does not touch a single byte of the slot in use:

1. super: the new version's dynamic partitions are written into the space (the partitions of the old slot give it up), and then the LP metadata is rewritten. The location of the slot in use does not change; it is checked before writing, and read back and compared after writing.
2. Physical partitions: `boot`, `init_boot`, `vendor_boot`, `vbmeta`, `pvmfw`, `recovery` and `ota_recovery` are written into the target slot, and each one is read back and compared.
3. Boot files on the ESP:
   - The target slot's initrd is `/gbos/<slot>/initrd.img`: the new version's ramdisk compressed with lz4, plus its bootconfig. In the bootconfig, `androidboot.slot_suffix` is changed to this slot, and `boot_part_uuid` is changed to this disk's boot_a.
   - If the kernel is the same, it is shared; only if it differs is a separate `/gbos/<slot>/kernel.efi` placed.
4. Boot menu:
   - entries such as `lapis-quiet.conf` are changed to point to the new slot;
   - the original entries are renamed to `prev-*.conf`, with "(previous version)" added after the title;
   - they are kept only when the ESP can hold two versions; when the Google build is the same, the kernel is shared and they fit.

The order of writes (every step is printed): state file → (when updating the internal disk from the installer stick: the stick's menu is handled first, see below) → delete the target slot's old entries and files
→ dynamic partitions → physical partitions → LP metadata → new boot files → (installer stick: the stick's menu is changed to boot the new version) → switch the boot menu → delete the state file.
Before the switch, no menu entry boots the slot that is being written.

Never written:

- userdata, metadata, misc, frp_persist, desktop_security_persist, desktop_security_storage;
- the partition table;
- all other partitions.

The tool has a built-in write guard: a write to these ranges fails before it is written.

Before it starts writing, it refuses in the following cases, without writing a single byte:

- the AVB key on the disk differs from the new version's (this would invalidate the KeyMint keys and the screen lock);
- the model differs;
- the KeyMint/Gatekeeper choice differs;
- the Google build is older than the one on the disk (not always after an interrupted update, see below);
- the partition table differs (a fresh installation is needed);
- the new version has additional dynamic partitions (a fresh installation is needed);
- it does not fit in super, or it exceeds the group limit of this slot in super;
- the image does not match its `.sha256`;
- the size stated by the FAT of the ESP (or of the installer stick's XBOOTLDR) exceeds its partition (mtools would write into the next partition);
- the opened device differs from the one that was confirmed: major:minor (`--rdev`), and the sysfs path (`--syspath`) and capacity (`--bytes`) that `write-usb.sh` passes in addition.

When it stops partway (power loss, the cable being pulled, a readback mismatch), `/gbos/update-state.txt` on the ESP records which slot is being written. In that case:

- the original version is still the default (for the `--without-fallback` exception, see below);
- running the same update once more writes that slot again from the beginning to completion;
- `rollback` refuses; the update has to be run to completion first.

**If an update stopped partway, run the same update again until it finishes, before you install any other release.** If you no longer have that release, use a newer one, never an older one. Up to v0.3.6 the updater does not always refuse an older Google build after an interrupted update. The newer system may already have upgraded your data, and the older one may then not start with it.

Since v0.3.6 each step is on the disk before the next one starts, so this also holds for a power cut. Exceptions: a cut in the middle of a write that leaves the tables of the ESP itself (FAT) or `/gbos/update-state.txt` half written is not repaired, and another run may then be refused or hang; and a disk that an older version left interrupted, whose ESP holds only one version, may start neither version if the power goes again. In the second case, running the same update once more completes it.

## USB stick users (Linux/WSL)

Use **the same working directory you originally built in**, which contains your AVB key:

```sh
git pull
install/update.sh --work ~/gbos-work --disk /dev/disk/by-id/usb-<your-stick>
```

`update.sh` does two things in order:

1. `install.sh --update`:
   - if the source code has changed, the old base or image is moved to `base.prev`/`build.prev`;
   - it rebuilds with the AVB key kept in `~/gbos-work/keys/vbmeta.pem` and the APEX payload/container keyset in `~/gbos-work/keys/apex-keys/`. The `apex-keys/` directory next to the AVB key is part of your signing identity; keep it together with the AVB key, back both up, and build every update with the same pair. If `GBOS_AVB_KEY` points to a copy in a temporary directory, the default keyset directory moves with it and a fresh APEX keyset is generated on every build; point `GBOS_APEX_KEYS_DIR` at a fixed, persistent directory. The first time a v0.1.0 working directory is run, the AVB key is copied from `base/keys/`; the APEX keyset is created by the first build that enables the IFMA patch and is reused from then on.
2. `sudo install/write-usb.sh --keep-data <image> <stick>`:
   - the same safeguards as a fresh write: it accepts only a whole USB disk, which must not be the system disk or in use, and you type the serial number;
   - then it hands over to `gbos-update.py`.

> **Do not delete `~/gbos-work/keys/`, and do not back up only `vbmeta.pem` while leaving out `apex-keys/`**. Losing either set changes the image identity. `out/build-info.txt` records the two APEX fingerprints (payload public-key SPKI and container certificate SHA-256); compare them before and after an update, and the fingerprints must stay the same. The first update from Google-signed APEXes to self re-signed APEXes has not yet been verified on KANO hardware; before updating, save your data and record the two APEX fingerprints in build-info, and later builds must keep the same fingerprints. If the identity is not continuous, stop the keep-data update and do a fresh installation instead.

### The ESP cannot hold two versions

This is the case when a new Google build changes the kernel: KANO's ESP is 64 MiB and the kernel is about 27 MB, so the kernels plus initrds of two versions do not fit.
The tool refuses and explains. In that case, add `--without-fallback` and run it once more; the boot menu then has only the new version, and the order is to delete the old files first and then write the new files:

- **From the deletion of the old files until just before the menu is switched, this disk's own boot menu cannot boot either version**. When the tool stops during this period it says so explicitly (including when it stops again on a rerun);
  /data is not affected, and running the same command once more completes the write (the stick is updated on another computer, so it can always be rerun).
- Only when the new boot files still fit next to the old files, short only of the few KiB for the two previous-version entries, are the new files written first and the old files deleted after the switch;
  in practice this is almost never encountered.

To go back, run `write-usb.sh --keep-data` once more with the old image. The old image is in `~/gbos-work/build.prev/`.

## Internal disk users (installer stick)

Googlebook on the internal disk has to be updated with the installer stick, not with `write-usb.sh --keep-data` (that command refuses a disk that has the extra XBOOTLDR and kano-maint). On 2026-10-29, a keep-data update from 16452207 on slot a to 16658739 on slot b was done on KANO; the package list, the number of accounts, the settings, the lock state and the main user file names compared as the same, while the contents of personal files and per-app data/sign-in validity were not verified; see the [verification record](VERIFICATION-v0.3.0.md) (Chinese); first back up and keep the existing AVB and APEX signing identity, and run it only after confirming:

1. Build the new image on your own computer. Run `install/stick/make-pristine.py` on the **same** image, then run `install/make-installer-stick.sh` (for `--root` and `--xbootldr`, see `install/stick/README.md`). The maintenance system is written into the new installer stick file; you do not need to run `setup-stick.sh` on the stick as well.
2. `sudo install/write-usb.sh <installer-stick-file> /dev/disk/by-id/usb-<your-stick>`. Do not add `--keep-data`.
3. From the stick's menu, choose "Update Googlebook on the internal disk (keep data)".

When you already have a maintenance-system stick and only want to replace the Googlebook partitions on it, developers can still use `tools/harness/kano-delta-push.py` from the git repo (the release package does not have this tool), and then redo pristine and the menu. That is not the general procedure above.

This entry uses the same boot protections as the installer:

- lockdown, `efi=noruntime`;
- the full module_blacklist, and initcall blocking of built-in drivers.

When it runs:

1. it first shows the internal disk's current version and slot;
2. it asks you to type the last 4 characters of the serial number;
3. it checks the new version on the stick (the SHA-256 of super, and so on), then writes it into the other slot.

The stick's menu is updated along with it:

- before any slot is written: "Googlebook (internal disk)" and "Googlebook (internal disk, previous version)" on the stick are both changed to boot
  the version in use, using the copies on the stick (`/gbos-nvme/<slot>/`, copied from the internal disk itself; the stick's original copies may be older, for example when the internal disk
  was once updated with another installer stick). Entries and files that point to the target slot are deleted first;
- after the new slot is written and read back and compared: "Googlebook (internal disk)" is changed to boot the new version, and "(previous version)" boots the original version;
- when it stops partway: "Googlebook (internal disk)" on the stick boots a complete version (the new version when only the last step is missing, otherwise the original version),
  and choosing this menu entry once more completes the write;
- after the update completes, the default of the stick's menu is set to "Googlebook (internal disk)".

When the internal disk's ESP cannot hold two versions (a new Google build that changes the kernel), the internal-disk update **always** deletes the old files first (no
`--without-fallback` needed): from then until just before the menu is switched, the internal disk's own menu cannot boot any version, and you can boot only from
"Googlebook (internal disk)" on this installer stick.

When there are two installer sticks: after the internal disk has been updated with one of them, "Googlebook (internal disk)" and "(previous version)" on the other one are still the old
copies, and booting them would boot the already replaced slot with the old kernel/initrd. Do not boot these two entries on that installer stick directly; first run an update with it (or
`rollback --stick-boot`, which refuses inconsistent copies) so that it resynchronizes.

## Going back to the previous version

The failed candidate of 2026-10-29 went back to the old version twice with data kept; going back after the successful update to 16658739 is still unverified. The new version may already have upgraded `/data`, and keeping the previous-version entry does not guarantee that the old version can boot.

- **Boot menu**: choose "Googlebook KANO quiet (previous version)", which is the slot from before the update and uses the same /data.
- **Make it the default**: `gbos-update.py rollback <disk> [--rdev MAJ:MIN] [--stick-boot <installer-stick-XBOOTLDR>] [--allow-build-change]`
  (needs root, and the system on the disk must not be running). It swaps the "current" and "previous version" sets of entries and writes no partition at all. Later updates are written into the slot that was swapped out.
  - for a block device, `--rdev` must always be given: first confirm which disk it is with `lsblk -dno MAJ:MIN <disk>`;
  - `--stick-boot`: "Googlebook (internal disk)" and "(previous version)" on the installer stick are swapped as well; it refuses when the stick's copies are not this disk's boot files (for example after a later update with a different installer stick);
  - it refuses when an update is half done (run it to completion first).
- **When the Google build differs**: once the new version has booted once, Android has already upgraded /data. The old version is not guaranteed to boot with this /data (Android does not support downgrades). Going back is reliable only when the new version cannot boot at all (and has not touched /data yet); otherwise the only option is a fresh installation. The screen reminds you of this during the update, and `rollback` also refuses unless `--allow-build-change` is added.

## Supporting a new Google build (maintainers)

The pinned values for each Google build are in `base/builds/<build>.sh`:

- the URL and SHA-256 of the recovery zip;
- the SHA-256 and size of the images inside it;
- the SHA-256 of every intermediate artifact;
- the vendor/system_ext partition sizes.

`base/build-base.sh` and `install/install.sh` read `GBOS_LAPIS_BUILD` (default 16452207) to select one of them.

This tree also provides separate pins for 16658739 (CL3B.260622.276.R4). When you select it, the whole base and the device build must use the same
`GBOS_LAPIS_BUILD=16658739`, for example:

```sh
GBOS_LAPIS_BUILD=16658739 GBOS_APEX_KEYS_DIR=/path/to/existing/keys/apex-keys \
  install/install.sh --work /path/to/work --key /path/to/existing/keys/vbmeta.pem --update
```

The AVB and APEX keys must carry over the identity of the existing installation. Switching the Google build invalidates the base cache, even if the base source code has not changed;
`--update` saves the previous base and then rebuilds according to the selected pins. 16658739 keeps the same kernel/boot parameters; the AVB rollback index
is updated from 1339 to the stock 1369, and the partition UUIDs, fingerprint, security patch and APEX salts are checked against that build's original images.
This keep-data update on KANO has the limited hardware evidence described above; other machines must still go through the cross-Google-build verification steps described above, which cannot be replaced by a software build or QEMU.

The experimental fix for the screen lighting up additionally requires setting `GBOS_EC=drain` explicitly; selecting 16658739 alone does not enable drain. It cannot be used together with other EC features, and recovery from a failed sleep may reset the AP and lose data. For the prerequisites, see the [safety notes](SAFETY.en.md); for the hardware results, see the [v0.3.0 verification record](VERIFICATION-v0.3.0.md) (Chinese).

Steps for adding a build:

1. Get the new zip's URL and SHA-256 from Google's recovery index (`production_recovery.json`), and make a copy of `base/builds/16452207.sh` under a new name.
2. Run it once with `build-base.sh --allow-drift`.
   - Look at every WARNING: which intermediate artifact changed, and why it changed (kernel, ramdisk, partition sizes).
   - After confirming there is no problem, fill the new SHA-256 values into the new file.
   - If the partition table differs from the old build, existing installations cannot be A/B-updated; `gbos-update.py` refuses and requires a fresh installation. This has to be written into the release notes.
   - `builder/image.py` pins the vendor_boot boot parameters of build 16452207 with a SHA-256, and `VCMD` in `tests/builder/profile-test.py` is also
     this set of parameters. When the new build's parameters differ, the build stops here (fail closed): confirm the differences one by one (especially the parameters related to console, SPI and the watchdog,
     and whether `stock_drop` in `_safety.toml` still covers them), then update these two places.
3. Run the full tests:
   - `tests/builder/e2e.sh` (the new-user flow and the QEMU self-test);
   - `tests/update/qemu-update.py <empty-dir> <previous-image> <new-image>`: boot the old version → update → boot the new slot, with /data the same file system → boot previous version;
   - hardware: verify on a USB stick first, then update the internal disk.
4. Confirm that the KeyMint/Gatekeeper choice (`androidboot.vendor.apex.*` in the bootconfig) has not changed. If it has changed, the update is refused: changing KeyMint invalidates the keys and the screen lock of the installed system, and a migration has to be designed separately.

## Tests

- `tests/update/selftest.py <empty-dir>`: a small synthetic disk; needs neither root nor QEMU. It covers:
  - an update, a second update (with a kernel change), and going back (including across Google builds, and with the installer stick's menu swapped along);
  - every kind of refusal (the disk is unchanged);
  - a rerun after an interruption at every step; when the second update of the internal disk is interrupted at each step, neither menu has an entry that boots the slot being written;
  - internal-disk mode and the installer stick's menu (including two installer sticks updating in turn);
  - the two orders when the ESP cannot hold both, and the window in between;
  - the write guard.
- `tests/update/check-updates-test.py`: offline tests of `check-updates.py` and of the `update.sh` hint (`tests/update/fixtures/updcheck/` holds trimmed copies of the two public JSON documents, plus newer/older entries; network errors and timeouts use a local socket). With `GBOS_UPDCHECK_LIVE=1` there is one more item that reads the two real URLs; it is skipped by default. The hint in the `install.sh` summary is tested in `tests/install/install-sh-test.sh`.
- `tests/update/power_loss.py` (part of the selftest): keeps what the ESP held at the last flush, checks before every change that something would still start, cuts the power before each flush, and finishes the update from there. Not modelled: torn FAT tables and the installer stick's boot partition.
- `tests/update/mutate.py`: removes the listed guards and each disk flush of `gbos-update.py` one by one in a temporary copy; each one must make at least one selftest check fail (if the broken copy cannot be compiled, or it crashes without any selftest check failing, both count as an error in this list). Not on the list: after-the-fact checks that trigger only when the writing program itself goes wrong, and the sysfs path check that needs a real block device to test (`tests/install/run.sh` tests it with a loop device).
- `tests/update/qemu-update.py <empty-dir> <N> <N+1>`: real images, Linux + KVM. In order:
  1. first boot of N (/data is formatted);
  2. update;
  3. firmware → ESP → systemd-boot boots the default (slot b);
  4. serial-debug boot of slot b: what is mounted is `system_b` and so on, /data was not reformatted, and the f2fs UUID is unchanged;
  5. previous version (slot a) boot: same as above;
  6. choose "(previous version)" with keys in the systemd-boot menu.

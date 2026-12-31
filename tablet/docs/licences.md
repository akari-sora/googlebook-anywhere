# Licences: which file is under what, and why

For the public release of the tablet code. **Our own code: GPL-3.0-or-later**, like the rest of the public repository.
The exceptions are below.

## Source files

| Files | Licence | Why |
|---|---|---|
| `third_party/tawcroot/`, our changes in it included | MIT, © 2026 Sophie Winter | Imported with this licence ([source and revision](../third_party/tawcroot/UPSTREAM.md)). `LICENSE.MIT` stays with it. |
| `guest/hal/composer/include/`, `guest/hal/gralloc/include/android/` | Apache-2.0 | Android's headers, unchanged. |
| `guest/java/compileonly/` | Apache-2.0 | Names and signatures of Android's own classes, needed to compile. Not in the APK. |
| The other files with an Apache header, in `guest/hal/audio/`, `terminal/`, `tools/sound/` and `tools/tab/probe-r12/rhsound_host.cpp` | Apache-2.0 | Our own code, marked so when it was written. It may stay: Apache-2.0 code can go into a GPL-3.0 program. |
| `tools/inputs/turnip/rh-early-present.patch` | MIT | A change to Mesa, under Mesa's licence. |
| Everything else | GPL-3.0-or-later | Our own code. `tools/inputs/quartz/recovery_stream.py` says so already; the others have no header yet. |

## What the APK carries from others

Each has its licence text in the app: the page "Licences", from the app's first page and from the menu of its icon. `licences()` in
`build_r12.py` puts it together from [app/licences](../app/licences) and the files that lie with the sources.

| Part | From | Licence |
|---|---|---|
| `libtawcroot.so`, `libtawcroot_slot.so` | tawcroot | MIT |
| C++ runtime inside `rh-graphics`, `rh-power`, `rh-health`, the presenter and other C++ parts | LLVM libc++ | Apache-2.0 with LLVM exception |
| Binder interfaces inside the same programs | generated from Android's AIDL files | Apache-2.0 |
| `vulkan.kgsl.so` (when the overlay goes into the APK) | Mesa, Turnip | MIT; Mesa's list of smaller licences goes with it |
| KeyMint (the same), built by us with [tools/keymint](../tools/keymint/README.md) | Android's sources, BoringSSL, Rust crates | Apache-2.0 and others; all in [tools/keymint/NOTICE](../tools/keymint/NOTICE), which goes with it |
| `fsck.erofs`, a program of its own (when the importer uses it) | erofs-utils 1.9.4, lz4 1.11.1, zstd 1.6.0 | GPL-2.0-only as a whole: `lib/hashmap.c` is under that alone, the rest is also offered under MIT. lz4 BSD-2-Clause, zstd BSD-3-Clause. The release must offer the three source archives, which [build-erofs.sh](../tools/inputs/build-erofs.sh) pins. |

Google's system files are never in the APK or in git. The user downloads them from Google.

## The broker's table

The broker decides by this table which program may talk to which. `ImagePolicy.java` makes it on the device, from the three
policy files in the user's own image, and adds our two lists: `guest/policy/rehost.cil` (the four domains of the programs we
add) and `guest/policy/rehost.table` (11 rows for them that the image leaves to the maker of the device, each with its reason,
and 21 services that nobody may look up, because no program of this guest offers them).

- It is made at the first start with a new image, and again when one of the three files, our lists or the method change. The
  three files must be the ones in `guest/sha-guest.txt`.
- A normal start checks the files' sizes and times and the table's sha256.
  This finds accidents: a damaged file, an update that was cut off. It is no protection against an attacker. All programs of the
  guest share one user ID, so one that can change these files can change the table and its mark too.
- Without a good table the app says why, and the guest does not start.
- `guest_slot_r12.sh` adds to a copy of it at each start: with the Terminal, `priv_app` also gets the rights that the image gives
  to `priv_app_all_virtualizationmanager`; with sound, three rows of ours.

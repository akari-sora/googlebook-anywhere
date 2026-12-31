# Our KeyMint (software only)

`android.hardware.security.keymint-service.nonsecure`, arm64: the AOSP reference KeyMint in Rust, HAL and trusted
application in one process. The guest's original keystore2 needs a KeyMint device and the guest does not boot without
one.

**Security class: software keys.** There is no trusted execution environment, no secure element, no isolation of the
key code from the rest of the guest, and no hardware binding or rate limiting. Key blobs are protected by software
only, and weakly: the root key is 16 zero bytes in AOSP's public source (`ta/soft.rs`, `root_kek`), so **the app's data
alone is enough** to open them. The attestation keys are AOSP's public test keys, so an attestation from this KeyMint
proves nothing. The same source is behind Google's Cuttlefish build and the binary used until now. AOSP ships this implementation for emulators
and calls it insecure. The app must not claim hardware-backed keys.

## Build

    bash fetch.sh SRC                # the pinned AOSP sources (sources.txt); git checks them against the revisions
    python3 -I build.py SRC OUT      # on macOS or Linux with NDK 28.2.13676358, the SDK's aidl 36, rustc 1.90.0

Crates from crates.io are pinned with checksums in Cargo.lock. The same sources and tools give the same bytes from a
different output directory (checked: two builds on one machine).

## How it differs from AOSP's build (Soong)

No line of AOSP source is changed: everything below is build files.

- cargo and NDK clang instead of Soong; BoringSSL is linked statically (AOSP: the vendor libcrypto.so next to it).
- crates.io versions from Cargo.lock instead of AOSP's vendored copies, except openssl (AOSP's, it has a patch).
- librustutils: only its system_properties module is compiled (three files, copied unchanged).
- The AIDL code comes from the SDK's aidl (build-tools 36.0.0), not from the aidl of the same AOSP revision.
- BoringSSL is compiled with the flags listed in build.py (NDEBUG, no strict aliasing, stack protector and clash
  protection, FORTIFY 3, hidden symbols, no executable stack), not with Soong's whole flag set. It is not the FIPS
  module.
- Rust is built with overflow checks and abort on panic, as AOSP builds device code.

Further differences: Rust 1.90.0 (AOSP's prebuilt at this manifest is 1.93.1); no stack protector in the Rust part (it
needs a nightly compiler); BoringSSL without `OPENSSL_SMALL` (bigger tables). Enumerations from the SDK's `aidl` lose
one doubled `repr(C)` after generation (build.py).

"Same bytes" was checked with two output directories and one source path on one machine, not across machines.

## Crate versions that differ from AOSP's copies (external/rust/android-crates-io at the same manifest)

All other linked crates have the same version number. AOSP may carry patches that the crates.io copy lacks.

| crate | ours | AOSP |
|---|---|---|
| base16ct | 0.2.0 | not there |
| const-oid | 0.9.6 | 0.10.2 |
| generic-array | 0.14.9 | not there |
| openssl-sys | 0.9.119 | not there |
| syn | 2.0.117, 3.0.10 | 2.0.117 |
| typenum | 1.20.1 | not there |

## For a release

Ship two things with the binary: the source archive and the licence texts.

    source.sh SRC_DIR BUILD_OUT_DIR keymint-source.tar.gz
    notices.py keymint-source.tar.gz <rust toolchain>/share/doc/rust/licenses <ndk>/NOTICE.toolchain NOTICES

`source.sh` stops unless every crate of `Cargo.lock` is in the archive. `NOTICES` is committed here; make it again when
the sources, the crates or the toolchain change.

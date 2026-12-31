# Build the tablet app from this source tree

The APK of a release comes from this tree and from the inputs below. It holds no file of Google's system; the app downloads
that from Google.

You need a Mac with the Command Line Tools, JDK 21, python3.14, rustup with Rust 1.90.0, and an Android SDK with NDK
28.2.13676358, build-tools 36.0.0 and platform 36. Everything else is fetched by the scripts and checked by its sha256.

1. **Inputs**: `tools/inputs/release-inputs.sh IN`. It makes Turnip, `fsck.erofs`, KeyMint and Android's interface files from
   their original sources. It also downloads Google's image (7.7 GB), because our guest programs are linked against one of its
   libraries. `inputs/manifest.toml` says where each input comes from.
2. **Keys**: one for the app, one for the small keyboard app inside it. Make your own with `keytool`. Android installs an APK
   over an older one only if both have the same key, so your build cannot update ours.
   The keyboard key needs the password `rhime1`: `guest/ime/build.sh` uses that one.
3. **Build**:

       export JAVA_HOME=<JDK 21> RHIME_KS=<keyboard key> RHIME_CERT=<its certificate's sha256>
       export RHBOOT_KS=<app key> RHBOOT_PASS_FILE=<file with its password> RHBOOT_CERT=<its certificate's sha256>
       RH_PUBLIC=1 RH_IMPORT=1 RH_INPUTS=IN tools/tab/build-release.sh OUT

   The result is `OUT/release.apk`. `OUT/inputs.txt` lists every input and every file in the APK with its sha256. The commit
   must have the tag of the release (`tablet-vX.Y.Z`), or the APK calls itself a test build. The scripts read the commit, so
   work in a clone. With the source archive, make a repository of it first (`git init`, add, commit, tag).

Two builds of one commit have the same files, except for ZIP times and one library that holds a path of its build folder.
Licences: [licences.md](licences.md).

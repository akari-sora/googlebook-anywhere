# Build and run the browser module yourself

**English** · [繁體中文](BUILD.zh-TW.md) · [简体中文](BUILD.zh-CN.md) · [日本語](BUILD.ja.md)

This builds our parts of the [browser module](README.md) from source, downloads the rest, and serves the page on your own computer. If you only want to try it, use the button on [its page](README.md): that needs no build.

## Build and start

You need macOS or Linux, Chrome, git, curl, Node.js 24 or later, and Docker. Free disk space: 15 GB for the build, 1 GB for the downloads and up to 6 GB for the browser. The first build took us 26 to 40 minutes.

After the build, the page gets the parts it needs from Google's recovery file. Read [Google's terms for it](README.md#google-terms) first.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build
```

1. Open the address it prints in Chrome, on the same computer. This address skips the setup wizard.
2. Press the button in the page. It gets 2.95 GB from Google, not all 7.7 GB, through the server on your own computer, which keeps nothing of it. After an interruption, press it again: it goes on where it stopped.
3. Wait for the first start, as in the [quick start](README.md#quick-start).
4. Ctrl-C in the terminal ends the server.

If you already have the recovery file, or want to download all of it, use one of these. The page then asks for the file and shows no button:

```sh
web/run.sh --build --recovery <recovery.zip>
web/run.sh --build --download-recovery
```

- **Tested by us:** the build on a Linux computer (arm64).
- **Not tested:** the build on macOS or x86-64.

## Options

| Option | What it does |
|---|---|
| `--build` | Builds the kernel, the renderer and the boot image from source in a Docker container. A second run uses what is already built. |
| `--recovery FILE` | For a recovery file you already have: checks that it is the one this was tested with. You then choose it in the page. |
| `--download-recovery` | Downloads the whole file from Google into the cache first (7.7 GB). Run it again to continue after an interruption. |
| `--port N` | Another port than 8498. |
| `--check` | Gets and checks everything, but does not start the server. |

The cache is `~/.cache/googlebook-web`; `GBOS_WEB_CACHE` moves it.

## Disk space

- **Build:** about 15 GB. Docker builds our three parts from source, because no release holds them yet.
- **Downloads:** about 1 GB, and 7.7 GB more with `--download-recovery`. What the button gets goes straight into the browser. A file given with `--recovery` is checked, and never copied.

What the browser needs is on the [page of the module](README.md#later-visits). A recovery file of another build is unpacked whole first, and needs up to 8 GB for that.

## How it works

`run.sh` fetches or builds the open parts, checks each one by SHA-256 against [`inputs.tsv`](inputs.tsv), and serves the page on 127.0.0.1. The server answers no other address.

What the page does from there: [how it works](README.md#how-it-works).

## Files and tests

| Path | Contents |
|---|---|
| `run.sh`, `build.sh`, `inputs.tsv` | Start, build from source, and the list of inputs with their SHA-256 |
| `page/` | The page and its local server |
| `site/` | The same page as plain files for a web address, without a server of its own: `build.sh vendor`, then `build.sh site` |
| `kernel/` | Patches for unkernel and Linux, and the build script |
| `guest/` | Our boot image: the first program and the start-up files |
| `source/` | List of the source code behind the files we build, and the script that packs it into one archive |
| `bench/` | The benchmark, the result of every run, and the tests of saving |
| `tools/` | Puts the vendor partition into the right order, makes the smaller one for a web address, and finds the needed parts of the recovery file |

The tests need no network, Docker or browser. The last one takes checks out of a copy, one at a time, and fails if no test notices:

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings tests/web/keyboard-test.mjs
node --no-warnings tests/web/site-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-pack-test.mjs
python3 -I tests/web/mutate.py
```

## Source code of the built files

`web/build.sh source OUT` packs the complete source of the built files into one archive of about 370 MB in the folder `OUT`; it needs Docker and a git checkout without uncommitted changes in `web/`.

We tested the archive that belongs to the page published on 23 December 2026 (SHA-256 `00b1ef2da6eded820acb5a71261ebbc534e5f8820a03668de38074b0d7bd8564`). Built from it alone, without a network connection once the compilers were there, all four files came out byte for byte as published: `gbos-boot.erofs`, `virgl.mjs`, `virgl.wasm` and `android.wasm`. That was on an arm64 Linux computer, with Debian's compiler packages of 23 December 2026; a later Debian version may give other bytes. We have not tried it on x86-64.

The licenses of all files are in [LICENSES.md](LICENSES.md), the notices for the built files in [NOTICES.txt](NOTICES.txt).

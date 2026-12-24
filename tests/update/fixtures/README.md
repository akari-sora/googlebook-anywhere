# Files for the updater's tests

## `gbos-update-0.3.6.py.txt`: do not use it

**An old copy of the updater, for the tests only. Never update a disk with it.** It has a known fault: after an update that
stopped partway it does not always refuse an older Google build. The newer system may already have upgraded your data, and
the older one may then not start with it.

It is `install/gbos-update.py` of the published release v0.3.6, byte for byte (SHA-256
`6ad3e709faa17e33b9d20397ca058af4dd4dcf347733735de1b91fda2da1987e`). `tests/update/selftest.py` checks that hash and runs the copy on
small test disks, to see that today's updater copes with a disk that the old one left unfinished. That is why this note
stands here and not in the file.

To update a disk, use the current `install/gbos-update.py` as [docs/UPGRADE.en.md](../../../docs/UPGRADE.en.md) describes.

## The others

- `golden.upd.b64`, `golden.pub`: one signed update file and its public key, for `tests/update/update-file-test.py`. The
  private key is gone.
- `updcheck/`: trimmed copies of two public JSON documents, for `tests/update/check-updates-test.py`.

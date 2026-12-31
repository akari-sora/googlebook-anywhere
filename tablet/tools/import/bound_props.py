"""The boot properties KeyMint binds every key to. An app that changes one of them makes every key its users made
before stop opening, with their data untouched. So a release build refuses such a change.

The files are in the order the guest's init reads them, where a later line wins: the property files of the overlay,
then tune.default, which the app appends to override.prop at each start without being part of the overlay."""
FILES = ('vendor/default.prop', 'vendor/build.prop', 'vendor/etc/rh/override.prop')
MUST = {'ro.boot.verifiedbootstate': 'orange', 'ro.boot.vbmeta.device_state': 'unlocked'}
# Set by nothing of ours: KeyMint takes the boot patch level from ro.build.version.security_patch when
# ro.vendor.boot_security_patch is missing, so only the image may set that one.
UNSET = ('ro.boot.vbmeta.public_key_digest', 'ro.vendor.build.security_patch', 'ro.vendor.boot_security_patch',
         'ro.build.version.security_patch')


def values(texts):
    out = {}
    for text in texts:
        for line in text.splitlines():
            key, eq, value = line.partition('=')
            if eq and not key.lstrip().startswith('#'):
                out[key.strip()] = value.strip()
    return out


def problems(texts, scripts=()):
    """What is wrong with these property files; `scripts` write property files at the start, so name none of them."""
    v = values(texts)
    bad = [f'{k} must be {want}, is {v.get(k)}' for k, want in MUST.items() if v.get(k) != want]
    bad += [f'{k} must not be set' for k in UNSET if k in v]
    bad += [f'a start script names {k}' for s in scripts for k in (*MUST, *UNSET) if k in s]
    return bad


def check_build(guest, probe):
    """Every build of the app, with the importer or not: the tree's property files and the tune may not change them."""
    texts = [(guest / f).read_text() for f in FILES if (guest / f).is_file()]
    texts.append((probe / "tune.default").read_text())
    if bad := problems(texts, [(probe / "guest_slot_r12.sh").read_text()]):
        raise RuntimeError(f"values that keys are bound to: {bad}")

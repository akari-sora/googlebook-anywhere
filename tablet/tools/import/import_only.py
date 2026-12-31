"""Files of ours that only an import brings into a guest. The start script copies the others from the app at every start. While
the renewal (ro.rh.overlay_renew) is off, a guest that an older version made keeps its old copy of these for good, so nothing may
count on another one: import-only.list has what every installed guest has, and any difference stops the build.

A difference means: let the app carry the file (build_r12.py runtime_assets) and the start script copy it from there. The list
only changes when the renewal is on and proved."""
import hashlib, re
from pathlib import Path

PROBE = 'tools/tab/probe-r12'
NOT_STAGED = {'vendor/etc/rh/keystore2-policy.table', 'vendor/etc/rh/vendor-policy.table'}     # make_overlay.py
MOVED = ('vendor/etc/permissions/android.hardware.vulkan.', 'vendor/etc/rh/tab-vulkan-features/android.hardware.vulkan.')


def renewal_on(repo):
    return re.search(r'^ro\.rh\.overlay_renew=1$', (repo / PROBE / 'tune.default').read_text(), re.M) is not None


def brought(repo):
    """What the start script copies into the guest from the app at every start: whole files, not edits in place."""
    script = (repo / PROBE / 'guest_slot_r12.sh').read_text()
    assets = set(re.findall(r'\brt / "([^"/]+)"', (repo / PROBE / 'build_r12.py').read_text()))
    out = {to for name, to in re.findall(r'\bcp "\$FILES/([^"$]+)" "\$G/([^"$]+)"', script) if name in assets}
    out |= set(re.findall(r'\bcp "\$N/[^"$]+" "\$G/([^"$]+)"', script))
    for names in re.findall(r'^for vlib in (.*); do\n +cp "\$N/\$vlib" "\$G/vendor/lib64/\$vlib"', script, re.M):
        out |= {f'vendor/lib64/{n}' for n in names.split()}
    return out


def installed():
    """{path: (sha256 as staged, sha256 of our source or None)}"""
    rows = [l.split() for l in Path(__file__).with_name('import-only.list').read_text().splitlines() if l and l[0] != '#']
    return {path: (staged, None if source == '-' else source) for staged, source, path in rows}


def sources(repo):
    """{path: sha256} of what is in git; programs and libraries are built later, only the staged overlay has them."""
    out = {}
    for f in (repo / 'guest/vendor').rglob('*'):
        path = f.relative_to(repo / 'guest').as_posix()
        if f.is_file() and f.name[0] != '.' and path not in NOT_STAGED and not path.startswith(('vendor/bin/', 'vendor/lib64/')):
            out[path.replace(*MOVED)] = hashlib.sha256(f.read_bytes()).hexdigest()
    return out


def problems(repo, staged=None):
    """What stops the build: with the renewal on nothing does, release_overlay.py still prints the differences."""
    return [] if renewal_on(repo) else differences(repo, staged)


def differences(repo, staged=None):
    """staged: {path: sha256} of the overlay (overlay.list). Without it our sources are compared."""
    ours, skip = sources(repo) if staged is None else staged, brought(repo)
    want = {path: row[0 if staged is not None else 1] for path, row in installed().items()}
    want = {path: h for path, h in want.items() if h}
    return [f'{p}: ' + ('an installed guest has none' if p not in want else 'an installed guest still has it' if p not in ours
                        else 'an installed guest has another one')
            for p in sorted({*ours, *want} - skip) if ours.get(p) != want.get(p)]

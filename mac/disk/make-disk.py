#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The VM's disk (Google's partitions and our vendor partition), its first files in memory and its kernel command line; then
reads everything back and compares."""
import hashlib
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import uuid
from pathlib import Path

work = Path(__file__).resolve().parent
recovery = work / "recovery"
vendor = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
sys.path.insert(0, str(work)); sys.path.insert(0, str(work.parent / "image"))
import gptdisk as gpt
from cpio_tools import read, write

MIB = 1 << 20
SECTOR = 512
checked = json.loads((recovery / "verified.json").read_text())
for name, record in checked.items():
    img = recovery / f"{name}.img"
    assert img.stat().st_size == record["size"]
    assert gpt.sha256_file(img) == record["manifest_sha256"], name

def assemble_super():
    # Metadata v10.0, two slots with a backup for each. Slot A contains the
    # verified OTA partitions, plus the locally rebuilt EROFS vendor.
    names = ("system", "system_ext", "product", "vendor", "system_dlkm", "vendor_dlkm")
    logical = []
    pos = MIB
    for name in names:
        source = vendor if name == "vendor" else recovery / f"{name}.img"
        size = source.stat().st_size
        if size % 4096:
            raise ValueError(f"{name} must be 4 KiB aligned")
        logical.append((name, pos, size, source))
        pos = gpt.align_up(pos+size, MIB)
    super_size = pos + 64*MIB
    maximum, slots = 65536, 2
    geometry = bytearray(struct.pack("<II32sIII", 0x616C4467, 52, b"", maximum, slots, 4096))
    geometry[8:40] = hashlib.sha256(geometry).digest()
    partitions = b"".join(struct.pack("<36sIIII", f"{name}_a".encode(), 1, i, 1, 0)
                          for i, (name, _, _, _) in enumerate(logical))
    extents = b"".join(struct.pack("<QIQI", size//SECTOR, 0, pos//SECTOR, 0)
                       for _, pos, size, _ in logical)
    group = struct.pack("<36sIQ", b"default", 0, 0)
    device = struct.pack("<QIIQ36sI", MIB//SECTOR, MIB, 0, super_size, b"super", 0)
    tables = partitions + extents + group + device
    descriptors = b""
    start = 0
    for data, size in ((partitions, 52), (extents, 24), (group, 48), (device, 64)):
        descriptors += struct.pack("<III", start, len(data)//size, size)
        start += len(data)
    header = bytearray(struct.pack("<IHHI32sI32s", 0x414C5030, 10, 0, 128, b"",
                                   len(tables), hashlib.sha256(tables).digest()) + descriptors)
    header[12:44] = hashlib.sha256(header).digest()
    metadata = bytes(header) + tables
    prefix = bytes(4096) + geometry.ljust(4096, b"\0")*2 + metadata.ljust(maximum, b"\0")*(slots*2)
    return super_size, prefix, logical

def assemble_disk():
    super_size, prefix, logical = assemble_super()
    static = ("boot", "init_boot", "vendor_boot", "dtbo", "vbmeta", "pvmfw")
    files = {f"{name}_a": recovery / f"{name}.img" for name in static}
    sizes = {name: img.stat().st_size for name, img in files.items()}
    sizes.update(super=super_size, misc=4*MIB, metadata=32*MIB, userdata=16*1024*MIB)
    pos = MIB
    partitions = []
    disk_guid = uuid.uuid4()
    linux_data = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")
    for name, size in sizes.items():
        partitions.append(gpt.Partition(name, pos, size, linux_data, uuid.uuid5(disk_guid, name)))
        pos = gpt.align_up(pos + size, MIB)
    geometry = gpt.Geometry(pos + MIB, 128)
    path = out / "googlebook.raw"
    with path.open("xb") as disk:
        disk.truncate(geometry.disk_size_bytes)
        gpt.write_gpt(disk, geometry, disk_guid, tuple(partitions))
        locations = {p.name: p.start_bytes for p in partitions}
        super_offset = locations["super"]
        disk.seek(super_offset)
        disk.write(prefix)
        for name, img in files.items():
            disk.seek(locations[name])
            with img.open("rb") as source:
                gpt.copy_exact(source, disk, img.stat().st_size)
        consume = os.environ.get("GB_CONSUME_INPUTS") == "1"
        for name, offset, size, img in logical:
            disk.seek(super_offset + offset)
            with img.open("rb") as source:
                gpt.copy_exact(source, disk, size)
            if consume and name in ("system", "system_ext", "product"):
                # Little disk space: the large images can be read again (carve.py); the readback below
                # still checks every copied byte stream against its verified hash.
                disk.flush()
                img.unlink()
    gpt.verify_gpt(path, geometry, disk_guid, tuple(partitions))
    with path.open("rb") as disk:
        assert gpt.read_exact(disk, super_offset, len(prefix)) == prefix
        for name, offset, size, img in logical:
            got = gpt.sha256_range(disk, super_offset+offset, size)
            want = gpt.sha256_file(img) if name == "vendor" else checked[name]["manifest_sha256"]
            assert got == want, name
            print(f"{name}\t{size}\t{got}", flush=True)

def assemble_initrd():
    cpio_dir = work / "ota-probe"
    shutil.copyfile(cpio_dir / "kernel.Image", out / "kernel.Image")
    (platform,) = cpio_dir.glob("vendor_*_platform.cpio")
    vendor_cpio = platform.read_bytes()
    ramdisk = (cpio_dir / "init_ramdisk.cpio").read_bytes()
    entries = read(vendor_cpio)
    fstab = "first_stage_ramdisk/fstab.android-desktop"
    mode, raw_fstab = entries[fstab]
    omit = tuple(f"/dev/block/by-name/{name} " for name in ("persist", "modem", "dsp", "bluetooth"))
    lines = []
    for line in raw_fstab.decode().splitlines():
        if line.startswith(omit):
            continue
        lines.append(line.replace(",avb=vbmeta", "") if line.startswith("vendor ") else line)
    overlay = {fstab: (mode, ("\n".join(lines)+"\n").encode())}
    modules = {
        "virtio_pci_legacy_dev.ko": (),
        "virtio_pci_modern_dev.ko": (),
        "virtio_pci.ko": ("virtio_pci_legacy_dev.ko", "virtio_pci_modern_dev.ko"),
        "virtio_blk.ko": (),
        "virtio_console.ko": (),
        "virtio_dma_buf.ko": (),
        "virtio-gpu.ko": ("virtio_dma_buf.ko",),
        "virtio_input.ko": (),
        "system_heap.ko": (),
        "mii.ko": (),
        "usbnet.ko": ("mii.ko",),
        "cdc_ether.ko": ("usbnet.ko", "mii.ko"),
        "vmw_vsock_virtio_transport.ko": (),
    }
    # Under test, off by default: Google's own TPM TIS driver in the ramdisk, for QEMU's tpm-tis-device (run_vm.py
    # with GB_HVF_SWTPM=1). /dev/tpm0 then exists before init's `wait /dev/tpm0 10`.
    tpm = {"tpm.ko": (), "tpm_tis_core.ko": ("tpm.ko",), "tpm_tis.ko": ("tpm_tis_core.ko", "tpm.ko")}
    if os.environ.get("GB_HVF_TPM_MODULES") == "1":
        modules.update(tpm)
    for folder in ("lib", "lib/modules"):
        overlay[folder] = (stat.S_IFDIR | 0o755, b"")
    donor = work / "cuttlefish/modules"
    dump = Path(os.environ.get("GB_EROFS_BIN", work / "tools/erofs/bin")) / "dump.erofs"
    modules_dep = []
    module_root = "/lib/modules/"
    for name, deps in modules.items():
        path = module_root + name
        if name in {"virtio_dma_buf.ko", "virtio-gpu.ko", "virtio_input.ko", "system_heap.ko"}:
            data = (donor / name).read_bytes()
        else:
            source = "vendor_dlkm.img" if name in tpm else "system_dlkm.img"
            data = subprocess.check_output([dump, "--cat", f"--path={path}", recovery / source])
        assert data.startswith(b"\x7fELF"), name
        overlay[path[1:]] = (stat.S_IFREG | 0o644, data)
        modules_dep.append(path + ":" + "".join(f" {module_root}{item}" for item in deps))
    for name in ("modules.load", "modules.load.recovery"):
        overlay["lib/modules/" + name] = (stat.S_IFREG | 0o644, ("\n".join(modules)+"\n").encode())
    overlay["lib/modules/modules.dep"] = (stat.S_IFREG | 0o644, ("\n".join(modules_dep)+"\n").encode())
    aliases = subprocess.check_output([dump, "--cat", "--path=/lib/modules/modules.alias", recovery / "system_dlkm.img"])
    aliases = b"\n".join(line for line in aliases.splitlines()
                         if line.split()[-1:] in ([b"cdc_ether"], [b"usbnet"], [b"mii"])) + b"\n"
    overlay["lib/modules/modules.alias"] = (stat.S_IFREG | 0o644, aliases)
    for name in ("modules.options", "modules.softdep"):
        overlay["lib/modules/" + name] = (stat.S_IFREG | 0o644, b"")
    (out / "initrd.img").write_bytes(subprocess.check_output(["lz4", "-l", "-c"],
                                                             input=vendor_cpio + ramdisk + write(overlay)))
    vbmeta = (recovery / "vbmeta.img").read_bytes()
    assert vbmeta[:4] == b"AVB0"
    size = 256 + sum(struct.unpack_from(">QQ", vbmeta, 12))
    digest = hashlib.sha256(vbmeta[:size]).hexdigest()
    arguments = (
        "console=ttyAMA0,115200 earlycon=pl011,0x9000000 loglevel=5 panic=10 root=/dev/ram0",
        "androidboot.hardware=android-desktop androidboot.hardware.platform=android-desktop",
        "androidboot.slot_suffix=_a androidboot.boot_devices=3f000000.pcie",
        f"androidboot.vbmeta.size={size} androidboot.vbmeta.digest={digest} androidboot.vbmeta.hash_alg=sha256",
        "androidboot.vbmeta.device_state=unlocked androidboot.verifiedbootstate=orange",
        "androidboot.veritymode=enforcing printk.devkmsg=on",
        "androidboot.hypervisor.vm.supported=1 androidboot.hypervisor.protected_vm.supported=0",
        "androidboot.vendor.apex.com.android.hardware.keymint.strongbox.desktop=none",
        "androidboot.vendor.apex.com.android.hardware.audio.desktop=none",
    )
    (out / "cmdline.txt").write_text(" ".join(arguments)+"\n")

out.mkdir()
assemble_initrd()
if os.environ.get("GB_HVF_INITRD_ONLY") != "1":     # 1: kernel, ramdisk and command line for an existing disk
    assemble_disk()

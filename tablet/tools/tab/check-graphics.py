#!/usr/bin/env python3.14
"""Check that a built Tab overlay exposes the allocator's Mapper 5 library."""

from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

from graphics_files import GRAPHICS_FILES

REPO = Path(__file__).resolve().parents[2]


def require(condition, message):
    if not condition:
        raise SystemExit(f"Tab mapper check: {message}")


def check(vendor):
    allocator = (REPO / "guest/hal/graphics/rhgraphics.cpp").read_text()
    match = re.search(r'getIMapperLibrarySuffix\(.*?\*out = hostBuffers \? "([a-z0-9_]+)"',
                      allocator, re.S)
    require(match, "could not read the Tab allocator suffix")
    suffix = match[1]
    mapper = f"mapper.{suffix}.so"
    service = f"mapper/{suffix}"

    manifest = ET.parse(vendor / "etc/vintf/manifest.xml").getroot()
    declared = [hal for hal in manifest.findall("hal") if hal.findtext("name") == "mapper"]
    require(len(declared) == 1 and declared[0].get("format") == "native"
            and declared[0].findtext("version") == "5.0"
            and [i.text for i in declared[0].findall("interface/instance")] == [suffix],
            f"expected one native Mapper 5.0 instance named {suffix}")

    labels_path = "etc/selinux/vendor_service_contexts"
    labels = [line.split() for line in (vendor / labels_path).read_text().splitlines()]
    assignments = [label[1] for label in labels if len(label) >= 2 and label[0] == service]
    require(assignments == ["u:object_r:hal_graphics_mapper_service:s0"],
            f"expected the Mapper service label for {service}")
    packaged_mappers = [Path(file).name for file in GRAPHICS_FILES if "/lib64/hw/" in file]
    require(packaged_mappers == [mapper] and f"vendor/{labels_path}" in GRAPHICS_FILES,
            "retained-root update must stage the adapter and service contexts")
    require(b"\0" + suffix.encode() + b"\0" in (vendor / "bin/hw/rh-graphics").read_bytes(),
            f"built allocator does not contain suffix {suffix}")

    ndk = Path.home() / "Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin"
    symbols = subprocess.check_output(
        [ndk / "llvm-nm", "--dynamic", "--defined-only", vendor / "lib64/hw" / mapper], text=True,
    )
    require(re.search(r"\bAIMapper_loadIMapper(?:@@\S+)?$", symbols, re.M), f"{mapper} does not export AIMapper_loadIMapper")

    original = """[system]
namespace.sphal.search.paths = /vendor/${LIB}
namespace.sphal.link.default.shared_libs = libc.so:libdl.so:liblog.so
"""
    config = subprocess.check_output(
        ["awk", "-v", "vndk_libraries=libhidlbase.so:libutils.so:libcutils.so:libc++.so",
         "-f", REPO / "tools/boot/tab-linkerconfig.awk"], input=original, text=True,
    )
    search_paths = re.findall(r"^namespace\.sphal\.search\.paths \+= (.*)$", config, re.M)
    require(any("/vendor/${LIB}/hw" in row.split(":") for row in search_paths),
            f"SP-HAL cannot search the directory containing {mapper}")
    require("namespace.sphal.links += tab_vndk" in config
            and "namespace.tab_vndk.isolated = true" in config
            and "namespace.sphal.link.tab_vndk.shared_libs = libhidlbase.so" in config,
            "SP-HAL has no isolated stock HIDL dependency path")
    print(f"Tab mapper check passed for allocator, VINTF, label, staged {mapper}, and SP-HAL")


if __name__ == "__main__":
    check(Path(sys.argv[1]))

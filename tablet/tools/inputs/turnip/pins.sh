# Pinned inputs for build-turnip.sh (sourced; POSIX sh). Every byte the build consumes is listed here with its
# SHA-256, computed from the download itself. Google's NDK zips were also checked against the SHA-1 in
# https://dl.google.com/android/repository/repository2-3.xml (ndk;28.2.13676358).

# Mesa 26.2.6 release archive (MIT).
MESA_VER=26.2.6
MESA_URL=https://archive.mesa3d.org/mesa-26.2.6.tar.xz
MESA_SHA=b9436b3e1a8be76fbd4823dc884f90596ab7c6ac5e1867a305e66ffccfb31a92

# Android NDK r28c (28.2.13676358): clang 19.0.1 (r530567e, Android 13624864), API 34 sysroot, static libc++.
NDK_DIR=android-ndk-r28c
NDK_URL_DARWIN=https://dl.google.com/android/repository/android-ndk-r28c-darwin.zip
NDK_SHA_DARWIN=0d4599e8bbf1a1668a0d51a541729b2246360f350018a2081d0b302dbb594f2a  # sha1 fc20a6bf15a30fb3428c9b60a7308793a362dc6d
NDK_URL_LINUX=https://dl.google.com/android/repository/android-ndk-r28c-linux.zip
NDK_SHA_LINUX=dfb20d396df28ca02a8c708314b814a4d961dc9074f9a161932746f815aa552f   # sha1 a7b54a5de87fecd125a17d54f73c446199e72a64

# Python >= 3.10 (mesa-26.2.6/meson.build:1092 `python_version_req = '>= 3.10'`; macOS CLT ships 3.9.6).
PY_VER=3.12.16
PY_REL=20261215
PY_BASE=https://github.com/astral-sh/python-build-standalone/releases/download/20261215
PY_ASSET_DARWIN_ARM64=cpython-3.12.16%2B20261215-aarch64-apple-darwin-install_only_stripped.tar.gz
PY_SHA_DARWIN_ARM64=608715a9847420a9928bdf8d2fb8138b85fdd688880a5f957c25513160597255
PY_ASSET_DARWIN_X86_64=cpython-3.12.16%2B20261215-x86_64-apple-darwin-install_only_stripped.tar.gz
PY_SHA_DARWIN_X86_64=c6383b7e07bfda82bde259e716b1a66b57e794601bc883c4a60a14d5685fa995
PY_ASSET_LINUX_X86_64=cpython-3.12.16%2B20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz
PY_SHA_LINUX_X86_64=482ab7e324d42b0701f9ae88a8a86e9591b84a9a89d69e91d760796474609aad
PY_ASSET_LINUX_AARCH64=cpython-3.12.16%2B20261215-aarch64-unknown-linux-gnu-install_only_stripped.tar.gz
PY_SHA_LINUX_AARCH64=377068f63325422b75679c9c1b3f9a73d5630ea545b289cfe4bc6b969dfd1c20

# Python packages: pure-Python wheels unpacked as-is; for MarkupSafe and PyYAML only the pure-Python package
# directory of the sdist is used (their optional C speedups are skipped), so no pip, setuptools or compiler is involved.
PYPI=https://files.pythonhosted.org/packages
MESON_URL=$PYPI/57/99/36cd25f9598eef70db97577440a70a360af505f6f01c2338a18d1556079c/meson-1.12.1-py3-none-any.whl
MESON_SHA=930bc7542cbd9f57009e182fd014eba48cf1a0180a7b9006d2d32d8f168d8b02
MAKO_URL=$PYPI/6d/a0/053d6af3e8f871e0073b4a36732d9e65be77a72e5434c31b94f6af78a6bb/mako-1.4.3-py3-none-any.whl
MAKO_SHA=723296007c870bfd6b3f0c3230dba7198096e5269297ebf5e4eff9e7ffa39d4f
PACKAGING_URL=$PYPI/ba/7b/5504f91c9c2733f693d7759e50ede5d27119d4da7e5836c46d3b5ff81d56/packaging-26.4-py3-none-any.whl
PACKAGING_SHA=81383611a09c1bc0b08b76e0fd5829d7c6824c65b27a6aee339da133f4233ea2
MARKUPSAFE_URL=$PYPI/38/9b/e422a865e1d5d57d0e509b4e0bf1c1a70a7f6382c29a5aa428df994c8bc8/markupsafe-3.0.4.tar.gz
MARKUPSAFE_SHA=2e9ad7dd851bf45fab9f75cbff4cb493fee9979e8d8c7c9c3ee119022518edd6
PYYAML_URL=$PYPI/e8/84/61687654a726c5a28b92f74c70745ee9bf769167e0222135399fe183abbe/pyyaml-6.0.5.tar.gz
PYYAML_SHA=0a4ff1cc504d5eb9d6b29df2b701379809d9a98a6d30c09a0ae135feb9b3b5f4

# Build tools compiled from source with the host C/C++ compiler.
NINJA_VER=1.13.2
NINJA_URL=https://github.com/ninja-build/ninja/archive/refs/tags/v1.13.2.tar.gz
NINJA_SHA=974d6b2f4eeefa25625d34da3cb36bdcebe7fbce40f4c16ac0835fd1c0cbae17
M4_VER=1.4.21
M4_URL=https://ftp.gnu.org/gnu/m4/m4-1.4.21.tar.xz
M4_SHA=f25c6ab51548a73a75558742fb031e0625d6485fe5f9155949d6486a2408ab66
BISON_VER=3.8.2
BISON_URL=https://ftp.gnu.org/gnu/bison/bison-3.8.2.tar.xz
BISON_SHA=9bba0214ccf7f1079c5d59210045227bcf619519840ebfa80cd3849cff5a5bf2
FLEX_VER=2.6.4
FLEX_URL=https://github.com/westes/flex/releases/download/v2.6.4/flex-2.6.4.tar.gz
FLEX_SHA=e87aae032bf07c26f85ac0ed3250998c37621d95f8bd748b31f15b33c45ee995
PATCHELF_VER=0.18.0
PATCHELF_URL=https://github.com/NixOS/patchelf/releases/download/0.18.0/patchelf-0.18.0.tar.bz2
PATCHELF_SHA=1952b2a782ba576279c211ee942e341748fdb44997f704dd53def46cd055470b

# glslang (glslangValidator compiles turnip's and the Vulkan runtime's GLSL into SPIR-V that is embedded in .rodata;
# its version therefore changes the output bytes).
GLSLANG_VER=15.1.0
GLSLANG_URL=https://github.com/KhronosGroup/glslang/archive/refs/tags/15.1.0.tar.gz
GLSLANG_SHA=4bdcd8cdb330313f0d4deed7be527b0ac1c115ff272e492853a6e98add61b4bc

# CMake, only to build glslang.
CMAKE_VER=4.4.6
CMAKE_BASE=https://github.com/Kitware/CMake/releases/download/v4.4.6
CMAKE_ASSET_DARWIN=cmake-4.4.6-macos-universal.tar.gz
CMAKE_SHA_DARWIN=74b500ff75fee53923b87a83699b31a01dd9381893ad19a9c7efe053757169b1
CMAKE_ASSET_LINUX_X86_64=cmake-4.4.6-linux-x86_64.tar.gz
CMAKE_SHA_LINUX_X86_64=6d70949b8a8c62c17cab98491393f25c416928ef55dabd200082a3a62714fe2c
CMAKE_ASSET_LINUX_AARCH64=cmake-4.4.6-linux-aarch64.tar.gz
CMAKE_SHA_LINUX_AARCH64=ea5acf4417ff97ff7fc6f3428d7e0784818e60f27de644b48a65b569d072d4f1

# Expected output: bit-identical to the R11 S21+ vulkan.kgsl.so built on Linux x86_64 (NDK r28c linux-x86_64;
# glslang 15.1.0 = Ubuntu 24.04 noble-updates). Reproduced on macOS arm64 from two work and tool directories.
TURNIP_OUT_SHA=f91f8f52eea3ecc03ffcf7972a45658995d7c5b4e5dbcece5b390336817e8eb6
TURNIP_OUT_SIZE=16442673
# RH_TURNIP_VARIANT=early (turnip/rh-early-present.patch): first built 2026-12-19
TURNIP_EARLY_OUT_SHA=2c74c41d430301962fe3888babad723362e8876d5942161ca570f8e5344e3f5f
TURNIP_EARLY_OUT_SIZE=16442697

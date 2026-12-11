#!/usr/bin/env python3
"""Fetches pinned, SHA-verified prebuilt binaries consumed at runtime
"""

import argparse
import base64
import collections
import ctypes
import filecmp
import hashlib
import json
import os
import platform
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

import android_pack
import linux_pack

ROOT_DIR = Path(__file__).resolve().parent.parent
PREBUILT_DIR = ROOT_DIR / "External" / "Prebuilt"

HOST_IS_WINDOWS = os.name == "nt"
HOST_IS_MACOS = sys.platform == "darwin"

DXC_VERSION = "v1.9.2602.24"
DXC_URL = f"https://github.com/microsoft/DirectXShaderCompiler/releases/download/{DXC_VERSION}/dxc_2026_05_27.zip"
DXC_SHA256 = "cf658aacf070d3045e31b8f1f8a696c2945f37c1095019481ef7c513368db3b4"
DXC_LINUX_URL = f"https://github.com/microsoft/DirectXShaderCompiler/releases/download/{DXC_VERSION}/linux_dxc_2026_05_26.x86_64.tar.gz"
DXC_LINUX_SHA256 = "928b3e9986d11dc4279050e02340950c29bcbd1e5efb9d3ded9669dade37639d"
DXC_MACOS_SDK_VERSION = "1.4.363.1"
DXC_MACOS_URL = f"https://sdk.lunarg.com/sdk/download/{DXC_MACOS_SDK_VERSION}/mac/vulkansdk-macos-{DXC_MACOS_SDK_VERSION}.zip"
DXC_MACOS_SHA256 = "a65c707cf0a32bf8c2ca6b9af1985b7af61dbadfc19b352dae51a323f3a547a6"

LAVAPIPE_VERSION = "26.1.3"
LAVAPIPE_URL = f"https://github.com/pal1000/mesa-dist-win/releases/download/{LAVAPIPE_VERSION}/mesa3d-{LAVAPIPE_VERSION}-release-msvc.7z"
LAVAPIPE_SHA256 = "6dd431f4620cea73970b13e3ffa94f721f2a3924306b8a4283c97648cdb6eb9c"

LLVM_MINGW_VERSION = "20260908"
LLVM_MINGW_ARCHIVE = f"llvm-mingw-{LLVM_MINGW_VERSION}-ucrt-x86_64"
LLVM_MINGW_URL = (
    f"https://github.com/mstorsjo/llvm-mingw/releases/download/{LLVM_MINGW_VERSION}/{LLVM_MINGW_ARCHIVE}.zip"
)
LLVM_MINGW_SHA256 = "1bcf74d06b724aeecaa6412ca85f5b26fb1da770e7cdcefa9263c9c5c3ad34b6"
LLVM_MINGW_LINUX_ARCHIVE = f"llvm-mingw-{LLVM_MINGW_VERSION}-ucrt-ubuntu-22.04-x86_64"
LLVM_MINGW_LINUX_URL = (
    f"https://github.com/mstorsjo/llvm-mingw/releases/download/{LLVM_MINGW_VERSION}/{LLVM_MINGW_LINUX_ARCHIVE}.tar.xz"
)
LLVM_MINGW_LINUX_SHA256 = "2258c745e3155870c80793f3e8c80b28fbde11b9ff73c4c78783635b3440b092"
LLVM_MINGW_MACOS_ARCHIVE = f"llvm-mingw-{LLVM_MINGW_VERSION}-ucrt-macos-universal"
LLVM_MINGW_MACOS_URL = (
    f"https://github.com/mstorsjo/llvm-mingw/releases/download/{LLVM_MINGW_VERSION}/{LLVM_MINGW_MACOS_ARCHIVE}.tar.xz"
)
LLVM_MINGW_MACOS_SHA256 = "d1dc5d1ecf3a3ced5ed5544c72f1acd0c8e84eb3024d520ecc6b143eec62a149"

LIBCLANG_VERSION = "23.1.1"
LIBCLANG_WIN_ARCHIVE = f"clang+llvm-{LIBCLANG_VERSION}-x86_64-pc-windows-msvc"
LIBCLANG_WIN_URL = (
    f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{LIBCLANG_VERSION}/{LIBCLANG_WIN_ARCHIVE}.tar.xz"
)
LIBCLANG_WIN_SHA256 = "c54ac8146b420fe72e11e6fdd56498d6818011ad23267196b6ab37b5ac9264c3"
LIBCLANG_WIN_DLL_SHA256 = "952b2672e67f4153e3c54a33621c8733557ff83957191e17fb0905ed752d2c21"
LIBCLANG_MACOS_ARCHIVE = f"LLVM-{LIBCLANG_VERSION}-macOS-ARM64"
LIBCLANG_MACOS_URL = (
    f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{LIBCLANG_VERSION}/{LIBCLANG_MACOS_ARCHIVE}.tar.xz"
)
LIBCLANG_MACOS_SHA256 = "64220f1c99132ef7e580447781b84f96fbba6862a43a8f6522b423052cd67502"
LLVM_LICENSE_URL = f"https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-{LIBCLANG_VERSION}/llvm/LICENSE.TXT"
LLVM_LICENSE_SHA256 = "8d85c1057d742e597985c7d4e6320b015a9139385cff4cbae06ffc0ebe89afee"
LIBCLANG_PY_FILES = (
    ("__init__.py", "961d8ad419dc7aa10d8d7b75e5fcd624cc681403a55ce99ad14ae4fe4a7be749"),
    ("cindex.py", "0d572be5704bd7065420166bbe5e5b3fb5943423bd73ba6e40e4f8e9253c3f08"),
)

CMAKE_VERSION = "4.2.0"
CMAKE_ARCHIVE = f"cmake-{CMAKE_VERSION}-windows-x86_64"
CMAKE_URL = f"https://github.com/Kitware/CMake/releases/download/v{CMAKE_VERSION}/{CMAKE_ARCHIVE}.zip"
CMAKE_SHA256 = "cf35a516c4f5f4646b301e51c8e24b168cc012c3b1453b8f675303b54eb0ef45"
CMAKE_LINUX_ARCHIVE = f"cmake-{CMAKE_VERSION}-linux-x86_64"
CMAKE_LINUX_URL = f"https://github.com/Kitware/CMake/releases/download/v{CMAKE_VERSION}/{CMAKE_LINUX_ARCHIVE}.tar.gz"
CMAKE_LINUX_SHA256 = "bbcebd4c433eab3af03a8c80bb5d84e8dfc3ff8a4ab9d01547b21240c23f7c2c"
CMAKE_MACOS_ARCHIVE = f"cmake-{CMAKE_VERSION}-macos-universal"
CMAKE_MACOS_URL = f"https://github.com/Kitware/CMake/releases/download/v{CMAKE_VERSION}/{CMAKE_MACOS_ARCHIVE}.tar.gz"
CMAKE_MACOS_SHA256 = "b8b040a06343b2b6bc090b03a9c2bb4e98037518846989fb7c40ebbf30655c5d"

NINJA_VERSION = "1.13.2"
NINJA_URL = f"https://github.com/ninja-build/ninja/releases/download/v{NINJA_VERSION}/ninja-win.zip"
NINJA_SHA256 = "07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65"
NINJA_LINUX_URL = f"https://github.com/ninja-build/ninja/releases/download/v{NINJA_VERSION}/ninja-linux.zip"
NINJA_LINUX_SHA256 = "5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6"
NINJA_MACOS_URL = f"https://github.com/ninja-build/ninja/releases/download/v{NINJA_VERSION}/ninja-mac.zip"
NINJA_MACOS_SHA256 = "c99048673aa765960a99cf10c6ddb9f1fad506099ff0a0e137ad8960a88f321b"
NINJA_COPYING_URL = f"https://raw.githubusercontent.com/ninja-build/ninja/v{NINJA_VERSION}/COPYING"
NINJA_COPYING_SHA256 = "eb7e9ab9690124c5c9f42bdc81383d886a3dede26345b6ed15bbad7caf81f7ea"

MINGW_LICENSE_DIR = ROOT_DIR / "Scripts" / "ThirdParty" / "mingw-w64"
MINGW_LGPL21_SHA256 = "20e50fe7aae3e56378ebf0417d9de904f55a0e61e4df315333e632a4d3555d95"
MINGW_GPL2_SHA256 = "edaef632cbb643e4e7a221717a6c441a4c1a7c918e6e4d56debc3d8739b233f6"

VULKANRT_VERSION = "1.4.321.0"
VULKANRT_URL = f"https://sdk.lunarg.com/sdk/download/{VULKANRT_VERSION}/windows/vulkan-runtime-components.zip"
VULKANRT_SHA256 = "f8ba79303face4b72a2f302f1a46e8c918995b54fbf24c0c9fc6c3d3ef525dca"

DOTNET_PIN_PATH = ROOT_DIR / "Source" / "CSharp" / "DotNetPin.json"

HOST = "windows" if HOST_IS_WINDOWS else ("macos" if HOST_IS_MACOS else "linux")
DOTNET_HOST_RID = "win-x64" if HOST_IS_WINDOWS else ("osx-arm64" if HOST_IS_MACOS else "linux-x64")

ANDROID_VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "AndroidVersions.json"
ANDROID_LICENSE_URL = "https://developer.android.com/studio/terms"
ANDROID_NDK_FILES = ("NOTICE", "NOTICE.toolchain", "source.properties")

WEB_VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "WebVersions.json"
# Windows zip copies of clang/wasm-ld (no links there) + clangd
EMSCRIPTEN_UNUSED = frozenset(("clang-dxc.exe", "clangd", "clangd.exe", "lld.exe", "wasm32-clang.exe", "wasm32-clang++.exe",
                               "wasm32-wasi-clang.exe", "wasm32-wasi-clang++.exe"))


ARCHIVES_DIR = None


def file_digest(path: Path, algorithm: str) -> str:
    digest = hashlib.new(algorithm)
    with open(path, "rb") as source:
        for block in iter(lambda: source.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def download_verified(url: str, expected: str, dest: Path, algorithm: str = "sha256") -> None:
    kept = ARCHIVES_DIR / dest.name if ARCHIVES_DIR else None
    if kept and kept.is_file() and file_digest(kept, algorithm) == expected:
        print(f"  using {kept}")
        if kept != dest:
            shutil.copyfile(kept, dest)
        return
    print(f"  downloading {url}")
    # LunarG CDN refuses the urllib default
    request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 (Shalltear fetch_prebuilt)"})
    with urllib.request.urlopen(request) as response, open(dest, "wb") as out:
        shutil.copyfileobj(response, out)
    digest = file_digest(dest, algorithm)
    if digest != expected:
        dest.unlink(missing_ok=True)
        raise RuntimeError(
            f"SHA-{algorithm[3:]} mismatch for {url}\n  expected {expected}\n  got      {digest}"
        )
    print(f"  {algorithm} verified ({digest[:12]}...)")
    if kept and kept != dest:
        shutil.copyfile(dest, kept)


def extract_tar(archive: Path, target: Path, prefix: str, wanted=None) -> None:
    with tarfile.open(archive) as tar:
        for member in tar:
            name = member.name[2:] if member.name.startswith("./") else member.name
            if not name.startswith(prefix):
                continue
            relative = name[len(prefix):]
            if not relative or (wanted is not None and not wanted(relative)):
                continue
            out = target / relative
            if member.isdir():
                out.mkdir(parents=True, exist_ok=True)
            elif member.issym():
                out.parent.mkdir(parents=True, exist_ok=True)
                if out.is_symlink() or out.exists():
                    out.unlink()
                os.symlink(member.linkname, out)
            elif member.isfile():
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(tar.extractfile(member).read())
                os.chmod(out, member.mode & 0o777)


def is_current(target_dir: Path, version: str) -> bool:
    marker = target_dir / ".fetched"
    return marker.exists() and marker.read_text(encoding="utf-8").strip() == version


def write_marker(target_dir: Path, version: str) -> None:
    (target_dir / ".fetched").write_text(version + "\n", encoding="utf-8")


def fetch_dxc_linux() -> None:
    target = PREBUILT_DIR / "dxc"
    if is_current(target, DXC_VERSION):
        print(f"dxc {DXC_VERSION} already fetched. Skipping")
        return
    print(f"fetching dxc {DXC_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "linux_dxc.tar.gz"
        download_verified(DXC_LINUX_URL, DXC_LINUX_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract_tar(archive, target, "", lambda name: name == "lib/libdxcompiler.so" or name.startswith("LICENSE"))
    if not (target / "lib" / "libdxcompiler.so").exists():
        raise RuntimeError("lib/libdxcompiler.so not found in the DXC archive. Layout changed?")
    write_marker(target, DXC_VERSION)
    print(f"dxc -> {target}")


def fetch_dxc_macos() -> None:
    target = PREBUILT_DIR / "dxc"
    if is_current(target, DXC_MACOS_SDK_VERSION) and (target / "lib" / "libdxcompiler.dylib").is_file():
        print(f"dxc (Vulkan SDK {DXC_MACOS_SDK_VERSION}) already fetched. Skipping")
        return
    print(f"fetching dxc from LunarG macOS Vulkan SDK {DXC_MACOS_SDK_VERSION} (~398 MB)")
    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        archive = tmp / f"vulkansdk-macos-{DXC_MACOS_SDK_VERSION}.zip"
        download_verified(DXC_MACOS_URL, DXC_MACOS_SHA256, archive)
        installer_dir = tmp / "installer"
        installer_dir.mkdir(parents=True)
        # macOS zip preserves .app bundle permissions/symlinks via ditto
        subprocess.run(["ditto", "-x", "-k", str(archive), str(installer_dir)], check=True)
        apps = sorted(installer_dir.glob("*.app"))
        if not apps:
            raise RuntimeError("Vulkan SDK installer .app not found in archive. Layout changed?")
        installer_bin = apps[0] / "Contents" / "MacOS" / apps[0].stem
        if not installer_bin.is_file():
            raise RuntimeError(f"installer binary {installer_bin} missing. Layout changed?")
        sdk_root = tmp / "sdk"
        result = subprocess.run(
            [
                str(installer_bin),
                "--root", str(sdk_root),
                "--accept-licenses",
                "--default-answer",
                "--confirm-command",
                "install",
                "com.lunarg.vulkan.core",
            ],
            capture_output=True,
            text=True,
        )
        if result.returncode != 0:
            raise RuntimeError(
                f"LunarG macOS Vulkan SDK installer failed (exit {result.returncode}):\n{result.stdout}{result.stderr}"
            )
        dylib = sdk_root / "macOS" / "lib" / "libdxcompiler.dylib"
        if not dylib.is_file():
            raise RuntimeError("macOS/lib/libdxcompiler.dylib not found after Vulkan SDK extraction. Layout changed?")
        if target.exists():
            shutil.rmtree(target)
        (target / "lib").mkdir(parents=True)
        shutil.copy2(dylib.resolve(), target / "lib" / "libdxcompiler.dylib")
        for lic in sorted((sdk_root / "macOS" / "share" / "vulkan").rglob("*LICENSE*")) if (sdk_root / "macOS" / "share" / "vulkan").is_dir() else []:
            if lic.is_file():
                shutil.copyfile(lic, target / lic.name)
        for lic in sorted(sdk_root.glob("LICENSE*")):
            if lic.is_file():
                shutil.copyfile(lic, target / lic.name)
    write_marker(target, DXC_MACOS_SDK_VERSION)
    print(f"dxc -> {target}")


def fetch_dxc() -> None:
    if HOST_IS_MACOS:
        fetch_dxc_macos()
        return
    if not HOST_IS_WINDOWS:
        fetch_dxc_linux()
        return
    target = PREBUILT_DIR / "dxc"
    if is_current(target, DXC_VERSION):
        print(f"dxc {DXC_VERSION} already fetched. Skipping")
        return
    print(f"fetching dxc {DXC_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "dxc.zip"
        download_verified(DXC_URL, DXC_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        (target / "bin" / "x64").mkdir(parents=True)
        with zipfile.ZipFile(archive) as zf:
            wanted = ["bin/x64/dxcompiler.dll"]
            wanted += [n for n in zf.namelist() if n.startswith("LICENSE")]
            for name in wanted:
                data = zf.read(name)
                out = target / Path(name)
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(data)
    write_marker(target, DXC_VERSION)
    print(f"dxc -> {target}")


def fetch_lavapipe() -> None:
    target = PREBUILT_DIR / "lavapipe"
    if is_current(target, LAVAPIPE_VERSION):
        print(f"lavapipe {LAVAPIPE_VERSION} already fetched. Skipping")
        return
    seven_zip = shutil.which("7z")
    if not seven_zip:
        raise RuntimeError("lavapipe extraction needs 7z on PATH (present on GitHub runners)")
    print(f"fetching lavapipe (mesa-dist-win {LAVAPIPE_VERSION})")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "mesa.7z"
        download_verified(LAVAPIPE_URL, LAVAPIPE_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        subprocess.run(
            [seven_zip, "x", str(archive), "-o" + str(target), "x64/*", "-y"],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        icds = list(target.rglob("lvp_icd.x86_64.json"))
        if not icds:
            raise RuntimeError("lvp_icd.x86_64.json not found in the mesa archive. Layout changed?")
        print(f"  ICD manifest: {icds[0]}")
    write_marker(target, LAVAPIPE_VERSION)
    print(f"lavapipe -> {target}")


def fetch_vulkan_runtime() -> None:
    target = PREBUILT_DIR / "vulkanrt"
    if is_current(target, VULKANRT_VERSION):
        print(f"vulkan runtime {VULKANRT_VERSION} already fetched. Skipping")
        return
    print(f"fetching vulkan runtime {VULKANRT_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "vulkanrt.zip"
        download_verified(VULKANRT_URL, VULKANRT_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        with zipfile.ZipFile(archive) as zf:
            for name in zf.namelist():
                if name.endswith("x64/vulkan-1.dll") or name.endswith("VulkanRT-License.txt"):
                    out = target / Path(name).name
                    out.write_bytes(zf.read(name))
    if not (target / "vulkan-1.dll").exists():
        raise RuntimeError("vulkan-1.dll not found in the runtime archive. Layout changed?")
    write_marker(target, VULKANRT_VERSION)
    print(f"vulkan runtime -> {target}")


def ensure_mingw_license_texts(target: Path) -> None:
    share = target / "x86_64-w64-mingw32" / "share" / "mingw32"
    if not share.is_dir():
        raise RuntimeError(f"{share} is absent. The llvm-mingw layout changed?")
    wanted = (
        ("COPYING.LGPLv2.1", MINGW_LGPL21_SHA256),
        ("COPYING.GPLv2", MINGW_GPL2_SHA256),
    )
    for name, digest in wanted:
        destination = share / name
        if destination.exists() and hashlib.sha256(destination.read_bytes()).hexdigest() == digest:
            continue
        source = MINGW_LICENSE_DIR / name
        if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
            raise RuntimeError(f"SHA-256 mismatch for {source}. Run git checkout {source}")
        print(f"  staging {name} beside COPYING.MinGW-w64.txt")
        shutil.copyfile(source, destination)


def fetch_toolchain_linux() -> None:
    target = PREBUILT_DIR / "llvm-mingw"
    if is_current(target, LLVM_MINGW_VERSION):
        print(f"llvm-mingw {LLVM_MINGW_VERSION} already fetched. Skipping")
        return
    print(f"fetching llvm-mingw {LLVM_MINGW_VERSION} (84 MB, unpacks to ~620 MB)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / (LLVM_MINGW_LINUX_ARCHIVE + ".tar.xz")
        download_verified(LLVM_MINGW_LINUX_URL, LLVM_MINGW_LINUX_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract_tar(archive, target, LLVM_MINGW_LINUX_ARCHIVE + "/")
    if not (target / "bin" / "clang++").exists():
        raise RuntimeError(f"{target / 'bin' / 'clang++'} is absent after extraction. Layout changed?")
    write_marker(target, LLVM_MINGW_VERSION)
    print(f"llvm-mingw -> {target}")


def stage_ld64_lld(bin_dir: Path) -> None:
    # .NET NativeAOT probes `clang -fuse-ld=lld -Wl,--version` without --target, which looks for ld64.lld on macOS
    link = bin_dir / "ld64.lld"
    if link.is_symlink() and os.readlink(link) == "lld":
        return
    if link.is_symlink() or link.exists():
        link.unlink()
    os.symlink("lld", link)


def fetch_toolchain_macos() -> None:
    target = PREBUILT_DIR / "llvm-mingw"
    if is_current(target, LLVM_MINGW_VERSION) and (target / "bin" / "clang++").exists():
        stage_ld64_lld(target / "bin")
        print(f"llvm-mingw {LLVM_MINGW_VERSION} already fetched. Skipping")
        return
    print(f"fetching llvm-mingw {LLVM_MINGW_VERSION} (118 MB, macOS universal)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / (LLVM_MINGW_MACOS_ARCHIVE + ".tar.xz")
        download_verified(LLVM_MINGW_MACOS_URL, LLVM_MINGW_MACOS_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract_tar(archive, target, LLVM_MINGW_MACOS_ARCHIVE + "/")
    if not (target / "bin" / "clang++").exists() or not (target / "bin" / "lld").exists():
        raise RuntimeError(f"{target / 'bin' / 'clang++'} or lld is absent after extraction. Layout changed?")
    stage_ld64_lld(target / "bin")
    write_marker(target, LLVM_MINGW_VERSION)
    print(f"llvm-mingw -> {target}")


def fetch_cmake_linux() -> None:
    target = PREBUILT_DIR / "cmake"
    if is_current(target, CMAKE_VERSION):
        print(f"cmake {CMAKE_VERSION} already fetched. Skipping")
        return
    print(f"fetching cmake {CMAKE_VERSION} (58 MB)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / (CMAKE_LINUX_ARCHIVE + ".tar.gz")
        download_verified(CMAKE_LINUX_URL, CMAKE_LINUX_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract_tar(archive, target, CMAKE_LINUX_ARCHIVE + "/",
                    lambda name: name in ("bin/cmake", "bin/ctest") or _cmake_wanted(name))
    if not (target / "bin" / "cmake").exists():
        raise RuntimeError("bin/cmake not found in the CMake archive. Layout changed?")
    write_marker(target, CMAKE_VERSION)
    print(f"cmake -> {target}")


def fetch_cmake_macos() -> None:
    target = PREBUILT_DIR / "cmake"
    if is_current(target, CMAKE_VERSION) and (target / "bin" / "cmake").is_file():
        print(f"cmake {CMAKE_VERSION} already fetched. Skipping")
        return
    print(f"fetching cmake {CMAKE_VERSION} (84 MB)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / (CMAKE_MACOS_ARCHIVE + ".tar.gz")
        download_verified(CMAKE_MACOS_URL, CMAKE_MACOS_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract_tar(archive, target, CMAKE_MACOS_ARCHIVE + "/CMake.app/Contents/",
                    lambda name: name in ("bin/cmake", "bin/ctest") or _cmake_wanted(name))
    if not (target / "bin" / "cmake").exists():
        raise RuntimeError("bin/cmake not found in the macOS CMake archive. Layout changed?")
    write_marker(target, CMAKE_VERSION)
    print(f"cmake -> {target}")


def fetch_ninja_macos() -> None:
    target = PREBUILT_DIR / "ninja"
    if is_current(target, NINJA_VERSION) and (target / "ninja").is_file():
        print(f"ninja {NINJA_VERSION} already fetched. Skipping")
        return
    print(f"fetching ninja {NINJA_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "ninja-mac.zip"
        download_verified(NINJA_MACOS_URL, NINJA_MACOS_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        with zipfile.ZipFile(archive) as zf:
            (target / "ninja").write_bytes(zf.read("ninja"))
        os.chmod(target / "ninja", 0o755)
        copying = Path(tmp) / "COPYING"
        download_verified(NINJA_COPYING_URL, NINJA_COPYING_SHA256, copying)
        shutil.copyfile(copying, target / "COPYING")
    write_marker(target, NINJA_VERSION)
    print(f"ninja -> {target}")


def fetch_ninja_linux() -> None:
    target = PREBUILT_DIR / "ninja"
    if is_current(target, NINJA_VERSION):
        print(f"ninja {NINJA_VERSION} already fetched. Skipping")
        return
    print(f"fetching ninja {NINJA_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "ninja-linux.zip"
        download_verified(NINJA_LINUX_URL, NINJA_LINUX_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        with zipfile.ZipFile(archive) as zf:
            (target / "ninja").write_bytes(zf.read("ninja"))
        os.chmod(target / "ninja", 0o755)
        copying = Path(tmp) / "COPYING"
        download_verified(NINJA_COPYING_URL, NINJA_COPYING_SHA256, copying)
        shutil.copyfile(copying, target / "COPYING")
    write_marker(target, NINJA_VERSION)
    print(f"ninja -> {target}")


def fetch_linux_pack() -> None:
    clang = PREBUILT_DIR / "llvm-mingw" / "bin" / ("clang.exe" if HOST_IS_WINDOWS else "clang")
    if not clang.exists():
        raise RuntimeError(f"{clang} is absent. Run python Scripts/fetch_prebuilt.py --toolchain")
    with tempfile.TemporaryDirectory() as tmp:
        def fetch_archive(url, sha256, name):
            archive = Path(tmp) / name
            download_verified(url, sha256, archive)
            return archive
        linux_pack.fetch(PREBUILT_DIR, fetch_archive, clang)


def fetch_toolchain() -> None:
    target = PREBUILT_DIR / "llvm-mingw"
    if is_current(target, LLVM_MINGW_VERSION):
        print(f"llvm-mingw {LLVM_MINGW_VERSION} already fetched. Skipping")
        ensure_mingw_license_texts(target)
        print(f"  {target / 'bin'}")
        return
    print(f"fetching llvm-mingw {LLVM_MINGW_VERSION} (190 MB, unpacks to ~750 MB)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "llvm-mingw.zip"
        download_verified(LLVM_MINGW_URL, LLVM_MINGW_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        prefix = LLVM_MINGW_ARCHIVE + "/"
        with zipfile.ZipFile(archive) as zf:
            for info in zf.infolist():
                if not info.filename.startswith(prefix):
                    raise RuntimeError(
                        f"unexpected entry '{info.filename}' in the llvm-mingw archive. Layout changed?"
                    )
                relative = info.filename[len(prefix):]
                if not relative:
                    continue
                out = target / relative
                if info.is_dir():
                    out.mkdir(parents=True, exist_ok=True)
                    continue
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(zf.read(info))
    driver = target / "bin" / "x86_64-w64-mingw32-clang++.exe"
    if not driver.exists():
        raise RuntimeError(f"{driver} is absent after extraction. Layout changed?")
    ensure_mingw_license_texts(target)
    write_marker(target, LLVM_MINGW_VERSION)
    print(f"llvm-mingw -> {target}")
    print("  Build.bat and the Scripts/*.py entry points use it from there.")
    print(f"  Configuring manually? Put {target / 'bin'} on PATH.")


def _cmake_wanted(relative: str) -> bool:
    if relative == "bin/cmake.exe":
        return True
    if relative.startswith("doc/cmake/"):
        return "/html/" not in relative and not relative.endswith((".qch", ".html"))
    if relative.startswith("share/"):
        tail = relative.split("/", 2)[-1]
        return tail.startswith(("Modules/", "Templates/", "Licenses/"))
    return False


def fetch_cmake() -> None:
    target = PREBUILT_DIR / "cmake"
    if is_current(target, CMAKE_VERSION):
        print(f"cmake {CMAKE_VERSION} already fetched. Skipping")
        return
    print(f"fetching cmake {CMAKE_VERSION} (50 MB)")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "cmake.zip"
        download_verified(CMAKE_URL, CMAKE_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        prefix = CMAKE_ARCHIVE + "/"
        with zipfile.ZipFile(archive) as zf:
            for info in zf.infolist():
                if info.is_dir() or not info.filename.startswith(prefix):
                    continue
                relative = info.filename[len(prefix):]
                if not _cmake_wanted(relative):
                    continue
                out = target / relative
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_bytes(zf.read(info))
    if not (target / "bin" / "cmake.exe").exists():
        raise RuntimeError("bin/cmake.exe not found in the CMake archive. Layout changed?")
    if not list(target.glob("share/cmake-*/Modules/CMakeDetermineCXXCompiler.cmake")):
        raise RuntimeError("share/cmake-*/Modules is absent")
    if not (target / "doc" / "cmake" / "LICENSE.rst").exists():
        raise RuntimeError("doc/cmake/LICENSE.rst is absent")
    write_marker(target, CMAKE_VERSION)
    print(f"cmake -> {target}")


def fetch_ninja() -> None:
    target = PREBUILT_DIR / "ninja"
    if is_current(target, NINJA_VERSION):
        print(f"ninja {NINJA_VERSION} already fetched. Skipping")
        return
    print(f"fetching ninja {NINJA_VERSION}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "ninja.zip"
        download_verified(NINJA_URL, NINJA_SHA256, archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        with zipfile.ZipFile(archive) as zf:
            (target / "ninja.exe").write_bytes(zf.read("ninja.exe"))
        copying = Path(tmp) / "COPYING"
        download_verified(NINJA_COPYING_URL, NINJA_COPYING_SHA256, copying)
        shutil.copyfile(copying, target / "COPYING")
    write_marker(target, NINJA_VERSION)
    print(f"ninja -> {target}")


def stage_lld_link(lld: Path) -> None:
    link = lld.with_name("lld-link.exe")
    if link.exists() and filecmp.cmp(lld, link, shallow=False):
        return
    print(f"  copying {lld.name} -> {link.name}")
    shutil.copyfile(lld, link)


def stop_build_servers(dotnet_dir: Path) -> None:
    for muxer in sorted(dotnet_dir.glob("*/dotnet.exe" if HOST_IS_WINDOWS else "*/dotnet")):
        try:
            subprocess.run([str(muxer), "build-server", "shutdown"], capture_output=True, text=True)
        except OSError:
            pass


def fetch_dotnet() -> None:
    pin = json.loads(DOTNET_PIN_PATH.read_text(encoding="utf-8"))
    version = pin["sdkVersion"]
    host = pin["sdk"][DOTNET_HOST_RID]
    lld = PREBUILT_DIR / "llvm-mingw" / "bin" / "ld.lld.exe"
    if HOST_IS_WINDOWS and not lld.exists():
        raise RuntimeError(f"{lld} is absent. Run python Scripts/fetch_prebuilt.py --toolchain")
    target = PREBUILT_DIR / "dotnet" / version
    if is_current(target, version):
        print(f".NET SDK {version} already fetched. Skipping")
    else:
        print(f"fetching .NET SDK {version} (~300 MB)")
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / host["url"].rsplit("/", 1)[-1]
            download_verified(host["url"], host["sha512"], archive, "sha512")
            if target.parent.exists():
                stop_build_servers(target.parent)
                shutil.rmtree(target.parent)
            target.mkdir(parents=True)
            if HOST_IS_WINDOWS:
                with zipfile.ZipFile(archive) as zf:
                    zf.extractall(target)
            else:
                extract_tar(archive, target, "")
        if not (target / ("dotnet.exe" if HOST_IS_WINDOWS else "dotnet")).exists():
            raise RuntimeError("dotnet not found in the SDK archive. Layout changed?")
        write_marker(target, version)
        print(f".NET SDK -> {target}")
    if HOST_IS_WINDOWS:
        stage_lld_link(lld)


def stale_packs(packages: Path, pinned: dict) -> list:
    stale = []
    for name, digest in sorted(pinned.items()):
        package_id, version = name.split("/")
        archive = packages / package_id / version / f"{package_id}.{version}.nupkg"
        if not archive.is_file() or file_digest(archive, "sha512") != digest:
            stale.append(name)
    return stale


def _extract_nupkg(url: str, digest: str, dest_dir: Path, pkg_id: str, ver: str, source_label: str) -> None:
    archive = dest_dir / f"{pkg_id}.{ver}.nupkg"
    print(f"fetching {pkg_id} {ver}")
    with tempfile.TemporaryDirectory() as tmp:
        tmp_archive = Path(tmp) / archive.name
        download_verified(url, digest, tmp_archive, algorithm="sha512")
        if dest_dir.exists():
            shutil.rmtree(dest_dir)
        dest_dir.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(tmp_archive) as zf:
            zf.extractall(dest_dir)
        if not HOST_IS_WINDOWS:
            tools_dir = dest_dir / "tools"
            if tools_dir.is_dir():
                for entry in tools_dir.iterdir():
                    if entry.is_file() and (entry.name == "ilc" or entry.suffix == ".dylib" or ".so" in entry.suffixes):
                        os.chmod(entry, 0o755)
        shutil.copy2(tmp_archive, archive)
        content_hash = base64.b64encode(bytes.fromhex(digest)).decode("ascii")
        (dest_dir / f"{pkg_id}.{ver}.nupkg.sha512").write_text(content_hash, encoding="ascii")
        (dest_dir / ".nupkg.metadata").write_text(
            json.dumps({"version": 2, "contentHash": content_hash, "source": source_label}, indent=2) + "\n",
            encoding="utf-8",
        )


def _host_custom_pack_urls(pin: dict) -> dict:
    pack_urls = pin.get("packUrls") or {}
    packs = pin.get("packs") or {}
    host_prefix = f"runtime.{DOTNET_HOST_RID}."
    return {
        name: url for name, url in pack_urls.items()
        if name in packs and (not name.startswith("runtime.") or name.startswith(host_prefix))
    }


def fetch_dotnet_wasm_packs() -> None:
    pin = json.loads(DOTNET_PIN_PATH.read_text(encoding="utf-8"))
    llvm_version = pin.get("wasmLlvmVersion", "")
    llvm_feed = pin.get("wasmLlvmFeed", "").rstrip("/")
    packs = pin.get("packs") or {}
    pack_urls = pin.get("packUrls") or {}
    host_rid = DOTNET_HOST_RID
    # only unsigned NativeAOT-LLVM packs; signed nuget.org packages (e.g. ILLink.Tasks) must be restored by dotnet so .nupkg.metadata contentHash matches lockfiles
    wanted = [
        (f"microsoft.dotnet.ilcompiler.llvm/{llvm_version}", llvm_feed),
        (f"runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm/{llvm_version}", llvm_feed),
        (f"runtime.browser-wasm.microsoft.dotnet.ilcompiler.llvm/{llvm_version}", llvm_feed),
    ]
    packages = PREBUILT_DIR / "nuget"
    missing = [(name, feed) for name, feed in wanted if name in packs and stale_packs(packages, {name: packs[name]})]
    if not missing:
        print(f".NET browser-wasm NativeAOT-LLVM packages {llvm_version} already staged. Skipping")
        return
    packages.mkdir(parents=True, exist_ok=True)
    for name, feed in missing:
        pkg_id, ver = name.split("/")
        digest = packs[name]
        dest_dir = packages / pkg_id / ver
        custom_url = pack_urls.get(name)
        url = custom_url or f"{feed}/{pkg_id}/{ver}/{pkg_id}.{ver}.nupkg"
        source_label = custom_url.rsplit("/", 1)[0] if custom_url else feed
        _extract_nupkg(url, digest, dest_dir, pkg_id, ver, source_label)
    print(f".NET browser-wasm NativeAOT-LLVM packages -> {packages}")


def fetch_dotnet_packs() -> None:
    import update_dotnet_pin

    pin = json.loads(DOTNET_PIN_PATH.read_text(encoding="utf-8"))
    if not pin.get("packs"):
        raise RuntimeError(f"{DOTNET_PIN_PATH.name} has no packs. Run python Scripts/update_dotnet_pin.py <channel> --packs")
    packages = PREBUILT_DIR / "nuget"
    pack_urls = pin.get("packUrls") or {}
    host_custom = _host_custom_pack_urls(pin)
    required = {name: digest for name, digest in pin["packs"].items() if name not in pack_urls or name in host_custom}
    if not stale_packs(packages, required):
        print(f".NET player packages {pin['runtimeVersion']} already restored. Skipping")
        return
    nuget_required = {name: digest for name, digest in required.items() if name not in host_custom}
    if stale_packs(packages, nuget_required):
        dotnet = PREBUILT_DIR / "dotnet" / pin["sdkVersion"] / ("dotnet.exe" if HOST_IS_WINDOWS else "dotnet")
        print(f"restoring .NET player packages {pin['runtimeVersion']} (~230 MB)")
        with tempfile.TemporaryDirectory() as tmp:
            update_dotnet_pin.restore_player_packs(dotnet, pin, Path(tmp), packages)
    for name, url in sorted(host_custom.items()):
        if stale_packs(packages, {name: pin["packs"][name]}):
            pkg_id, ver = name.split("/")
            packages.mkdir(parents=True, exist_ok=True)
            _extract_nupkg(url, pin["packs"][name], packages / pkg_id / ver, pkg_id, ver, url.rsplit("/", 1)[0])
    stale = stale_packs(packages, required)
    if stale:
        raise RuntimeError(f"{', '.join(stale)} don't match the SHA-512 in {DOTNET_PIN_PATH.name}. "
                           f"Delete {packages} and run python Scripts/fetch_prebuilt.py --dotnet-packs")
    print(f".NET player packages -> {packages}")


def archive_name(url: str) -> str:
    parts = url.split("/")
    name = parts[-1].replace("%2B", "+")
    # system image kinds share file names (x86_64-33_r02.zip)
    return f"{parts[-2]}-{name}" if len(parts) > 2 and parts[-3] == "sys-img" else name


# names like wasm-binaries.zip have no version
def keyed_archive_name(url: str, key: str) -> str:
    name = archive_name(url)
    return name if key in name else f"{key}-{name}"


def url_stem(url: str) -> str:
    name = archive_name(url)
    for suffix in (".tar.gz", ".tar.xz", ".zip"):
        if name.endswith(suffix):
            return name[:-len(suffix)]
    return name


# wanted(name) -> path under target (None to skip)
def extract_zip(archive: Path, target: Path, wanted) -> int:
    extracted = 0
    with zipfile.ZipFile(archive) as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            relative = wanted(info.filename)
            if not relative:
                continue
            out = target / relative
            out.parent.mkdir(parents=True, exist_ok=True)
            mode = info.external_attr >> 16
            if stat.S_ISLNK(mode):
                if HOST_IS_WINDOWS:
                    raise RuntimeError(f"'{info.filename}' in {archive.name} is a symbolic link. Layout changed?")
                if out.is_symlink() or out.exists():
                    out.unlink()
                os.symlink(zf.read(info).decode("utf-8"), out)
            else:
                with zf.open(info) as source, open(out, "wb") as sink:
                    shutil.copyfileobj(source, sink)
                if not HOST_IS_WINDOWS and mode & 0o777:
                    os.chmod(out, mode & 0o777)
            extracted += 1
    return extracted


def below_top_folder(name: str):
    return name.split("/", 1)[1] if "/" in name else None


# kept(path below top) -> bool
def extract_below(archive: Path, target: Path, top: str, kept=None) -> None:
    if not archive.name.endswith(".zip"):
        extract_tar(archive, target, top, kept)
        return

    def wanted(name: str):
        relative = name[len(top):] if name.startswith(top) else None
        return relative if relative and (kept is None or kept(relative)) else None
    extract_zip(archive, target, wanted)


def android_ndk_wanted(architectures):
    sysroot = f"toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/sysroot/"
    triples = tuple(f"{architecture}-linux-android" for architecture in architectures)

    def wanted(name: str):
        relative = below_top_folder(name)
        if not relative:
            return None
        if relative.startswith(sysroot):
            parts = relative[len(sysroot):].split("/")
            other = len(parts) > 2 and parts[0] == "usr" and parts[1] in ("lib", "include") and "-linux-android" in parts[2]
            return relative if not other or parts[2] in triples else None
        if relative.endswith("/lldb-server"):
            return relative if relative.split("/")[-2] in architectures else None
        return relative if relative.startswith("simpleperf/") or relative in ANDROID_NDK_FILES else None
    return wanted


def android_layer_wanted(abis):
    def wanted(name: str):
        parts = name.split("/")
        return "/".join(parts[-2:]) if len(parts) >= 2 and parts[-2] in abis and parts[-1].endswith(".so") else None
    return wanted


def fetch_component(what: str, version: str, target: Path, entry: dict, extract, probe: str, key: str = None) -> None:
    if is_current(target, version):
        print(f"{what} {version} already fetched. Skipping")
        return
    megabytes = entry["size"] // 1000000
    print(f"fetching {what} {version} ({megabytes} MB)" if megabytes else f"fetching {what} {version}")
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / (keyed_archive_name(entry["url"], key) if key else archive_name(entry["url"]))
        download_verified(entry["url"], entry["sha256"], archive)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True)
        extract(archive, target)
    if not (target / probe).exists():
        raise RuntimeError(f"{probe} not found in the {what} archive. Layout changed?")
    write_marker(target, version)
    print(f"{what} -> {target}")


def fetch_android(jobs=None) -> None:
    versions = json.loads(ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
    clang = PREBUILT_DIR / "llvm-mingw" / "bin" / ("clang.exe" if HOST_IS_WINDOWS else "clang")
    if not clang.exists():
        raise RuntimeError(f"{clang} is absent. Run python Scripts/fetch_prebuilt.py --toolchain")
    target = PREBUILT_DIR / "android"
    exe = ".exe" if HOST_IS_WINDOWS else ""

    def all_below_top(archive, folder):
        extract_zip(archive, folder, below_top_folder)

    architectures = [android_pack.architecture(abi) for abi in versions["abis"]]
    fetch_component("Android NDK sysroot", versions["ndk"]["version"], target / "ndk" / versions["ndk"]["version"],
                    versions["ndk"]["hosts"][HOST],
                    lambda archive, folder: extract_zip(archive, folder, android_ndk_wanted(architectures)),
                    f"toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/sysroot/usr/include/android/api-level.h")
    fetch_component("Android build-tools", versions["buildTools"]["version"], target / "build-tools" / versions["buildTools"]["version"],
                    versions["buildTools"]["hosts"][HOST], all_below_top, "aapt2" + exe)
    platform = versions["platform"]
    fetch_component("Android platform", f"{platform['api']}r{platform['revision']}", target / "platforms" / f"android-{platform['api']}",
                    platform, all_below_top, "android.jar")
    fetch_component("Android platform-tools", versions["platformTools"]["version"], target / "platform-tools",
                    versions["platformTools"]["hosts"][HOST], all_below_top, "adb" + exe)

    jdk = versions["jdk"]

    def extract_jdk(archive, folder):
        if archive.name.endswith(".zip"):
            extract_zip(archive, folder, below_top_folder)
        else:
            top = f"jdk-{jdk['version']}/Contents/Home/" if HOST_IS_MACOS else f"jdk-{jdk['version']}/"
            extract_tar(archive, folder, top)

    fetch_component("Temurin JDK", jdk["version"], target / "jdk" / jdk["version"], jdk["hosts"][HOST],
                    extract_jdk, "bin/javac" + exe)

    bundletool = versions["bundletool"]
    fetch_component("bundletool", bundletool["version"], target / "bundletool", bundletool,
                    lambda archive, folder: shutil.copyfile(archive, folder / archive.name),
                    archive_name(bundletool["url"]))
    layer = versions["validationLayer"]
    fetch_component("Vulkan validation layer", layer["version"], target / "validation-layer" / layer["version"], layer,
                    lambda archive, folder: extract_zip(archive, folder, android_layer_wanted(versions["abis"])),
                    f"{versions['abis'][0]}/libVkLayer_khronos_validation.so")

    write_android_license(versions, target)

    with tempfile.TemporaryDirectory() as tmp:
        def fetch_archive(url, sha256, name):
            archive = Path(tmp) / name
            download_verified(url, sha256, archive)
            return archive
        android_pack.build(PREBUILT_DIR, versions, fetch_archive, clang, jobs)


def write_android_license(versions: dict, target: Path) -> None:
    licenses = target / "licenses"
    licenses.mkdir(parents=True, exist_ok=True)
    (licenses / versions["license"]["id"]).write_bytes(f"\n{versions['license']['acceptedHash']}\n".encode("ascii"))


def fetch_android_test() -> None:
    versions = json.loads(ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
    test = versions.get("test")
    if not test:
        raise RuntimeError(f"{ANDROID_VERSIONS_PATH.name} has no test entry. Run python Scripts/update_android_versions.py")
    target = PREBUILT_DIR / "android"
    exe = ".exe" if HOST_IS_WINDOWS else ""

    def all_below_top(archive, folder):
        extract_zip(archive, folder, below_top_folder)

    emulator = test["emulator"]
    fetch_component("Android emulator", emulator["version"], target / "emulator", emulator["hosts"][HOST],
                    all_below_top, "emulator" + exe)
    host_abi = "arm64-v8a" if platform.machine().lower() in ("arm64", "aarch64") else "x86_64"
    images = [image for image in test["systemImages"] if image.get("abi") == host_abi] or test["systemImages"]
    for image in images:
        fetch_component(f"Android system image {image['path']}", f"r{image['revision']}",
                        target.joinpath(*image["path"].split(";")), image, all_below_top, "system.img")
    write_android_license(versions, target)


def fetch_android_gradle() -> None:
    versions = json.loads(ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
    gradle = versions.get("gradle")
    if not gradle:
        raise RuntimeError(f"{ANDROID_VERSIONS_PATH.name} has no gradle entry. Run python Scripts/update_android_versions.py")
    fetch_component("Gradle", gradle["version"], PREBUILT_DIR / "android" / "gradle" / gradle["version"], gradle,
                    lambda archive, folder: extract_zip(archive, folder, below_top_folder), "bin/gradle")


def emscripten_kept(relative: str) -> bool:
    parts = relative.split("/")
    if parts[0] == "bin":
        return parts[-1] not in EMSCRIPTEN_UNUSED
    if parts[0] == "emscripten":
        return parts[1:2] != ["test"]
    return parts[0] == "lib"


# found by Emscripten next to emcc.py with no EM_CONFIG
def emscripten_config(root: Path) -> Path:
    return root / "emscripten" / ".emscripten"


def write_emscripten_config(root: Path, node: Path) -> None:
    config = emscripten_config(root)
    node_path = os.path.relpath(node, config.parent).replace(os.sep, "/")
    lines = (
        "import os",
        "import sys",
        "LLVM_ROOT = '$CFGDIR/../bin'",
        "BINARYEN_ROOT = '$CFGDIR/..'",
        f"NODE_JS = '$CFGDIR/{node_path}'",
        # Emscripten's launchers run python from EMSDK_PYTHON (else PATH)
        "os.environ['EMSDK_PYTHON'] = sys.executable",
    )
    config.write_bytes(("\n".join(lines) + "\n").encode("utf-8"))


def fetch_web_component(what: str, folder: str, version: str, entry: dict, extract, probe: str, key: str = None) -> Path:
    target = PREBUILT_DIR / "web" / folder / version
    fetch_component(what, version, target, entry, extract, probe, key or version)
    for other in target.parent.iterdir():
        if other != target:
            print(f"  removing {other}")
            shutil.rmtree(other)
    return target


WebComponent = collections.namedtuple("WebComponent", "what folder version entry top kept probe key")


# each web tool's extracted files per host (bytes counted by update_web_versions.py)
def web_components(versions: dict, host: str) -> list:
    exe = ".exe" if host == "windows" else ""
    node_program = "node.exe" if host == "windows" else "bin/node"
    tint = "bin/tint" + exe
    emscripten, node, python, dawn = versions["emscripten"], versions["node"], versions["python"], versions["dawn"]
    node_entry, dawn_entry = node["hosts"][host], dawn["hosts"][host]
    components = [
        WebComponent("Emscripten", "emscripten", emscripten["version"], emscripten["hosts"][host], "install/", emscripten_kept,
                     "emscripten/emcc.py", emscripten["version"]),
        WebComponent("Node.js", "node", node["version"], node_entry, url_stem(node_entry["url"]) + "/",
                     lambda name: name in (node_program, "LICENSE"), node_program, node["version"]),
    ]
    if host in python["hosts"]:
        py_entry = python["hosts"][host]
        py_top = "" if host == "windows" else url_stem(py_entry["url"]).split("-macos")[0] + "/"
        py_probe = "python.exe" if host == "windows" else "bin/python3"
        components.append(WebComponent("Python", "python", python["version"], py_entry, py_top, None, py_probe, python["version"]))
    components.append(WebComponent("Tint", "tint", dawn["tag"], dawn_entry, url_stem(dawn_entry["url"]) + "/", lambda name: name == tint, tint,
                                   dawn["commit"]))
    components.append(WebComponent("Dawn's WebGPU bindings", "emdawnwebgpu", dawn["tag"], dawn["bindings"], "emdawnwebgpu_pkg/", None,
                                   "emdawnwebgpu.port.py", dawn["tag"]))
    return components


def kept_bytes(archive: Path, top: str, kept=None) -> int:
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive) as opened:
            entries = [(info.filename, info.file_size) for info in opened.infolist() if not info.is_dir()]
    else:
        with tarfile.open(archive) as opened:
            entries = [(member.name, member.size) for member in opened.getmembers() if member.isfile()]
    total = 0
    for name, size in entries:
        relative = name[len(top):] if name.startswith(top) else None
        if relative and (kept is None or kept(relative)):
            total += size
    return total


def fetch_web() -> None:
    versions = json.loads(WEB_VERSIONS_PATH.read_text(encoding="utf-8"))
    dawn = versions["dawn"]
    roots = {}
    for component in web_components(versions, HOST):
        def extract(archive, folder, component=component):
            extract_below(archive, folder, component.top, component.kept)
            if component.folder == "tint":
                license = archive.with_name(keyed_archive_name(dawn["license"]["url"], "dawn-" + dawn["commit"]))
                download_verified(dawn["license"]["url"], dawn["license"]["sha256"], license)
                shutil.copyfile(license, folder / "LICENSE")
        roots[component.folder] = (fetch_web_component(component.what, component.folder, component.version, component.entry, extract,
                                                       component.probe, component.key), component.probe)

    emscripten_root = roots["emscripten"][0]
    node_root, node_program = roots["node"]
    tint_root, tint_program = roots["tint"]
    write_emscripten_config(emscripten_root, node_root / node_program)
    check_emscripten(emscripten_root, emscripten_python(versions))
    check_tint(tint_root / tint_program)


def check_tint(tint_bin: Path) -> None:
    result = subprocess.run([str(tint_bin), "--help"], capture_output=True, text=True)
    help_text = result.stdout + result.stderr
    input_line = next((line for line in help_text.splitlines() if "--input-format" in line), "")
    if "spirv" not in input_line.lower():
        raise RuntimeError(
            f"Tint at {tint_bin} lacks SPIR-V input support (TINT_BUILD_SPV_READER=ON required):\n{help_text}"
        )


def emscripten_python(versions: dict) -> str:
    if HOST_IS_WINDOWS:
        return str(PREBUILT_DIR / "web" / "python" / versions["python"]["version"] / "python.exe")
    if HOST_IS_MACOS:
        return str(PREBUILT_DIR / "web" / "python" / versions["python"]["version"] / "bin" / "python3")
    return sys.executable


def check_emscripten(root: Path, python: str) -> None:
    sanity = root / "emscripten" / "cache" / "sanity.txt"
    # whole damn prebuilt cache wiped by Emscripten on stale sanity.txt
    sanity.unlink(missing_ok=True)
    env = dict(os.environ, EM_CONFIG=str(emscripten_config(root)), EMSDK_PYTHON=python)
    result = subprocess.run([python, "-E", str(root / "emscripten" / "emcc.py"), "--check"], env=env, capture_output=True, text=True)
    if result.returncode != 0 or not sanity.is_file():
        raise RuntimeError(f"Emscripten at {root} failed its check (exit {result.returncode}):\n{result.stdout}{result.stderr}")
    version = next((line for line in result.stderr.splitlines() if line.startswith("emcc")), "no version line")
    print(f"Emscripten checked: {version}")


CHROME_BINARY = (
    "chrome.exe" if HOST_IS_WINDOWS else
    "Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing" if HOST_IS_MACOS else
    "chrome"
)


def fetch_web_test() -> None:
    versions = json.loads(WEB_VERSIONS_PATH.read_text(encoding="utf-8"))
    chrome = versions["test"]["chrome"]
    entry = chrome["hosts"][HOST]

    def extract_chrome(archive, folder):
        if HOST_IS_WINDOWS:
            # Chrome's sandboxed processes need read access as app packages
            subprocess.run(["icacls", str(folder), "/grant", "*S-1-15-2-1:(OI)(CI)(RX)", "*S-1-15-2-2:(OI)(CI)(RX)"],
                           check=True, capture_output=True)
        extract_below(archive, folder, url_stem(entry["url"]) + "/")

    fetch_web_component("Chrome for Testing", "chrome", chrome["version"], entry, extract_chrome, CHROME_BINARY)


def _pe_imported_dlls(dll_path: Path) -> list[str]:
    data = dll_path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise RuntimeError(f"{dll_path} is not a PE image")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\0\0":
        raise RuntimeError(f"{dll_path} has no PE signature")
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise RuntimeError(f"{dll_path} is not PE32+ (x64)")
    import_rva, import_size = struct.unpack_from("<II", data, opt_off + 120)
    if import_rva == 0 or import_size == 0:
        return []
    sec_off = opt_off + opt_size
    sections = []
    for i in range(num_sections):
        base = sec_off + i * 40
        vsize, vrva, rawsize, rawptr = struct.unpack_from("<IIII", data, base + 8)
        sections.append((vrva, max(vsize, rawsize), rawptr, rawsize))

    def rva_to_off(rva: int) -> int:
        for vrva, span, rawptr, rawsize in sections:
            if vrva <= rva < vrva + span:
                delta = rva - vrva
                if delta >= rawsize:
                    raise RuntimeError(f"RVA {rva:#x} outside raw section data in {dll_path}")
                return rawptr + delta
        raise RuntimeError(f"unmapped RVA {rva:#x} in {dll_path}")

    desc_off = rva_to_off(import_rva)
    imports = []
    while desc_off + 20 <= len(data):
        orig_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, desc_off)
        if orig_thunk == 0 and name_rva == 0 and first_thunk == 0:
            break
        name_off = rva_to_off(name_rva)
        end = data.index(0, name_off)
        imports.append(data[name_off:end].decode("ascii", "replace"))
        desc_off += 20
    return imports


def _assert_win_libclang_valid(dll_path: Path) -> None:
    imports = [name.lower() for name in _pe_imported_dlls(dll_path)]
    forbidden = [name for name in imports if name.startswith(("vcruntime", "msvcp", "msvcr"))]
    if forbidden:
        raise RuntimeError(
            f"{dll_path} imports non-inbox MSVC runtime DLL(s): {', '.join(forbidden)}"
        )
    loaded = ctypes.CDLL(str(dll_path))
    if not hasattr(loaded, "clang_createIndex"):
        raise RuntimeError(f"{dll_path} does not export clang_createIndex")


def _elf_dt_needed(so_path: Path) -> list[str]:
    data = so_path.resolve().read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise RuntimeError(f"{so_path} is not a 64-bit little-endian ELF shared object")
    e_phoff = struct.unpack_from("<Q", data, 0x20)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 0x36)
    segments = []
    dyn_off, dyn_size = 0, 0
    for i in range(e_phnum):
        base = e_phoff + i * e_phentsize
        p_type, _, p_offset, p_vaddr, _, p_filesz, p_memsz, _ = struct.unpack_from("<IIQQQQQQ", data, base)
        if p_type == 1:
            segments.append((p_vaddr, p_memsz, p_offset, p_filesz))
        elif p_type == 2:
            dyn_off, dyn_size = p_offset, p_filesz
    if dyn_off == 0 or dyn_size == 0:
        return []

    def vaddr_to_off(vaddr: int) -> int:
        for pv, pm, po, pf in segments:
            if pv <= vaddr < pv + max(pm, pf):
                return po + (vaddr - pv)
        raise RuntimeError(f"unmapped ELF vaddr {vaddr:#x} in {so_path}")

    needed_offsets = []
    strtab_vaddr = 0
    pos = dyn_off
    while pos + 16 <= dyn_off + dyn_size:
        d_tag, d_val = struct.unpack_from("<qQ", data, pos)
        if d_tag == 0:
            break
        if d_tag == 1:
            needed_offsets.append(d_val)
        elif d_tag == 5:
            strtab_vaddr = d_val
        pos += 16
    if not needed_offsets or strtab_vaddr == 0:
        return []
    strtab_off = vaddr_to_off(strtab_vaddr)
    out = []
    for off in needed_offsets:
        start = strtab_off + off
        end = data.index(0, start)
        out.append(data[start:end].decode("utf-8", "replace"))
    return out


def _ensure_libclang_python_bindings(target: Path, tmp: Path) -> None:
    pkg_dir = target / "python" / "clang"
    pkg_dir.mkdir(parents=True, exist_ok=True)
    for name, expected_sha in LIBCLANG_PY_FILES:
        dst = pkg_dir / name
        if dst.is_file() and file_digest(dst, "sha256") == expected_sha:
            continue
        url = f"https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-{LIBCLANG_VERSION}/clang/bindings/python/clang/{name}"
        dl = tmp / f"clang_py_{name}"
        download_verified(url, expected_sha, dl)
        shutil.copyfile(dl, dst)


def fetch_libclang_linux() -> Path:
    target = PREBUILT_DIR / "libclang"
    so_link = target / "lib" / "libclang.so"
    license_path = target / "LICENSE.TXT"
    py_cindex = target / "python" / "clang" / "cindex.py"
    if is_current(target, linux_pack.LLVM_VERSION) and so_link.exists() and license_path.is_file() and py_cindex.is_file():
        loaded = ctypes.CDLL(str(so_link))
        if not hasattr(loaded, "clang_createIndex"):
            raise RuntimeError(f"{so_link} does not export clang_createIndex")
        print(f"libclang {linux_pack.LLVM_VERSION} already fetched. Skipping")
        return so_link
    print(f"fetching libclang {linux_pack.LLVM_VERSION} (Linux x64)")
    prefix = f"{linux_pack.LLVM_ARCHIVE}/"
    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        if not so_link.exists():
            archive = tmp / f"{linux_pack.LLVM_ARCHIVE}.tar.xz"
            download_verified(linux_pack.LLVM_URL, linux_pack.LLVM_SHA256, archive)
            if target.exists():
                shutil.rmtree(target)
            (target / "lib").mkdir(parents=True)
            with tarfile.open(archive, mode="r|xz") as tar:
                for member in tar:
                    name = member.name[2:] if member.name.startswith("./") else member.name
                    if not name.startswith(prefix):
                        continue
                    rel = name[len(prefix):]
                    is_license = rel == "LICENSE.TXT"
                    is_candidate_lib = rel.startswith("lib/") and "/" not in rel[4:] and (
                        rel[4:].startswith(("libclang.so", "libLLVM", "libRemarks", "libc++.so", "libc++abi.so", "libunwind.so"))
                    )
                    if not (is_license or is_candidate_lib):
                        continue
                    out = target / rel
                    out.parent.mkdir(parents=True, exist_ok=True)
                    if member.issym():
                        if out.is_symlink() or out.exists():
                            out.unlink()
                        os.symlink(member.linkname, out)
                    elif member.isfile():
                        out.write_bytes(tar.extractfile(member).read())
                        os.chmod(out, member.mode & 0o777)
        if not license_path.is_file():
            lic_tmp = tmp / "LICENSE.TXT"
            download_verified(LLVM_LICENSE_URL, LLVM_LICENSE_SHA256, lic_tmp)
            shutil.copyfile(lic_tmp, license_path)
        _ensure_libclang_python_bindings(target, tmp)

    if not so_link.exists():
        raise RuntimeError(f"lib/libclang.so not found in {linux_pack.LLVM_ARCHIVE}.tar.xz")

    lib_dir = target / "lib"
    keep = set()
    queue = [entry.name for entry in lib_dir.iterdir() if entry.name.startswith("libclang.so")]
    while queue:
        name = queue.pop()
        if name in keep:
            continue
        entry = lib_dir / name
        if not entry.exists() and not entry.is_symlink():
            continue
        keep.add(name)
        if entry.is_symlink():
            queue.append(os.path.basename(os.readlink(entry)))
        if entry.exists():
            for needed in _elf_dt_needed(entry):
                if (lib_dir / needed).exists() or (lib_dir / needed).is_symlink():
                    queue.append(needed)

    for entry in list(lib_dir.iterdir()):
        if entry.name not in keep:
            entry.unlink()

    loaded = ctypes.CDLL(str(so_link))
    if not hasattr(loaded, "clang_createIndex"):
        raise RuntimeError(f"{so_link} does not export clang_createIndex")
    write_marker(target, linux_pack.LLVM_VERSION)
    print(f"libclang -> {target}")
    return so_link


def fetch_libclang_macos() -> Path:
    target = PREBUILT_DIR / "libclang"
    dylib_path = target / "lib" / "libclang.dylib"
    clang_format_path = target / "bin" / "clang-format"
    license_path = target / "LICENSE.TXT"
    py_cindex = target / "python" / "clang" / "cindex.py"
    if (
        is_current(target, LIBCLANG_VERSION)
        and dylib_path.exists()
        and clang_format_path.is_file()
        and license_path.is_file()
        and py_cindex.is_file()
    ):
        loaded = ctypes.CDLL(str(dylib_path))
        if not hasattr(loaded, "clang_createIndex"):
            raise RuntimeError(f"{dylib_path} does not export clang_createIndex")
        print(f"libclang {LIBCLANG_VERSION} already fetched. Skipping")
        return dylib_path
    print(f"fetching libclang + clang-format {LIBCLANG_VERSION} (macOS arm64)")
    prefix = f"{LIBCLANG_MACOS_ARCHIVE}/"
    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        if not dylib_path.exists() or not clang_format_path.is_file():
            archive = tmp / f"{LIBCLANG_MACOS_ARCHIVE}.tar.xz"
            download_verified(LIBCLANG_MACOS_URL, LIBCLANG_MACOS_SHA256, archive)
            if target.exists():
                shutil.rmtree(target)
            (target / "lib").mkdir(parents=True)
            (target / "bin").mkdir(parents=True)
            with tarfile.open(archive, mode="r|xz") as tar:
                for member in tar:
                    name = member.name[2:] if member.name.startswith("./") else member.name
                    if not name.startswith(prefix):
                        continue
                    rel = name[len(prefix):]
                    is_license = rel == "LICENSE.TXT"
                    is_clang_format = rel == "bin/clang-format"
                    is_candidate_lib = rel.startswith("lib/") and "/" not in rel[4:] and (
                        rel[4:].startswith(("libclang", "libLLVM", "libRemarks", "libc++", "libunwind"))
                        and rel.endswith(".dylib")
                    )
                    if not (is_license or is_clang_format or is_candidate_lib):
                        continue
                    out = target / rel
                    out.parent.mkdir(parents=True, exist_ok=True)
                    if member.issym():
                        if out.is_symlink() or out.exists():
                            out.unlink()
                        os.symlink(member.linkname, out)
                    elif member.isfile():
                        out.write_bytes(tar.extractfile(member).read())
                        os.chmod(out, member.mode & 0o777)
        if not license_path.is_file():
            lic_tmp = tmp / "LICENSE.TXT"
            download_verified(LLVM_LICENSE_URL, LLVM_LICENSE_SHA256, lic_tmp)
            shutil.copyfile(lic_tmp, license_path)
        _ensure_libclang_python_bindings(target, tmp)

    if not dylib_path.exists():
        raise RuntimeError(f"lib/libclang.dylib not found in {LIBCLANG_MACOS_ARCHIVE}.tar.xz")
    if not clang_format_path.is_file():
        raise RuntimeError(f"bin/clang-format not found in {LIBCLANG_MACOS_ARCHIVE}.tar.xz")

    # prune unused dylibs by walking otool -L dependencies from libclang.dylib and clang-format
    lib_dir = target / "lib"
    keep = set()
    queue = [entry.name for entry in lib_dir.iterdir() if entry.name.startswith("libclang")]

    def otool_rpath_deps(binary: Path) -> list[str]:
        proc = subprocess.run(["otool", "-L", str(binary)], capture_output=True, text=True, check=True)
        deps = []
        for line in proc.stdout.splitlines()[1:]:
            dep = line.strip().split(" ", 1)[0]
            if dep.startswith(("@rpath/", "@loader_path/")):
                deps.append(os.path.basename(dep))
        return deps

    for dep in otool_rpath_deps(clang_format_path):
        if (lib_dir / dep).exists() or (lib_dir / dep).is_symlink():
            queue.append(dep)
    while queue:
        name = queue.pop()
        if name in keep:
            continue
        entry = lib_dir / name
        if not entry.exists() and not entry.is_symlink():
            continue
        keep.add(name)
        if entry.is_symlink():
            queue.append(os.path.basename(os.readlink(entry)))
        if entry.exists():
            for dep in otool_rpath_deps(entry):
                if (lib_dir / dep).exists() or (lib_dir / dep).is_symlink():
                    queue.append(dep)
    for entry in list(lib_dir.iterdir()):
        if entry.name not in keep:
            entry.unlink()

    loaded = ctypes.CDLL(str(dylib_path))
    if not hasattr(loaded, "clang_createIndex"):
        raise RuntimeError(f"{dylib_path} does not export clang_createIndex")
    write_marker(target, LIBCLANG_VERSION)
    print(f"libclang -> {target}")
    return dylib_path


def fetch_libclang() -> Path:
    if HOST_IS_MACOS:
        return fetch_libclang_macos()
    if not HOST_IS_WINDOWS:
        return fetch_libclang_linux()
    target = PREBUILT_DIR / "libclang"
    dll_path = target / "bin" / "libclang.dll"
    license_path = target / "LICENSE.TXT"
    py_cindex = target / "python" / "clang" / "cindex.py"
    if (
        is_current(target, LIBCLANG_VERSION)
        and dll_path.is_file()
        and file_digest(dll_path, "sha256") == LIBCLANG_WIN_DLL_SHA256
        and license_path.is_file()
        and py_cindex.is_file()
    ):
        _assert_win_libclang_valid(dll_path)
        print(f"libclang {LIBCLANG_VERSION} already fetched. Skipping")
        return dll_path
    print(f"fetching libclang {LIBCLANG_VERSION} (Windows x64)")
    prefix = f"{LIBCLANG_WIN_ARCHIVE}/"
    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        need_dll = not (dll_path.is_file() and file_digest(dll_path, "sha256") == LIBCLANG_WIN_DLL_SHA256)
        if need_dll:
            archive = tmp / f"{LIBCLANG_WIN_ARCHIVE}.tar.xz"
            download_verified(LIBCLANG_WIN_URL, LIBCLANG_WIN_SHA256, archive)
            if target.exists():
                shutil.rmtree(target)
            (target / "bin").mkdir(parents=True, exist_ok=True)
            with tarfile.open(archive, mode="r|xz") as tar:
                for member in tar:
                    if not member.isfile():
                        continue
                    name = member.name[2:] if member.name.startswith("./") else member.name
                    rel = name[len(prefix):] if name.startswith(prefix) else name
                    if rel == "bin/libclang.dll":
                        dll_path.write_bytes(tar.extractfile(member).read())
                        break
        else:
            (target / "bin").mkdir(parents=True, exist_ok=True)
        if not (license_path.is_file() and file_digest(license_path, "sha256") == LLVM_LICENSE_SHA256):
            lic_tmp = tmp / "LICENSE.TXT"
            download_verified(LLVM_LICENSE_URL, LLVM_LICENSE_SHA256, lic_tmp)
            shutil.copyfile(lic_tmp, license_path)
        _ensure_libclang_python_bindings(target, tmp)
    if not dll_path.is_file() or file_digest(dll_path, "sha256") != LIBCLANG_WIN_DLL_SHA256:
        raise RuntimeError(f"bin/libclang.dll missing or SHA-256 mismatch in {LIBCLANG_WIN_ARCHIVE}.tar.xz")
    if not license_path.is_file():
        raise RuntimeError("LICENSE.TXT missing for libclang")
    _assert_win_libclang_valid(dll_path)
    write_marker(target, LIBCLANG_VERSION)
    print(f"libclang -> {target}")
    return dll_path


def fetch_debian_sources(dest_dir: Path) -> None:
    dest_dir.mkdir(parents=True, exist_ok=True)
    for rel_url, sha256 in linux_pack.GLIBC_SOURCE_FILES + linux_pack.GCC_SOURCE_FILES:
        name = Path(rel_url).name
        out = dest_dir / name
        if out.is_file() and file_digest(out, "sha256") == sha256:
            print(f"  {name} already verified")
            continue
        download_verified(f"{linux_pack.DEBIAN_URL}/{rel_url}", sha256, out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lavapipe", action="store_true", help="also fetch the CI software Vulkan driver + loader")
    parser.add_argument("--skip-dxc", action="store_true", help="skip the DXC fetch")
    parser.add_argument("--toolchain", action="store_true", help="also fetch llvm-mingw/cmake/ninja (what the SDK bundles)")
    parser.add_argument("--linux", action="store_true", help="also build the Linux target pack (sysroot + C++ runtime). Needs --toolchain once")
    parser.add_argument("--debian-sources", type=Path,
                        help="download SHA-verified glibc and gcc-10 corresponding source packages into this directory")
    parser.add_argument("--dotnet", action="store_true", help="also fetch the pinned .NET SDK (C# scripting)")
    parser.add_argument("--dotnet-packs", action="store_true",
                        help="also restore the pinned NativeAOT packages (C# players then build offline). Implies --dotnet")
    parser.add_argument("--android", action="store_true",
                        help="also fetch the Android tools + build the Android target pack. Needs --toolchain once")
    parser.add_argument("--android-test", action="store_true",
                        help="also fetch the Android emulator + its system images (for suite runs in a checkout/CI)")
    parser.add_argument("--android-gradle", action="store_true",
                        help="also fetch Gradle for the Gradle build's artifact test (fetched by an editor at its 1st Gradle build)")
    parser.add_argument("--accept-android-sdk-license", action="store_true",
                        help=f"you read + accept the Android SDK license ({ANDROID_LICENSE_URL})")
    parser.add_argument("--web", action="store_true",
                        help="also fetch the Web tools (Emscripten, Node.js, Tint, Dawn's WebGPU bindings + Python on Windows)")
    parser.add_argument("--web-test", action="store_true", help="also fetch Chrome for Testing (for suite runs in a checkout/CI)")
    parser.add_argument("--jobs", type=int, help="compile jobs for the Android target pack (1/2 of the cores if omitted)")
    parser.add_argument("--libclang", action="store_true", help="also fetch libclang (C++ header binding generator and naming lint)")
    parser.add_argument("--archives", type=Path, help="keep downloaded archives in this directory and reuse them")
    args = parser.parse_args()

    if (args.android or args.android_test) and not args.accept_android_sdk_license:
        print(f"Android SDK license was not accepted. Read {ANDROID_LICENSE_URL}, then pass --accept-android-sdk-license.")
        return 1

    global ARCHIVES_DIR
    if args.archives:
        ARCHIVES_DIR = args.archives.resolve()
        ARCHIVES_DIR.mkdir(parents=True, exist_ok=True)

    if args.debian_sources:
        fetch_debian_sources(args.debian_sources.resolve())
        return 0

    PREBUILT_DIR.mkdir(parents=True, exist_ok=True)
    if not args.skip_dxc:
        fetch_dxc()
    if args.lavapipe:
        if HOST_IS_WINDOWS:
            fetch_lavapipe()
            fetch_vulkan_runtime()
        else:
            print("lavapipe comes with the distribution's Mesa Vulkan drivers. Skipping")
    if args.toolchain:
        if HOST_IS_WINDOWS:
            fetch_toolchain()
            fetch_cmake()
            fetch_ninja()
        elif HOST_IS_MACOS:
            fetch_toolchain_macos()
            fetch_cmake_macos()
            fetch_ninja_macos()
        else:
            fetch_toolchain_linux()
            fetch_cmake_linux()
            fetch_ninja_linux()
    if args.linux or (args.toolchain and not HOST_IS_WINDOWS and not HOST_IS_MACOS):
        fetch_linux_pack()
    if args.dotnet or args.dotnet_packs:
        fetch_dotnet()
    if args.dotnet_packs:
        fetch_dotnet_packs()
    if args.android:
        fetch_android(args.jobs)
    if args.android_test:
        fetch_android_test()
    if args.android_gradle:
        fetch_android_gradle()
    if args.web:
        fetch_web()
        if DOTNET_PIN_PATH.is_file():
            fetch_dotnet_wasm_packs()
    if args.web_test:
        fetch_web_test()
    if args.libclang or args.dotnet or args.dotnet_packs:
        fetch_libclang()
    return 0


if __name__ == "__main__":
    sys.exit(main())

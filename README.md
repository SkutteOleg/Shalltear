# Shalltear (Fork)

[![CI](https://img.shields.io/github/actions/workflow/status/SkutteOleg/Shalltear/ci.yml?branch=main&style=for-the-badge&logo=githubactions&label=CI)](https://github.com/SkutteOleg/Shalltear/actions/workflows/ci.yml)
[![GitHub Releases](https://img.shields.io/github/v/release/SkutteOleg/Shalltear?style=for-the-badge&logo=github&label=Releases)](https://github.com/SkutteOleg/Shalltear/releases)
[![Upstream Ko-fi](https://img.shields.io/badge/Support%20Upstream%20on%20Ko--fi-FF5E5B?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/mewiof)

A C++ and C# game engine fork of [mewiof/Shalltear](https://github.com/mewiof/Shalltear).

It's in active development. Things may (!) change and break.

[Download (GitHub Releases)](https://github.com/SkutteOleg/Shalltear/releases) · [Fork Issues](https://github.com/SkutteOleg/Shalltear/issues) · [Upstream Repo](https://github.com/mewiof/Shalltear) · [Upstream Discord](https://discord.gg/tYFstqd7jE)

![Shalltear editor](.github/screenshot.png)

## What This Fork Adds

Built cleanly on top of upstream [mewiof/Shalltear](https://github.com/mewiof/Shalltear), this fork adds:

- **Native macOS (Apple Silicon) & Metal 3 renderer:** Native **Metal 3** RHI backend (DXC → SPIRV-Cross MSL) with DisplayLink frame pacing and memoryless MSAA/depth transients, Cocoa windowing with native macOS menu bar, `⌘` shortcuts, and fullscreen notch/Dock handling, CoreCLR C# scripting, self-contained ad-hoc signed `Shalltear.app` SDK packaging, and **macOS** / **macOS Dedicated Server** build targets.
- **iOS targets (Device & Simulator):** `arm64` static iOS Device (`iphoneos`) and Simulator (`iphonesimulator`) players on Metal 3 with static NativeAOT C# scripting, Apple signing identity and provisioning profile discovery with build-time auto-matching, and interactive Simulator runs from the editor.
- **C# on Web via NativeAOT-LLVM:** Compiles C# game scripts ahead-of-time into WebAssembly directly inside the player binary (zero `.dll`/IL shipped, passes `ManagedCodeGate`) on top of upstream's WebGPU + `OffscreenCanvas` + `AudioWorklet` runtime, plus cooperative WebAssembly async/timer pumping.
- **Zero-glue C++/C# interop (`libclang`):** Bind existing C/C++ headers directly via `shalltear_add_module(... BIND_HEADERS ... BIND_NAMESPACES ...)` with zero manual wrapper code — generates `<Game>.Native` C# bindings and `UserThunks.generated.cpp` (routed through `ModuleThunkRegistry`), plus generated C++20 views (`<Class>.generated.h`) for `[Callable]` C# methods and reflected fields.
- **Single-file standalone players (`singleFile`):** Links static NativeAOT C# + static C++ runtime + embedded `Content.slpak` (`PakOverlayFooter`) into a single zero-sidecar `.exe` (Windows) or `.x86_64` binary (Linux), with embedded third-party notices (`--third-party-notices`).
- **Procedural assets & C# workflow extras:** `Asset.CreateTransient<T>()` and zero-alloc `ReadOnlySpan<T>` mesh/texture uploads, `[FormerlySerializedAs]` migration, auto-property `[Reflect]`, Roslyn class rename when renaming `.cs` assets, and camera render-pass configuration from C#.
- **Export, pacing & SDK packaging extras:** Custom `pageTemplate` folder support and `keepPreviousBuilds` pruning for Web builds, hardened Vulkan present pacing and Mailbox swapchain headroom, native Linux x64 and macOS arm64 SDK packaging (`./Build.sh sdk`), optional offline `.NET` (`--bundle-dotnet`) and Linux cross-build (`--bundle-linux`) SDK flags, and automated Windows x64, Linux x64, and macOS arm64 GitHub Releases.

## Prebuilt Downloads

Prebuilt **Windows x64** (`.zip`), **Linux x64** (`.tar.gz`), and **macOS arm64** (`.tar.gz`) Editor + SDK archives are published on [GitHub Releases](https://github.com/SkutteOleg/Shalltear/releases). Each passing CI build on `main` publishes a dedicated release (`dev-YYYYMMDD-<sha>`) marked as Latest.

- **Windows x64 SDK:** Editor + Windows, Web (WebGPU + NativeAOT-LLVM C#), Android (`arm64-v8a`, `x86_64`), and Linux x64 cross-compilation targets.
- **Linux x64 SDK:** Editor + Linux, Web (WebGPU + NativeAOT-LLVM C#), and Android (`arm64-v8a`, `x86_64`) targets.
- **macOS arm64 SDK:** Self-contained `Shalltear.app` Editor (Metal 3 + CoreCLR C#) + macOS Player/Server, iOS Device/Simulator (`arm64`, static NativeAOT C#), and Web (WebGPU + NativeAOT-LLVM C#) targets.

The `.NET` SDK, Android NDK/JDK, and Emscripten Web tools are downloaded on demand by the editor when needed (keeping the SDK slim by default).

## Core Features (Upstream)

- Editor with a scene view/hierarchy/inspector/asset browser/console/profiler/etc.
- C++ and C# scripting with hot reload + play mode
- Vulkan 1.3 renderer (and WebGPU on Web) with HLSL shaders, post-processing + node-based shader editor
- GPU particle effects (also built from nodes)
- 3D physics, skeletal animation, audio, networking
- glTF/FBX/.blend import
- UI toolkit with layout, styling/docking + visual UI builder
- Building pipeline for Windows, Linux, Android, and Web

## Requirements

- Windows 10 or 11, 64-bit (or Linux / Apple Silicon macOS, see below)
- A GPU with Vulkan 1.3 drivers (Windows/Linux) or Metal 3 on Apple Silicon (macOS)
- [Git](https://git-scm.com/download/win)
- [Python 3](https://www.python.org/downloads/) (tick _**Add python.exe to PATH**_ in the installer)
- ~6 GB of free disk space

Visual Studio is not required on Windows. The engine builds with Clang only and automatically downloads its pinned toolchain (on macOS it uses Xcode's Apple Clang with fetched DXC, CMake, and Ninja).

## Building

```bat
git clone --recursive https://github.com/SkutteOleg/Shalltear.git
cd Shalltear
Build.bat
```

The first run downloads the toolchain and compiles everything (so it takes a while). Run `Build.bat` again after every `git pull`.

Then start the editor:

```bat
Build.bat run
```

### Build.bat commands

| Command | Purpose |
| --- | --- |
| `Build.bat` | Builds the editor (Debug) in `build\` |
| `Build.bat run` | Starts the editor you built |
| `Build.bat tests` | Builds, then runs the test suite |
| `Build.bat sdk` | Packages the SDK into `ShalltearSDK\` (Release, shared/static) |
| `Build.bat shell` | Opens a command prompt with the pinned toolchain on `PATH` |
| `Build.bat clean` | Deletes `build\` |

## Linux

Editor + game builds work on x86-64 Linux too (X11/XWayland). Building needs glibc 2.34+ (Ubuntu 22.04 or newer), `git` + `python3`:

```sh
git clone --recursive https://github.com/SkutteOleg/Shalltear.git
cd Shalltear
./Build.sh
./Build.sh run
```

`Build.sh` takes the same commands as `Build.bat` (including `./Build.sh sdk` to package `ShalltearSDK/` and `Dist/*.tar.gz`), and builds into `build-linux/`.

A Windows editor can build Linux games too. In `Build.bat shell`:

```bat
python Scripts\fetch_prebuilt.py --linux
cmake --preset linux-static-release
cmake --build --preset linux-static-release
```

Then pick the **Linux**/**Linux Dedicated Server** target in a build profile.

## macOS & iOS

Editor + macOS/iOS game builds work natively on Apple Silicon Macs (`arm64`, Metal 3). Building needs **macOS 14.0+**, **Xcode** (selected via `xcode-select`), `git`, and `python3`:

```sh
git clone --recursive https://github.com/SkutteOleg/Shalltear.git
cd Shalltear
./Build.sh
./Build.sh run
```

`Build.sh` takes the same commands as `Build.bat` (including `./Build.sh tests` and `./Build.sh sdk` to package self-contained `ShalltearSDK/Shalltear.app` and `Dist/*.tar.gz`), and builds into `build-macos/`. For C# scripting or packaging the SDK, fetch `.NET` and `libclang` once first (`python3 Scripts/fetch_prebuilt.py --toolchain --dotnet`).

To build **iOS** games (`iOS 17.0+`, `arm64` Device or Simulator, static NativeAOT C#), install the iOS SDK in Xcode and pick the **iOS** target in a build profile (signing identities and provisioning profiles are discovered automatically).

To build **Web** games (WebGPU + Emscripten + NativeAOT-LLVM C#) from a macOS checkout, fetch the Web tools (`python3 Scripts/fetch_prebuilt.py --toolchain --web`), build the Web static tree (`cmake --preset web-static-release && cmake --build --preset web-static-release`), and pick the **Web** target in a build profile.

## VS Code

Open the folder. If you see the blue bar at the top saying "Restricted Mode...", click "Manage", then "Trust". Accept the recommended extensions. `CMakePresets.json` and `.vscode\` are ready, so pick the **Debug (shared)** preset when CMake Tools asks. Don't select a kit. Reload the window once after the first "configure" (so clangd picks up the right compiler).

TODO: CMake Tools 1.23 (and newer) can freeze VS Code for a while after a configure. Install 1.22.28 until that's fixed (sent a pull request https://github.com/microsoft/vscode-cmake-tools/pull/5101):

```bat
code --install-extension ms-vscode.cmake-tools@1.22.28
```

Builds go A LOT faster with Windows Defender configured to skip the checkout. In an elevated PowerShell:

```powershell
Add-MpPreference -ExclusionPath "C:\path\to\Shalltear"
Add-MpPreference -ExclusionProcess clang++.exe,clang.exe,ninja.exe,lld.exe,ld.lld.exe
```

## Issues & Contributing

- For bugs or issues specific to this fork (macOS/iOS/Metal 3, Web C# NativeAOT-LLVM, `BIND_HEADERS` interop, `singleFile`, or fork releases), open an issue on [GitHub Issues](https://github.com/SkutteOleg/Shalltear/issues).
- For upstream engine feedback, bug reports, or supporting the original author, visit [mewiof/Shalltear](https://github.com/mewiof/Shalltear), the [Discord](https://discord.gg/tYFstqd7jE), or [Ko-fi](https://ko-fi.com/mewiof).

## License

MIT, see [LICENSE.txt](LICENSE.txt). Third-party code and assets keep their licenses, listed in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

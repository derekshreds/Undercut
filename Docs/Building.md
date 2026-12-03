# Building from source

[Undercut documentation](README.md) › Building from source

Undercut builds with CMake on macOS, Windows and Linux. CMake downloads JUCE 8.0.12 the first time you configure.

**On this page:** [Requirements](#requirements) · [macOS](#macos) · [Windows](#windows) · [Linux](#linux) · [Build options](#build-options) · [What the install contains](#what-the-install-contains) · [Release builds](#release-builds) · [Tests and benchmarks](#tests-and-benchmarks) · [Source layout](#source-layout)

## Requirements

- CMake 3.22 or newer, Git, and a C++17 compiler
- **macOS:** Xcode
- **Windows:** Visual Studio 2022 or 2026 with the *Desktop development with C++* workload and a Windows SDK. Visual Studio 2026 needs CMake 4.2 or newer. On Windows on Arm, also install the Arm64 C++ tools.
- **Linux:** Debian 13 or a similar distribution, with the [packages listed below](#linux)

All commands run from the repository root.

## macOS

```sh
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release
cmake --build build/macos --config Release --parallel 4 --target Undercut StudioPluginSuite TideRender UndercutUnpack
ctest --test-dir build/macos -C Release --output-on-failure
cmake --install build/macos --config Release --prefix out/macOS
```

Open `out/macOS/Undercut.app`. The build signs the app and plug-ins with a local ad hoc signature.

## Windows

Run these from a Visual Studio developer shell. Use `-A x64` on an x64 PC or `-A ARM64` on Windows on Arm, and use a fresh build directory when you change architecture. With Visual Studio 2026, use the `"Visual Studio 18 2026"` generator. [Visual Studio native Arm64 tools](https://learn.microsoft.com/en-us/visualstudio/install/visual-studio-on-arm-devices) · [Visual Studio 2026 CMake generator](https://cmake.org/cmake/help/latest/generator/Visual%20Studio%2018%202026.html)

```powershell
cmake -S . -B build/windows -G "Visual Studio 17 2022" -A x64
cmake --build build/windows --config Release --parallel 4 --target Undercut StudioPluginSuite TideRender UndercutUnpack
ctest --test-dir build/windows -C Release --output-on-failure
cmake --install build/windows --config Release --prefix out/Windows
```

Run `out/Windows/Undercut.exe`. The default audio backend is WASAPI; see [Build options](#build-options) for ASIO. Arm64 VST3 bundles use the Classic Arm64 ABI to match the Arm64 Undercut host. [VST3 bundle formats](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/Locations%2BFormat/Plugin%2BFormat.html)

## Linux

Install the compiler, audio and windowing libraries, and the virtual display the tests use:

```sh
sudo apt-get update
sudo apt-get install build-essential git cmake pkg-config ca-certificates \
  libasound2-dev libjack-jackd2-dev libcurl4-openssl-dev libssl-dev libicu-dev \
  libsecret-1-dev libfontconfig1-dev libfreetype-dev libx11-dev libxcomposite-dev \
  libxcursor-dev libxext-dev libxinerama-dev libxrandr-dev libxrender-dev xvfb xauth
```

Then build, test and install:

```sh
cmake -S . -B build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux --parallel 4 --target Undercut StudioPluginSuite TideRender UndercutUnpack
xvfb-run -a ctest --test-dir build/linux --output-on-failure
cmake --install build/linux --prefix out/Linux
```

Run `./Undercut` from `out/Linux`. The app uses libcurl and the system certificate store for HTTPS requests to the generation services, and libsecret to save API keys in the desktop keyring. If `libsecret-1-dev` is missing when you configure, Undercut builds without saved-key support.

## Build options

| Option | Effect |
| --- | --- |
| `-DJUCE_SOURCE_DIR=/path/to/JUCE` | Use an existing JUCE 8.0.12 checkout instead of downloading one. |
| `-DUNDERCUT_ENABLE_ASIO=ON` | Windows only. Adds ASIO driver support using the ASIO SDK bundled with JUCE. Read the ASIO entry in [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md) before you distribute such a build. |

The portable-project tool builds on its own, without JUCE:

```sh
cmake -S Source/Transfer -B build/transfer
cmake --build build/transfer --config Release --target UndercutUnpack
```

## What the install contains

| Folder | Contents |
| --- | --- |
| *(top level)* | `Undercut.app` on macOS, `Undercut.exe` on Windows, or `Undercut` on Linux |
| `VST3` | All 20 built-in instruments and effects as VST3 plug-ins for other hosts |
| `Tools` | **Undercut Unpack** for inspecting and extracting `.undercutpack` files, **Tide Render** for offline level riding, and on Windows **Undercut Project Files**, which adds Undercut to File Explorer's **Open with** menu |
| `Example Projects` | The packaged example projects and their listening previews |
| `Licenses` | License texts for Undercut and the third-party code, fonts and SDKs it includes |

To write the 156 factory presets as `.vstpreset` files, run the app with `--export-factory-presets "<new folder>"`.

## Release builds

Each platform builds fastest natively, so a release is split across a Mac and an x64 Windows PC. On each machine, run one script from the repository root with no options:

| Run | On | Produces |
| --- | --- | --- |
| `./build-releases.sh` | The Mac, with Docker Desktop running | The signed, notarized macOS disk image and extras zip, and the Linux arm64 tarball |
| `build-releases.bat` (double-click) | The Windows PC | The signed Windows x64 and ARM64 zips and the Linux x64 tarball |

Both read the version from `CMakeLists.txt`, run the tests, and write the packages and SHA256SUMS files to `out/release/<version>`. Collect the two folders for the GitHub release.

They call the per-platform scripts below, which you can also run on their own; the macOS and Windows packages are signed.

| Script | Run on | Produces |
| --- | --- | --- |
| `./build-mac.sh` | A Mac | `Undercut-<version>-macOS.dmg` and `-macOS-extras.zip`, a universal build for Apple silicon and Intel, signed and notarized |
| `./build-linux.sh` | A Mac with Docker Desktop, or a Linux PC | `Undercut-<version>-Linux-x64.tar.gz` and `-Linux-arm64.tar.gz` |
| `build-windows.bat` | A Windows PC | `Undercut-<version>-Windows-x64.zip` and `-Windows-ARM64.zip`, signed; add `-Linux` for the Linux x64 tarball too |

Every script accepts `--help` (`-?` on Windows) and an option to skip the tests.

### macOS signing and notarization

`build-mac.sh` signs the app, plug-ins and tools with your **Developer ID Application** certificate and the hardened runtime, notarizes them with Apple, and staples the tickets. The disk image holds just `Undercut.app` and an Applications shortcut to drag it onto; the example projects and license texts travel inside the app. The VST3 plug-ins for other hosts, the factory presets and the command-line tools go in a separate `-macOS-extras.zip`. It reads four values from a gitignored `.env.mac.local` file in the repository root. These are the same names Snacks uses, so you can copy that file:

```sh
export CSC_NAME="Your Name (TEAMID)"
export APPLE_ID="you@example.com"
export APPLE_TEAM_ID="TEAMID"
export APPLE_APP_SPECIFIC_PASSWORD="xxxx-xxxx-xxxx-xxxx"
```

Without them the script makes an ad hoc signed build that runs only on your Mac. The app's entitlements are in [Scripts/release/Undercut.entitlements](../Scripts/release/Undercut.entitlements): microphone input, and loading third-party plug-ins signed by other developers. The minimum macOS version defaults to 12.0; set `UNDERCUT_MACOS_MIN` to change it. If CMake or Ninja is missing, the script installs it with Homebrew.

### Linux in Docker

On a Mac, `build-linux.sh` builds each architecture in a Debian 13 container, so start Docker Desktop first. On Apple silicon the x64 build runs under emulation and takes hours, so build Linux x64 on the Windows PC with `build-windows.bat -Linux` instead. That runs the same container and build script through Docker Desktop for Windows, and installs Docker Desktop with winget if it's missing. Docker Desktop's default 4 GB of memory limits the build to two parallel jobs; giving it 8 GB or more in **Settings → Resources** speeds things up. On a Linux PC the script builds that PC's architecture directly, using the packages listed under [Linux](#linux).

### Windows tools and signing

Double-click `build-windows.bat`, or run it from a terminal with options such as `-Arch x64` or `-SkipTests`. It installs anything missing with winget: Git, CMake, and Visual Studio 2022 Build Tools with the x64 and ARM64 C++ tools. Windows asks for permission during those installs.

Every executable and plug-in is Authenticode-signed. The script uses `signing\undercut-signing.pfx`, with its password in `signing\password.txt`, if you add one. Otherwise it uses the code-signing certificate for "CN=Derek Morris" in your Windows certificate store, and creates a self-signed one there, valid for five years, the first time. The public certificate is saved next to the zips as `Undercut-signing-certificate.cer`. A self-signed signature names the publisher, but other PCs don't trust it automatically. Keep the repository at a short path such as `C:\src\Undercut` to stay clear of Windows path-length limits.

## Tests and benchmarks

`ctest` runs two suites. **StudioRoundTrip** is the app's self-test: audio rendering, project relocation, MIDI interchange, automation and DSP checks. **StudioVST3RoundTrip** repeats it with the freshly built plug-ins loaded as external VST3s.

[Scripts/benchmarks](../Scripts/benchmarks/README.md) holds the offline comparisons, including the Surge XT, Apple limiter and Apple MatrixReverb references and the EBU loudness tests. Each folder explains how to build and run its tool. Measurements describe behavior under their stated conditions; a saved blind trial records a listener's preference.

The other scripts in [Scripts](../Scripts) check an installed build before release:

| Script | What it checks |
| --- | --- |
| `verify_packaged_examples.py` | Every installed example matches `SHA256SUMS`, unpacks and opens |
| `render_example.py`, `render_house_examples.py` | Creates the example sessions and verifies their masters, sections and stems |
| `validate_vst3.py`, `validate_pluginval.py` | Runs Steinberg's validator or Tracktion's pluginval against the installed VST3s |
| `verify_windows_package.py` | Windows executable types and CPU architecture |
| `verify_linux_package.py`, `verify_linux_https.py`, `verify_linux_keyring.sh`, `verify_linux_desktop.sh` | Linux binary architecture, HTTPS, saved keys and the desktop window under Xvfb |

## Source layout

| Directory | Contents |
| --- | --- |
| `Source/AI` | Google and Stability AI requests, secure key storage, take audio and request receipts |
| `Source/Model` | Project format, atomic saves, media collection, the example projects, MIDI interchange |
| `Source/Engine` | Devices and transport, recording, VST3 hosting, track processing and offline export |
| `Source/UI` | Arrangement, piano roll, mixer, device rack and application controls |
| `Source/Transfer` | The portable `.undercutpack` format, built independently of JUCE |
| `Source/Tools` | Undercut Unpack, Tide Render and the Windows project-file helper |
| `Plugins` | The instrument and effect processors, their editors and VST3 entry points |
| `Assets` | Fonts, cover artwork, logos and the example projects installed with the app |
| `Tests` | The self-test suites run by `ctest` |
| `Scripts` | Release checks and offline benchmarks |

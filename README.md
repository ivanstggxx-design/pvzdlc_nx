<div align="center">

<img src="icons/mixed-bag-android.svg" alt="Mixed Bag Android" width="180">

# Plants vs. Zombies: Mixed Bag — Android Port

**Community Android adaptation · ARM64 · Touch controls · OpenGL ES**

[![Android](https://img.shields.io/badge/Android-10%2B-3DDC84?style=for-the-badge&logo=android&logoColor=white)](#requirements)
[![Architecture](https://img.shields.io/badge/CPU-ARM64-blue?style=for-the-badge)](#requirements)
[![Build](https://img.shields.io/badge/Build-GitHub_Actions-2088FF?style=for-the-badge&logo=githubactions&logoColor=white)](https://github.com/ivanstggxx-design/pvzdlc_nx/actions/workflows/android-runtime-check.yml)

*A separate Android-focused branch for playing Plants vs. Zombies: Mixed Bag on compatible devices.*

</div>

---

## About

This repository branch adapts **Plants vs. Zombies: Mixed Bag** for Android. It uses the project's native recompilation/runtime approach with SDL2 and OpenGL ES rather than running the Windows game inside a conventional emulator.

The Android port includes:

- ARM64 Android application and native game runtime.
- Touch-oriented setup and gameplay flow.
- Android on-screen text input forwarded to the game's Windows-compatible message layer.
- Import of the user's own patched Mixed Bag executable and `main.pak`.
- GitHub Actions build pipeline for producing a signed APK.

This is an unofficial community project. It is not affiliated with or endorsed by PopCap Games, Electronic Arts, or the Mixed Bag/DLC creators.

## Status

<sub>Current project state: community-tested beta</sub>

The app has been launched and tested on a **Xiaomi Pad 6S Pro (Snapdragon 8 Gen 2 / Adreno 740)**. The game reached its user-creation screen, and text entry through the Android keyboard was confirmed working.

A successful launch on one device does not guarantee compatibility with every Android device or every game build. Other devices, Android versions, graphics drivers, and game content may behave differently.

## Download

APK builds are published as GitHub Actions artifacts:

**[Open Android builds](https://github.com/ivanstggxx-design/pvzdlc_nx/actions/workflows/android-runtime-check.yml)**

1. Open the latest successful workflow run.
2. Scroll to **Artifacts**.
3. Download `PvZ-Mixed-Bag-Android-Beta-2.5.3`.
4. Extract the ZIP and install the APK on an ARM64 Android device.

Artifacts are temporary and may expire. Check the run's status and date before downloading. Only install builds from this repository that you trust.

## Requirements

- Android 10 or newer.
- 64-bit ARM device (`arm64-v8a`).
- OpenGL ES 3.0 support.
- Your own legally obtained Plants vs. Zombies game files and the appropriate Mixed Bag patch/content.

**Game data is not included.** The setup screen asks you to provide the patched 32-bit Mixed Bag executable and its matching `main.pak`. Use files from the same game/patch package; mixing versions can prevent the game from starting.

## Installation and first launch

1. Download and extract the APK artifact from a successful Actions run.
2. Install the APK. Android may ask you to allow installation from the app used to open the file.
3. Start **Plants vs. Zombies: Mixed Bag**.
4. In the setup screen, select your own patched Mixed Bag executable.
5. Select the matching `main.pak` file and let the app copy and validate the game data.
6. Launch the game after setup completes.

Keep your original game files safe. Do not delete the source files until the app has completed setup and you have confirmed the game starts.

## Build from source

The Android build is automated by [`.github/workflows/android-runtime-check.yml`](.github/workflows/android-runtime-check.yml).

The workflow:

- Installs Android NDK r27d, SDK build tools, and SDL2.
- Downloads the private game executable from a repository Actions secret and verifies its SHA-256.
- Generates the Mixed Bag game C sources on the temporary runner.
- Compiles the Android runtime and packages a signed ARM64 APK.
- Uploads the APK as a short-lived Actions artifact.

The proprietary executable, generated game sources, and `main.pak` are not committed to this repository. The build requires the repository owner to configure `PVZ_EXE_URL` and `PVZ_EXE_SHA256` Actions secrets; these values must never be placed in public source files.

For a local build, see [`tools/build_android.sh`](tools/build_android.sh) and the Android-related targets in [`recomp/Makefile`](recomp/Makefile). A local environment needs Android SDK/NDK, Java, SDL2 2.32.10, ImageMagick, and the generated Mixed Bag game sources.

## Project structure

| Path | Purpose |
| --- | --- |
| `android/` | Android manifest and Java activities |
| `recomp/host/` | SDL2 platform layer and Android host integration |
| `recomp/runtime/` | Windows API compatibility/runtime layer |
| `tools/build_android.sh` | APK packaging and signing |
| `.github/workflows/` | Automated Android build |

## Credits and acknowledgements

- **Plants vs. Zombies** — PopCap Games / Electronic Arts.
- **Plants vs. Zombies: Mixed Bag** — the Mixed Bag creators and contributors.
- **Original recompilation / multi-platform port foundation** — [aks796's pvzdlc_nx](https://github.com/aks796/pvzdlc_nx).
- **Android adaptation, integration, and device testing** — this repository's contributors.
- Third-party libraries and their notices are listed in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

All game names and trademarks belong to their respective owners. This project distributes no proprietary game executable or game asset pack.

## Disclaimer and license

This is an unofficial fan-made technical project, provided as-is, with no warranty. You must provide game content that you are legally entitled to use. The port's source code is distributed under the license in [`LICENSE`](LICENSE), subject to the notices and licenses of third-party components. Game content and trademarks remain the property of their respective owners.

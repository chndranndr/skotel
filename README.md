# Skotel

**Live-code music on your Android tablet, offline.**

Write a rhythm, press Play, and reshape it while it runs. Skotel brings
Strudel's language and editor to Android, with a native audio engine built
for music that keeps playing beyond the editor.

## About the project

Skotel is for Strudel users who want to make music directly on a tablet
without relying on a browser session or an internet connection. Its goal is
to preserve the familiar Strudel workflow: write patterns, hear the result,
and update the code as the music evolves.

The app combines the original Strudel editor in a local WebView, Strudel JS
running in QuickJS-NG, and C++ audio through AAudio. Evaluation and playback
run independently of the editor so music can continue in the background or
while the screen is locked.

The project is open source and targets Android tablets, with the Samsung
Galaxy Tab S8 Wi-Fi (SM-X700) as the primary acceptance device. The
[product requirements](docs/PRD.md) define the intended scope; the
[architecture decisions](docs/adr/0002-strudel-js-with-native-cpp-audio.md)
explain the language and audio boundary.

## Getting started

### Prerequisites

The supported build workflow uses PowerShell on Windows. Install:

- Node.js 18 or newer and npm.
- JDK 21.
- Android SDK 36, NDK `27.1.12297006`, and Android CMake `3.22.1`.
- Visual Studio C++ Build Tools with CMake support for the native host checks.

Set `JAVA_HOME` and `ANDROID_HOME` (or `ANDROID_SDK_ROOT`) to your local
installations. Ensure Android SDK platform-tools are on `PATH` for `adb`.
The pinned Strudel and QuickJS sources are Git submodules. After cloning, fetch
them before building:

```powershell
git submodule update --init --recursive
```

The source tree must include `vendor/strudel`, `vendor/quickjs`, and the web
lockfile. Use the included Gradle wrapper.

### Build and install

From the project root, build the debug APK:

```powershell
./scripts/build.ps1
```

The script installs the locked web dependencies, builds the editor/runtime,
runs the web and native host checks, and packages the Android app. The APK is
written to `android/app/build/outputs/apk/debug/app-debug.apk`.

Connect a test tablet with USB debugging enabled, or start an Android emulator.
List the devices, select the intended serial, confirm its model, and install:

```powershell
adb devices -l
$deviceSerial = Read-Host "Enter the target serial shown above"
adb -s $deviceSerial shell getprop ro.product.model
adb -s $deviceSerial install -r android/app/build/outputs/apk/debug/app-debug.apk
```

### Make your first pattern

Open Skotel and enter this rhythm using the bundled Garden samples:

```javascript
setcps(1)
$: s("bd sd hh sd").gain(0.3)
```

Press **Play** to start. Edit the pattern and press **Update** to apply it
while keeping the musical position. **Pause** holds that position; pressing
Play evaluates the current draft and resumes if it succeeds. An invalid
Update shows an error and preserves the last successfully activated code.

The installed app runs offline. Building it initially requires access to
package repositories for dependencies.

## Disclaimer

Skotel is an experimental integration prototype. It does not yet support
all music features in the pinned Strudel reference or meet the full MVP
requirements. Existing Strudel compositions may use features or samples
that are unavailable in this build.

For build status, recorded verification, device evidence, source pins, and
known limitations, see [Build status and verification](docs/BUILD-STATUS.md).
See [Feature coverage](docs/FEATURE-COVERAGE.md) for compatibility details
and [Sample availability](docs/M2-OPTIONAL-SAMPLE-ASSETS.md) for bundled and
optional banks.

## Contributing

Contributions to Android workflows, Strudel compatibility, native audio,
documentation, and reproducible bug reports are welcome. Start with the
[roadmap](docs/ROADMAP.md), [product requirements](docs/PRD.md), and
[contributor guidance](AGENTS.md) to understand the scope and code boundaries.
Use the [build and verification guide](docs/BUILD-STATUS.md#build-and-verification)
for checks appropriate to your change.

For a bug report, include a minimal Strudel example, expected and actual
behavior, device model, Android version, and the build you tested. For a
music feature, compare behavior with the pinned Strudel reference and retain
source and asset attribution.

## License and acknowledgements

Skotel is licensed under [AGPL-3.0](LICENSE). It builds on Strudel's language
and editor, QuickJS-NG, and Mot4i's Garden samples. Dependencies and sample
assets retain their respective licenses and notices, including the
[Garden attribution](android/app/src/main/assets/samples/garden/NOTICE.txt).
Pinned sources are listed in the
[source and license record](docs/BUILD-STATUS.md#sources-and-licenses).

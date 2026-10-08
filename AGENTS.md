# Skotel agent guide

Skotel is an offline Android live-coding music app: Strudel JS language/patterns,
the original Strudel editor in a local WebView, and C++ audio through AAudio.
The current build is an integration prototype. Full MVP acceptance requires
every in-scope music feature in the pinned Strudel snapshot; minor sound
differences are acceptable, missing features are not.

## Read the relevant project documents first

- [README](README.md): project introduction, quick start, contribution, and license.
- [Build status and verification](docs/BUILD-STATUS.md): source pins, build procedures, recorded evidence, and prototype limits.
- [PRD](docs/PRD.md): requirements, state transitions, and acceptance criteria.
- [Roadmap](docs/ROADMAP.md): milestones, dependencies, and execution priorities.
- [Product constraints](docs/PRODUCT-CONSTRAINTS.md) and [glossary](GLOSSARY.md): agreed scope and terminology.
- [Feature coverage](docs/FEATURE-COVERAGE.md): JS coverage and remaining gaps.
- Architecture decisions: [compatibility](docs/adr/0001-preserve-strudel-music-compatibility.md) and [JS/C++ boundary](docs/adr/0002-strudel-js-with-native-cpp-audio.md).

Use documents for requirements and inspect code for actual behavior. Resolve
discrepancies explicitly; do not silently weaken requirements to match a prototype.

## Code map and boundaries

| Path | Responsibility |
| --- | --- |
| `web/src/`, `web/build.mjs`, `web/check.mjs` | Original-editor integration, headless Strudel adapter, bundling, and Node checks |
| `native/include/`, `native/src/` | QuickJS worker, event scheduling, C++ rendering, AAudio, JNI, and `host_check.cpp` |
| `android/app/src/main/` | Java service, local WebView bridge, persistence, permissions, and audio focus |
| `android/app/src/androidTest/` | `SmokeInstrumentation` lifecycle/playback scenario |
| `scripts/build.ps1` | Existing Windows build and verification entry point |
| `vendor/strudel`, `vendor/quickjs` | Pinned upstream sources; inspect instead of reinventing behavior |


## Coding delegation

- Delegate implementation and code fixes to subagents.
- The coordinating agent handles planning, documentation, review, integration, and verification.

## Setup and commands

Use PowerShell on Windows, with `JAVA_HOME` and `ANDROID_HOME` (or
`ANDROID_SDK_ROOT`) pointing to installed tools. Requirements: Node/npm,
JDK 21, SDK 36, NDK `27.1.12297006`, Android CMake `3.22.1`, and a host C++
toolchain. Use the existing Gradle wrapper and lockfile. Keep machine paths out
of source. Initialize the pinned Strudel and QuickJS submodules with
`git submodule update --init --recursive` before building. Commands below run
from the project root unless noted.

| Purpose | Command |
| --- | --- |
| Install locked web dependencies | `npm.cmd --prefix web ci` |
| Rebuild web assets | `npm.cmd --prefix web run build` |
| Check the fresh JS bundle | `npm.cmd --prefix web run check` |
| Rebuild/check web and native host | `./scripts/build.ps1 -SkipApk` |
| Full web, host, and APK build | `./scripts/build.ps1` |
| Android-only APK build | From `android/`: `./gradlew.bat :app:assembleDebug` |
| Connected emulator smoke test | `./scripts/build.ps1 -RunInstrumentation` |

Host checks use Release; Android debug APKs use native RelWithDebInfo. Keep
these optimized profiles: unoptimized QuickJS frames previously exceeded the
bounded JS stack. Investigate failures instead of disabling limits to pass tests.
Rebuild `web/dist` before packaging changed web code with an Android-only build.
Outputs: `build/proof.wav` and `android/app/build/outputs/apk/debug/app-debug.apk`.

## Verification and device safety

| Change | Required evidence |
| --- | --- |
| Documentation/instructions | Verify local links, commands, and consistency with requirements; no app rebuild needed |
| JS runtime/events | Rebuild web, run Node checks and native host checks against the fresh bundle |
| Native/JNI/audio | Run native host checks, build APKs for both configured ABIs, and verify affected Android behavior |
| Editor/Android lifecycle | Build APK; exercise the affected UI or emulator smoke scenario, including relevant failure paths |
| New music feature | Compare events/parameters/timing and representative audio with the pinned Strudel reference |

The smoke test overwrites draft/active state and stops playback; Gradle connected
tests may uninstall the app. Use a disposable emulator. Never run destructive
tests, `pm clear`, or uninstall on the user's tablet without explicit authorization
for data loss. For an authorized install, select the requested target with
`adb -s <serial>` and use `install -r`; verify model and installation result.
Never store wireless pairing codes or temporary device addresses in project files.

Target-device acceptance is SM-X700. Distinguish host, emulator, user-reported
sound, and measured physical-device results. A passing build does not prove
audio quality, latency, background endurance, or full Strudel compatibility.

Test behaviour not implementation
Follow TDD methodology

## Working conventions and completion

- Follow existing ES-module JS, Java, and C++17 conventions. Reuse upstream code, standard libraries, platform APIs, and existing checks before adding dependencies or frameworks.
- Fix the shared cause; leave a small runnable regression for nontrivial logic in the existing checks. Do not add speculative abstractions or unrelated refactors.
- Change sources, not generated `web/dist`, build outputs, `.cxx`, or caches. Do not edit vendor snapshots or update pins unless the task requires it; retain licenses and provenance.
- Preserve unrelated edits and local work. Do not initialize Git, stage, commit, push, create PRs, or publish unless requested.
- Keep planning/instruction documents in English. Record implementation gaps and update linked docs when behavior changes; do not copy full specifications into this file.
- Report what changed, checks actually run, outcomes, and remaining blockers. A skipped check or an agent's completion message is not passing evidence.
- Claim a milestone complete only when its PRD/roadmap gate is satisfied. Keep this guide concise; add guidance for demonstrated recurring friction and link deeper details.

# Build status and verification

Recorded evidence through 9 October 2026.

Skotel is an integration prototype, not the full MVP. M1 foundations and M2's
validated Garden-only default package are complete under their agreed scopes;
full Strudel music compatibility remains open.

This document preserves the implementation details, build instructions,
verification results, and limitations previously kept in the root README.
The results below describe recorded runs; moving them here does not constitute
a new verification run. Older task-specific APK hashes identify historical
builds. Use the [M2 baseline](M2-BASELINE.md) for the latest accepted M2 build,
and the [roadmap](ROADMAP.md) for milestone status.

Return to the [README](../README.md) for the project introduction and quick start.
Unless a link says otherwise, command and artifact paths are relative to the
project root. Generated logs, reports, and captures under `build/` and
`android/app/build/` are local evidence and may be absent from a source-only copy.

## Implemented prototype features

- Strudel's CodeMirror editor from the upstream snapshot, bundled locally in a WebView.
- Play, Update, Pause, and editor shortcuts; no Web Audio output.
- Code evaluation and pattern queries in a C++ worker, independent of the editor
  lifecycle and audio callback. Each Update uses an isolated candidate runtime.
- Basic `sine`, `sawtooth`, `square`, and `triangle` synths, with `note`, `freq`,
  and `gain`. Mini notation, pattern transformations, and tonal functions use Strudel JS.
- The validated Garden sampler bank (`bd`, `sd`, `hh`), sample registration and aliases, bounded async loading, and WAV/MP3 local-bank imports. See the [M2 baseline](M2-BASELINE.md) for the tested scope and import limits.
- Draft and active code stored separately. A failed Update preserves the active
  code; Pause freezes musical position, and Play evaluates the draft before resuming.
- A foreground service, audio focus, notification playback, and a wake lock
  during playback. Notification Play now evaluates the saved draft through the
  same path; valid/invalid draft scenarios passed on the disposable AVD.
  Destroying the Activity does not stop the service.

Example for testing the prototype:

```javascript
setcps(1)
$: note("c3 [e3 g3] c4").s("sine").gain(0.2)
```

## Build and verification

Requirements: Node.js 18 or newer/npm, JDK 21, Android SDK 36, NDK `27.1.12297006`, CMake
`3.22.1` for Android, and a host C++ toolchain. On Windows, use Visual Studio
C++ Build Tools. Set `JAVA_HOME` and `ANDROID_HOME` (or `ANDROID_SDK_ROOT`)
to your local installations.

```powershell
./scripts/build.ps1
```

The script builds the web bundle, runs language checks, builds and runs
`skotel_check` with the actual QuickJS runtime, generates `build/proof.wav`,
then builds the debug APK. The native host build uses Release; the native
Android build uses RelWithDebInfo for optimization, while the APK remains a
debug build that can be installed for testing.

APK: `android/app/build/outputs/apk/debug/app-debug.apk`.

Install on the explicitly selected test device. Use the exact serial shown by
`adb devices -l`; do not omit `-s` when more than one device is connected:

```powershell
adb -s emulator-5554 install -r android/app/build/outputs/apk/debug/app-debug.apk
```

The serial above is an emulator example; replace it with the intended target
and verify its model before installation.

Instrumentation overwrites draft/active state and stops playback; Gradle
connected tests may uninstall the app. Use a disposable emulator. Do not run
destructive tests on a personal device without explicit authorization for
data loss.

With exactly one disposable AVD online and no physical devices connected (the
script refuses connected instrumentation when a physical or multiple targets
are online):

```powershell
./scripts/build.ps1 -SkipWeb -RunInstrumentation
```

Use `-SkipWeb` only when `web/dist` has already been rebuilt from the current
sources. Omit it to rebuild and check the web bundle before packaging.
For host and web checks without an APK, use `./scripts/build.ps1 -SkipApk`.

Instrumentation checks successful and failed Updates, active-code persistence,
failed Updates during playback, audio focus and wake locks, pause/resume, and
whether the service keeps running after the Activity closes. Recorded SM-X700
checks include controls, the software keyboard, notification Play, clock/load
checks, Updates, and locked-screen sessions. Detailed measurements and their
limits are in the [M1 baseline](M1-BASELINE.md). The simplified plan reuses
this evidence; it does not require repeating long sessions for M1.

M1 baseline verification results through October 3, 2026:

| Check | Result |
| --- | --- |
| Strudel bundle on Node | Recorded 11 pinned-reference cases across 21 windows passed; sampler/SoundFont/effect control events are event evidence, not native rendering proof. |
| QuickJS-NG + C++ audio on Windows Release | Recorded 123/123 host checks and five repeat runs passed for the tested subset. The earlier isolated admission failure and workload limits remain recorded in the baseline. |
| APK builds for arm64-v8a and x86_64 | Both ABIs built; the installed SM-X700 APK hash-matched the build. |
| Instrumentation on an Android 14/API 34 tablet emulator | Smoke scenario passed 1/1, including pending-candidate focus-loss handling from another request in Skotel's package context. Cross-app/headphone behavior is not yet physically verified. |
| Editor buttons on the emulator | Play, Update, Pause passed; on-screen keyboard appeared |
| Emulator screen turned off, then awakened | Playback stayed active and the cycle advanced; brief 8-second test |
| Physical Samsung SM-X700 | Recorded touch/keyboard/notification workflows, invalid-Update preservation, a 100-update burst, clock sweeps, and locked-screen runs passed their reported checks. The latest brief lock check outlasted the seven-second scheduling runway with zero xruns/errors; the user confirmed locked playback was audible. Update p95 was 271 ms; this is processing time, not acoustic latency or an agreed numeric gate. See the baseline for workload/resource details and remaining physical-route tests. |

Build/host logs are available in `build/verification.txt`; the Android report is in
`android/app/build/reports/androidTests/connected/debug/index.html`.
Editor and keyboard screenshots are available in `build/editor-proof.png` and
`build/editor-keyboard.png`. Emulator checks ran without speaker output;
PCM output was verified on the host, but device sound quality has not been assessed.

### M2 sampler evidence (5–9 October 2026)

M2 is complete under the user-approved default-package scope. Current evidence,
import limits, and optional sample policy are consolidated in the
[M2 baseline](M2-BASELINE.md) and
[optional sample asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md).

| Check | Result |
| --- | --- |
| Pinned Garden event reference | REF-08 captured 12 cases across 22 query windows for the unchanged `s("bd sd hh sd")` pattern. REF-09/10 add patterned selection, bank/variant, pitch, rate/reverse, unit, and region cases; the fresh web check passes all 14 cases across 24 windows. |
| T03 C++ host versus browser audio | The first 2 seconds compare at zero-frame lag and 0.999845 correlation. WAVs: `build/m2/t03/garden-native.wav` and unique browser reports under `build/m2/t03/garden-audio/`. T03 has no sampler ADSR yet; T05 owns envelope behavior. |
| T04 C++ host versus browser audio | `build/m2/t04/garden-native.wav` and the pinned-browser PCM compare at zero-frame lag with correlation 0.999759 and normalized RMS error 0.021947. After the first 1 ms, correlation is 0.999816 and normalized RMS error 0.019209. Browser WAV: stereo 48 kHz PCM16, 96,000 frames, SHA-256 `e6bdf31214ae14966faf2b38743bfd4df2644645daf13cfb85485aaaa9fea3ae`; capture report is under `build/m2/t04/garden-audio/`. |
| T05 C++ host versus browser audio | The fresh Garden renders compare at zero-frame lag: correlation 0.9999999992, normalized RMS error 0.000042635, and maximum absolute error 0.000030518. Browser WAV SHA-256: `e1c3fcb20921bad2dec374ae197887f59cb5f7709beddac2aa077e5a439550ef`; native WAV SHA-256: `3004f1ea4562110cb32fc30dd22dccd6e909018582e2fbd60edf29114ff87aff`. Both are stereo 48 kHz PCM16, 96,000 frames. |
| T05 Garden host checks | The T05 implementation run passed 217/217 checks. Windows skipped the symlink-escape check because it denied symlink creation. This is historical T05-slice evidence. |
| Fresh integrated checks | The fresh web check passed 14 reference cases plus 10 T05 event cases. The Release host passed 248/248 checks; focused catalog/loader checks passed 40/40. Both arm64-v8a and x86_64 APKs built. Windows skipped the symlink-escape check because it denied symlink creation. |
| Android path | On 6 October, `SmokeInstrumentation` passed on the physical SM-X700 (Android 16/API 36) using `setcps(1);s("bd").speed(-1).begin(0.5).end(1)` as `goodSource`; installed and local APK hashes matched. This verifies logical Update/Play/recovery, not PCM capture or audible output. The test overwrote Skotel draft/active state and stopped playback (authorized). On 7 October, the fixed app APK (`2A26F2403406E136CD103ECEE387EB4D9B1CCB45228EF0E4708AB14F67856E9C`) passed Play/status parsing. Two approved runs initially failed at deferred `sampler` candidate replacement (`.slow(8)`, then `.slow(12)` at cycle 4.12). Luna moved the invalid event to `.slow(18)`; the exact authorized rerun passed `SmokeInstrumentation` 1/1 on SM-X700 (Android 16/API 36), with installed app/test APK hashes matching local (`2A26F2403406E136CD103ECEE387EB4D9B1CCB45228EF0E4708AB14F67856E9C` / `1AEF0287E2CB2956F449A23734C74A22F74A7B55F6E3F725101282E0F8E5EA75`). `goodSource` was `setcps(2);s("bd").loop(1).loopBegin(0.25).loopEnd(0.75).duration(0.5).clip(0.5).attack(0.02).decay(0.1).sustain(0.4).release(0.3).gain(1.25).velocity(0.5).cut(2).nudge(-0.01)`. The run proves logical service/recovery/pause/lifecycle assertions, not Android PCM or audibility; it overwrote draft/active state and stopped the service (authorized). |
| T06 registration and loading | `samples`, `aliasBank`, `soundAlias`, async `getDuration`/`getDur`, immutable catalog installation, bounded async preparation, and later-window recovery pass the fresh web/native checks. See the [T06 gate](../build/m2/execution/gates/leaf-t06.md). |
| T07 local-bank imports | Existing v3 TSV and upstream `strudel.json` picker imports pass on a disposable Android 14 x86_64 AVD. Array/string/pitch maps, `_base`, original URL/`github:` identities, WAV/MP3, replacement/multi-source behavior, incomplete and invalid rejection, generated-manifest retained-size bounds, storage failure, cancellation, and offline process restart without autoplay are verified. Community-bank import remains AVD-verified; physical SM-X700 evidence covers the unchanged Garden workflow. The full website-profile package is optional. See the [T07 gate](../build/m2/execution/gates/leaf-t07.md). |
| T08 sample asset audit | The current profile has 4,573 sample path references and 4,568 unique path strings. Eight corrected VCSL `tom_mallet` files are hashed. The user decided incomplete families are optional for the default package; the Tidal, unresolved Dirt, Uzu drumkit, and Mridangam rows also retain their unclear-rights issues. Only the Garden fixture is currently bundled. The app must not present an absent/incomplete alias as playable. See [M2-ASSET-AUDIT.md](M2-ASSET-AUDIT.md) and the [sample availability policy](M2-OPTIONAL-SAMPLE-ASSETS.md). |

The PCM comparisons cover the isolated Garden fixture. T04's six-track WAV remains aggregate evidence; isolated host checks cover reverse-plus-region, natural stops, and `unit("c")` region timing. T05 has ten separate event cases and native PCM checks for its assigned Garden behavior. T07 import persistence passes on the disposable Android 14 AVD, including an airplane-mode restart. On the SM-X700, Garden Update/Play passed; the user confirmed speaker output. Manual Play/Update/Pause worked; Pause held its displayed cycle, and an unavailable-sample Update showed an error while Garden stayed active and playing. Garden remained audible while the screen was locked during a continuity run beyond the seven-second runway. The default Garden package also passed in Android Airplane mode after update-install; Wi-Fi stayed enabled only for ADB, and Skotel has no Internet permission while WebView network loads are blocked. M2 is complete under this agreed package scope; PCM capture and sound-quality measurement were not performed. Full website-profile assets are optional, and only verified local catalog entries may be presented as available. See the [device smoke report](../build/m2/execution/device-smoke-2026-10-08.md).


## Prototype limitations

- Only the isolated Garden sampler fixture is bundled, with T03 playback and T04/T05 host/browser-verified subsets. T05 covers loops, slicing, duration, ADSR, nudge, and cut transitions for those fixture files. T06 provides sample registration, local source mapping, async duration helpers, and bounded later loading. T07's Android import/persistence path passes on a disposable AVD. Incomplete website-profile families and groups with unclear rights are optional for the default package under the [sample policy](M2-OPTIONAL-SAMPLE-ASSETS.md); the app must show only validated local entries as playable. SoundFonts, advanced synths/effects, named compositions, and text import/export are not yet available. Unsupported audio controls produce errors.
- Source positions are available from JS queries, but playback highlighting,
  visual feedback, tooltips, and the complete autocomplete catalog are not yet connected.
- Queries remain synchronous. Candidate evaluation supports bounded async
  sample registration and duration work; unrelated async and browser-dependent
  helpers remain incomplete. Before evaluation and queries, the native worker
  supplies the current audio-derived cycle, CPS, started/paused state, and
  generation to Strudel's scheduler helpers. This is verified for the M1 test
  subset and T06 sample-loading cases.
- Audio is 48 kHz stereo, with a maximum of 32 voices, 256 events per query,
  and a queue of 4096 events. Exceeding capacity stops playback with an error.
- Candidate validation covers only the next two cycles. A deferred failure
  recovers the retained previous program when it can be queried within the
  remaining headroom; otherwise playback stops with an error. Tested recovery
  cases pass on the host and disposable AVD, but do not establish full Strudel
  compatibility.
- JS limits: 64 MiB of memory, a 512 KiB stack, and 750 ms for user-code
  evaluation/queries; loading the application bundle has a separate 5-second
  limit. Reloading a candidate can still exhaust the buffer at high tempos.
- Notification Play evaluates the saved draft through the editor Play path;
  valid and invalid draft cases passed on the disposable AVD. The injected
  audio-focus callback cancels a pending candidate and prevents auto-resume on
  the AVD; real Android focus dispatch, headphone removal, and stream restart
  after a device disconnect remain unverified.
- The primary target device, Samsung Galaxy Tab S8 Wi-Fi **SM-X700**, completed
  a physical 1-CPS locked-screen run on October 2, 2026, and a ten-minute
  16-events-per-cycle sine run at 16 CPS on October 3. A brief October 3 lock
  check also remained active beyond the seven-second lookahead; the user
  confirmed playback was audible while locked. With the cover keyboard
  detached, the software keyboard opened and entered text into the editor.
  Full compatibility, representative mixed-feature loads, and real Samsung
  focus/headphone/stream-recovery acceptance remain open. Calibrated latency or
  waveform capture is a diagnostic option when needed, not an M1 equipment gate.
  See the [device report](M1-BASELINE.md).

The MVP still requires all internal Strudel music features to be available.
Minor sound differences are acceptable; missing features still fail that criterion.
See [product constraints](PRODUCT-CONSTRAINTS.md) and
[JS bundle coverage](FEATURE-COVERAGE.md).

Planning documents: [PRD](PRD.md) and [implementation roadmap](ROADMAP.md).
For M2, see the [task-based implementation plan](M2-Implementation-plan.md),
the [first sampler handoff](M1-BASELINE.md#m2-handoff),
the [completed M1 plan](M1-IMPLEMENTATION-PLAN.md), and the
[compatibility matrix](COMPATIBILITY-MATRIX.csv).

## Sources and licenses

- Strudel: `vendor/strudel`, commit
  `c57320a2dea420c319ef66ce9af3e2b7c46479ba`, from
  [Codeberg](https://codeberg.org/uzu/strudel/src/commit/c57320a2dea420c319ef66ce9af3e2b7c46479ba).
- QuickJS-NG: `vendor/quickjs`, v0.13.0, commit
  `dec012362bd93876449f3ecff4f835b2eba89bab`, from
  [GitHub](https://github.com/quickjs-ng/quickjs/tree/dec012362bd93876449f3ecff4f835b2eba89bab).

Skotel follows Strudel's AGPL-3.0 license; see [LICENSE](../LICENSE). QuickJS-NG and
other dependencies retain their respective upstream licenses. Vendor sources
and the lockfile must be available when building; build artifacts are not stored in Git.

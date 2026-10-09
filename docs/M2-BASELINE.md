# M2 baseline

Updated: 9 October 2026

Status: M2 complete on 9 October 2026 under the user-approved default-package
scope. T07 imports both existing v3 TSV manifests and upstream `strudel.json`
community banks through Android's system directory picker; unchanged original
URL/`github:` references resolve after an offline process restart. Invalid and
incomplete imports preserve the existing catalog and playback. The default app
bundles only the validated Garden fixture; incomplete or unclear-rights profile
families are optional and are not presented as playable. All eight M2
acceptance gates pass for this scope. The SM-X700
verified Garden playback in Airplane mode, direct editor controls and missing
alias recovery, plus audible Garden continuity while the screen was locked
beyond the seven-second scheduling runway. This closes M2, not the full MVP;
remaining feature work belongs to later milestones.

This baseline collects the current evidence and its limits. Requirements remain
in [M2-Implementation-plan.md](M2-Implementation-plan.md), the
[PRD](PRD.md), and the [compatibility matrix](COMPATIBILITY-MATRIX.csv).

## Pinned inputs and build

- Strudel reference: `vendor/strudel`, commit
  `c57320a2dea420c319ef66ce9af3e2b7c46479ba`.
- QuickJS-NG: v0.13.0, commit
  `dec012362bd93876449f3ecff4f835b2eba89bab`.
- Garden fixture: Mot4i Garden commit
  `e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13`; 18 WAV files, 2,413,896 bytes,
  exact sizes and SHA-256 values in the [M2 plan](M2-Implementation-plan.md).
- Fresh web check: 14 baseline reference cases across 24 query windows, plus
  10 separate T05 event cases.
- Native Release host: 248 passed, 0 failed. The focused T06 loader/catalog
  checks passed 40/40. Windows skipped the symlink-escape check because it
  denied symlink creation.
- Fresh 9 October debug APK build: `arm64-v8a` and `x86_64`.
- `:app:assembleDebugAndroidTest` passed. On the disposable `sdk_gphone64_x86_64`
  Android 14/API 34 AVD, the final T07 source-reference, incomplete-map,
  retained-size-cap, full-import, and airplane-mode process-restart phases passed.
- App APK SHA-256: `170D39ED89686E694AC63118B81E1A7EF669DFA3F20863A5643FF6646B7C6833`;
  Android test APK SHA-256:
  `625FA72917CAA86469B061D9FA8A0F164AE5C509F01FCF67E9F2F0DB2CC24BEA`.
- The matrix has 1,353 rows; the width regression and full matrix checks pass.

## Verified implementation

T03–T05 compare the Garden fixture with the pinned Strudel reference. The T05
96,000-frame stereo 48 kHz WAVs compare at zero-frame lag with correlation
0.9999999992, normalized RMS error 0.000042635, and maximum absolute error
0.000030518. This is a Garden-only audio result, not full-profile sampler
coverage or Android PCM evidence.

T06 implements `samples`, `aliasBank`, `soundAlias`, and async
`getDuration`/`getDur`; resolves source URL and `github:` identities from local
catalogs; validates and atomically installs immutable catalog versions; and
prepares assets discovered in later query windows with bounded work and
recovery. The fresh web, focused loader/catalog, and Release host checks cover
these behaviors. The APK still bundles only the Garden fixture.

T07 accepts the existing v3 TSV format and upstream Strudel `strudel.json`
maps through the Android system directory picker. Upstream array/string variants,
pitch-keyed maps, variant order, root/nested `_base`, and map identities are
translated internally to the validated catalog; users do not prepare a TSV
manifest or edit their `samples("<original-source>")` code. The user enters
the exact original URL or `github:` reference once when importing a map. Tests
cover local Mot4i Garden WAV payloads and NOTICE, short/branch GitHub references,
the pinned raw-map URL, and a distinct CDN `_base`. Supported audio remains WAV
and MP3. Current limits are 8 MiB per asset,
8 MiB per manifest, 256 MiB of retained private catalog data, at most 64 bank
sources, and 8,192 entries/files/directories. It validates and copies files to
app-private storage before publishing a combined local catalog pointer. The
cap is for compact community banks; it is not capacity for the canonical
website profile.

## Canonical profile and asset scope

The selected website profile has six JSON sample maps, inline Dirt, and a
separate Tidal alias map: 4,573 sample path references, 4,568 unique path
strings, and 66 Tidal alias pairs. The complete required per-payload size/hash
package is not pinned, and the APK does not contain the full upstream profile.
The detailed
[asset audit](M2-ASSET-AUDIT.md) and [VCSL corrections](M2-VCSL-Corrections.json)
record the source evidence.

| Asset family and status | Exact open issue |
| --- | --- |
| Optional: Tidal drum machines | 2,348 mapped files; redistribution evidence was not found. Not required or bundled by default. |
| Optional: Dirt-Samples | 74 mapped files across nine folders have no matching redistribution notice. The separately mapped `num/00.wav`–`num/20.wav` set has CC BY 4.0 evidence and tim.kahn attribution, but is not bundled. |
| Optional: Uzu drumkit | The root Unlicense notice's scope for 41 contributor-provided recordings remains unresolved. Not required or bundled by default. |
| Optional: Mridangam | The creator's 131-file README says CC BY-SA without a version; the separate curator states 4.0. Not required or bundled by default. |
| Default package: Garden fixture | Parent verified 18 APK payload hashes/sizes and three aliases; physical SM-X700 Garden Update/Play passes and the user confirmed audible output. No PCM capture or sound-quality measurement was made. |
| Optional: Piano, VCSL, Uzu wavetables, Dirt `num` | Their map/payload coverage remains incomplete or outside M2 rendering scope. Keep source evidence and exact gaps in the audit; these families are not advertised or required in the default install. |

No payload with unresolved redistribution evidence is packaged. Optional rows
remain visible in the matrix and can be supplied through local import only by a
user who has rights to the files; the importer does not assess licenses. The
app must not imply that omitted/incomplete families are available. No
maintainer was contacted.

## Acceptance status

| M2 gate | Status | Evidence still required |
| --- | --- | --- |
| AC-01 scope/assets | Pass | The current default package contains only the validated 18-file Garden bank with three aliases and its notice. Incomplete or absent families are optional and are not presented as playable. |
| AC-02 native playback | Pass | Garden is the only sample presented by the default app. REF-08–20 and host/browser PCM comparisons verify the assigned Garden slice; physical Update/Play succeeded in Airplane mode and the user confirmed speaker output. |
| AC-03 sampler behavior | Pass | Fresh web checks cover 14 baseline reference cases plus 10 T05 event cases; Release host PCM checks cover selection, pitch/rate/reverse, regions, loops/slices, cut, duration, and envelopes for Garden. The full website profile is optional. |
| AC-04 preparation/recovery | Pass | Host/AVD checks cover missing/corrupt/later assets, bounded loading, and failed import preservation. On SM-X700, a missing-alias Update displayed an error while Garden source, generation, and playback remained intact. |
| AC-05 offline banks/imports | Pass | T07 TSV and upstream `strudel.json` picker import, unchanged exact source-reference resolution, multi-source/replacement behavior, incomplete/missing-payload and retained-size rejection, cancellation/storage failure preservation, and airplane-mode process restart pass on the disposable AVD. The installed Garden package also passed SM-X700 playback in Airplane mode. |
| AC-06 real-time/resource safety | Pass | Release host and AVD resource/lifetime checks pass. On SM-X700 the Garden service remained active after Activity destruction; its cycle advanced and the user heard it continue during a locked run beyond the seven-second scheduling runway. |
| AC-07 tablet workflow | Pass | On SM-X700, Garden Update/Play/Pause passed; the user confirmed audio, Pause held the displayed cycle, and missing-alias Update showed an error while Garden stayed active. Activity destruction and audible locked playback beyond lookahead passed. See the [8 October device smoke](../build/m2/execution/device-smoke-2026-10-08.md). |
| AC-08 reproduction/handoff | Pass | Fresh web/host checks, both APK ABIs, AVD import scenarios, physical online/locked/Airplane-mode workflows, matrix validation, and local documentation links pass. |

## Android evidence and boundary

On 9 October, the disposable Android 14 x86_64 AVD passed five final T07
instrumentation phases: upstream URL/`github:` source mapping with
array/string/pitch forms and `_base`; incomplete-payload rollback; rejection at
the retained-size boundary while preserving healthy playback; the complete
TSV/WAV/MP3/replacement, multi-source, and invalid-import suite; and
force-stop/offline restart without autoplay. The source-reference phase also
checked branch-qualified GitHub and the corresponding raw `strudel.json` URL.
The fixture used a reduced local Mot4i Garden sample set and NOTICE already
present in the APK; it does not claim full Garden-bank import coverage. See the
[T07 run record](../build/m2/execution/t07-parent-verification.md).

The 7 October SM-X700 (`Android 16/API 36`) `SmokeInstrumentation` pass verifies
logical service Update/Play/recovery/lifecycle behavior only. It is not PCM
capture or audibility proof. On 8 October, the disposable Android 14 x86_64 AVD
passed the T07 system-picker WAV/MP3 import, replacement, multi-source catalog,
rejection/cancellation/storage-preservation, process-restart, and orphan-cleanup
scenarios, plus `SmokeInstrumentation` 1/1. The parent repeated the restart
check with airplane mode on; URL and GitHub source identities still resolved,
then the AVD's network state was restored. These are emulator results and do
not establish physical-device sound quality or audibility.

On 8 October, after the user confirmed playback was paused, the app and test APK
were update-installed on the SM-X700 without clearing data or uninstalling.
The standard `SmokeInstrumentation` passed 1/1. A focused
`garden-sample-continuity` mode then passed 1/1 on the same SM-X700: a missing
sample was rejected while active Garden playback/generation remained intact;
after Activity destruction and service rebind, the service remained active and
the musical cycle advanced during an 8.75-second wait. Android status does not
expose the query horizon. A second run sent the power-key lock event during the
test; the test again passed 1/1, the keyguard reported showing after the run,
and the user confirmed Garden remained audible from the speaker while locked.
This directly verifies audible Garden continuity beyond the seven-second
runway, although the exact scheduler horizon is not exposed as a status field.
The test paused and stopped its service. Draft/active/error preferences were
restored byte-for-byte from a pretest snapshot and SHA-256 verified; no app data
was cleared or package uninstalled.

In a separate direct UI check, Garden Update and Play succeeded and the user
confirmed speaker output. Pause held the displayed cycle across a two-second
wait. Updating the draft with `skotel_missing_sample` displayed the actionable
error while Garden remained active and playing. That identifier was synthetic
negative-test input only, not a real, bundled, catalogued, or playable sample.
The instrumentation source now uses the unmistakably test-only identifier
`__test_missing_sample__` for this check. The pre-UI state snapshot was
restored with SHA-256
`1543a8fea62cb50e49fd153c743be617c3159a53a09dd00f287f2c1905ed5a7a`; the app
was force-stopped and no playback service remained.

For the offline check, the app and test APK were update-installed with
`adb install -r` after Android Airplane mode was enabled. Wi-Fi stayed enabled
solely to retain wireless ADB; the app manifest has no `INTERNET` permission
and `MainActivity` blocks WebView network loads. The same focused
Garden/missing-alias scenario passed 1/1. Airplane mode and the original radio
configuration were restored; the saved-state hash again matched the pre-UI
snapshot, and the app/service were stopped. No app data was cleared or package
uninstalled. Android PCM capture and sound-quality measurement were not
performed. M2 is complete under this scope; see the [physical smoke
report](../build/m2/execution/device-smoke-2026-10-08.md).

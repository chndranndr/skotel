# T07 parent verification

Date: 9 October 2026 (Asia/Jakarta)

## Final upstream-compatible rerun

- `scripts/build.ps1` rebuilt the web bundle, passed 14 web reference cases and the optimized Release host suite (248/248), and assembled the app APK for `arm64-v8a` and `x86_64`. `:app:assembleDebugAndroidTest` also passed. Windows denied symlink creation, so the host symlink-escape check was skipped.
- App APK SHA-256: `170D39ED89686E694AC63118B81E1A7EF669DFA3F20863A5643FF6646B7C6833`.
- Android test APK SHA-256: `625FA72917CAA86469B061D9FA8A0F164AE5C509F01FCF67E9F2F0DB2CC24BEA`.
- The only ADB target was `emulator-5554`, model `sdk_gphone64_x86_64` (Android 14/API 34). Both APKs were update-installed there; app/test data resets and all five final phases ran only on this disposable AVD.
- `source-reference` passed through Android's actual system directory picker. A reduced local Mot4i Garden map plus local WAVs and NOTICE verified the exact `github:` reference, branch-qualified GitHub reference, derived raw `strudel.json` URL, and an audio `_base` different from the map URL. Unchanged `samples(...)` queries resolved all tested identities.
- The new picker/reference regression first failed when branch-qualified `github:` source code derived a raw map URL that did not match the frozen catalog. Native identity matching was then fixed; the same source-reference scenario passed on the final APK.
- `upstream-missing` passed: a `strudel.json` with a missing WAV was rejected after healthy TSV playback started, preserving the catalog pointer, draft, active code, and playback.
- `import` passed: existing v3 TSV WAV/MP3 imports, upstream URL import and unchanged source code, array/string/pitch-keyed maps, variant ordering, notice/provenance, replacement, multiple banks, wrong-version, missing/corrupt payload, traversal, unsupported codec, entry/storage caps, source conflict, cancellation, and provider-read failure.
- `retained-cap` passed: a sparse near-cap fixture plus a padded upstream JSON caused rejection based on the generated manifest that is actually retained; the old source mapping, draft, active code, and playback remained healthy. The sparse file was deleted by the test.
- After force-stop, `restart` passed with airplane mode enabled through Android's connectivity service: imported URL/GitHub source identities resolved from local catalogs, startup did not autoplay, and obsolete immutable versions were removed. Airplane mode was disabled afterward and verified off.
- Instrumentation output files are under the local ignored `build/m2/execution/`: `t07-source-reference-pass-2026-10-09.txt`, `t07-upstream-missing-pass-2026-10-09.txt`, `t07-retained-cap-pass-2026-10-09.txt`, `t07-import-pass-2026-10-09.txt`, and `t07-offline-restart-pass-2026-10-09.txt`. The fresh build log is `m2-build-2026-10-09-final.txt` in the same directory.
- No physical tablet command was issued in this run. Physical Garden playback, audible locked playback, and editor controls below are earlier SM-X700 evidence for unchanged playback behavior; community-bank import was tested on the AVD only.

## Historical 8 October verification

Date: 8 October 2026 (Asia/Jakarta)

### Build results

- `scripts/build.ps1` completed successfully after installing locked web dependencies, rebuilding the editor bundle, and running web/Release-host checks.
- Web check: 14 pinned reference cases passed; the separate T05 event checks passed 10 cases.
- Native Release host: 248 passed, 0 failed. The Windows symlink-escape scenario was skipped because the host denied symlink creation.
- APK assembly passed for `arm64-v8a` and `x86_64`; `:app:assembleDebugAndroidTest` succeeded.
- App APK SHA-256: `7C83F9271183B52E0F8920EA80BE75FE51EA240C51E0B551F6099C9E0A958A1E`.
- Android test APK SHA-256: `47091CCE4A3F11FBCB3DE01C876DEA84EF8FB5FAB8400210A5C72F18A3526681`.

## Disposable Android runtime

The only listed target was `emulator-5554`, model `sdk_gphone64_x86_64` (Android 14/API 34). The app and Android test APKs were installed with `adb -s emulator-5554 install -r`.

The first import-phase invocation found a `fixture-bank-two` mapping left by an earlier emulator run and stopped at its clean-state precondition. The parent cleared app data only on emulator-5554, then reran the complete import and restart phases.

The clean import phase passed. It used Android's system directory picker for WAV and MP3 manifests; added a second source; replaced only the first source; and checked wrong-version, missing/corrupt payload, traversal, unsupported-codec, entry cap, 256 MiB retained-storage cap, source conflict, picker/provider cancellation, and provider-storage failure. The rejection paths preserved the existing catalog and healthy draft, active program, and playback.

After `adb -s emulator-5554 shell am force-stop cc.skotel`, the restart phase passed. Both the original URL and `github:` source identities resolved after a fresh service process, while startup removed obsolete immutable bank/catalog versions. The existing `SmokeInstrumentation` then passed 1/1 (`strudelAudioProof`).

The parent repeated the restart phase with Android airplane mode enabled. Both local source identities still resolved, and airplane mode was disabled afterward to restore the emulator's prior network state.

## Boundary

The import, restart, and smoke results are emulator evidence. A read-only connection check to the currently supplied wireless-debugging target timed out before any command reached the physical SM-X700. No tablet app data, installation, or playback state was changed. This evidence does not establish physical-device PCM quality or audibility.

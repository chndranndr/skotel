# Gates: M2 root acceptance

Scope: Close the applicable M2 acceptance criteria and hand off only with exact remaining blockers recorded.

- [x] G1: The matrix regression gate is parent-rerun and all required/optional asset row IDs, scope, milestone, ownership, and aliases remain intact.
  CHECK: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/check-compatibility-matrix-width.ps1`
  EXPECT: `PASS compatibility matrix width regression`
  EVIDENCE: Parent rerun passed the width regression and full checker after splitting Dirt into its required `num` row and optional 74-file row: 1,353 valid rows, unique IDs, 554 source rows/locators, 10 source files, zero violations. The width regression passed.

- [x] G2: T06 registration and loading pass through fresh JS, QuickJS/native, actual file decoding, and healthy-program recovery checks.
  CHECK: `./scripts/build.ps1 -SkipApk`
  EXPECT: `PASS`
  EVIDENCE: Parent fresh `scripts/build.ps1` passed the web checks (14 reference cases and 10 T05 cases) and optimized Release host suite (248 passed, 0 failed). Focused catalog/loader checks passed 40/40.

- [x] G3: T07 import passes the disposable Android runtime checks and unchanged original-source code works after restart and offline.
  EVIDENCE: The 9 October final APK passed upstream URL/`github:` reference, missing-payload rollback, retained-size-cap rejection, full TSV/upstream import, and airplane-mode restart phases on the disposable Android 14 AVD. See `gates/leaf-t07.md` and `t07-parent-verification.md` for the exact run and logs.

- [x] G4: Asset identity, manifest, payload hashes, attribution, and alias availability are closed for every default-bundled or presented-as-available sample. Incomplete website-profile families and unresolved-rights groups are optional and not advertised by default.
  EVIDENCE: Parent rerun verified the 18-entry Garden manifest (`bd`, `sd`, `hh`), sizes/hashes/RIFF headers, Mot4i notice, APK path set, and 18/18 APK payload hashes. Physical SM-X700 sample Update/Play also passed with `setcps(1); s("bd sd hh sd").gain(0.4)`. No other sample family is packaged. Piano, VCSL, Uzu wavetables, Dirt `num`, Tidal, 74 unresolved Dirt files, Uzu drumkit, and Mridangam remain optional audit entries.

- [x] G5: Both configured APK ABIs build from the fresh web bundle, and the authorized SM-X700 workflow verifies sample playback, missing-sample failure preservation, offline operation, manual Play/Update/Pause, and locked/background querying beyond lookahead.
  EVIDENCE: Both APK ABIs built from the fresh web bundle on 9 October. Existing physical SM-X700 Garden/missing-alias continuity instrumentation passed 1/1 with test APK SHA-256 `4E80C6A9D99DAC3F87D632A1CDB7A20AD154801E3F17F7BC6C61B24F43E5C2D7`; a second run locked the display and also passed 1/1. The user confirmed Garden remained audible while locked beyond the seven-second runway. Another approved run passed in Android Airplane mode. Direct editor Update/Play/Pause and failed-Update behavior passed. This task reused those physical results because its native change only accepts a canonical raw GitHub map identity for matching imported assets; no SM-X700 command was issued. See [physical smoke evidence](../device-smoke-2026-10-08.md).

- [x] G6: Matrix, feature coverage, README, roadmap, M2 plan, and one concise M2 baseline agree with observed evidence and remaining scope.
  EVIDENCE: Baseline, README, roadmap, PRD, M2 plan, feature coverage, gates, matrix, and asset policy record upstream `strudel.json` imports alongside TSV, and retain the user-directed optional-profile scope and 8 October physical Garden/UI evidence. Parent reran local Markdown-link, matrix-width, and full matrix checks; 1,353 rows validate with zero violations. No temporary wireless endpoint is stored in project files.

- [x] G7: Every non-blocked applicable M2 acceptance gate has direct evidence. M2 is marked complete only if all eight M2-AC gates pass.
  EVIDENCE: AC-01–AC-08 pass for the user-approved default-package scope: the 18-file Garden package and notice are verified; REF-08–20, fresh web/native checks, and Garden PCM comparisons cover the assigned sampler slice; T06/T07 TSV/upstream import, failure, retained-size, offline restart, and recovery scenarios pass on the disposable AVD; both APK ABIs build. Previously recorded SM-X700 online, Airplane-mode, editor, missing-alias, and locked/background checks remain evidence for unchanged playback behavior. Incomplete website-profile families are optional and are not presented as playable. M2 is complete; the broader full-MVP feature inventory remains in later milestones.

# Skotel — M1: Inventory and Foundations

Date: 3 October 2026  
Version: 1.1 — simplified verification; agreed product scope unchanged.  
Status: complete for the v1.1 M1 acceptance gates; use the [baseline](M1-BASELINE.md) for recorded results.  
References: [PRD](PRD.md), [roadmap](ROADMAP.md), [agent guide](../AGENTS.md).

## 1. Finish the foundations, then build the sampler

M1 makes the shared runtime safe and identifies the work needed to support the pinned Strudel snapshot. It does not finish every backend, helper, or editor feature.

The full MVP still includes every agreed music feature, the familiar editor, offline banks/imports, local compositions, background playback, pause/resume, safe Updates, and recovery. Minor sound differences are acceptable; missing features are not. All Skotel audio stays in C++. MIDI, OSC, and Hydra remain deferred.

Use what already exists: [compatibility matrix](COMPATIBILITY-MATRIX.csv), [reference fixtures](../web/fixtures/compatibility/README.md), `web/reference.mjs`, `web/check.mjs`, native host checks, and the Android smoke scenario. Do not replace working foundations or add a testing framework to satisfy this plan.

## 2. What changed from plan v1.0

| Previous M1 obligation | Simpler approach |
| --- | --- |
| A ten-minute session with five locked minutes | A brief lock/unlock check that outlasts the actual scheduling lookahead and demonstrates newly generated music |
| Calibrated acoustic latency equipment | Record the device/route and check usable playback; investigate output latency when there is a reported problem or an agreed numeric target |
| Reference audio from every future backend family | Compare each backend when implementing it in M2/M4; complete the cross-feature audit in M5 |
| Fully resolve examples/signatures for every generated export row | Catalog public features and dependencies now; review detailed semantics with their implementation milestone |
| Fixed 100-update bursts, CPS sweeps, and repeated resource sampling | Existing targeted regressions and a representative working pattern; stress only a reproduced problem or a newly changed limit |
| Proposed 250 ms/30 ms targets used as gates | Timing measurements are diagnostic; actual gaps, wrong timing, unbounded work, or unusable interaction remain failures |
| Separate tests/reports for every gate or alias | Reuse one case/report wherever it demonstrates the same behavior; aliases can share a parameterized check |

Existing long runs, captures, audit scripts, fixtures, and measurements remain valid evidence. No work is deleted because it exceeds this lighter plan. Fixed-duration soak tests and arbitrary repeat counts are not M1 completion requirements.

## 3. Step-by-step completion

### Step 1 — Close the useful inventory gaps

1. Keep the existing CSV, IDs, columns, source locators, statuses, and evidence. Do not regenerate or delete rows merely to shorten the plan.
2. Check public music APIs/aliases, significant parameters, sound/asset families, editor behaviors, and workflows against the pinned source. Keep JS event support, native rendering, and editor support separate.
3. Assign required work to M1–M5. Preserve uncertain items as pending review with a source and owner; uncertainty must not become an exclusion.
4. Resolve questions that affect the runtime or first sampler slice now. Detailed helper signatures, per-control audio semantics, and reproduction examples for later features can close with those features.
5. Identify asset sources, original aliases, rough size/license risks, and the loader/error boundary needed by M2. Exact files, redistribution licenses, and complete bank manifests must be verified before that bank is bundled in M2.

**Done:** the catalog covers the agreed feature families and discovered public surface; required work and uncertainties have owners/milestones. No required feature is silently dropped. Full row-level semantic and passing-evidence reconciliation remains a full-MVP gate.

### Step 2 — Verify the shared runtime contract

Reuse the existing pinned-reference comparisons and host regressions. Add or fix a case only for an uncovered behavior or changed implementation:

- Nonzero audio-driven time, CPS inheritance/change, started state, adjacent query windows, long events, and Pause/Play at a saved position.
- Successful Update preserves phase. Syntax/unsupported-feature rejection and hung evaluation preserve the healthy active program and draft.
- Candidate work does not starve active scheduling; cancelled, timed-out, or superseded work cannot commit later.
- Deferred query/timeout/injected-asset failure recovers the retained healthy program at the current phase, preserves the failed draft, and reconciles persisted active code.
- Capacity and resource boundaries reject explicitly; the callback remains free of JS/JNI, blocking locks, file I/O, and dynamic allocation.

Compare events independently against pinned upstream Strudel, not against another execution of Skotel's adapter. Preserve event multiplicity, meaningful order, parameters, and clock semantics. Document timing tolerance rather than hiding a missing event. Use the PRD for deliberate Pause/recovery adaptations.

Keep reference capture separate from checks. Do not refresh golden results to conceal a mismatch. Source reuse or a passing build alone does not prove compatibility.

**Done:** relevant existing cases pass for the implemented subset. Actual runtime regressions block M1. Future audio controls/helpers stay recorded for their assigned milestone.

### Step 3 — Verify Android actions and stored state

Use the disposable-emulator smoke scenario to check editor/notification Play, valid and invalid drafts, Pause/edit/Play, Unicode, active/draft separation, deferred recovery, Activity destruction, and reopen without autoplay.

Exercise the shared interruption/cancellation path: Pause wins over a pending candidate, focus return cannot resume automatically, and notification/error state agrees with playback. Keep real cross-app focus, headphone disconnection, and stream-restart verification assigned to M6; simulated dispatch must not be described as physical-route acceptance.

Named compositions, switching compositions, and text import/export remain M3 work. Their requirements do not disappear because the prototype stores only one draft/active pair.

**Done:** the implemented actions follow the PRD and preserve code. Reuse existing evidence for unchanged behavior; rerun affected scenarios after relevant changes.

### Step 4 — Perform one short tablet workflow check

On the authorized SM-X700 build:

1. Record build identity, Android version, and audio route.
2. Play a simple changing/generative pattern. Try valid/invalid Update and Pause/edit/Play; confirm usable touch/keyboard interaction and audible output.
3. Hide/destroy the editor and briefly lock the screen. Wait beyond the actual buffered lookahead and hear new pattern changes, then return to the editor. A counter advancing alone is not proof of audio.
4. Record the outcome and any actual gap, stall, stream error, or lost state. Existing longer observations can cover the same behavior; do not repeat them for duration alone.

No mandatory ten-minute timer, CPS sweep, CPU/thermal log, update percentile, or calibrated microphone/loopback setup. Use existing counters/timings to investigate an observed problem. A stream buffer size is not measured acoustic latency.

Select the current device explicitly and preserve the user's draft/compositions. Do not run state-overwriting instrumentation, uninstall, or `pm clear` on the tablet without authorization for those data changes. Never persist pairing codes or temporary device addresses.

**Done:** actual tablet playback and the current basic workflow work, including new music while the editor is absent or locked. Full mixed-backend/device acceptance remains M6.

### Step 5 — Write the minimal M2 handoff

Record the event/asset/error contract, asynchronous helpers needed by the first bank, bank candidates/license questions, and the first task:

licensed local bank → unchanged Strudel code → off-callback decode/cache → C++ sample voice → offline tablet playback.

Use `s("bd sd hh sd")` as a first example, not as proof that the complete sampler is finished. Repeat the recovery checks with real missing/corrupt assets when the loader exists. Bank selection and exact license/payload verification are M2 entry work; researching every future soundfont first is unnecessary.

**Done:** the sampler can start without an unresolved shared-runtime dependency. Keep all sampler parameters and community-bank alias/import requirements in M2.

### Step 6 — Close M1 from existing evidence

Review the gates below against `M1-BASELINE.md`, resolve remaining M1 defects, and update coverage/README only where behavior changed. Keep the earlier admission failure recorded; give it a focused current-build reproduction/regression disposition instead of running ever-longer generic stress tests.

Do not automatically mark M1 complete because some old measurement obligations were removed. Do not reopen passing unchanged behavior just to generate a new report.

**Done (3 October 2026):** all twelve v1.1 acceptance gates pass; see the current gate assessment in the [baseline](M1-BASELINE.md). Continue with the first sampler slice in M2.

## 4. Acceptance gates

IDs are retained so existing evidence remains traceable. One check may satisfy several gates; these are outcomes, not twelve separate test suites. The old v1.0 assessments in the baseline are historical; evaluate completion against this table.

| Gate | M1 completion criterion |
| --- | --- |
| M1-AC-01 — Reproducibility | Relevant JS/host checks and both configured APK ABIs build from pinned sources/lockfiles; identify the tested build |
| M1-AC-02 — Inventory | Public feature families/APIs/aliases and asset/editor/workflow needs are cataloged; required and uncertain items have source, scope/status, and milestone ownership |
| M1-AC-03 — Reference corpus | Independent event/state cases cover the implemented foundation; comparisons detect mismatches; future backend audio comparisons are assigned to M2/M4/M5 |
| M1-AC-04 — Clock/state | Nonzero time, CPS, started/Pause/Play behavior, tempo changes, and relevant query boundaries follow the established contract |
| M1-AC-05 — Safe staging | A healthy representative pattern keeps receiving events during successful, invalid, and timed-out Updates; actual starvation blocks completion |
| M1-AC-06 — Atomic adoption | Successful Update preserves phase; rejected/cancelled/superseded candidates cannot replace active state or commit later |
| M1-AC-07 — Deferred recovery | Tested later query/unsupported-feature/timeout/injected-asset failures recover healthy A without losing draft B; active storage agrees with runtime |
| M1-AC-08 — Play/interruption | Editor/notification use the available draft; invalid Play stays paused; interruption/cancellation pauses without automatic resume |
| M1-AC-09 — Resource safety | Existing limits and overload errors are explicit, callback constraints hold, and normal tested work does not lose events or leak retained contexts |
| M1-AC-10 — Persistence/lifecycle | Draft/active text and Unicode survive relevant lifecycle cases; editor destruction does not own querying; reopening does not autoplay |
| M1-AC-11 — Tablet check | A short audible SM-X700 workflow/background/lock check passes beyond actual lookahead; no duration or laboratory measurement quota |
| M1-AC-12 — M2 readiness | Shared runtime/asset/error interfaces and first-bank dependencies are clear; unresolved future work stays assigned |

M1 does not claim every PRD requirement is complete. M5/M6 still require all in-scope features and FR-01–FR-12 to pass, including full helper/editor behavior, real assets, compositions, physical interruptions, and recovery.

## 5. Run only the checks affected by the change

```powershell
# JS/runtime/native changes: rebuild and run the existing checks.
./scripts/build.ps1 -SkipApk

# Integrated Android/native changes: include both APK ABIs.
./scripts/build.ps1

# Lifecycle/notification changes: exactly one disposable emulator,
# with physical devices disconnected; the script enforces this.
./scripts/build.ps1 -RunInstrumentation
```

For matrix edits, use `./scripts/check-compatibility-matrix.ps1`. Structural validation checks locators/shape, not musical correctness. Regenerate the pinned reference with `node web/reference.mjs --capture` only when intentionally reviewing reference inputs/results; normal builds/checks should use the existing reviewed fixtures.

The build script requires SDK/JDK configuration even for `-SkipApk`. Keep native host Release and Android native RelWithDebInfo. Do not loosen JS limits to hide an unoptimized-build failure.

Documentation-only changes need link/consistency checks, not an APK rebuild or tablet session. Broaden testing only after a failure, a changed limit, a new backend combination, or a relevant lifecycle change. Longer sessions or calibrated output capture are useful investigations when behavior warrants them, not automatic per-task gates.

Record one compact result: source/build identity, case/workload, host/emulator/device, expected versus actual result, and unresolved issues. Reuse the baseline and logs rather than creating a parallel report system.

## 6. Ownership and remaining work

Luna subagents handle coding; the coordinator owns docs, review, integration, and verification. Give one worker ownership of shared runtime/native files at a time. Parallelize independent inventory or UI work only after shared contracts are clear.

Keep the matrix, working checks, diagnostics, and existing recovery implementation. Add workers, queues, adapters, or counters only for a demonstrated need; this planning revision does not request a code rewrite.

The roadmap's effort ranges remain estimates, not mandatory weeks of testing. Re-estimate remaining work from actual gaps; fewer procedural obligations do not automatically reduce DSP or compatibility effort. Record M1 completion once its applicable gates pass, then spend the next effort on the sampler.

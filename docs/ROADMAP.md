# Skotel — Implementation Roadmap

Date: 9 October 2026

Version: 1.3  
Requirements reference: [PRD](PRD.md). Starting status: runnable prototype, not the full MVP.

## 1. How to read this roadmap

Progress is based on demonstrated outcomes, not the number of features written. An alpha can be shared to try a subset of features, but the full MVP label is reserved for a release that satisfies every music requirement in the PRD.

Main sequence: compatibility inventory → runtime foundations → sampler → complete synths/effects → complete workflows/editor → device acceptance. Library work can run in parallel once the draft/active-code contract is stable. Compatibility checks are developed alongside each feature. Reuse focused regressions and the existing baseline; do not run full stress/device sessions for unrelated changes. Compare backend audio when that backend is implemented, then exercise representative combinations before release.

Coding remains delegated to **Luna subagents**, as instructed by the user. Work is divided into non-overlapping file/module scopes. Luna's output is reviewed, built, and tested through the actual application path; an agent's report alone is not passing evidence.

## 2. Milestones and completion criteria

| Stage | Required output | Completion criteria | Status |
| --- | --- | --- | --- |
| M0 — Integration path | Strudel editor → QuickJS → C++ synth → APK | Host/emulator checks pass and the basic synth produces sound on SM-X700 | Basic proof complete; user confirmation on 1 October 2026 |
| M1 — Inventory and foundations | Initial public-feature catalog, event/state reference cases, correct clock/state, safe evaluation | Existing foundation checks and a brief audible tablet workflow pass; Updates/recovery preserve active music; M2 interfaces are clear | Complete under M1 plan v1.1; see baseline |
| M2 — Offline sampler | Sample engine, validated default sample package, optional incomplete/unclear-rights families, community bank mapping | Assigned sampler cases pass offline; every sample presented by the app is locally available and playable; missing samples report errors without damaging active music | Complete on 9 October under the agreed default-package scope. T01–T05 Garden comparisons pass; T06 registration, aliases, duration helpers, bounded async loading, and later-load recovery pass fresh web/native checks (248/248 Release host checks; 40/40 focused loader checks). T07 supports both v3 TSV and upstream `strudel.json` imports through the system picker; exact URL/`github:` references resolve offline after process restart. Rejection at the generated-manifest size boundary, cancellation, storage failure, and incomplete-map scenarios preserve healthy state on a disposable Android 14 AVD. T08 records the full profile audit; incomplete and unclear-rights families remain optional and are not offered as playable. Only Garden is bundled. Existing SM-X700 evidence covers Garden playback online and in Airplane mode, plus audible locked/background continuity beyond the seven-second scheduling runway; manual Play/Update/Pause and missing-alias preservation also passed. No device PCM capture or sound-quality measurement was made. See the [T07 report](../build/m2/execution/t07-parent-verification.md), [device report](../build/m2/execution/device-smoke-2026-10-08.md), [M2 baseline](M2-BASELINE.md), and [sample policy](M2-OPTIONAL-SAMPLE-ASSETS.md). |
| M3 — Usable alpha | M2 + minimum library, draft/active workflow, basic feedback | Create/open/save compositions, Play/Update/Pause, text import/export, offline operation, and basic background playback tested on the tablet | Not started; not the full MVP |
| M4 — Complete music backend | All synths/soundfonts, effects, modulation, routing/mixing/orbit in the inventory | Every required audio feature has passing reference evidence; shared checks may cover related controls; no Web Audio fallback | Not started |
| M5 — Full compatibility | Required runtime/helpers/async behavior, complete editor and workflows | Music and workflow corpus passes; complete highlighting and local assistance; no in-scope gaps | Not started |
| M6 — Full MVP | Offline release build and SM-X700 acceptance | Every PRD acceptance gate passes, including representative combined-feature use, physical audio interruptions, recovery, assets, and licenses | Not started |

M0 being "complete" does not mean every Strudel pattern or synth feature is compatible. Current host/emulator/device evidence and its limits are recorded in the [M1 baseline](M1-BASELINE.md); keep that execution record separate from milestone requirements.

## 3. Work packages

### P1. Inventory and foundations — for M1

Use the [simplified M1 plan](M1-IMPLEMENTATION-PLAN.md) and existing [baseline](M1-BASELINE.md).

- Catalog the public music surface, aliases, significant parameters, assets, editor/workflow needs, and milestone ownership. Keep uncertain items pending rather than excluding them.
- Reuse independent pinned-reference event/state cases for the implemented runtime. Detailed API semantics and backend audio comparisons close with each feature.
- Verify nonzero time/state, tempo changes, safe candidate work/adoption, deferred-error recovery, and editor/notification Play without losing draft or active music.
- Check basic audible SM-X700 playback and a short background/lock interval beyond actual lookahead. Reuse earlier evidence for unchanged behavior.
- Resolve shared-runtime dependencies needed by the first sampler bank. Assign exact bank payload/license work to M2 and remaining helper/editor semantics to M5.

**Deliverable:** usable runtime foundations, an owned feature backlog, and a clear M2 entry point. No mandatory long lock-screen timer, full future-backend audio capture, calibrated latency equipment, repeat-count quota, or numerical performance gate.

### P2. Sampler and assets — for M2

Use the [M2 implementation plan](M2-Implementation-plan.md) for task order, interfaces, and acceptance gates. T01–T03 deliver the first sampler slice; all eight tasks are required to close M2.

- Decode/load samples outside the audio callback; provide a sample cache with ownership that is safe across Updates.
- Implement bank names, sample indices, patterned sample selection, pitch/speed, reverse, begin/end, slicing, loops, envelopes, and other parameters according to the reference inventory.
- Bundle only validated sample payloads with manifests and recorded redistribution terms; show only entries present in the packaged/imported catalog. Incomplete or unclear-rights families remain optional under the [M2 asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md).
- Import local community banks and alias their original sources; validate corrupt files, missing samples, duplicates, and unavailable mappings.
- Test drum patterns, polyphony, bank changes during playback, and asset failures without replacing active music.

**Deliverable:** offline sampler APK and comparison results. The first example is `s("bd sd hh sd")`; that example working does not by itself complete the sampler feature set.

### P3. Library and workflows — for M3, completed before M5

- Named compositions, autosave per composition, separate active code, rename, open, and delete.
- Opening composition B while A is playing changes the editor while A's music continues; a successful Update for B does not reset the cycle.
- Text import/export through Android's file picker, including Unicode characters and storage failures.
- Recovery after force-stop without autoplay; access to invalid drafts and the last active code.
- Edit/Play/Update/Pause with the on-screen keyboard; physical shortcuts; errors and basic source-position feedback.

**Deliverable:** alpha for creating and storing local compositions. Release notes clearly identify features that remain unavailable.

### P4. Complete audio backend — for M4

- Complete synths, soundfonts, envelopes, and modulation according to the matrix, beyond the prototype's four waveforms.
- Implement effects and parameter interactions, routing/mixing/orbit, and parameter changes during playback.
- Compare gain, envelopes, pitch, delay timing, filters, and effect behavior against the reference; record accepted sound-character tolerances.
- Check representative synth + sample + effect combinations on SM-X700. Measure capacity and adjust limits when a changed backend or an observed failure warrants it.

**Deliverable:** every required audio feature is available with passing evidence. Related features/aliases can share checks; no per-row test-framework or recording requirement.

### P5. Runtime, editor, and compatibility — for M5

- Close gaps in music helpers, state, async/assets, and scheduling semantics against the reference snapshot.
- Connect event positions to playback highlighting and all in-scope editor feedback; restore the offline documentation/autocomplete catalog.
- Test the Strudel user experience: paste code, edit during playback, failed Update, Pause/edit/Play, switch compositions, and notifications.
- Run the corpus of cross-feature combinations and audit untested items. Reusing upstream sources does not automatically prove compatibility.

**Deliverable:** the complete in-scope matrix passes, the familiar workflow is demonstrated, and users do not need to modify code for in-scope APIs.

### P6. Acceptance and release — for M6

- Exercise representative synth/sample/effect combinations on SM-X700, including editing, orientation changes, Activity teardown, background, and locked-screen playback.
- Test real audio focus loss/regain, calls or equivalent interruptions, headphone disconnection, and stream recovery with explicit resume.
- Test airplane mode from installation onward for every shipped sample and imported bank, plus local documentation.
- Test force-stop/reopen, import/storage failures, Unicode, and invalid drafts without losing compositions.
- Check full feature coverage, source builds, asset/dependency licenses, documented supported loads, and any explicitly agreed performance targets.

Longer soak/stress runs, thermal sampling, or calibrated latency capture are investigations for instability, changed capacity, or an agreed target. There is no automatic fixed-duration or laboratory-equipment requirement. Actual feature, audio, timing, and data failures still block release.

**Deliverable:** release APK, acceptance report, reproducible sources/build, and compatibility notes for the reference snapshot.

## 4. Effort estimates

These are low-confidence person-week estimates from the project start, not remaining work, release dates, or mandatory testing time. Assumption: one experienced audio/Android developer, assisted by AI. Only M2 has been refreshed from partial M1 findings; other ranges remain the initial estimates.

| Work package | Estimated person-weeks |
| --- | ---: |
| Initial inventory/corpus | 1–2 |
| Runtime, clock, evaluation, and device baseline foundations | 2–4 |
| Sampler and offline banks | 6–12 |
| Synths, soundfonts, envelopes, modulation | 4–8 |
| Effects, routing, mixing/orbit | 6–12 |
| Library, import/export, Android lifecycle | 3–5 |
| Editor/feedback and remaining compatibility gaps | 3–6 |
| Acceptance, optimization, and release | 4–8 |
| **Working total** | **29–57 person-weeks** |

The existing M2 refresh is 6–12 person-weeks, with a 2–4 person-week first-bank slice; see the [baseline handoff](M1-BASELINE.md#m2-handoff) for assumptions. The total above simply includes that refresh rather than mixing it with the older 4–8 estimate. It is not a new whole-project assessment.

On the same sequential assumptions, M1 + M2 + library work gives an M3 alpha range of 12–23 person-weeks from the start. Earlier calendar-month conversions are omitted because staffing and actual availability are unset. The alpha still lacks full music/editor coverage.

Review remaining effort after M1 and the first sampler slice using completed work, actual feature gaps, and integration cost. Parallel work can help, but time cannot be divided mechanically by worker count. Simplifying verification does not by itself establish a faster DSP implementation.

## 5. Immediate execution sequence

1. Use the M1 baseline handoff to choose a first local bank and verify its exact payload, license, attribution, and pinned manifest.
2. Deliver one sampler path end to end: `s("bd sd hh sd")` → asynchronous local asset preparation → C++ sample voice → offline Android playback and comparison.
3. Verify missing/corrupt asset rollback, then complete sampler parameters and expand the library and synths/effects according to matrix dependencies.
4. Review M2 effort after the first bank slice using actual asset, audio, and integration work.

Always test APKs locally first. Installation on the user's device follows existing authorization and a currently active wireless debugging address; temporary ports or old pairing codes are not stored as product configuration.

## 6. Evidence and change rules

Each milestone records the reference commit/snapshot, tested build, device and Android version, corpus/tests, results, and remaining gaps. Distinguish host, emulator, physical-device, and user-confirmation evidence.

- A successful build does not prove correct audio; reusing Strudel does not prove every API is compatible.
- Unsupported features are not hidden behind fallbacks or removed from the MVP definition.
- Audio/timing/data failures block the relevant milestone until corrected and retested.
- Changes to the upstream snapshot, target device, or scope are reflected in the PRD and matrix before compatibility claims are expanded.
- Work on MIDI, OSC, Hydra, cloud, or rewriting the language in C++ does not take priority before all MVP requirements are met, unless the user changes priorities.

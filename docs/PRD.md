# Skotel — Product Requirements Document

Date: 3 October 2026  
Version: 1.2  
Status: agreed product requirements unchanged; verification procedures simplified. Numeric performance targets require agreement before becoming release gates.  
Related documents: [Roadmap](ROADMAP.md), [product constraints](PRODUCT-CONSTRAINTS.md), [glossary](../GLOSSARY.md).

## 1. Product purpose

Skotel is an Android application for live coding music using Strudel's language and user experience. Strudel users can bring their code and workflow to a tablet, play offline, and keep music running while the editor is hidden or the screen is locked.

The language and patterns use Strudel JS. All audio output uses a C++ engine; the original Strudel editor runs in a local WebView. Web Audio is not a fallback for features that have not yet been ported.

**Definition of success:** every internal music feature in the reference Strudel snapshot is available through a familiar workflow. Minor differences in sound character are acceptable; a missing internal music feature means the MVP requirements are not met. An alpha with partial feature coverage is not the full MVP.

## 2. Users and device

The primary users are Strudel users who want to create, edit, and play music directly on a tablet. New users can learn from the same examples and local documentation as the reference version.

Primary acceptance device: Samsung Galaxy Tab S8 Wi-Fi **SM-X700**. The on-screen keyboard must be sufficient to complete the main workflows; physical keyboards and shortcuts remain supported. Phone layouts are not an initial priority.

Record the actual Android version, audio output path, and tablet power settings during device testing. The prototype's minimum Android version is API 27; release support decisions must be reviewed against test results rather than build success alone.

## 3. Compatibility reference

| Component | Reference |
| --- | --- |
| Strudel language, editor, and musical behavior | Commit `c57320a2dea420c319ef66ce9af3e2b7c46479ba` in `vendor/strudel` |
| Prototype JS runtime | QuickJS-NG v0.13.0, commit `dec012362bd93876449f3ecff4f835b2eba89bab` |
| Product decisions | User interview and `PRODUCT-CONSTRAINTS.md` |

"Full compatibility" means compatibility with that snapshot within the product scope, not automatic compatibility with every upstream update. Updating the snapshot requires a review of changes and renewed testing.

An [initial feature inventory](COMPATIBILITY-MATRIX.csv) exists and is still being reviewed. Group names such as "sampler" or "effects" are insufficient to declare every feature in that group complete. By full-MVP acceptance, each required API, alias, parameter, and important combination must have coverage and evidence. Select representative reference examples; duplicate examples do not require duplicate checks. M1 catalogs the public surface and dependencies; detailed semantics and comparisons close with the corresponding feature milestone. Shared or parameterized checks can cover related APIs without a separate suite for every row.

## 4. Release scope

| Required for the full MVP | Deferred until after the MVP |
| --- | --- |
| Language, mini notation, patterns, and music helpers in the reference snapshot | MIDI and OSC |
| Samplers, synths, soundfonts, envelopes, modulation, effects, mixing/orbit | Hydra visuals |
| Editor visual feedback, local documentation, and assistance within the reference scope | Cloud synchronization and online collaboration |
| Bundled offline banks with documented redistribution terms and local community bank imports; sample families with unclear rights are optional | Downloading community banks directly from the internet |
| Local library, autosave, recovery, and text import/export | Phone-specific UX optimization |
| Background playback, pause/resume, and audio interruption handling | Platforms other than Android |

Cloud services, accounts, and a backend are not required for the main offline workflows. Deferring internal music features must not be used to declare the full MVP complete.

## 5. Main user workflows

1. The user opens the application; the latest draft appears without autoplay.
2. The user writes or pastes Strudel code, then presses Play.
3. Successfully evaluated code becomes the active code and plays through C++.
4. The user edits the draft while music is playing. New text does not yet replace the music.
5. A successful Update replaces the active code without resetting the musical position. A failed Update displays an error and preserves the previous music.
6. Pause stops the musical position from advancing. Play evaluates the visible draft; success resumes from the saved position, while failure leaves playback paused.
7. The user saves composition A, opens composition B, and edits B. Music from A continues until Update for B succeeds.
8. The user leaves the editor or locks the screen; playback, including generative patterns, continues.

## 6. Functional requirements and acceptance criteria

| ID | Requirement | Acceptance criteria |
| --- | --- | --- |
| FR-01 | Strudel language | The reference code corpus produces equivalent event structures, cycle timing, tempo, and parameters. API renaming or code rewriting is not required. |
| FR-02 | Familiar editor | Reuse the reference editor; editing, evaluation, errors, shortcuts, playback highlighting, and local assistance work. Users can write and play code using the on-screen keyboard. |
| FR-03 | Complete C++ audio | Every music feature in the inventory is available through C++. Parameters are not silently ignored, features are not replaced with generic sounds, and there is no Web Audio fallback. |
| FR-04 | Offline assets | Every bundled or presented sample is available and plays offline after installation. The default package may omit incomplete sample families; omitted or missing samples are not presented as playable. Sample families with unclear recording-level redistribution rights remain optional, as recorded in [the M2 asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md). |
| FR-05 | Community bank imports | Users select local files and map banks to their original sources. Code using those source addresses continues to work unchanged once the assets are mapped. Formats, versions, and asset completeness are validated. |
| FR-06 | Safe Update | Syntax errors, unavailable assets, and hung evaluations do not replace the active code or interrupt the last successfully activated music. Errors are associated with the draft; draft data is not lost. |
| FR-07 | Clock and pause | Update does not reset the cycle. Pause freezes the position; Play evaluates the draft and resumes from that position only if evaluation succeeds. |
| FR-08 | Background playback | Patterns continue to be queried and played when the editor is closed or the screen is locked, rather than merely playing a previously generated buffer. |
| FR-09 | Audio interruptions | Losing audio focus, a call taking over audio, or disconnecting headphones pauses playback. Regaining focus does not automatically restart playback. Resuming requires user action. |
| FR-10 | Local library | Multiple named compositions support autosave, rename, open, and delete. Opening a different composition changes only the editor; it does not automatically replace the active music. |
| FR-11 | Recovery and files | Draft and active code are stored separately, including the identity of the active composition. After the process is stopped and the app reopens, the draft is restored without autoplay; the last active code can be recovered. Text file import/export preserves code content. |
| FR-12 | Actionable errors | Syntax, asset, capacity, and audio errors display causes the user can act on. Failed imports do not damage previously stored banks or compositions. |

FR-06 includes failures during generative queries after the initial validation window. Check recovery with real assets when their backend is implemented. Implementation results belong in the [M1 baseline](M1-BASELINE.md), not in this requirements section.

Play from the notification must follow the same draft/Play contract when a draft is available; differences between notification and editor behavior must not be hidden from the user.

## 7. Application states

| State/action | Required behavior |
| --- | --- |
| Typing | Changes and autosaves the draft; active code remains unchanged. |
| Successful Update while playing | The draft becomes active code; the cycle continues. |
| Failed Update while playing | The draft and error remain available; the active code and previous music continue. |
| Pause | The musical position stops; the draft can be edited. |
| Play from pause | Evaluate the draft; success resumes from the paused position, failure leaves playback paused. |
| Open composition B while A is playing | The editor displays B; A remains active until Update for B succeeds. |
| Activity/editor destruction | The playback service keeps running. |
| Process stopped, then app reopened | Restore the draft and access to stored active code; no autoplay. |
| Audio focus lost/headphones disconnected | Pause; do not automatically resume. |

## 8. Nonfunctional requirements

- The audio callback does not execute JS or JNI, load assets, allocate dynamically, or wait on locks. Those operations happen outside the real-time audio path.
- The audio clock drives scheduling. UI and WebView lifecycle do not control music continuity.
- User code and imported files have resource limits and validation. Limits must not silently discard events or change code semantics.
- Determine supported voice, memory, tempo, and event-density limits from representative SM-X700 use. Prototype numbers are not promises of MVP capacity.
- Build from pinned sources and lockfiles; retain dependency/asset provenance and distribution licenses.
- Controls support touch, keyboard focus, and accessibility labels. Errors are not distinguished by color alone.

Verify behavior with the shortest check that can expose the relevant failure:

| Area | Required outcome | Verification approach |
| --- | --- | --- |
| Playback continuity | Music remains usable while editing, updating, backgrounded, and locked under supported load | Brief development checks beyond buffered lookahead; a representative combined-feature session before release |
| Update responsiveness | Valid code activates without disrupting active music; invalid or hung work preserves it | Focused success/failure/timeout cases; collect phase timings when diagnosing stalls |
| Musical timing | Events, tempo changes, and pause/resume match the reference/product contract | Controlled event/frame comparisons with a documented tolerance |
| Output latency | Playback is responsive enough for the live-coding workflow | Practical device use; calibrated output measurement when investigating noticeable delay or validating an agreed numeric target |
| Persistence | Draft/active recovery and file scenarios pass without loss or autoplay | Relevant lifecycle/file failure checks, including force-stop/reopen |

Fixed-duration soak tests, repeat quotas, and numeric latency/Update thresholds are not default milestone or release gates. Adopt them only for an agreed need or a measured problem.

Longer sessions, repeated stress runs, acoustic capture, and CPU/RAM/thermal/battery sampling are diagnostic tools. Use them for observed instability, changed capacity limits, or release concerns; do not create a quota. Real audio gaps, missing/wrong events, unbounded work, code loss, and failures of the agreed workflows still block the relevant milestone. Before release, exercise representative synth/sample/effect combinations and real device interruptions; a brief M1 check does not replace that coverage.

Assess sound equivalence through the implemented parameters and targeted comparisons. Minor sound-character differences are allowed; functional differences are not. Bit-for-bit identical PCM is not required.

## 9. Agreed architecture

```text
Local Strudel editor in a WebView
                 ↓ user actions / status / source positions
Android playback service + local storage
                 ↓ evaluation / pattern queries
Strudel JS in QuickJS-NG, on a separate worker
                 ↓ scheduled musical events
C++ sampler/synth/effects engine → AAudio → device output
```

Java handles Android platform integration, services, permissions, storage, and lifecycle. Strudel JS preserves the language and patterns. C++ generates audio. Moving the entire language or editor to C++ is not a product requirement.

## 10. Current implementation evidence

Use [build status and verification](BUILD-STATUS.md) for the implementation summary and recorded checks, the [M1 baseline](M1-BASELINE.md) for foundation evidence, and the [M2 baseline](M2-BASELINE.md) for the accepted sampler scope. This PRD defines the product; it does not duplicate the evolving execution log.

M1 foundations are complete under plan v1.1. M2-T03 verifies the bounded Garden sample slice. T04 adds pinned host/browser evidence for selection, pitch, rate/reverse, unit, and regions; T05 adds loops, slicing, ADSR, nudge, and cut behavior for that fixture. T06 registration, alias, duration, bounded async, immutable-catalog, and later-load recovery gates pass; the fresh Release host has 248/248 checks and focused catalog/loader checks have 40/40. T07 imports existing TSV banks and upstream `strudel.json` maps through the Android system picker; local WAV/MP3 payloads preserve original URL/`github:` identities and unchanged source code after offline process restart. Invalid and incomplete imports preserve healthy state. These scenarios pass on a disposable Android 14 AVD. M2 is complete on 9 October under the user's agreed default-package scope: Garden is the only bundled sample family, and incomplete or unclear-rights families remain optional and are not presented as playable. Existing SM-X700 evidence covers Garden playback in Airplane mode, user-confirmed audible playback while locked beyond the seven-second runway, and editor Play/Update/Pause plus missing-alias preservation. PCM capture and sound-quality measurement were not performed. See [T07 execution evidence](../build/m2/execution/t07-parent-verification.md), [device test evidence](../build/m2/execution/device-smoke-2026-10-08.md), and the [M2 baseline](M2-BASELINE.md). Advanced synths/soundfonts, effects/mixing, compositions/files, complete editor feedback/help, and broader helper/async compatibility remain later milestone work; the full MVP is not complete.

## 11. Full MVP acceptance

A release qualifies as the full MVP only if:

1. The feature inventory for the reference snapshot is complete; every in-scope music item has an implementation and passing evidence, with no missing or untested items.
2. The compatibility corpus compares events, timing, parameters, representative sounds, and workflows against the reference. Record each accepted sound tolerance; functional differences are not accepted.
3. All requirements from FR-01 through FR-12 pass, including problematic generative assets, invalid drafts, switching compositions, and recovery without autoplay.
4. SM-X700 passes offline operation, on-screen keyboard use, background/lock-screen playback, real audio interruptions, representative combined-feature workloads, and any explicitly agreed performance targets.
5. Every bundled or presented sample is available offline, has the required source/attribution record, and plays through the native backend. Optional or incomplete sample families are documented and are not presented as available. Builds, sources, and distribution notices can be reproduced.

## 12. Risks and remaining decisions

| Risk/open issue | Required resolution |
| --- | --- |
| API and audio feature inventory is incomplete | Close coverage gaps in the existing matrix with each feature milestone; retain source, scope, and evidence. |
| Browser, async, and time/state semantics | Test on QuickJS and determine adapters without changing musical behavior. |
| Effects/modulation differ despite identical API names | Compare parameters, routing, envelopes, and audio examples against the reference. |
| JS reloads and slow queries disrupt active music | Reproduce the affected Update/query case and fix scheduling or adoption before dependent backend work. |
| Large assets or unclear bank licenses | Pin required, documented assets before bundling; keep unresolved sample families optional under the M2 asset decision. |
| Device clock, thermal behavior, and background restrictions | Reuse device evidence; repeat affected checks after relevant changes or investigate an observed problem. |

Skotel is the working product name. Budget, developer count, release date, and distribution channels have not been finalized. Changing the MVP definition requires an explicit user decision.

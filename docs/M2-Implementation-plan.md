# Skotel — M2: Offline Sampler Implementation Plan

Date: 9 October 2026

Version: 1.3  
Status: complete on 9 October 2026 under the user-approved default-package scope. T06 registration, duration helpers, bounded async loading, immutable catalog replacement, and later-load recovery pass fresh web and Release host checks. T07 accepts both Skotel v3 TSV and upstream `strudel.json` banks through Android's system directory picker; maps, aliases, variants, pitch keys, `_base`, and original URL/`github:` identities survive import and offline process restart without code changes. Invalid/incomplete imports preserve healthy banks and playback. These scenarios pass on a disposable Android 14 x86_64 AVD. T08 records the full map census, while completeness of the website sample profile remains optional; only validated Garden is bundled and absent/incomplete families are not presented as playable. Existing SM-X700 evidence covers Garden playback in Airplane mode, missing-alias preservation, direct editor Play/Update/Pause, and audible locked/background continuity beyond the seven-second scheduling runway. Full M2 acceptance passes for this scope; the full MVP remains later work. See the [device smoke report](../build/m2/execution/device-smoke-2026-10-08.md) and [9 October import verification](../build/m2/execution/t07-parent-verification.md).
References: [M2 baseline](M2-BASELINE.md), [optional sample asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md), [PRD](PRD.md), [roadmap](ROADMAP.md), [M1 baseline and handoff](M1-BASELINE.md), [compatibility matrix](COMPATIBILITY-MATRIX.csv), [agent guide](../AGENTS.md).

## 1. Outcome and scope

M2 delivers an offline C++ sampler, a documented/validated set of bundled samples, and local community-bank imports that preserve Strudel names and source addresses. At the user's direction, the full canonical website sample profile is not required in the default install. Only samples that exist in the validated packaged/imported catalog may be shown or suggested as playable. Unclear-rights and incomplete families remain optional audit entries under the [asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md). Available sample code must work through the existing editor, JS worker, scheduling service, and native renderer; a missing reference must report an error without replacing healthy playback.

Start with `s("bd sd hh sd")`, then complete the sampler surface. One working drum pattern or one compact bank is a first slice, not M2 completion. Minor sound-character differences are acceptable; missing controls, wrong selection/timing, generic oscillator substitutions, and Web Audio fallback are not.

| M2 owns | Work retained in later milestones |
| --- | --- |
| Sample decoding, immutable PCM storage, selection, pitch/speed, reverse, regions, loops, slicing, cut groups, and sample duration/envelope behavior | M4: complete synths, soundfonts, effects, modulation, routing/mixing/orbit, and their sample interactions |
| Bundled sample manifests, original aliases, local imports, original-source mappings, and asset validation | M3: named compositions and text import/export |
| Sample registration/loading helpers and bounded async behavior needed for sample code, including later generative asset failures | M5: remaining general helper/async semantics, editor highlighting, documentation, and assistance |
| Sampler-specific offline, Update, recovery, pause/resume, and background checks | M6: complete combined-feature release acceptance and real physical interruptions |

Shared controls are not excluded by this split. M2 implements their sampler behavior and records remaining M4/M5 interactions. MIDI, OSC, and Hydra remain deferred under the PRD.

## 2. Starting point and source map

The [M1 v1.1 assessment](M1-BASELINE.md#current-gate-assessment-plan-v11) establishes the clock, bounded evaluation, candidate adoption, recovery, persistence, and brief SM-X700 playback foundation. Reuse it; reopen a foundation issue only when sampler changes expose a regression.

The parser and native event model now recognize sample `s`/`sound` events without oscillator notes, prepare Garden fixture aliases and bank prefixes, and render patterned array or pitch-key selection, pitch/frequency, speed/reverse, `unit`, and normalized regions. T06 installs the sample registration, alias, duration, and bounded loading helpers against local catalogs. T07 imports either v3 TSV manifests or upstream `strudel.json` maps through the system directory picker and resolves unchanged original source references offline after restart. The complete canonical website asset profile remains optional; only validated local catalog entries are presented as playable.

| Existing location | M2 use |
| --- | --- |
| [JS adapter](../web/src/runtime-entry.mjs) | Preserve event values and Strudel semantics; add sample-related scope/loading support |
| [QuickJS session](../native/src/quickjs_session.cpp) | Distinguish sample events from synth events; validate controls; integrate bounded sample preparation |
| [Event types](../native/src/audio_types.h), [renderer](../native/src/audio_renderer.cpp), [engine](../native/src/native_engine.cpp) | Carry prepared sample references, render voices, retain buffers across generations, and recover failed programs |
| [Android service](../android/app/src/main/java/cc/skotel/MediaPlaybackService.java), [native bridge](../android/app/src/main/java/cc/skotel/NativeBridge.java), [JNI](../native/src/jni_bridge.cpp) | Supply packaged/private assets and import results independently of Activity lifetime |
| [Pinned sampler](../vendor/strudel/packages/superdough/sampler.mjs), [sample selection utilities](../vendor/strudel/packages/superdough/util.mjs) | Reference selection, maps, playback rate, regions, duration, and cut semantics |
| [Pinned controls](../vendor/strudel/packages/core/controls.mjs), [patterns](../vendor/strudel/packages/core/pattern.mjs) | Reference aliases, defaults, loop controls, and slicing transformations |
| [Website profile](../vendor/strudel/website/src/repl/prebake.mjs), [standalone REPL profile](../vendor/strudel/packages/repl/prebake.mjs) | Resolve the different default-bank profiles and alias dependencies |
| [Reference runner](../web/reference.mjs), [Node checks](../web/check.mjs), [host checks](../native/src/host_check.cpp), [Android smoke](../android/app/src/androidTest/java/cc/skotel/SmokeInstrumentation.java) | Extend existing verification instead of introducing another framework |

At the M1 handoff, the matrix assigned 17 rows directly to M2: ten sampler controls and seven website sample-profile asset rows. T01 moves `loopBegin`/`loopEnd` into direct M2 ownership, adds four sample-helper rows and the Mot4i Garden first-slice asset, for 24 direct M2 rows. The regenerated matrix also assigns nine shared controls to M2/M4 and seven sampler transforms to M2/M5. Under the user's 8 October decision, incomplete profile asset rows are optional for default packaging; assigned sampler APIs and behavior remain in scope. Preserve row IDs and record shared ownership or justified milestone changes.

## 3. Implementation contract

### Events and rendering

- Keep public cycle fields `begin`, `end`, `wholeBegin`, and `wholeEnd`. Sample-region `value.begin`/`value.end` are separate values; do not confuse them with event timing.
- A sample event identifies the original sound/bank and variant, prepared buffer, and implemented playback parameters. Do not require `note` or `freq` for an unpitched drum. Preserve existing oscillator events.
- Resolve names and validate parameters on the worker side. The queue carries bounded playback data and stable buffer references, not file paths to load in the callback.
- Decode before scheduling. Retain source sample rate/channel metadata and document conversion/resampling so rate, duration, mono/stereo behavior, and pitch match the reference.
- Reuse fixed voice storage and the audio clock. The callback must not execute JS/JNI, access files/network, allocate, wait on locks, or free the last owner of a sample buffer. Retire buffers on a non-audio thread after queues and voices release them.
- Match the reference's natural sample tails, explicit duration/clip/envelopes, and loop/cut behavior. Do not truncate every sample at the mini-notation subdivision merely because the synth prototype uses an event end frame.

### Asset preparation and safe adoption

The M1 handoff's requirement to prepare aliases before adoption applies to the initial bounded candidate/query window and explicitly registered dependencies. Arbitrary generative JS can introduce a new sample later; do not try to enumerate every future alias or reject generative patterns merely because their future is not statically known.

1. Resolve and decode dependencies encountered during candidate preparation before accepting it. Candidate registrations and source mappings remain isolated until adoption.
2. Keep JS pattern queries synchronous; resolve newly encountered assets outside JS querying and outside the audio callback, before their events are due.
3. Use existing worker/admission/cancellation machinery where possible. Add only the bounded loading/job support demonstrated necessary by real sample cases. File decoding must not starve active queries.
4. Apply memory, file, pending-work, and decode-time limits. Reuse ready buffers; retain buffers needed by active voices and the healthy predecessor. No unbounded eager decoding of the whole catalog.
5. Missing/corrupt assets, exhausted capacity, or loading that cannot meet safe scheduling headroom produce an actionable error rather than a skipped event or generic sound.
6. Failure before adoption leaves healthy A playing and draft B available. A later failure in B uses M1 recovery to restore A at the current phase, without overwriting the failed draft or persisted healthy active code. With no healthy predecessor, pause and report the cause. Pause/focus cancellation cannot later adopt or resume a pending job.

### Offline identity and imports

A bank manifest records original source identity, aliases, variant order and root-note metadata, local payload mapping, format/version, size/hash, and license/attribution. Preserve upstream map forms and source resolution; an internal manifest must not require users to rewrite Strudel code.

Original URLs and `github:` references act as identities for installed local mappings. They do not trigger downloads. Android assets and accepted imports must remain readable by the service after the editor closes and after restart. Copy imported data into validated app-private storage when that is the simplest durable path.

Imports prepare a new bank version before publishing it. A failed or cancelled import leaves previous banks, source mappings, compositions, and playback intact. A replacement affects future accepted work; queued/playing samples and the retained healthy predecessor keep their existing buffers.

## 4. Tasks and order

Keep these tasks in one document. Split a task further only when implementation reveals an independently reviewable change; separate task documents are not needed initially.

| Task | Result | Depends on | Main owner |
| --- | --- | --- | --- |
| M2-T01 | Source-backed sampler scope, first bank, profile, formats, and decoder decision | M1 | Coordinator |
| M2-T02 | Local asset resolution, miniaudio decoding, and safe PCM ownership | T01 | Luna native worker; Android asset bridge as needed |
| M2-T03 | Unchanged first drum pattern plays offline through C++ | T02 | Luna runtime/native worker |
| M2-T04 | Reference sample selection, pitch/speed, and regions | T03 | Luna runtime/native worker |
| M2-T05 | Loops, slicing, sample envelopes/duration, and cut groups | T04 | Luna runtime/native worker |
| M2-T06 | Sample helpers, async registration, and generative asset recovery | T03; integrate T04/T05 | Luna runtime/native worker |
| M2-T07 | Local community-bank imports, codec acceptance, and persistent original-source mappings | T06 resolver/registration contract | Luna Android worker; native changes coordinated |
| M2-T08 | Required bank coverage, sampler acceptance, and handoff | T01–T07 | Luna for remaining code; coordinator for review/verification/docs |

T01 decisions are recorded. Implement T02 → T03 first, then normally T04 → T05 → T06 → T07 → T08. T06 may move earlier if a selected reference case needs registration/await. Shared runtime/native files have one coding owner at a time. Parallel Android work is useful only after its asset interface is settled and file ownership does not overlap.

### M2-T01 — Settle assets and the sampler surface

1. Reconcile current sampler rows and pinned sampler/control/helper sources. Add missing semantics, aliases, relevant combinations, and implementation-task ownership to the existing matrix.
2. Use the pinned website REPL preload as the reference profile, retain every required and optional row in the matrix, and assign exact manifest/payload pinning to T08. Apply the documented optional scope to sample groups with unclear redistribution rights.
3. Use Mot4i Garden only as an isolated first-slice bank fixture for `bd`/`sd`/`hh`; do not substitute it for the canonical website profile's default banks. Its commit-pinned README grants use, sharing, and adaptation with source credit; the selected manifest and every payload hash/size are recorded below.
4. Use miniaudio v0.11.25 for host/Android decode and PCM conversion of observed website-map formats. A T01 suffix review of the six tracked maps in [website/public](../vendor/strudel/website/public/) plus inline Dirt found only WAV/MP3 in the current references; T08 re-censuses after pinning. T07 owns the local-import codec matrix and explicit rejection of unsupported formats.

**Done when:** T01's source-backed profile, first-bank, format, and decoder decisions are recorded, and the matrix assigns their work. The Garden subset has a verified source-credit grant. Tidal, 74 Dirt files, Uzu drumkit, and Mridangam are optional for the default package by user decision; this changes no source license or grant.

### M2-T01 decisions and evidence

**Canonical profile.** Use the pinned website REPL preload in [`prebake.mjs`](../vendor/strudel/website/src/repl/prebake.mjs#L13-L158) as the reference behavior profile, matching the M1 browser reference environment. The M1 captured audio selects Tidal's `tr909` bank ([capture record](../build/m1/reference/audio-evidence.json)); it is not Uzu drumkit playback evidence. Keep every mapped family in the audit. The default app currently bundles the 18-file Garden fixture only. Piano, VCSL, Uzu wavetables, Dirt `num`, Tidal drum machines, Uzu drumkit, Mridangam, and the 74 unresolved Dirt recordings remain optional for default packaging; some have incomplete payload coverage, while rights questions for the unresolved groups remain unchanged. This optional default scope does not change any license. Only validated packaged/imported entries may be surfaced as playable. The standalone profile in [`packages/repl/prebake.mjs`](../vendor/strudel/packages/repl/prebake.mjs#L23-L48) differs and does not load Uzu wavetables. The local runtime implements sample registration/loading helpers. See [the optional asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md).

**First-slice bank.** Use only the `garden_bd`, `garden_sd`, and `garden_hh` variant arrays from Mot4i Garden as a separate local fixture. Keep those upstream map keys; for T03's isolated local manifest, map the selected variants to event aliases `bd`, `sd`, and `hh` only for `s("bd sd hh sd")` and its paired reference. This does not replace or redefine the canonical website profile's default mappings or establish default-profile selection compatibility. Pin the source to commit [`e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13`](https://github.com/mot4i/garden/tree/e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13). Its `strudel.json` is 1,798 bytes with SHA-256 `CCBDDAC3DF59E576C92504CFBC5BE4E211900852A4C77EEAC921E8B20D006A95`; its `_base` points to mutable `main`, so packaging must override that base with the pinned commit or local root. The pinned [README](https://github.com/mot4i/garden/blob/e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13/README.md) permits use, sharing, and adaptation with source credit; retain Mot4i attribution. This is an explicit README grant, not an SPDX license. All 18 selected payloads were fetched at that commit, returned HTTP 200, and were verified as RIFF/WAVE:

| Alias | Pinned source path | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| `bd` | `garden_bd/kick01.wav` | 143,672 | `E286B785B1CD9745C1880E43E4FA05C797DDE75A900869810A6B1B463E7BD5CA` |
| `bd` | `garden_bd/kick02.wav` | 136,640 | `59C9FDE53142C0D55B96F9BC1167C20C0A3817D03DA94459C1A2D9FC9F683D99` |
| `bd` | `garden_bd/kick03.wav` | 101,486 | `4EF1CC1774FD696A59AEF746FDAD83BA8AEE8E08C6A3B4B30914108FADF0961A` |
| `bd` | `garden_bd/kick04.wav` | 108,518 | `CBB5B5EC9EDCD0A6EAD73BF179ECCD6C4B5458D3CEE16F698E6E73239A20515A` |
| `bd` | `garden_bd/kick05.wav` | 345,644 | `47806B39C7848A2BB052A80FA28EC3EE78A65D3E791764F655C1A280E37AE2B9` |
| `bd` | `garden_bd/kick06.wav` | 149,882 | `FB650D693A9231CBA7526A5946DA8BC3EFB8BB75AEEDC53EE28E16F2C47494C1` |
| `bd` | `garden_bd/kick07.wav` | 144,044 | `A3A38A03427904F70D9D6319FA0F2B7F63F327557209997F01B70E5405645CEE` |
| `bd` | `garden_bd/kick08.wav` | 126,428 | `245075F5A6B1E3D4F5FD791AD43EF2A27B62F86F440FA5AC34566EEFA47352A6` |
| `bd` | `garden_bd/kick09.wav` | 43,682 | `95B554CAD7832D62C77E1B89936EF18F97F3E541CCBBB34F69B44F6378017E0F` |
| `bd` | `garden_bd/kick10.wav` | 133,628 | `E86100C0AFC68448A5FE4DA0808DB7720761A28B53FD2472C4527DB946054F4A` |
| `sd` | `garden_sd/snare01.wav` | 188,672 | `E7461B0E4B6534DDAD1E22CB79D9D04897169E549325CEE672B24CAC67DC3313` |
| `sd` | `garden_sd/snare02.wav` | 91,640 | `74EF4A897156BE37E1226620B3E4970F1A51A9B1F8BC5C5ABF6633F0F53E9F5B` |
| `sd` | `garden_sd/snare03.wav` | 135,236 | `DA5AD2A83E03E7043053E392521E24ACAE0447A349E6F7D291E53BE3ACE097A4` |
| `sd` | `garden_sd/snare04.wav` | 56,318 | `00C5A65CC7A4EE24113369DC269C69E96EC6D82968B64CF3B195FA08575A5AD6` |
| `hh` | `garden_hh/hihat01.wav` | 190,082 | `24C5A2F1658ED0DA0F76892941D6C4242374D8872036A79279A8A9E3E18FB7CF` |
| `hh` | `garden_hh/hihat02.wav` | 97,268 | `305B2F7723528FB42417FE605CA7DAAFD18BFA8B849F27C4EAA41728292435E1` |
| `hh` | `garden_hh/hihat03.wav` | 149,012 | `EE9BD05F3278456B74CB152D4B24957E731845DC4D543E39C9C7D51E3998DDD5` |
| `hh` | `garden_hh/hihat04.wav` | 72,044 | `66DEB0216E67F8960B9FC394988B8F1AA7B56986681AFA22770D897A3F26D687` |

The payload total is 2,413,896 bytes (about 2.30 MiB). Preserve source array ordering; upstream `n` defaults to 0 and selects rounded, modulo-wrapped array indexes. This compact bank does not replace the website profile census. Under the user's 8 October decision, it is sufficient for default asset scope if the package is reproducible and only its playable entries are exposed. The Uzu drumkit stays in the T08 audit as an optional group because the root notice's scope for contributor-provided WAVs remains unclear.

**Decoder and format boundary.** Use [miniaudio v0.11.25](https://github.com/mackron/miniaudio/tree/9634bedb5b5a2ca38c1ee7108a9358a4e233f14d), commit `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d`, under MIT-0. Its pinned README/header documents WAV, FLAC, MP3, Android/Windows support, and decoder-side output conversion. Configure `ma_decoder_config_init(ma_format_f32, 2, 48000)` and read with `ma_decoder_read_pcm_frames`, matching the native F32 stereo 48 kHz output; define `MA_NO_DEVICE_IO` so the dependency supplies decoding/conversion only and cannot compete with AAudio. This single decoder API avoids separate codec-specific conversion wrappers.

The T01 suffix review of the six tracked website sample-map snapshots and inline Dirt paths found WAV and MP3 in the current references, with all inline Dirt files WAV. This is not a pinned or exhaustive profile codec guarantee because the website maps use mutable URLs. T08 must pin and re-census required maps plus inline Dirt before required offline-coverage claims. The selected Garden `garden_bd`/`garden_sd`/`garden_hh` fixture arrays are WAV; unselected Garden maps include MP3 and are outside this first slice. The upstream import picker also offers M4A, FLAC, AAC, and OGG, but its `audio/*`/extension filter does not prove those formats are mandatory or decodable. Miniaudio covers WAV, MP3, and FLAC, not M4A, AAC, or OGG. T07 owns a source-backed import codec case matrix; unsupported inputs must be rejected explicitly, never silently accepted or treated as implemented.

**Sampler semantics and ownership.** Preserve pinned selection, playback, loop, and cut behavior from [`sampler.mjs`](../vendor/strudel/packages/superdough/sampler.mjs#L56-L107) and [`util.mjs`](../vendor/strudel/packages/superdough/util.mjs#L71-L110): array `n` wrapping, closest-key pitch-map selection, transpose, speed/reverse/zero-speed, natural-duration regions, normalized loops, and 10 ms cut-group fade. T04 owns selection/rate/regions; T05 owns loops, transformations' emitted sample fields, duration/envelopes, and cut behavior; T06 implements `samples`, `aliasBank`, `soundAlias`, and async `getDuration`/`getDur`. Generic transform semantics remain M5. The complete website sample profile is not installed; T06 helper implementation and host verification are recorded in the [T06 gate](../build/m2/execution/gates/leaf-t06.md).

### M2-T02 — Prepare and retain local samples

1. Add the minimal registry/manifest reader and the pinned miniaudio v0.11.25 decoder. Configure decoder output as F32 stereo at 48 kHz with `MA_NO_DEVICE_IO`. Provide the same logical asset resolver to host fixtures and the Android service; do not depend on WebView fetch or temporary picker permissions.
2. Decode the first bank's files into immutable PCM. Validate metadata, nonempty frames, channel/rate handling, malformed files, arithmetic/size bounds, and resource limits before publication.
3. Cache by stable asset/version identity so variants sharing a file do not decode repeatedly. Keep registry lookup and allocation outside the callback. Pin in-use buffers and reclaim them on the worker after audio use ends.
4. Package the first validated files and notices from source/build inputs. Exercise a real missing file and a corrupt file through this loader, not only the old injected asset-error string.

**Done when:** host and Android obtain matching prepared assets, failed loads publish nothing, and buffer lifetime is safe across Update, Pause, recovery, and shutdown. Record decoded memory as well as compressed payload size; a cache must remain bounded without evicting live buffers.

#### Resolver seam and partial verification (acceptance pending)

- `SampleAssetSource::read(logicalPath, maximumBytes, bytes, error)` is the host/Android storage boundary. The host fixture reads the packaged asset root; the Android JNI bridge adapts the service-owned `AssetManager`. Both use the same `SampleAssetStore` manifest, alias ordering, path validation, and decoder. `is_safe_sample_asset_path` is the shared logical-path rule; the host backend canonicalizes resolved files and rejects symlink escapes from its root.
- Seven-column manifest entries pin compressed size and SHA-256. `prepare(entry)` verifies both before decoding or cache publication; it returns immutable interleaved PCM and source/output conversion metadata, reusing the `source@version:path` cache key. Preparation stays off the callback; `NativeEngine::create` prepares this bounded Garden manifest before AAudio starts.
- Limits are 64 KiB per manifest, 64 entries, 1 MiB per compressed asset, 16 MiB per decoded sample, and 64 MiB total cached PCM. The cache does not evict; exhaustion rejects a load. The host check reports compressed payload bytes and actual decoded PCM bytes when run. The Garden preload is an isolated T03 fixture, not the canonical website sample profile.
- `NativeEngine` retains the cache across Update, Pause, predecessor recovery, and queued playback. T03 should put only non-owning `const PreparedSample*` references in callback-side events/voices; the engine cache pins them for its lifetime. Shutdown stops AAudio and joins workers before the candidate worker clears the cache. Do not refcount, allocate, decode, or release the final PCM owner in the callback.
- On 5 October 2026, `./scripts/build.ps1` passed the fresh web check and all 157 native host checks. The host decoded 18 Garden assets: 2,413,896 compressed bytes and 3,215,168 bytes of F32 stereo 48 kHz PCM.
- The fresh `app-debug.apk` contains both `arm64-v8a` and `x86_64` libraries; APK SHA-256: `021088B524A135ABFDB88AD15A28673671E66812F0968D9CDC8820367D52B489`.
- The host symlink-escape regression was skipped because Windows denied symlink creation.
- A disposable Android 14/API 34 x86_64 AVD with Wi-Fi disabled passed the packaged sample Update/Play path through the service-owned `AssetManager`. Android runtime sample access was exercised, but decoded host/Android PCM parity was not measured; T02 acceptance remains partial. The physical SM-X700 was not touched.

### M2-T03 — Complete the first end-to-end slice

1. Extend native event parsing and scheduling for sample events. Accept `s("bd sd hh sd")` without a note/frequency; preserve aliases, variant defaults, onset timing, gain, and ordinary sample tails.
2. Add a C++ sample voice to the existing renderer. Preserve oscillator playback and allow representative sample polyphony without silently dropping voices.
3. Carry prepared buffers through the existing generation/adoption path. Reject missing/corrupt candidate assets while the previously healthy program continues; retain the draft and error. Verify successful Update preserves cycle and Pause/Play follows the current draft contract.
4. Capture an independent pinned-browser reference with the same isolated Garden-to-`bd`/`sd`/`hh` mapping and payloads. Compare event aliases/onsets and representative rendered output, then play the actual APK offline on SM-X700. This first-slice comparison does not prove compatibility with the canonical website profile's default banks.

**Done when:** the unchanged drum source produces the intended distinct samples through C++, offline; reference comparisons and real asset-failure preservation pass. T01–T03 complete the first slice only. Record its build identity and results before expanding controls.

#### T03 evidence snapshot (5 October 2026; physical-device clause pending)

- `node web/reference.mjs --capture --output build/m2/t03/garden-event-capture.json` captured 12 cases across 22 query windows. `REF-08-garden` confirms `bd`, `sd`, `hh`, `sd` at cycles 0, ¼, ½, and ¾ for the unchanged source.
- The pinned browser renderer loaded the Garden `bd`/`sd`/`hh` default WAVs with HTTP 200 and no decode errors. Its 48 kHz stereo PCM16 output has 96,000 frames and SHA-256 `c80e0fcf1df8545729fade3749c46dc275dc1c7e40d11d9fa5032954366468ea`.
- Compared with the first two seconds of `build/m2/t03/garden-native.wav`, browser and host output align at zero-frame lag with correlation 0.999845 and normalized RMS error 0.006511. After the first 1 ms, correlation is 0.999915 and RMS error 0.004823; the remaining startup difference is consistent with the browser's 1 ms default attack, which T05 owns.
- `SmokeInstrumentation` passed on the disposable AVD with `setcps(1); s("bd sd hh sd")`; the test checks logical playback and recovery, not captured Android PCM or sound quality.
- Host, pinned-browser, and disposable-APK evidence close the first Garden slice. The plan's physical SM-X700 playback requirement remains unverified; no M2 or device acceptance is inferred from this subset.

### M2-T04 — Selection, rate, reverse, and regions

1. Match `s`/`sound`, colon notation, `n`, patterned selection, `bank`, aliases, variant ordering, and the pinned index rounding/wrapping rules. Cover pitch-keyed maps as well as arrays.
2. Match default sample pitch and `note`/`freq` selection/transposition where consumed by the reference. Implement playback rate, negative-speed reverse, zero-speed behavior, `unit`, and sample-rate conversion without inheriting oscillator-only validation.
3. Implement sample-region `begin`/`end`, including their interaction with speed, reverse, and natural duration. Validate nonfinite inputs and reproduce supported boundary behavior rather than inventing clamping or ranges.
4. Add shared event/audio comparisons for these semantic families. Verify parameter changes and bank/variant changes during playback preserve phase and buffer safety.

**Done when:** selection and rate/region behavior match the pinned implementation, including patterned values and aliases. Wrong sample/pitch/region behavior blocks this task; JS event pass-through alone is insufficient.

#### T04 evidence snapshot (5–6 October 2026; isolated interaction checks run)

- `node web/reference.mjs --capture --output build/m2/t04/garden-event-capture.json` captured 14 cases across 24 query windows. REF-09 covers Garden selection and bank notation; REF-10 covers patterned playback controls.
- The pinned browser capture returned `status: ok`, six local sample loads, no load/decode/browser errors, and a stereo 48 kHz PCM16 WAV with 96,000 frames. Its SHA-256 is `e6bdf31214ae14966faf2b38743bfd4df2644645daf13cfb85485aaaa9fea3ae`; the report is under `build/m2/t04/garden-audio/5c5bfaa7-dede-43b1-8c96-0b3ed40e7ce2/`.
- `build/m2/t04/garden-native.wav` compares with the browser WAV at zero-frame lag: correlation 0.999759 and normalized RMS error 0.021947. After the first 1 ms, correlation is 0.999816 and normalized RMS error is 0.019209; startup envelope behavior remains T05 work.
- The six-line T04 WAV is one mixed render and does not isolate individual controls. New native assertions separately verify positive and negative speed with `begin=0.25,end=0.5`, including the reversed-buffer region offset and silence after the Strudel slice duration; another assertion verifies `unit("c")` with `begin=0.25,end=0.75` and natural stop. The Android smoke remains logical-path evidence only.
- At the T04 checkpoint, fresh web checks passed 14 reference cases and the host-only run passed 183/183 checks, including the new T04 boundaries. That checkpoint is superseded by the fresh T06 integration evidence in the [M2 baseline](M2-BASELINE.md): 248/248 Release host checks and 40/40 focused loader/catalog checks. An earlier full `-SkipApk` run reported three failures in the existing boundary-voice scenario but did not capture the Play error; a later run passed those checks. The symlink-escape regression was skipped because Windows denied symlink creation.
- On 6 October, `SmokeInstrumentation` passed on the SM-X700 (Android 16/API 36) with `goodSource=setcps(1);s("bd").speed(-1).begin(0.5).end(1)`. APK SHA-256 `74D0A7DD9349DF75181AE3770280B60BC629EEC762402FB137A7D23AAB711A97` matched the installed `base.apk` after `adb install -r`. This verifies logical service Update/Play/recovery for that sample source, not PCM capture, audible output, reverse/region frame mapping, or natural-stop timing. The smoke overwrote Skotel draft/active test state and stopped playback, as authorized; no app-data clear or package uninstall occurred.


### M2-T05 — Loops, slices, tails, envelopes, and cut groups

1. Implement `loop`, `loopBegin`/`loopb`, and `loopEnd`/`loope`, preserving their region and duration semantics.
2. Reuse upstream transformations for `chop`, `slice`, `splice`, `striate`, `loopAt`, and other sampler helpers found in T01. Implement the emitted playback fields and relevant CPS interactions; do not rebuild the pattern language in C++.
3. Implement sample gain, default and explicit duration, `clip`, sampler ADSR behavior, and `cut` groups against the pinned trigger path. Record remaining shared modulation/effect interactions for M4 rather than marking them complete.
4. Compare representative loops, slices, sustained/polyphonic samples, and cut transitions. Exercise region/rate/envelope combinations and verify capacity failures are surfaced without silent event/voice loss.

**Done when:** every sampler behavior assigned here has passing event and representative audio evidence, with aliases covered by shared checks. No tail, loop, or cut rule is approximated by the prototype's fixed synth duration.

#### T05 evidence snapshot (7 October 2026)

- `web/check.mjs` separately compares the 10 T05 event cases REF-11–REF-20 in `web/fixtures/compatibility/manifest.json`. They cover sampler controls and aliases, `chop`, `striate`, `slice`, `splice`, `loopAt`, `fit`, and `loopAtCps`.
- The full host run passed 217/217 checks. Native PCM assertions cover loop points, reverse-region loops, explicit duration and ADSR, velocity, default release, transformed sample playback, positive and negative nudge, and cut-group ordering. Windows skipped the symlink-escape check because it denied symlink creation.
- The pinned browser capture loaded three Garden samples and reported no sample-load, decode, browser, or Strudel errors. The reference WAV is stereo 48 kHz PCM16, 96,000 frames, SHA-256 `e1c3fcb20921bad2dec374ae197887f59cb5f7709beddac2aa077e5a439550ef`.
- `build/m2/t05/garden-native.wav` matches the reference at zero-frame lag with correlation 0.9999999992, normalized RMS error 0.000042635, and maximum absolute error 0.000030518. The native WAV SHA-256 is `3004f1ea4562110cb32fc30dd22dccd6e909018582e2fbd60edf29114ff87aff`.
- This closes T05's isolated Garden fixture host/browser subset. It does not prove the canonical website profile, imports, Android PCM, or full M2 acceptance.
- The first authorized 7 October SM-X700 `SmokeInstrumentation` run failed because native status JSON omitted its closing `}` after Play. `Impl::status_json()` now emits the closing delimiter; app APK SHA-256: `2A26F2403406E136CD103ECEE387EB4D9B1CCB45228EF0E4708AB14F67856E9C`.
- The first approved fixed-build rerun parsed the Play response, then failed at deferred candidate adoption because `s("<sine sampler>").slow(8)` was rejected as unsupported during candidate prefill. After changing the fixture to `.slow(12)`, a second approved run failed at the same assertion at cycle 4.12; that invalid event was still inside the candidate prefill window. The error reported playback active. Playback was paused via Skotel's existing Pause action after each failure. Neither run is a T05 device pass or provides Android PCM/audibility evidence.
- The existing host recovery cases use delayed unsupported assets at `.slow(12)` from a fresh cycle and `.slow(18)` after the predecessor has advanced to cycle 6. The Android test begins its candidate later, so `.slow(12)` was not sufficiently delayed. Luna changed the test fixture to `.slow(18)`, matching the existing host boundary. `:app:assembleDebugAndroidTest` succeeded; revised test APK SHA-256: `1AEF0287E2CB2956F449A23734C74A22F74A7B55F6E3F725101282E0F8E5EA75`. After renewed approval, a direct `SmokeInstrumentation` run passed 1/1 on physical SM-X700 (Android 16/API 36). The installed app/test APK hashes matched local builds: `2A26F2403406E136CD103ECEE387EB4D9B1CCB45228EF0E4708AB14F67856E9C` and `1AEF0287E2CB2956F449A23734C74A22F74A7B55F6E3F725101282E0F8E5EA75`. `goodSource` was `setcps(2);s("bd").loop(1).loopBegin(0.25).loopEnd(0.75).duration(0.5).clip(0.5).attack(0.02).decay(0.1).sustain(0.4).release(0.3).gain(1.25).velocity(0.5).cut(2).nudge(-0.01)`. The test overwrote draft/active state and stopped the service. This proves logical service/recovery/pause/lifecycle assertions, not Android PCM or audibility.



### M2-T06 — Registration, loading helpers, and later failures

1. Add the sample-related helpers identified in T01, including supported `samples(...)` map/source forms, bank aliases, and duration queries. Reuse pure upstream code where it can run without browser audio; keep audio creation in C++.
2. Support the bounded async evaluation/job handling needed by unchanged sample-registration/await examples. Preserve public return/error behavior and cancellation; the current synchronous evaluation adapter may need a narrow change. General unrelated async helpers remain M5 work.
3. Resolve mapped sources locally. Prepare assets discovered in later generative windows before their events are due, while healthy active queries continue. Deduplicate work and reject obsolete job results by request/generation identity.
4. Exercise a valid alias first encountered later, a later missing/corrupt asset, load timeout/capacity failure, and Pause/supersession during loading. Verify healthy-A recovery, failed-draft persistence, and no automatic resume.

**Done when:** sample registration/helper reference cases work offline and generative loading passes through actual files/decoding. The initial validation window is not treated as proof that all future assets are available. Cancellation cannot mutate the active registry or accept stale music.

### M2-T07 — Import community banks without changing code

1. Use Android's system picker for a local bank's manifest and files. Start with an upstream-compatible manifest plus directory selection; add archive handling only when a required input format warrants it.
2. Let the user associate the bank with its original source address. Preserve map names, base paths, relative paths, variants, and pitch metadata; normalization must not accidentally merge distinct source identities.
3. Validate format/version, completeness, decode support, paths, size limits, duplicates/conflicting mappings, and storage failures before publishing an import. Prevent paths from escaping the import root; define an explicit replacement choice for an existing source mapping.
4. Persist accepted mappings and payloads in service-accessible storage. Reload them after process restart without autoplay. Test unchanged `samples("<original-source>")` code in airplane mode, including failure/cancellation and an import attempted while music plays.

**Done when:** a real local community bank works through its original Strudel source reference after restart; a rejected import leaves existing banks, draft/active code, and playback unchanged. Import UI belongs to assets; composition file workflows still belong to M3.

#### T07 verification snapshot (9 October 2026)

- A fresh `scripts/build.ps1` run passed the 14-case web check, 10 T05 event checks, Release host suite (248/248), and app APK assembly for `arm64-v8a` and `x86_64`. `:app:assembleDebugAndroidTest` also passed.
- On a disposable Android 14/API 34 x86_64 AVD, the real system directory picker imported upstream Mot4i Garden `strudel.json` and selected local WAVs/NOTICE. Regressions covered array, string, and pitch-keyed maps; root/nested `_base`; exact `github:` identity; its pinned raw GitHub map URL; and unchanged `samples(...)` code. Existing v3 TSV WAV/MP3 imports, replacement, and multi-source retention still pass.
- Wrong-version, missing/corrupt payload, traversal, unsupported-codec, entry-cap, 256 MiB storage-cap, source-conflict, cancellation, provider-read failure, and incomplete upstream-map scenarios reject without changing the prior catalog and healthy draft/active/playback state.
- A retained-size regression pads a valid `strudel.json` while using sparse near-cap storage. The importer rejects based on the translated manifest and payload bytes that it actually retains; it preserves the old pointer, draft, active code, and playback.
- After force-stop and a fresh service process, URL and `github:` references resolved with airplane mode on and no autoplay; startup removed obsolete immutable versions. Run logs and APK hashes are recorded in the [T07 parent verification](../build/m2/execution/t07-parent-verification.md).
- No command reached or changed the SM-X700 during this run. Existing physical Garden audibility, offline playback, editor control, and locked/background continuity evidence remains documented separately; community-bank import is AVD-verified.

### M2-T08 — Complete M2 and prepare the next milestones

1. Reproduce and verify the default Garden package, its aliases, all payload hashes, notice, and offline availability. Do not add incomplete or unclear-rights families by default. Keep omitted families and coverage gaps in the audit. Soundfont/wavetable synthesis remains M4.
2. Close all assigned M2 sampler APIs, behavior, failure/recovery paths, and dependencies using source-backed evidence against available packaged/imported samples. Update [feature coverage](FEATURE-COVERAGE.md) and [build status](BUILD-STATUS.md); keep JS, native, and editor evidence distinct. A sample may be presented as available only when validated locally; unavailable or unverified M2 behavior still blocks completion.
3. Run the relevant fresh-bundle host checks, both APK ABIs, affected disposable-emulator scenarios, and a brief offline SM-X700 sampler workflow. Include changing samples beyond actual scheduling lookahead while backgrounded/locked.
4. Record one concise M2 baseline: sources/build/asset identity, passing cases, representative audio tolerances, supported limits, failures, and remaining M3/M4/M5/M6 work. Mark the roadmap complete only after the gates below pass.

**Done when:** all M2 gates pass. The handoff identifies stable asset interfaces for M3 and sampler/envelope/modulation integration points for M4; it does not claim the full MVP is complete.

#### T08 canonical-profile rights and provenance audit (7–8 October 2026)

The reference profile is the website preload in the pinned Strudel source. It loads six JSON maps, defines Dirt inline, and loads a separate Tidal alias map. The live maps still use mutable CDN and branch identities. [The T08 audit](M2-ASSET-AUDIT.md) records each live map hash, source commit observed on 7 October, path count, and rights evidence. The six JSON maps contain 4,478 path references. Dirt adds 95. The profile has 4,573 references and 4,568 unique path strings, plus 66 Tidal alias pairs. These counts describe maps, not licensed or packaged audio. The [optional asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md) defines which families are excluded from the default M2 package.

| Matrix row | Verified notice/provenance evidence | Remaining closure evidence |
| --- | --- | --- |
| `ASSET-PIANO` (optional default) | The pinned [dough-samples README](https://github.com/felixroos/dough-samples/blob/9eacfc86ec4393e68a463ff52b01c19cfaa77f38/README.md) identifies Alexander Holm and CC BY 3.0 for Salamander. | Full map/payload package is omitted from default scope; retain source evidence and exact coverage gap. |
| `ASSET-VCSL` (optional default) | The pinned [VCSL README](https://github.com/sgossner/VCSL/blob/c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e/README.md) states CC0. Its [LICENSE](https://github.com/sgossner/VCSL/blob/c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e/LICENSE) contains CC0 1.0. The eight unavailable `tom_mallet` paths were corrected by adding `Membranophones/`; all eight files returned HTTP 200, passed RIFF/WAVE checks, and have recorded sizes and SHA-256 hashes. Their key and variant order remain unchanged. | The complete 1,908-file package is omitted from default scope; retain the corrected-path evidence and coverage gap in the audit. |
| `ASSET-TIDAL-DRUMS` (optional) | The observed [geikha repository commit](https://github.com/geikha/tidal-drum-machines/tree/6577395a4d05031728ced2ec3e5637fa89d8be48) contains all 2,348 mapped files. Its tree has no license or copyright notice, and its README gives no audio grant. | No distribution grant was found. Optional for the default package; do not bundle unless evidence is established and the user opts the family back in. |
| `ASSET-UZU-DRUMKIT` (optional) | The inspected commit has one root [Unlicense notice](https://github.com/tidalcycles/uzu-drumkit/blob/2f3e05c70ab4d73ad053a1467adec89bd27377a0/LICENSE), no file-level exceptions, and a [README](https://github.com/tidalcycles/uzu-drumkit/blob/2f3e05c70ab4d73ad053a1467adec89bd27377a0/README.md) that credits Mot4i, Switch Angel, and Ludens. The audit checked the actual mapped files and the notice. | Contributor scope remains unclear. Optional for the default package; preserve the notice and credits if the user later opts it in with source-backed rights. |
| `ASSET-UZU-WAVETABLES` (optional default; M4 rendering) | The pinned [README](https://github.com/tidalcycles/uzu-wavetables/blob/3432ce3f35746356728f9bea3fea4b76624f98cd/readme.md) credits Glossing and Adventure Kid. The mapped `wt_digital` files have a directory Unlicense. The mapped `wt_vgame` files match blobs in [AKWF-FREE](https://github.com/KristofferKarlAxelEkstrand/AKWF-FREE/tree/8de90bf94376670947369e69de0af6b9fbd19286), whose license states CC0. | Keep source evidence, credits, and the incomplete package status in the audit. Wavetable rendering remains M4. |
| `ASSET-MRIDANGAM` (optional) | The [creator README](https://github.com/yaxu/mrid/blob/5ba409cabb2893e6e8a52a15a2812c35585cdadb/README.md) credits Arthur Carabott and performer Harishankar V Menon and says CC BY-SA without a version. The pinned [dough-samples README](https://github.com/felixroos/dough-samples/blob/9eacfc86ec4393e68a463ff52b01c19cfaa77f38/README.md) specifies CC BY-SA 4.0. | Optional for the default package. Reconsider only after the creator-side version is clarified and the user opts it in; retain required attribution if included. |
| `ASSET-DIRT-UNRESOLVED` (optional) | The 74 mapped files are in nine folders without matching notices. The exact folder counts are listed in the [asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md). | Optional for the default package. No rights resolution is required to omit these files; do not bundle until source-backed rights are established and the user opts them in. |
| `ASSET-DIRT-NUM` (optional default) | The `num` pack has an [Attribution 4.0 notice](https://github.com/tidalcycles/Dirt-Samples/blob/c74fc80f8db8038f6a33648ffef5ac00a07ad402/num/_readme_and_license.txt) for 21 source recordings. Their exact paths, filenames, Freesound IDs, sizes, and hashes are recorded in the [crosswalk](M2-ASSET-AUDIT.md#dirt-num-path-to-source-crosswalk) and local [result manifest](../build/m2/execution/num-crosswalk-results.tsv). | Keep the notice and tim.kahn credit with the audit; the full payload set is omitted from default scope. |

The separate [Tidal alias map](../vendor/strudel/website/public/tidal-drum-machines-alias.json) is not a sample family. Soundfonts remain a separate M4 row. Incomplete-profile families stay optional for the default package even where some rights evidence exists. Tidal, 74 Dirt files, Uzu drumkit, and Mridangam also retain their existing unresolved-rights notes and remain unbundled. Garden permission and the Strudel software license do not replace rights for other recordings.

`ASSET-SOUNDFONTS` remains separate M4 scope: the repository MIT notice does not establish rights to its preset payloads, and source notices were found for only GeneralUserGS and FluidR3 of ten families. This M2 decision does not change the separate M4 row.

For any payload included in the default APK, record immutable source identity, byte size, SHA-256, format, and notice, and verify that its public alias resolves to a present file. The older size scan and narrow M1 reference hashes do not establish complete website-profile coverage; that census remains audit data rather than a default-package gate.


## 5. Acceptance gates

These are outcomes, not separate test suites or repeat quotas. One comparison may cover several controls and aliases.

| Gate | Required evidence |
| --- | --- |
| M2-AC-01 — Scope and assets | Required sampler APIs/helpers/aliases have source-backed ownership; each bundled or surfaced sample has a validated local mapping, pinned identity, and applicable notice |
| M2-AC-02 — Native playback | Unchanged code for every sample surfaced by the default app plays offline through C++; sample selection, timing, channels, and defaults match; existing synth behavior still passes |
| M2-AC-03 — Complete sampler behavior | All assigned selection, rate/reverse, region, loop/slice, cut, and sampler duration/envelope behavior has event and representative audio comparisons; no silent ignored controls |
| M2-AC-04 — Safe preparation and recovery | Actual missing/corrupt/later assets and bounded-work failures preserve or recover healthy music and draft/active storage; cancelled jobs cannot commit or resume |
| M2-AC-05 — Offline banks and imports | Every default sample works from installation in airplane mode; a community bank resolves through its original source mapping after restart; failed imports preserve prior data |
| M2-AC-06 — Real-time and resource safety | Callback constraints and sample lifetimes hold; supported representative work has no silent lost events/voices, stale buffer access, or unbounded cache/job growth |
| M2-AC-07 — Tablet workflow | SM-X700 sampler Play/Update/Pause, failed Update, editor-independent querying, and a brief audible background/lock check beyond lookahead pass |
| M2-AC-08 — Reproduction and handoff | Fresh JS/native checks and both APK ABIs pass; affected Android paths are checked; matrix/docs and recorded build/asset evidence agree |

Real sampler/timing/data failures block completion. The unresolved historical M1 admission failure remains recorded; investigate it if it recurs in the changed path. Do not create a new repetition quota to eliminate uncertainty from an uncaptured old response.

## 6. Verification without another test program

Extend existing fixtures and checks for meaningful new logic. Synthetic tiny PCM can expose rate, offset, lifetime, and cut errors deterministically; real licensed samples and the independent browser reference establish the actual integration. Do not derive expected values from the new C++ implementation itself.

Compare exact selection/event semantics and frame-converted timing, then duration, pitch/rate, loop/slice/cut/envelope behavior, and representative sound. Document justified timing/PCM tolerances where conversion or sound character differs. An audible difference that removes behavior is a failure, not a sound tolerance.

| Change | Smallest appropriate check |
| --- | --- |
| Matrix/docs only | Local links, source locators, and scope/status consistency; `./scripts/check-compatibility-matrix.ps1` for changed matrix rows |
| JS/events or native sampler logic | `./scripts/build.ps1 -SkipApk` against the fresh bundle; extend existing Node/host checks for changed behavior |
| Android/native integration | `./scripts/build.ps1`; verify affected behavior on Android and build both configured ABIs |
| Picker, persistence, cancellation, or lifecycle | Relevant disposable-emulator scenario; `./scripts/build.ps1 -RunInstrumentation` where the existing smoke applies |
| Completed sampler slice/M2 | Independent sample reference/audio comparison and brief authorized offline SM-X700 use; reuse unchanged M1 evidence |

The build script still requires SDK/JDK configuration for `-SkipApk`. Keep host Release and Android native RelWithDebInfo. Intentionally capture/review new pinned reference inputs with `node web/reference.mjs --capture`; do not overwrite approved expected results just to make a failing implementation pass.

There is no mandatory ten-minute lock test, fixed Update count, calibrated-latency equipment, or CPU/thermal/battery sampling quota. Longer runs or profiling become useful when changed capacity, actual instability, or an agreed target warrants them. M6's representative combined-feature and physical-interruption acceptance remains required.

Connected instrumentation can overwrite state/uninstall the app: use exactly one disposable emulator with physical devices disconnected. On the user's tablet, preserve data and use only authorized installs/checks; never clear data or run state-overwriting tests without explicit data-loss authorization. Do not save wireless addresses or pairing codes in project files.

## 7. Execution, estimates, and open decisions

The coordinator owns this plan, source/asset review, integration, and verification. Implementation and code fixes go to Luna subagents (`luna_worker` where available), with explicit file ownership and preserved unrelated work. If Luna is unavailable, continue useful planning/verification and report the coding blocker.

Before each task, read its source/requirements, name its owned files and expected outcome, then implement and run only affected checks. Update its matrix evidence and the shared baseline after verification. Keep status **pending** until evidence exists; creating this plan does not start or complete M2. Do not create a generic engine/plugin framework, replacement editor, or new scheduler to solve this milestone.

The M1 handoff's provisional estimate is **6–12 person-weeks**, with **2–4 person-weeks for T01–T03**. It assumes a compact bank and is not a validated estimate for shipping the complete multi-bank catalog. Re-estimate after T03 exposes actual decode/cache/integration costs. Do not promise a release date or divide effort mechanically by subagent count.

| Decision/risk | Resolve in |
| --- | --- |
| Canonical reference profile, available aliases, and difference between the Garden first slice and the audit census | T01 selects the website profile; T08 verifies the shipped package and records omitted families as optional |
| Default-package manifest/hash pins, missing files, APK/storage size, and installation-time offline packaging | T08 verifies the shipped Garden package and that absent/incomplete families are not presented as available; full-profile completeness is optional |
| Decoder formats, Android/host parity, PCM conversion, and memory ownership/budget | T01 selects miniaudio; T02 implements parity/conversion, while T07/T08 close remaining import/profile formats |
| Async sample helpers and decode work without starving active scheduling | T02/T06; reproduce the affected path before adding machinery |
| Conflicting imported mappings and replacing banks with live voices/predecessors | T06/T07; atomic publication and retained old buffers |
| Sampler controls/helpers currently classified under M4/M5 | T01 assigns sampler dependencies; T05/T06 close them and retain later interactions |

T01 decisions, T02/T03 Garden evidence, T04 host/browser comparisons, T05 Garden event/PCM evidence, T06 registration/loading evidence, T07 upstream-compatible local import/restart evidence, and T08 asset audit are recorded. The Garden-only default package is within the revised scope; incomplete and unclear-rights profile families remain optional audit items under the [asset decision](M2-OPTIONAL-SAMPLE-ASSETS.md). Existing physical SM-X700 Garden audio, Airplane-mode playback, locked/background continuity, editor controls, and failed missing-alias preservation are verified. All M2 acceptance gates pass for this scope. See the [M2 baseline](M2-BASELINE.md).

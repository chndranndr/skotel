# Strudel slice coverage

This is the first runnable integration proof, not the completed Skotel MVP. The
headless bundle is built from the pinned `vendor/strudel` snapshot and keeps the
upstream language implementation at these entry points:

Current M2 results and open acceptance gates are summarized in the [M2
baseline](M2-BASELINE.md).

- `vendor/strudel/packages/core/index.mjs`
- `vendor/strudel/packages/mini/index.mjs`
- `vendor/strudel/packages/transpiler/index.mjs`
- `vendor/strudel/packages/tonal/index.mjs`
- `vendor/strudel/packages/xen/index.mjs`
- `vendor/strudel/packages/edo/index.mjs`
- `vendor/strudel/packages/codemirror/codemirror.mjs`

The proven host-JavaScript slice covers synchronous `update(source)` and
`query(begin, end)`, upstream transpilation, mini notation, normal Strudel
pattern transformations, tonal scale-to-note events, default `.5` CPS,
`setcps`, `setcpm`, failed update preservation, onset filtering,
`_cps`/`cyclist` query controls, and source locations when Strudel attaches
them to a hap. The independent corpus now has 11 cases across 21 query
windows, including direct `mini()` and `h()` calls with nested notes, rests,
and subdivisions. REF-02 covers tonal scale and chord voicings, xen tuning and
frequency transpose aliases, `withBase`, `edo()`, and `edoScale()`. REF-07 compares
sampler aliases, a GM preset label, envelope, filter, delay/reverb, pan, and
orbit as event data; it does not load or render samples or SoundFonts. Query
times are musical cycles. Event values are JSON-safe objects; primitive values are wrapped as
`{value: ...}` to satisfy the public contract.

`web/dist/runtime.js` deliberately does not create a scheduler, timer, audio
context, DOM dependency, or WebView dependency. Before evaluation and each
query, the native worker supplies the current audio-derived cycle, CPS,
started/paused state, and generation. Strudel's time, tempo, and started-state
helpers use that snapshot; a query's future window does not advance the clock.
The native worker owns candidate isolation in a fresh QuickJS runtime,
evaluation limits, feature checks, clock progression, and adoption.
`web/check.mjs` compares 14 baseline cases across 24 query windows: 12 M1/T03
cases and two T04 cases. It separately checks the 10 T05 event cases REF-11
through REF-20 in `web/fixtures/compatibility/manifest.json`. Those T05 cases
are not included in the baseline `referenceCases` count.

The native `skotel_check` runs the fresh bundle through QuickJS-NG and renders
the supported C++ sample and synth slices. M1 time/state behavior is proven
for the M1 reference subset, not the full Strudel scheduler. `edoScale()`
adds event fields that the native bridge rejects, so its C++ path is not
implemented. M1 REF-07 proves event mapping only. M2 REF-08-garden verifies
first-variant Garden playback. REF-09/10 cover selection, pitch, rate/reverse,
unit, and regions. T04 browser/native WAVs are aggregate six-track evidence;
isolated host checks cover reverse-plus-region and natural-stop boundaries.

T05 REF-11–20 cover sampler controls, aliases, and the supported transformations.
The host passed 217/217 checks, including PCM assertions for loop points,
transformed playback, ADSR/duration, nudge timing, and cut-group transitions.
The fresh 96,000-frame Garden WAVs compare at zero-frame lag with correlation
0.9999999992 and normalized RMS error 0.000042635. This proves only the
isolated Garden subset. The first authorized 7 October T05 smoke exposed native
status JSON without a closing delimiter after Play. The fixed app APK
(`2A26F2403406E136CD103ECEE387EB4D9B1CCB45228EF0E4708AB14F67856E9C`)
parsed Play/status on two approved reruns; both then failed at deferred
candidate replacement on unsupported `sampler` (`.slow(8)`, then `.slow(12)`
at cycle 4.12). Playback was paused through Skotel after each failure. Luna
changed the fixture to `.slow(18)`, matching the existing host recovery
boundary; revised test APK SHA-256:
`1AEF0287E2CB2956F449A23734C74A22F74A7B55F6E3F725101282E0F8E5EA75`.
After renewed approval, the direct physical SM-X700 (Android 16/API 36)
`SmokeInstrumentation` run passed 1/1; installed app and test APK hashes
matched their local builds. A later focused Garden test rejected a missing
alias while preserving active playback, then verified service/generation
continuity and musical cycle advancement after Activity destruction during an
8.75-second wait. A locked-display run passed, and the user confirmed Garden
remained audible beyond the seven-second scheduling runway. The same focused
scenario passed in Airplane mode with Wi-Fi retained for ADB; the app has no
Internet permission and WebView network loads are blocked. Direct editor
Play/Update/Pause also passed; Pause froze the displayed cycle, and the failed
Update showed an error while Garden kept playing. Android status does not
expose query horizon as a numeric field. M2 is complete for the validated
Garden-only default package; incomplete website-profile assets are optional
and must not be offered as playable. See the
[M2 plan](M2-Implementation-plan.md) and [build status](BUILD-STATUS.md) for the capture hashes
and remaining limits.

The 7 October T08 audit records current map identities and confirms the eight
corrected VCSL file hashes. The full website profile is an optional default
package follow-up under the user's 8 October decision; Piano, VCSL, Uzu
wavetables, and Dirt `num` are also omitted until included deliberately. Tidal,
74 Dirt files, Uzu drumkit, and Mridangam retain their unresolved-rights notes
and remain optional. See the [sample availability policy](M2-OPTIONAL-SAMPLE-ASSETS.md)
and [canonical asset audit](M2-ASSET-AUDIT.md).

Android Update replies now include native phase timings, and status exposes the
opened AAudio stream configuration, xrun count, and callback error. On the
SM-X700, 100 alternating valid/invalid Updates at 1 CPS preserved playback,
phase, generation, and the saved draft/active state; valid Update p95 was 271 ms
through the WebView bridge, above the proposed 250 ms target. This measures
Update processing, not speaker output latency. See the [M1 baseline](M1-BASELINE.md)
for per-phase values and device configuration.

The corrected SM-X700 clock sweep ran a four-note sine pattern at 0.5, 1, 2,
4, 8, and 16 CPS for about 15 seconds per setting. Native audio-frame cycles
matched the Android WebView monotonic clock within 0.03% of target, with zero
xrun/error delta; saved code was restored and playback left paused. A separate
16-events-per-cycle pattern at 16 CPS measured 16.001 CPS. These tests do not
bound longer music sessions or speaker latency. See the [M1 baseline](M1-BASELINE.md)
for the reports and brief CPU, memory, thermal, and battery samples.

For Step 4, the native scheduling worker targets seven seconds of active
lookahead using queries capped at two cycles and 256 events. A playing Update is
admitted only with 6.5 seconds of scheduled headroom and a free 256-event staging
slot; denser workloads may be rejected before candidate evaluation. The
64-CPS continuity result is host-only. See the [M1 baseline](M1-BASELINE.md)
and [initial compatibility matrix](COMPATIBILITY-MATRIX.csv).

The native proof must reject unknown or unsupported audio controls/features,
including patterned `event.cps`, rather than dropping them. JavaScript prepares
sample registrations and bounded duration/loading work; native C++ performs
decoding and playback. The checked-in APK still contains only the isolated
Garden fixture. T07 accepts both v3 TSV and upstream `strudel.json` through
Android's system directory picker. The disposable Android 14 AVD passed array,
string, pitch-keyed, `_base`, exact source-reference, and offline restart checks,
plus invalid/missing-payload, generated-manifest retained-size, cancellation,
storage-failure, and state-preserving rejection scenarios. The app has no sample browser, and its optional CodeMirror
completion catalog is empty; the native catalog is populated from validated
packaged/imported manifests. Keep future suggestions limited to that validated
catalog, and show an actionable error for a missing direct reference. Full
website-profile completeness is optional for M2. Synth/effect rendering, background
playback, pause/resume position, persistence, library workflows, MIDI, OSC, and
Hydra are not counted as complete here. Full music compatibility remains open
until native execution is independently compared with pinned Strudel behavior.

The editor bundle uses the original Strudel CodeMirror source and keeps the
visible flow to editing, Play, Update, Pause, and the familiar Strudel
shortcuts. `window.Skotel` is the only playback boundary; when it is absent the
editor reports that Android is required and never starts Web Audio.

The pinned checkout does not include its generated root `doc.json`. The build
therefore supplies an empty local catalog only to keep the original optional
CodeMirror completion and tooltip modules loadable; those documentation
surfaces are not counted as proven coverage.

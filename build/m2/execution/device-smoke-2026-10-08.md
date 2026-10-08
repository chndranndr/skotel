# Physical SM-X700 smoke evidence — 8 October 2026

## Target and artifacts

- Device: Samsung Galaxy Tab S8 Wi-Fi, SM-X700, Android 16 / API 36.
- App: `cc.skotel`, version `0.1.0-proof`.
- The app and Android instrumentation APKs were update-installed with `adb install -r`. Both installs returned `Success`; neither app data clearing nor uninstall was used.
- App APK SHA-256: `7c83f9271183b52e0f8920ea80be75fe51ea240c51e0b551f6099c9e0a958a1e`.
- Latest instrumentation APK SHA-256: `4e80c6a9d99dac3f87d632a1cdb7a20ad154801e3f17f7bc6c61b24f43e5c2d7`.
- Component: `cc.skotel.test/cc.skotel.SmokeInstrumentation`.

## Result

The first `SmokeInstrumentation` run reported `status=PASS`, 1/1, on the physical tablet. Its service-level checks covered valid and invalid Play/Update, preservation of active code and generation after failure, playback continuing through failed Update, audio focus and wake-lock retention, deferred-candidate recovery without phase reset, Pause/Play phase behavior, notification Play using the saved draft, rejection of an invalid notification draft, Activity destruction while playback continues, and a focus-loss candidate race.

## Follow-up Garden sample run

After the user confirmed playback was paused, the app and then-current
instrumentation APK were update-installed again with `adb install -r`; both
returned `Success`. No app data was cleared and nothing was uninstalled.
`SmokeInstrumentation` ran with `goodSource` set to
`setcps(1); s("bd sd hh sd").gain(0.4)` and reported `status=PASS`, 1/1.
This exercises the three bundled Garden aliases through the SM-X700 service's
Update/Play path. The instrumentation verified the candidate became active,
playback remained active during the service checks, and the normal lifecycle,
failure-recovery, Pause/Play, and notification checks still passed.

The pretest `shared_prefs/skotel_state.xml` snapshot was restored byte-for-byte
after this run. Its SHA-256 was
`e43fa16030ad1160bae39c1d7edb2de70a80870bd735ceb39a39a2357f7bcb28`, and its
original `660` permission mode was restored. Notification permission remained
granted. The app process was stopped and no playback service remained.

## Focused Garden continuity and missing-sample run

The latest instrumentation APK was built with
`:app:compileDebugAndroidTestJavaWithJavac :app:assembleDebugAndroidTest`,
SHA-256 `4e80c6a9d99dac3f87d632a1cdb7a20ad154801e3f17f7bc6c61b24f43e5c2d7`,
and update-installed on the SM-X700 with `adb install -r`. The focused
`garden-sample-continuity` mode reported `status=PASS`, 1/1.

It started `setcps(1); s("bd sd hh sd").gain(0.4)`, then submitted
`setcps(1); s("skotel_missing_sample").gain(0.4)` as synthetic negative-test
input. This identifier was not a real, bundled, catalogued, or playable Skotel
sample. The unsupported alias returned a visible error while the saved draft
became the failed source and active Garden source, generation, and playback
stayed unchanged. The instrumentation source now uses the clearer
test-only identifier `__test_missing_sample__`; the recorded device run above
used the earlier synthetic name. The test destroyed the
Activity, rebound to the service, and waited 8.75 seconds while checking that
Garden remained active/playing; the reported musical cycle advanced. It paused
and stopped the service in cleanup. Android `status()` does not expose
`queryUntilCycle`, so this confirms Activity-independent service/cycle
continuity but does not directly establish that new scheduler queries advanced
beyond the buffered runway. The test did not lock the display or record PCM.

Afterward, the pre-UI `shared_prefs/skotel_state.xml` snapshot was restored with
SHA-256
`1543a8fea62cb50e49fd153c743be617c3159a53a09dd00f287f2c1905ed5a7a` and mode
`660`. The app was force-stopped; a service/process query returned no Skotel
playback service or app process. No app data was cleared or package
uninstalled.

## Direct editor controls and audibility

On the unlocked tablet, the Garden source was entered in the editor and Update
made it active. Play showed `Playing`; the user confirmed Garden was audible
from the SM-X700 speaker. Pause showed a frozen cycle (`52.240`) across a
two-second wait. After resuming Garden, the editor draft was changed to
`setcps(1); s("skotel_missing_sample").gain(0.4)` and Update. This was a
synthetic invalid identifier for the negative check, not a real or playable
sample. The editor showed
`initial query rejected: unsupported sample alias 'skotel_missing_sample'`
while Garden stayed active and Playing. The instrumentation now names this
test input `__test_missing_sample__`. This verifies the visible failure
state and active-playback preservation through the actual editor. It does not
measure speaker PCM or sound quality.

## Locked Garden continuity

A repeat of `garden-sample-continuity` passed 1/1 with the display locked during
the service wait. The mode again checked Activity destruction, Garden
source/generation/playback continuity, and musical cycle advancement during its
8.75-second wait. After the run, Android reported the keyguard showing. The
user confirmed Garden remained audible from the SM-X700 speaker while locked,
including beyond the seven-second scheduling runway. Android `status()` still
does not expose the scheduler horizon as a numeric field; audible Garden
continuity and cycle advancement provide the behavioral evidence. This was not
an Android PCM capture.

## Airplane-mode Garden install and playback

Before the check, Airplane mode was off and the radio list included Wi-Fi. To
keep the wireless ADB session alive, Wi-Fi was temporarily excluded from the
radios disabled by Airplane mode. With Airplane mode on, both the app and test
APK were update-installed using `adb install -r`; both returned `Success`. The
focused Garden/missing-alias scenario passed 1/1. Wi-Fi remained available only
for ADB transport; Skotel's manifest requests no `INTERNET` permission, and
`MainActivity` blocks WebView network loads. Airplane mode was switched off and
the original radio list restored afterward. This verifies the packaged Garden
route without requiring app network access; it does not test importing a bank
on the SM-X700.

After the offline run, the saved-state hash again matched
`1543a8fea62cb50e49fd153c743be617c3159a53a09dd00f287f2c1905ed5a7a`,
notification permission remained granted, and the app/service were stopped.
The temporary host and device snapshots were removed after the hash check. No
app data was cleared or package uninstalled.

## State preservation

The user confirmed playback was paused before the test. Before running it, draft, active, and error preferences were snapshotted. After instrumentation, Skotel was force-stopped and the snapshot was restored into `shared_prefs/skotel_state.xml`; its SHA-256 matched the pre-test snapshot. `POST_NOTIFICATIONS` was already granted before the run and remained granted. A final service query reported no Skotel playback service, and the app process was not running. Temporary device and local snapshots were removed after verification.

## Limits

The combined evidence proves Garden playback through the physical service and
editor paths, user-confirmed speaker output online, in Airplane mode, and while
locked, manual Play/Update/Pause, visible missing-alias failure with Garden
preserved, and service/cycle continuity after Activity destruction. Wi-Fi was
retained for ADB during Airplane mode; Skotel has no Internet permission and
WebView network loads are blocked. Android status does not report the numeric
query horizon, but Garden remained audible beyond the seven-second runway.
Device PCM capture and sound-quality measurement were not performed. M2 is
complete under the agreed package scope; the full MVP remains in later
milestones.

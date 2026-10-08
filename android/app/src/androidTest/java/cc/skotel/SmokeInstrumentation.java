package cc.skotel;

import android.Manifest;
import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;

import org.json.JSONObject;

import java.io.PrintWriter;
import java.io.StringWriter;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

public final class SmokeInstrumentation extends Instrumentation {
    private static final String TAG = "SkotelSmoke";
    private static final int TEST_START = 1;
    private static final int TEST_END = 0;
    private static final int TEST_FAILURE = -2;
    private static final String TEST_CLASS = SmokeInstrumentation.class.getName();
    private static final String TEST_NAME = "strudelAudioProof";
    private static final long TIMEOUT_SECONDS = 20;
    private static final String GARDEN_SAMPLE_CONTINUITY_MODE = "garden-sample-continuity";
    private static final String GARDEN_SAMPLE_SOURCE =
            "setcps(1); s(\"bd sd hh sd\").gain(0.4)";
    private static final String TEST_ONLY_INVALID_SAMPLE_SOURCE =
            "setcps(1); s(\"__test_missing_sample__\").gain(0.4)";
    private static final long GARDEN_CONTINUITY_WAIT_MILLIS = 8_750;
    private static final long GARDEN_CONTINUITY_POLL_MILLIS = 500;
    private Bundle arguments = Bundle.EMPTY;

    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        this.arguments = arguments == null ? new Bundle() : new Bundle(arguments);
        start();
    }

    @Override
    public void onStart() {
        super.onStart();
        sendStatus(TEST_START, report(null));
        Bundle result = new Bundle();
        try {
            Context target = getTargetContext();
            String goodSource = arguments.getString(
                    "goodSource", "// 🌀\n$: note(\"c3 e3 g3 c4\").s(\"sine\").gain(0.2)");
            String badSource = "this is definitely not valid Strudel";
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                    && target.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                    != PackageManager.PERMISSION_GRANTED) {
                Log.i(TAG, "Granting POST_NOTIFICATIONS to instrumentation target");
                getUiAutomation().grantRuntimePermission(
                        target.getPackageName(), Manifest.permission.POST_NOTIFICATIONS);
            }
            Instrumentation.ActivityMonitor activityMonitor =
                    new Instrumentation.ActivityMonitor(MainActivity.class.getName(), null, false);
            addMonitor(activityMonitor);
            Activity activity;
            try {
                target.startActivity(new Intent(target, MainActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                activity = activityMonitor.waitForActivityWithTimeout(
                        TimeUnit.SECONDS.toMillis(TIMEOUT_SECONDS));
            } finally {
                removeMonitor(activityMonitor);
            }
            require(activity != null, "MainActivity did not launch within timeout");

            String mode = arguments.getString("mode");
            if (mode != null) {
                require(GARDEN_SAMPLE_CONTINUITY_MODE.equals(mode),
                        "unknown smoke mode: " + mode);
                runGardenSampleContinuity(target, activity);
                result.putString("status", "PASS");
                sendStatus(TEST_END, report(null));
                finish(Activity.RESULT_OK, result);
                return;
            }

            BoundService first = bind(target);

            JSONObject goodUpdate = new JSONObject(first.service.update(goodSource));
            require(goodUpdate.optBoolean("ok", false), "good draft update failed: " + goodUpdate);
            long goodGeneration = goodUpdate.optLong("generation", -1L);
            require(goodGeneration >= 0L, "good update did not report a generation: " + goodUpdate);
            require(new JSONObject(first.service.loadState()).optString("active")
                            .equals(goodSource), "good draft was not persisted as active");

            JSONObject badUpdate = new JSONObject(first.service.update(badSource));
            require(!badUpdate.optBoolean("ok", false), "bad draft unexpectedly activated");
            require(badUpdate.optLong("generation", -1L) == goodGeneration,
                    "bad draft changed native generation: " + badUpdate);
            require(new JSONObject(first.service.loadState()).optString("active")
                            .equals(goodSource), "bad draft replaced active source");

            JSONObject playing = new JSONObject(first.service.play(goodSource));
            require(playing.optBoolean("ok", false) && playing.optBoolean("playing", false),
                    "good draft did not start playback: " + playing);
            Thread.sleep(250);
            JSONObject beforePause = new JSONObject(first.service.status());
            require(beforePause.optBoolean("playing", false), "playback stopped before pause phase");
            JSONObject badWhilePlaying = new JSONObject(
                    first.service.update(badSource));
            require(!badWhilePlaying.optBoolean("ok", false)
                            && badWhilePlaying.optBoolean("playing", false),
                    "failed update interrupted active playback: " + badWhilePlaying);
            require(badWhilePlaying.optLong("generation", -1L) ==
                            new JSONObject(first.service.status()).optLong("generation", -2L),
                    "failed update changed native generation during playback: " + badWhilePlaying);
            Thread.sleep(1100);
            JSONObject afterFailedUpdate = new JSONObject(first.service.status());
            require(afterFailedUpdate.optBoolean("playing", false),
                    "failed update stopped playback after the status poll: " + afterFailedUpdate);
            require(first.service.playbackResourcesHeldForSmoke(),
                    "failed update released audio focus or the playback wake lock");

            String recoveryA = "// 🌀 A\nsetcps(1); note(\"<c3 e3 g3>\").s(\"sine\").gain(.15)";
            JSONObject recoveryAUpdate = new JSONObject(first.service.update(recoveryA));
            require(recoveryAUpdate.optBoolean("ok", false),
                    "stateful predecessor update failed: " + recoveryAUpdate);
            JSONObject recoveryAPlaying = new JSONObject(first.service.play(recoveryA));
            require(recoveryAPlaying.optBoolean("ok", false)
                            && recoveryAPlaying.optBoolean("playing", false),
                    "stateful predecessor did not start: " + recoveryAPlaying);

            String deferredB = "// 🌀 B\nsetcps(1); note(\"c4\").s(\"<sine sampler>\").slow(18).gain(.15)";
            JSONObject deferredBUpdate = new JSONObject(first.service.update(deferredB));
            require(deferredBUpdate.optBoolean("ok", false),
                    "deferred recovery candidate was not adopted: " + deferredBUpdate);
            long deferredBGeneration = deferredBUpdate.optLong("generation", -1L);
            JSONObject recovered = waitForRecovered(first, recoveryA, deferredB);
            require(recovered.optBoolean("playing", false),
                    "deferred recovery did not keep playback active: " + recovered);
            require(recovered.optLong("generation", -1L) > deferredBGeneration,
                    "deferred recovery did not publish a new native generation: " + recovered);
            require(recovered.optDouble("cycle", Double.NaN)
                            >= deferredBUpdate.optDouble("cycle", Double.NaN),
                    "deferred recovery reset the current phase: " + deferredBUpdate + " -> " + recovered);

            JSONObject recoveryPaused = new JSONObject(first.service.pausePlayback());
            double recoveryPausedCycle = recoveryPaused.optDouble("cycle", Double.NaN);
            Thread.sleep(250);
            JSONObject stillRecoveryPaused = new JSONObject(first.service.loadState());
            require(!stillRecoveryPaused.optBoolean("playing", true)
                            && Math.abs(stillRecoveryPaused.optDouble("cycle", Double.NaN)
                            - recoveryPausedCycle) <= 0.01
                            && stillRecoveryPaused.optString("active").equals(recoveryA),
                    "recovery resumed after user Pause: " + recoveryPaused + " -> " + stillRecoveryPaused);

            JSONObject paused = new JSONObject(first.service.pausePlayback());
            require(!paused.optBoolean("playing", true), "pause did not stop playback: " + paused);
            double pausedCycle = paused.optDouble("cycle", Double.NaN);
            require(!Double.isNaN(pausedCycle) && pausedCycle > 0.0,
                    "pause phase did not advance before stopping: " + paused);

            Thread.sleep(150);
            JSONObject stillPaused = new JSONObject(first.service.status());
            require(!stillPaused.optBoolean("playing", true), "paused playback resumed without user action");
            double afterPauseWait = stillPaused.optDouble("cycle", Double.NaN);
            require(Math.abs(afterPauseWait - pausedCycle) <= 0.01,
                    "pause did not freeze the native phase: " + paused + " -> " + stillPaused);

            JSONObject badPlay = new JSONObject(first.service.play(badSource));
            require(!badPlay.optBoolean("ok", false) && !badPlay.optBoolean("playing", true),
                    "bad Play resumed or replaced active playback: " + badPlay);
            JSONObject resumed = new JSONObject(first.service.play(goodSource));
            require(resumed.optBoolean("ok", false) && resumed.optBoolean("playing", false),
                    "resume did not start playback: " + resumed);
            require(resumed.optDouble("cycle", Double.NaN) >= pausedCycle,
                    "resume moved the native phase backwards");

            JSONObject notificationPaused = new JSONObject(first.service.pausePlayback());
            double notificationPauseCycle = notificationPaused.optDouble("cycle", Double.NaN);
            require(!notificationPaused.optBoolean("playing", true)
                            && !Double.isNaN(notificationPauseCycle),
                    "notification Play setup did not pause at a valid cycle: " + notificationPaused);
            String notificationSource = "// 🔔\n$: note(\"d3 f3 a3 d4\").s(\"sine\").gain(0.15)";
            first.service.saveDraft(notificationSource);
            JSONObject savedNotificationDraft = new JSONObject(first.service.loadState());
            require(!savedNotificationDraft.optBoolean("playing", true)
                            && savedNotificationDraft.optString("draft").equals(notificationSource)
                            && savedNotificationDraft.optString("active").equals(goodSource),
                    "new notification draft was not saved separately: " + savedNotificationDraft);

            target.startService(new Intent(target, MediaPlaybackService.class)
                    .setAction(MediaPlaybackService.ACTION_PLAY));
            JSONObject notificationPlaying = waitForNotificationPlaying(first, notificationSource);
            require(notificationPlaying.optDouble("cycle", Double.NaN) >= notificationPauseCycle,
                    "notification Play moved the native phase backwards: " + notificationPlaying);

            first.service.pausePlayback();
            first.service.saveDraft(badSource);
            target.startService(new Intent(target, MediaPlaybackService.class)
                    .setAction(MediaPlaybackService.ACTION_PLAY));
            JSONObject rejectedNotification = waitForRejectedNotificationPlay(
                    first, badSource, notificationSource);
            require(!rejectedNotification.optBoolean("playing", true),
                    "invalid notification draft resumed playback: " + rejectedNotification);
            Thread.sleep(150);
            JSONObject stillRejected = new JSONObject(first.service.loadState());
            require(!stillRejected.optBoolean("playing", true)
                            && stillRejected.optString("draft").equals(badSource)
                            && stillRejected.optString("active").equals(notificationSource)
                            && !stillRejected.optString("error").isEmpty(),
                    "invalid notification draft fell back to active playback: " + stillRejected);

            JSONObject finalResume = new JSONObject(first.service.play(notificationSource));
            require(finalResume.optBoolean("ok", false) && finalResume.optBoolean("playing", false),
                    "final editor Play did not restore playback: " + finalResume);

            target.unbindService(first.connection);
            activity.runOnUiThread(activity::finish);
            waitForIdleSync();
            Thread.sleep(750);

            BoundService survivor = bind(target);
            JSONObject backgroundStatus = new JSONObject(survivor.service.status());
            require(backgroundStatus.optBoolean("playing", false),
                    "foreground service stopped with Activity destruction: " + backgroundStatus);
            runFocusLossCandidateRace(survivor.service);
            survivor.service.pausePlayback();
            target.unbindService(survivor.connection);
            target.stopService(new Intent(target, MediaPlaybackService.class));

            result.putString("status", "PASS");
            sendStatus(TEST_END, report(null));
            finish(Activity.RESULT_OK, result);
        } catch (Throwable throwable) {
            Log.e(TAG, "smoke checks failed", throwable);
            result.putString("status", "FAIL");
            result.putString("error", throwable.toString());
            sendStatus(TEST_FAILURE, report(stackTrace(throwable)));
            finish(Activity.RESULT_CANCELED, result);
        }
    }

    private void runGardenSampleContinuity(Context target, Activity activity) throws Exception {
        BoundService bound = null;
        boolean serviceStopped = false;
        try {
            bound = bind(target);
            JSONObject gardenUpdate = new JSONObject(bound.service.update(GARDEN_SAMPLE_SOURCE));
            require(gardenUpdate.optBoolean("ok", false),
                    "packaged Garden sample update failed: " + gardenUpdate);
            require(GARDEN_SAMPLE_SOURCE.equals(gardenUpdate.optString("active")),
                    "Garden sample update did not become active: " + gardenUpdate);

            JSONObject gardenPlay = new JSONObject(bound.service.play(GARDEN_SAMPLE_SOURCE));
            require(gardenPlay.optBoolean("ok", false)
                            && gardenPlay.optBoolean("playing", false),
                    "packaged Garden samples did not start playback: " + gardenPlay);
            require(GARDEN_SAMPLE_SOURCE.equals(gardenPlay.optString("active")),
                    "Garden playback reported a different active source: " + gardenPlay);

            JSONObject beforeRejectedUpdate = new JSONObject(bound.service.status());
            long gardenGeneration = beforeRejectedUpdate.optLong("generation", -1L);
            require(beforeRejectedUpdate.optBoolean("playing", false)
                            && gardenGeneration >= 0L,
                    "Garden playback did not expose an active generation: "
                            + beforeRejectedUpdate);

            JSONObject rejectedSample = new JSONObject(
                    bound.service.update(TEST_ONLY_INVALID_SAMPLE_SOURCE));
            require(!rejectedSample.optBoolean("ok", false)
                            && !rejectedSample.optString("error").trim().isEmpty(),
                    "unavailable sample update did not fail visibly: " + rejectedSample);
            require(GARDEN_SAMPLE_SOURCE.equals(rejectedSample.optString("active"))
                            && rejectedSample.optLong("generation", -1L) == gardenGeneration,
                    "unavailable sample replaced the active Garden source or generation: "
                            + rejectedSample);
            require(rejectedSample.optBoolean("playing", false),
                    "unavailable sample update interrupted Garden playback: " + rejectedSample);

            JSONObject rejectedState = new JSONObject(bound.service.loadState());
            require(TEST_ONLY_INVALID_SAMPLE_SOURCE.equals(rejectedState.optString("draft"))
                            && GARDEN_SAMPLE_SOURCE.equals(rejectedState.optString("active"))
                            && !rejectedState.optString("error").trim().isEmpty()
                            && rejectedState.optBoolean("playing", false)
                            && rejectedState.optLong("generation", -1L) == gardenGeneration,
                    "unavailable sample was not retained as a visible failed draft while Garden "
                            + "kept playing: " + rejectedState);

            target.unbindService(bound.connection);
            bound = null;
            finishActivityAndWaitForDestroy(activity);

            bound = bind(target);
            JSONObject afterRebind = new JSONObject(bound.service.status());
            require(afterRebind.optBoolean("playing", false)
                            && GARDEN_SAMPLE_SOURCE.equals(afterRebind.optString("active"))
                            && afterRebind.optLong("generation", -1L) == gardenGeneration,
                    "Garden playback did not survive Activity destruction and service rebind: "
                            + afterRebind);
            double initialCycle = afterRebind.optDouble("cycle", Double.NaN);
            require(!Double.isNaN(initialCycle) && !Double.isInfinite(initialCycle),
                    "rebound Garden status did not report a finite cycle: " + afterRebind);

            long waitStart = System.nanoTime();
            long requiredWaitNanos = TimeUnit.MILLISECONDS.toNanos(
                    GARDEN_CONTINUITY_WAIT_MILLIS);
            JSONObject latest = afterRebind;
            while (System.nanoTime() - waitStart < requiredWaitNanos) {
                latest = new JSONObject(bound.service.status());
                require(latest.optBoolean("playing", false)
                                && GARDEN_SAMPLE_SOURCE.equals(latest.optString("active"))
                                && latest.optLong("generation", -1L) == gardenGeneration,
                        "Garden playback stopped or changed generation during background wait: "
                                + latest);
                Thread.sleep(GARDEN_CONTINUITY_POLL_MILLIS);
            }
            latest = new JSONObject(bound.service.status());
            long waitedMillis = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - waitStart);
            double finalCycle = latest.optDouble("cycle", Double.NaN);
            require(waitedMillis > TimeUnit.SECONDS.toMillis(8),
                    "background continuity wait did not exceed eight seconds: " + waitedMillis);
            require(latest.optBoolean("playing", false)
                            && GARDEN_SAMPLE_SOURCE.equals(latest.optString("active"))
                            && latest.optLong("generation", -1L) == gardenGeneration,
                    "Garden playback was not active after the background wait: " + latest);
            require(!Double.isNaN(finalCycle) && !Double.isInfinite(finalCycle)
                            && finalCycle > initialCycle + 0.1,
                    "Garden playback cycle did not advance during the background wait: "
                            + afterRebind + " -> " + latest);

            JSONObject paused = new JSONObject(bound.service.pausePlayback());
            require(!paused.optBoolean("playing", true),
                    "Garden playback did not pause cleanly: " + paused);
            target.unbindService(bound.connection);
            bound = null;
            serviceStopped = target.stopService(
                    new Intent(target, MediaPlaybackService.class));
            require(serviceStopped, "playback service did not accept the stop request");
        } finally {
            finishActivityBestEffort(activity);
            if (bound != null) {
                try {
                    bound.service.pausePlayback();
                } catch (Throwable throwable) {
                    Log.w(TAG, "Could not pause Garden playback during cleanup", throwable);
                }
                try {
                    target.unbindService(bound.connection);
                } catch (Throwable throwable) {
                    Log.w(TAG, "Could not unbind Garden playback service during cleanup", throwable);
                }
            }
            if (!serviceStopped) {
                target.stopService(new Intent(target, MediaPlaybackService.class));
            }
        }
    }

    private void finishActivityAndWaitForDestroy(Activity activity) throws Exception {
        if (!activity.isFinishing() && !activity.isDestroyed()) {
            activity.runOnUiThread(activity::finish);
        }
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        while (!activity.isDestroyed() && System.nanoTime() < deadline) {
            waitForIdleSync();
            Thread.sleep(50);
        }
        require(activity.isDestroyed(), "MainActivity was not destroyed before background test");
    }

    private void finishActivityBestEffort(Activity activity) {
        try {
            finishActivityAndWaitForDestroy(activity);
        } catch (Throwable throwable) {
            Log.w(TAG, "Could not finish MainActivity during smoke cleanup", throwable);
        }
    }

    private static Bundle report(String stack) {
        Bundle report = new Bundle();
        report.putString("class", TEST_CLASS);
        report.putString("test", TEST_NAME);
        report.putInt("current", 1);
        report.putInt("numtests", 1);
        if (stack != null) {
            report.putString("stack", stack);
        }
        return report;
    }

    private static String stackTrace(Throwable throwable) {
        StringWriter writer = new StringWriter();
        throwable.printStackTrace(new PrintWriter(writer));
        return writer.toString();
    }

    private static BoundService bind(Context target) throws Exception {
        CountDownLatch connected = new CountDownLatch(1);
        AtomicReference<MediaPlaybackService> serviceReference = new AtomicReference<>();
        ServiceConnection connection = new ServiceConnection() {
            @Override
            public void onServiceConnected(android.content.ComponentName name,
                                           android.os.IBinder binder) {
                serviceReference.set(((MediaPlaybackService.LocalBinder) binder).getService());
                connected.countDown();
            }

            @Override
            public void onServiceDisconnected(android.content.ComponentName name) {
                connected.countDown();
            }
        };
        if (!target.bindService(new Intent(target, MediaPlaybackService.class), connection,
                Context.BIND_AUTO_CREATE)) {
            throw new IllegalStateException("could not bind playback service");
        }
        if (!connected.await(TIMEOUT_SECONDS, TimeUnit.SECONDS) || serviceReference.get() == null) {
            target.unbindService(connection);
            throw new IllegalStateException("playback service did not connect");
        }
        return new BoundService(connection, serviceReference.get());
    }

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static JSONObject waitForNotificationPlaying(BoundService bound, String active)
            throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        JSONObject state = null;
        while (System.nanoTime() < deadline) {
            state = new JSONObject(bound.service.loadState());
            if (state.optBoolean("playing", false) && active.equals(state.optString("active"))) {
                return state;
            }
            Thread.sleep(50);
        }
        throw new AssertionError("notification Play did not activate draft: " + state);
    }

    private static JSONObject waitForRejectedNotificationPlay(
            BoundService bound, String draft, String active) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        JSONObject state = null;
        while (System.nanoTime() < deadline) {
            state = new JSONObject(bound.service.loadState());
            if (!state.optBoolean("playing", false)
                    && draft.equals(state.optString("draft"))
                    && active.equals(state.optString("active"))
                    && !state.optString("error").isEmpty()) {
                return state;
            }
            Thread.sleep(50);
        }
        throw new AssertionError("invalid notification draft was not rejected: " + state);
    }

    private static JSONObject waitForRecovered(
            BoundService bound, String active, String draft) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        JSONObject state = null;
        while (System.nanoTime() < deadline) {
            state = new JSONObject(bound.service.loadState());
            if (state.optBoolean("playing", false)
                    && active.equals(state.optString("active"))
                    && draft.equals(state.optString("draft"))
                    && state.optString("error").contains("unsupported sound")) {
                return state;
            }
            Thread.sleep(50);
        }
        throw new AssertionError("deferred failure did not recover predecessor: " + state);
    }

    private static void runFocusLossCandidateRace(MediaPlaybackService service) throws Exception {
        String healthyA = "// injected focus-loss A\nsetcps(1); note(\"c3 e3 g3\").s(\"sine\").gain(.15)";
        String pathologicalB = "// injected focus-loss B\n"
                + "const slowUntil = Date.now() + 500; while (Date.now() < slowUntil) {}\n"
                + "setcps(1); note(\"c4\").s(\"sine\").gain(.15)";
        JSONObject updatedA = new JSONObject(service.update(healthyA));
        require(updatedA.optBoolean("ok", false), "focus-loss A update failed: " + updatedA);
        JSONObject playingA = new JSONObject(service.play(healthyA));
        require(playingA.optBoolean("ok", false) && playingA.optBoolean("playing", false),
                "focus-loss A did not start playback: " + playingA);

        AudioManager audioManager = (AudioManager) service.getSystemService(Context.AUDIO_SERVICE);
        require(audioManager != null, "audio manager is unavailable for focus-loss scenario");
        AudioAttributes focusAttributes = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
        AudioFocusRequest focusB = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(focusAttributes)
                .setOnAudioFocusChangeListener(focusChange -> { })
                .build();
        boolean focusBHeld = false;
        AtomicReference<String> bResult = new AtomicReference<>();
        Thread bUpdate = new Thread(() -> {
            bResult.set(service.update(pathologicalB));
        },
                "skotel-focus-loss-candidate");
        try {
            bUpdate.start();
            Thread.sleep(100);
            require(bUpdate.isAlive(), "pathological B Update was not pending at focus-loss request");

            int focusResult = audioManager.requestAudioFocus(focusB);
            require(focusResult == AudioManager.AUDIOFOCUS_REQUEST_GRANTED,
                    "second audio-focus request was not granted: " + focusResult);
            focusBHeld = true;

            bUpdate.join(TimeUnit.SECONDS.toMillis(TIMEOUT_SECONDS));
            require(!bUpdate.isAlive(), "pathological B Update exceeded its bounded timeout");
            require(bResult.get() != null, "pathological B Update returned no result");
            JSONObject rejectedB = new JSONObject(bResult.get());
            require(!rejectedB.optBoolean("ok", false),
                    "focus-loss B unexpectedly activated: " + rejectedB);
            require(healthyA.equals(rejectedB.optString("active"))
                            && !rejectedB.optString("error").isEmpty(),
                    "focus-loss B changed active A or returned no candidate error: " + rejectedB);

            String rejectedError = rejectedB.optString("error");
            JSONObject paused = waitForFocusLossState(service, healthyA, pathologicalB, rejectedError);
            double pausedCycle = paused.optDouble("cycle", Double.NaN);
            require(!paused.optBoolean("playing", true)
                            && healthyA.equals(paused.optString("active"))
                            && pathologicalB.equals(paused.optString("draft"))
                            && !paused.optString("error").isEmpty(),
                    "real focus loss did not preserve A, pause playback, and retain B error state: "
                            + paused);

            audioManager.abandonAudioFocusRequest(focusB);
            focusBHeld = false;
            Thread.sleep(250);
            JSONObject stillPaused = new JSONObject(service.loadState());
            require(!stillPaused.optBoolean("playing", true)
                            && healthyA.equals(stillPaused.optString("active"))
                            && pathologicalB.equals(stillPaused.optString("draft"))
                            && rejectedError.equals(stillPaused.optString("error"))
                            && Math.abs(stillPaused.optDouble("cycle", Double.NaN) - pausedCycle) <= 0.01,
                    "focus regain/abandon resumed playback or changed persisted candidate state: "
                            + stillPaused);

            JSONObject resumed = new JSONObject(service.play(healthyA));
            require(resumed.optBoolean("ok", false)
                            && resumed.optBoolean("playing", false)
                            && healthyA.equals(resumed.optString("active")),
                    "explicit Play did not resume active A after focus loss: " + resumed);
        } finally {
            if (focusBHeld) {
                audioManager.abandonAudioFocusRequest(focusB);
            }
            if (bUpdate.isAlive()) {
                bUpdate.join(TimeUnit.SECONDS.toMillis(TIMEOUT_SECONDS));
            }
        }
    }

    private static JSONObject waitForFocusLossState(
            MediaPlaybackService service, String active, String draft, String error) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        JSONObject state = null;
        while (System.nanoTime() < deadline) {
            state = new JSONObject(service.loadState());
            if (!state.optBoolean("playing", false)
                    && active.equals(state.optString("active"))
                    && draft.equals(state.optString("draft"))
                    && error.equals(state.optString("error"))) {
                return state;
            }
            Thread.sleep(50);
        }
        throw new AssertionError("injected focus-loss state was not preserved: " + state);
    }

    private static final class BoundService {
        private final ServiceConnection connection;
        private final MediaPlaybackService service;

        private BoundService(ServiceConnection connection, MediaPlaybackService service) {
            this.connection = connection;
            this.service = service;
        }
    }
}

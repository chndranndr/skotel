package cc.skotel;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.res.AssetManager;
import android.content.Context;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Binder;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.FutureTask;
import java.util.concurrent.RejectedExecutionException;

public final class MediaPlaybackService extends Service {
    public static final String ACTION_PLAY = "cc.skotel.action.PLAY";
    public static final String ACTION_PAUSE = "cc.skotel.action.PAUSE";

    private static final int NOTIFICATION_ID = 1001;
    private static final String CHANNEL_ID = "skotel-playback";
    private final IBinder binder = new LocalBinder();
    private final AudioManager.OnAudioFocusChangeListener audioFocusListener = focusChange -> {
        if (focusChange < 0) {
            pauseForInterruption();
        }
    };

    private Handler mainHandler;
    private HandlerThread nativeThread;
    private Handler nativeHandler;
    private ExecutorService sampleImportExecutor;
    private SampleBankImporter sampleBankImporter;
    private final Object sampleImportLock = new Object();
    private volatile SampleBankImporter.ImportHandle sampleImportHandle;
    private volatile String sampleBankStatus = "{\"ok\":true,\"importing\":false}";
    private StateStore store;
    private AssetManager assetManager;
    private NotificationManager notificationManager;
    private AudioManager audioManager;
    private AudioFocusRequest audioFocusRequest;
    private AudioDeviceCallback audioDeviceCallback;
    private PowerManager.WakeLock wakeLock;
    private volatile long nativeHandle;
    private volatile String nativeError = "native audio is unavailable";
    private volatile boolean destroyed;
    private volatile boolean audioFocusHeld;
    private boolean lastPolledPlaying;
    private String lastPolledError = "";

    interface SampleBankCallback {
        void onComplete(SampleBankImporter.ImportResult result);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        mainHandler = new Handler(Looper.getMainLooper());
        store = new StateStore(this);
        sampleBankImporter = new SampleBankImporter(this);
        sampleImportExecutor = Executors.newSingleThreadExecutor(runnable -> {
            Thread thread = new Thread(runnable, "skotel-sample-import");
            thread.setPriority(Thread.NORM_PRIORITY);
            return thread;
        });
        assetManager = getAssets();
        notificationManager = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        createNotificationChannel();

        // Android 35+ requires focus requests to come from a top app or an existing FGS.
        startForeground(NOTIFICATION_ID, buildNotification(false));

        nativeThread = new HandlerThread("skotel-native");
        nativeThread.start();
        nativeHandler = new Handler(nativeThread.getLooper());
        callNative(() -> {
            initializeNative();
            return null;
        }, null);
        configureWakeLock();
        configureAudioFocus();
        configureAudioDevices();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null) {
            String action = intent.getAction();
            if (ACTION_PLAY.equals(action)) {
                mainHandler.post(this::playActiveFromNotification);
            } else if (ACTION_PAUSE.equals(action)) {
                mainHandler.post(this::pausePlayback);
            }
        }
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return binder;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        return true;
    }

    @Override
    public void onDestroy() {
        destroyed = true;
        cancelSampleBankImport();
        if (sampleImportExecutor != null) {
            sampleImportExecutor.shutdownNow();
        }
        if (audioManager != null) {
            abandonAudioFocus();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M && audioDeviceCallback != null) {
                audioManager.unregisterAudioDeviceCallback(audioDeviceCallback);
            }
        }
        releaseWakeLock();
        callNative(() -> {
            if (nativeHandle != 0) {
                try {
                    NativeBridge.destroy(nativeHandle);
                } finally {
                    nativeHandle = 0;
                }
            }
            return null;
        }, null);
        assetManager = null;
        if (nativeThread != null) {
            nativeThread.quitSafely();
        }
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }

    public void saveDraft(String source) {
        store.saveDraft(source);
    }

    public String loadState() {
        try {
            JSONObject state = new JSONObject(status());
            state.put("draft", store.draft());
            state.put("active", store.active());
            String error = responseError(state);
            state.put("error", error.isEmpty() ? store.error() : error);
            return state.toString();
        } catch (Exception exception) {
            return store.localState();
        }
    }

    public String update(String source) {
        String normalized = source == null ? "" : source;
        store.saveDraft(normalized);
        String result = callNative(() -> runUpdate(normalized), failure(nativeError));
        publishNotificationState(result);
        return result;
    }

    public String play(String source) {
        String normalized = source == null ? "" : source;
        store.saveDraft(normalized);
        String result = callNative(() -> runPlay(normalized), failure(nativeError));
        publishNotificationState(result);
        return result;
    }

    public String pausePlayback() {
        String result = callNative(this::runPause, failure(nativeError));
        publishNotificationState(result);
        return result;
    }

    public String status() {
        return callNative(this::runStatus, failure(nativeError));
    }

    void importSampleBank(Uri treeUri, boolean replaceExisting, SampleBankCallback callback) {
        importSampleBank(treeUri, replaceExisting, "", callback);
    }

    void importSampleBank(
            Uri treeUri, boolean replaceExisting, String sourceReference, SampleBankCallback callback) {
        final SampleBankImporter.ImportHandle handle;
        synchronized (sampleImportLock) {
            if (sampleImportHandle != null) {
                SampleBankImporter.ImportResult result = SampleBankImporter.ImportResult
                        .failure("a sample bank import is already in progress");
                if (callback != null && mainHandler != null) {
                    mainHandler.post(() -> callback.onComplete(result));
                }
                return;
            }
            handle = sampleBankImporter.newHandle();
            sampleImportHandle = handle;
            sampleBankStatus = "{\"ok\":true,\"importing\":true}";
        }
        if (!submitSampleImport(() -> {
            SampleBankImporter.ImportResult result = sampleBankImporter.importTree(
                    treeUri, replaceExisting, sourceReference, handle);
            if (result.ok) {
                try {
                    SampleBankImporter.CatalogPointer pointer = result.pointer;
                    String nativeResult = callNative(
                            () -> NativeBridge.installSampleCatalog(
                                    nativeHandle,
                                    sampleBankImporter.rootFor(pointer).getAbsolutePath(),
                                    pointer.manifestPath),
                            failure("native sample catalog installation failed"));
                    JSONObject response = new JSONObject(nativeResult);
                    if (!response.optBoolean("ok", false)) {
                        String error = response.optString("error", "native sample catalog installation failed");
                        try {
                            sampleBankImporter.rollback(result);
                        } catch (Exception rollbackException) {
                            error += "; catalog rollback failed: " + message(rollbackException, "unknown error");
                        }
                        result = SampleBankImporter.ImportResult.failure(error);
                    }
                } catch (Throwable throwable) {
                    String error = message(throwable, "native sample catalog installation failed");
                    try {
                        sampleBankImporter.rollback(result);
                    } catch (Exception rollbackException) {
                        error += "; catalog rollback failed: " + message(rollbackException, "unknown error");
                    }
                    result = SampleBankImporter.ImportResult.failure(error);
                }
            }
            final SampleBankImporter.ImportResult completed = result;
            synchronized (sampleImportLock) {
                sampleImportHandle = null;
                sampleBankStatus = importStatusJson(completed);
            }
            if (callback != null && mainHandler != null) {
                mainHandler.post(() -> callback.onComplete(completed));
            }
        })) {
            synchronized (sampleImportLock) {
                sampleImportHandle = null;
                sampleBankStatus = importStatusJson(
                        SampleBankImporter.ImportResult.failure("sample bank import worker is unavailable"));
            }
            if (callback != null && mainHandler != null) {
                SampleBankImporter.ImportResult result = SampleBankImporter.ImportResult
                        .failure("sample bank import worker is unavailable");
                mainHandler.post(() -> callback.onComplete(result));
            }
        }
    }

    void cancelSampleBankImport() {
        synchronized (sampleImportLock) {
            if (sampleImportHandle != null) {
                sampleImportHandle.cancel();
            }
        }
    }

    String sampleBankStatus() {
        return sampleBankStatus;
    }

    boolean playbackResourcesHeldForSmoke() {
        return audioFocusHeld && wakeLock != null && wakeLock.isHeld();
    }

    public final class LocalBinder extends Binder {
        public MediaPlaybackService getService() {
            return MediaPlaybackService.this;
        }
    }

    private void initializeNative() {
        try {
            String runtimeBundle = readRuntimeBundle();
            nativeHandle = NativeBridge.create(runtimeBundle, assetManager);
            if (nativeHandle == 0) {
                nativeError = "native audio returned an empty handle";
            } else {
                nativeError = "";
                restoreSampleCatalog();
                nativeHandler.postDelayed(this::pollNativeStatus, 1000);
            }
        } catch (Throwable throwable) {
            nativeHandle = 0;
            nativeError = message(throwable, "native audio initialization failed");
        }
    }

    private void restoreSampleCatalog() {
        try {
            try {
                int removed = sampleBankImporter.cleanupOrphanedVersionsBeforeRestore();
                if (removed > 0) {
                    Log.i("Skotel", "Removed " + removed + " unreferenced sample bank versions before restore");
                }
            } catch (Exception cleanupException) {
                // Cleanup is safe to skip if storage cannot be inspected. The
                // persisted catalog remains authoritative and is still restored.
                Log.w("Skotel", "Could not clean orphaned sample bank versions",
                        cleanupException);
            }
            SampleBankImporter.CatalogPointer pointer = sampleBankImporter.loadCurrentPointer();
            if (pointer == null) {
                return;
            }
            String result = NativeBridge.installSampleCatalog(
                    nativeHandle,
                    sampleBankImporter.rootFor(pointer).getAbsolutePath(),
                    pointer.manifestPath);
            JSONObject response = new JSONObject(result);
            if (!response.optBoolean("ok", false)) {
                store.saveError(response.optString("error", "stored sample bank could not be reloaded"));
            }
        } catch (Throwable throwable) {
            store.saveError(message(throwable, "stored sample bank could not be reloaded"));
        }
    }

    private String readRuntimeBundle() throws Exception {
        AssetManager assets = assetManager;
        if (assets == null) {
            throw new IllegalStateException("service sample asset manager is unavailable");
        }
        StringBuilder bundle = new StringBuilder();
        try (InputStream input = assets.open("runtime.js");
             BufferedReader reader = new BufferedReader(new InputStreamReader(input, StandardCharsets.UTF_8))) {
            char[] buffer = new char[8192];
            int count;
            while ((count = reader.read(buffer)) != -1) {
                bundle.append(buffer, 0, count);
            }
        }
        if (bundle.length() == 0) {
            throw new IllegalStateException("runtime.js asset is empty");
        }
        return bundle.toString();
    }

    private String runUpdate(String source) {
        if (nativeHandle == 0) {
            return failure(nativeError);
        }
        try {
            JSONObject response = new JSONObject(NativeBridge.update(nativeHandle, source));
            reconcileNativeActive(response);
            boolean ok = response.optBoolean("ok", false);
            String error = responseError(response);
            if (ok) {
                store.activate(source);
                error = "";
            } else {
                if (error.isEmpty()) {
                    error = "update failed";
                }
                store.saveError(error);
            }
            return decorate(response, ok, error);
        } catch (Throwable throwable) {
            String error = message(throwable, "update failed");
            store.saveError(error);
            return failureWithStatus(error, false);
        }
    }

    private String runPlay(String source) {
        if (nativeHandle == 0) {
            return failure(nativeError);
        }
        try {
            JSONObject update = new JSONObject(NativeBridge.update(nativeHandle, source));
            if (!update.optBoolean("ok", false)) {
                String error = responseError(update);
                if (error.isEmpty()) {
                    error = "update failed";
                }
                store.saveError(error);
                return failureWithStatus(error, false);
            }
            store.activate(source);
            if (!requestAudioFocus()) {
                String error = "audio focus denied";
                store.saveError(error);
                releaseWakeLock();
                return failureWithStatus(error, false);
            }
            String error = NativeBridge.play(nativeHandle);
            if (error != null && !error.trim().isEmpty()) {
                abandonAudioFocus();
                releaseWakeLock();
                store.saveError(error);
                return failureWithStatus(error, false);
            }
            JSONObject status = nativeStatus();
            observeNativeStatus(status);
            String statusError = responseError(status);
            store.saveError(statusError);
            String result = decorate(status, true, statusError);
            syncWakeLock(result);
            return result;
        } catch (Throwable throwable) {
            abandonAudioFocus();
            releaseWakeLock();
            String error = message(throwable, "play failed");
            store.saveError(error);
            return failureWithStatus(error, false);
        }
    }

    private String runPause() {
        if (nativeHandle == 0) {
            abandonAudioFocus();
            releaseWakeLock();
            return failure(nativeError);
        }
        try {
            NativeBridge.pause(nativeHandle);
            abandonAudioFocus();
            releaseWakeLock();
            JSONObject status = nativeStatus();
            observeNativeStatus(status);
            String result = decorate(status, true, null);
            syncWakeLock(result);
            return result;
        } catch (Throwable throwable) {
            abandonAudioFocus();
            releaseWakeLock();
            return failure(message(throwable, "pause failed"));
        }
    }

    private String runStatus() {
        if (nativeHandle == 0) {
            return failure(nativeError);
        }
        try {
            JSONObject response = nativeStatus();
            observeNativeStatus(response);
            return decorate(response, null, null);
        } catch (Throwable throwable) {
            return failure(message(throwable, "status failed"));
        }
    }

    private JSONObject nativeStatus() throws Exception {
        JSONObject response = new JSONObject(NativeBridge.status(nativeHandle));
        if (!response.has("playing")) {
            response.put("playing", false);
        }
        if (!response.has("cycle")) {
            response.put("cycle", 0);
        }
        return response;
    }

    private String failureWithStatus(String error, boolean ok) {
        try {
            JSONObject response = nativeStatus();
            observeNativeStatus(response);
            return decorate(response, ok, error);
        } catch (Exception ignored) {
            return failure(error);
        }
    }

    private String decorate(JSONObject response, Boolean okOverride, String errorOverride) throws Exception {
        String error = errorOverride == null ? responseError(response) : errorOverride;
        if (error.isEmpty()) {
            error = store.error();
        }
        response.put("ok", okOverride == null ? error.isEmpty() : okOverride);
        response.put("error", error);
        if (!response.has("playing")) {
            response.put("playing", false);
        }
        if (!response.has("cycle")) {
            response.put("cycle", 0);
        }
        response.put("active", store.active());
        return response.toString();
    }

    private void observeNativeStatus(JSONObject response) {
        reconcileNativeActive(response);
        boolean playing = response.optBoolean("playing", false);
        String error = responseError(response);
        if (!error.isEmpty()) {
            store.saveError(error);
            if (!playing) {
                abandonAudioFocus();
                releaseWakeLock();
            }
        } else if (!playing) {
            abandonAudioFocus();
            releaseWakeLock();
        }
    }

    private void reconcileNativeActive(JSONObject response) {
        if (!response.has("activeSource")) {
            return;
        }
        String nativeActive = response.optString("activeSource", "");
        if (!nativeActive.isEmpty() && !nativeActive.equals(store.active())) {
            // Native recovery publishes A while the visible draft remains B.
            // Persist only the active identity; saveDraft remains untouched.
            store.activate(nativeActive);
        }
    }

    private void pollNativeStatus() {
        if (destroyed || nativeHandler == null || nativeHandle == 0) {
            return;
        }
        String result = runStatus();
        try {
            JSONObject response = new JSONObject(result);
            boolean playing = response.optBoolean("playing", false);
            String error = responseError(response);
            if (playing != lastPolledPlaying || !error.equals(lastPolledError)) {
                lastPolledPlaying = playing;
                lastPolledError = error;
                publishNotificationState(result);
            }
        } catch (Exception ignored) {
        }
        nativeHandler.postDelayed(this::pollNativeStatus, 1000);
    }

    private static String responseError(JSONObject response) {
        Object value = response.opt("error");
        return value == null || value == JSONObject.NULL ? "" : String.valueOf(value);
    }

    private void configureWakeLock() {
        PowerManager powerManager = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (powerManager != null) {
            wakeLock = powerManager.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "Skotel:Playback");
            wakeLock.setReferenceCounted(false);
        }
    }

    private void syncWakeLock(String result) {
        try {
            if (new JSONObject(result).optBoolean("playing", false)) {
                acquireWakeLock();
            } else {
                releaseWakeLock();
            }
        } catch (Exception ignored) {
            releaseWakeLock();
        }
    }

    private void acquireWakeLock() {
        if (wakeLock != null && !wakeLock.isHeld()) {
            wakeLock.acquire();
        }
    }

    private void releaseWakeLock() {
        if (wakeLock != null && wakeLock.isHeld()) {
            wakeLock.release();
        }
    }

    private boolean requestAudioFocus() {
        if (audioManager == null || audioFocusRequest == null) {
            return false;
        }
        audioFocusHeld = audioManager.requestAudioFocus(audioFocusRequest)
                == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        return audioFocusHeld;
    }

    private void abandonAudioFocus() {
        if (audioManager != null && audioFocusRequest != null) {
            audioManager.abandonAudioFocusRequest(audioFocusRequest);
        }
        audioFocusHeld = false;
    }

    private void configureAudioFocus() {
        audioManager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        if (audioManager == null) {
            return;
        }
        AudioAttributes attributes = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
        audioFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attributes)
                .setWillPauseWhenDucked(true)
                .setOnAudioFocusChangeListener(audioFocusListener, mainHandler)
                .build();
    }

    private void configureAudioDevices() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M || audioManager == null) {
            return;
        }
        audioDeviceCallback = new AudioDeviceCallback() {
            @Override
            public void onAudioDevicesRemoved(AudioDeviceInfo[] removedDevices) {
                for (AudioDeviceInfo device : removedDevices) {
                    if (device.isSink()) {
                        pauseForInterruption();
                        return;
                    }
                }
            }
        };
        audioManager.registerAudioDeviceCallback(audioDeviceCallback, mainHandler);
    }

    private void pauseForInterruption() {
        if (destroyed) {
            return;
        }
        long handle = nativeHandle;
        if (handle != 0) {
            // Cancel candidate adoption now; runPause below performs state cleanup.
            try {
                NativeBridge.signalPause(handle);
            } catch (Throwable ignored) {
            }
        }
        if (nativeHandler != null) {
            nativeHandler.post(() -> {
                String result = runPause();
                publishNotificationState(result);
            });
        }
    }

    private void playActiveFromNotification() {
        String source = store.draft();
        if (source.isEmpty()) {
            store.saveError("no draft code to play");
            publishNotificationState(failure("no draft code to play"));
            return;
        }
        play(source);
    }

    private void publishNotificationState(String result) {
        if (notificationManager == null || mainHandler == null) {
            return;
        }
        boolean playing = false;
        try {
            playing = new JSONObject(result).optBoolean("playing", false);
        } catch (Exception ignored) {
        }
        boolean finalPlaying = playing;
        mainHandler.post(() -> notificationManager.notify(NOTIFICATION_ID, buildNotification(finalPlaying)));
    }

    private Notification buildNotification(boolean playing) {
        Intent contentIntent = new Intent(this, MainActivity.class);
        PendingIntent contentPendingIntent = PendingIntent.getActivity(
                this, 10, contentIntent, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Intent actionIntent = new Intent(this, MediaPlaybackService.class)
                .setAction(playing ? ACTION_PAUSE : ACTION_PLAY);
        PendingIntent actionPendingIntent = PendingIntent.getService(
                this, playing ? 11 : 12, actionIntent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder builder = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        return builder
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle("Skotel")
                .setContentText(playing ? "Playing" : "Paused")
                .setContentIntent(contentPendingIntent)
                .setCategory(Notification.CATEGORY_TRANSPORT)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setOngoing(playing)
                .addAction(new Notification.Action.Builder(
                        playing ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play,
                        playing ? "Pause" : "Play", actionPendingIntent).build())
                .build();
    }

    private void createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && notificationManager != null) {
            NotificationChannel channel = new NotificationChannel(
                    CHANNEL_ID, "Skotel playback", NotificationManager.IMPORTANCE_LOW);
            channel.setDescription("Playback controls for Skotel");
            notificationManager.createNotificationChannel(channel);
        }
    }

    private <T> T callNative(Callable<T> callable, T fallback) {
        if (nativeHandler == null || nativeThread == null) {
            return fallback;
        }
        if (Looper.myLooper() == nativeThread.getLooper()) {
            try {
                return callable.call();
            } catch (Throwable ignored) {
                return fallback;
            }
        }
        FutureTask<T> task = new FutureTask<>(callable);
        if (!nativeHandler.post(task)) {
            return fallback;
        }
        boolean interrupted = false;
        for (;;) {
            try {
                T result = task.get();
                if (interrupted) {
                    Thread.currentThread().interrupt();
                }
                return result;
            } catch (InterruptedException exception) {
                interrupted = true;
            } catch (Exception ignored) {
                if (interrupted) {
                    Thread.currentThread().interrupt();
                }
                return fallback;
            }
        }
    }

    private String failure(String error) {
        try {
            return new JSONObject()
                    .put("ok", false)
                    .put("error", error == null ? "unknown error" : error)
                    .put("playing", false)
                    .put("cycle", 0)
                    .put("active", store == null ? "" : store.active())
                    .toString();
        } catch (Exception ignored) {
            return "{\"ok\":false,\"error\":\"unknown error\",\"playing\":false,\"cycle\":0,\"active\":\"\"}";
        }
    }

    private static String message(Throwable throwable, String fallback) {
        String message = throwable.getMessage();
        return message == null || message.isEmpty() ? fallback : message;
    }

    private static String importStatusJson(SampleBankImporter.ImportResult result) {
        try {
            return new JSONObject()
                    .put("ok", result.ok)
                    .put("importing", false)
                    .put("conflict", result.conflict)
                    .put("cancelled", result.cancelled)
                    .put("needsSourceReference", result.needsSourceReference)
                    .put("error", result.error)
                    .toString();
        } catch (Exception ignored) {
            return "{\"ok\":false,\"importing\":false,\"error\":\"sample bank import failed\"}";
        }
    }

    private boolean submitSampleImport(Runnable runnable) {
        if (sampleImportExecutor == null) {
            return false;
        }
        try {
            sampleImportExecutor.submit(runnable);
            return true;
        } catch (RejectedExecutionException exception) {
            return false;
        }
    }
}

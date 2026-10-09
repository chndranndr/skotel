package cc.skotel;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.IBinder;
import android.provider.DocumentsContract;
import android.view.accessibility.AccessibilityNodeInfo;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Disposable-emulator behavior proof for the SAF import boundary. The test
 * provider supplies a real tree/content URI; no file path is handed to the
 * importer. Run this instrumentation separately from the stateful smoke
 * proof on a disposable emulator.
 */
public final class SampleBankImportInstrumentation extends Instrumentation {
    private static final long TIMEOUT_SECONDS = 20;
    private static final long PICKER_TIMEOUT_SECONDS = 60;
    private static final long PICKER_CALLBACK_GRACE_MILLIS = 2000L;
    private static final String STATE_PREFERENCES = "sample-bank-import-instrumentation";
    private static final String OBSOLETE_VERSIONS_KEY = "obsolete-version-directories";
    private final Set<String> obsoleteVersionDirectories = new HashSet<>();
    private String requestedPhase = "import";

    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        requestedPhase = arguments == null ? "import" : arguments.getString("phase", "import");
        start();
    }

    @Override
    public void onStart() {
        super.onStart();
        Bundle result = new Bundle();
        try {
            Context target = getTargetContext();
            grantNotificationPermission(target);
            String phase = requestedPhase;
            require("import".equals(phase) || "restart".equals(phase) || "source-reference".equals(phase)
                            || "upstream-missing".equals(phase) || "retained-cap".equals(phase),
                    "unknown instrumentation phase: " + phase);
            Activity activity = launchActivity(target);
            require(activity != null, "MainActivity did not launch");
            BoundService bound = bind(target);
            try {
                if ("restart".equals(phase)) {
                    obsoleteVersionDirectories.addAll(readObsoleteVersionDirectories());
                    runRestartProof(activity, bound.service);
                } else if ("source-reference".equals(phase)) {
                    runSourceReferenceProof(activity, bound.service);
                } else if ("upstream-missing".equals(phase)) {
                    runUpstreamMissingProof(activity, bound.service);
                } else if ("retained-cap".equals(phase)) {
                    runRetainedCatalogCapProof(activity, bound.service);
                } else {
                    runImportProof(activity, bound.service);
                    writeObsoleteVersionDirectories();
                }
            } finally {
                bound.service.pausePlayback();
                target.unbindService(bound.connection);
            }
            activity.runOnUiThread(activity::finish);
            waitForIdleSync();
            result.putString("result", "sample bank " + phase + " phase passed");
            finish(Activity.RESULT_OK, result);
        } catch (Throwable throwable) {
            result.putString("error", stack(throwable));
            finish(Activity.RESULT_CANCELED, result);
        }
    }

    private void runImportProof(Activity activity, MediaPlaybackService service) throws Exception {
        String healthy = "// import predecessor\nnote(\"c4\").s(\"sine\").gain(.1)";
        JSONObject before = new JSONObject(service.update(healthy));
        require(before.optBoolean("ok", false), "healthy predecessor update failed: " + before);

        chooseSampleBankWithSystemPicker(activity, service, "valid", true, false);

        JSONObject importedUpdate = new JSONObject(service.update(
                "await samples('https://bank.example.invalid/kit.json'); s('bd')"));
        require(importedUpdate.optBoolean("ok", false),
                "original source identity did not resolve after import: " + importedUpdate);

        String upstreamReference =
                "https://raw.githubusercontent.com/mot4i/garden/main/strudel.json";
        JSONObject upstreamImport = importUpstreamWithReference(
                activity, service, "upstream", upstreamReference);
        require(upstreamImport.optBoolean("ok", false),
                "upstream strudel.json sample bank import failed: " + upstreamImport.optString("error"));
        JSONObject upstreamUpdate = new JSONObject(service.update(
                "await samples('" + upstreamReference + "'); s('garden_bd')"));
        require(upstreamUpdate.optBoolean("ok", false),
                "original upstream URL source did not resolve after import: " + upstreamUpdate);
        JSONObject upstreamPitchUpdate = new JSONObject(service.update(
                "await samples('" + upstreamReference + "'); note('c3').s('garden_sd')"));
        require(upstreamPitchUpdate.optBoolean("ok", false),
                "upstream pitch-keyed map did not resolve after import: " + upstreamPitchUpdate);
        JSONObject upstreamVariantUpdate = new JSONObject(service.update(
                "await samples('" + upstreamReference + "'); n(1).s('garden_bd')"));
        require(upstreamVariantUpdate.optBoolean("ok", false),
                "upstream array variants did not resolve through unchanged source code: "
                        + upstreamVariantUpdate);

        JSONObject catalogAfterPicker = readCurrentPointer(activity);
        String upstreamCatalog = readCurrentManifest(activity, catalogAfterPicker);
        require(upstreamCatalog.contains("Garden sample pack by Mot4i.")
                        && upstreamCatalog.contains("e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13")
                        && upstreamCatalog.contains("no redistribution rights inferred"),
                "upstream notice/provenance was not retained in the aggregate catalog");
        String firstGardenVariant = "entry\tgarden_bd\tgarden_bd\tgarden_bd\t0\t"
                + "garden_bd/kick01.wav";
        String secondGardenVariant = "entry\tgarden_bd\tgarden_bd\tgarden_bd\t1\t"
                + "garden_bd/kick02.wav";
        int firstGardenVariantIndex = upstreamCatalog.indexOf(firstGardenVariant);
        int secondGardenVariantIndex = upstreamCatalog.indexOf(secondGardenVariant);
        require(firstGardenVariantIndex >= 0 && secondGardenVariantIndex > firstGardenVariantIndex,
                "upstream array variant order was not preserved in the translated catalog");
        String aggregateAfterPicker = catalogAfterPicker.getString("versionDirectory");
        String firstBankVersion = sourceVersion(catalogAfterPicker, "fixture-bank");

        JSONObject mp3Import = chooseSampleBankWithSystemPicker(activity, service, "mp3", true, false);
        require(mp3Import.optBoolean("ok", false),
                "valid MP3 sample bank import failed: " + mp3Import.optString("error"));
        JSONObject mp3Update = new JSONObject(service.update(
                "await samples('https://bank.example.invalid/kit.json'); s('bd')"));
        require(mp3Update.optBoolean("ok", false),
                "original source identity did not resolve through MP3 import: " + mp3Update);

        JSONObject catalogAfterMp3Replace = readCurrentPointer(activity);
        String firstBankAfterMp3Replace = sourceVersion(catalogAfterMp3Replace, "fixture-bank");
        require(!firstBankVersion.equals(firstBankAfterMp3Replace),
                "replacing the first bank did not publish a new immutable source version");

        JSONObject secondImport = chooseSampleBankWithSystemPicker(activity, service, "second", false, false);
        require(secondImport.optBoolean("ok", false),
                "distinct second sample bank import failed: " + secondImport.optString("error"));
        String firstProgram = "await samples('https://bank.example.invalid/kit.json'); s('bd')";
        String secondProgram = "await samples('https://bank-two.example.invalid/snare.json'); s('sd')";
        JSONObject firstStillResolved = new JSONObject(service.update(firstProgram));
        require(firstStillResolved.optBoolean("ok", false),
                "adding a distinct bank discarded the first source mapping: " + firstStillResolved);
        JSONObject secondResolved = new JSONObject(service.update(secondProgram));
        require(secondResolved.optBoolean("ok", false),
                "the second source identity or alias did not resolve: " + secondResolved);

        JSONObject catalogAfterSecond = readCurrentPointer(activity);
        String aggregateAfterSecond = catalogAfterSecond.getString("versionDirectory");
        String secondBankVersion = sourceVersion(catalogAfterSecond, "fixture-bank-two");
        requireVersionDirectoryExists(activity, aggregateAfterPicker,
                "the original aggregate snapshot disappeared while the service was alive");
        requireVersionDirectoryExists(activity, firstBankVersion,
                "the first source version disappeared while the service was alive");

        JSONObject replacedFirstInAggregate =
                chooseSampleBankWithSystemPicker(activity, service, "mp3", true, false);
        require(replacedFirstInAggregate.optBoolean("ok", false),
                "replacing one bank in a multi-bank catalog failed: "
                        + replacedFirstInAggregate.optString("error"));
        JSONObject firstAfterAggregateReplace = new JSONObject(service.update(firstProgram));
        require(firstAfterAggregateReplace.optBoolean("ok", false),
                "first source identity did not resolve after its replacement: " + firstAfterAggregateReplace);
        JSONObject secondAfterFirstReplace = new JSONObject(service.update(secondProgram));
        require(secondAfterFirstReplace.optBoolean("ok", false),
                "replacing the first bank discarded the second source mapping: " + secondAfterFirstReplace);

        JSONObject catalogAfterAggregateReplace = readCurrentPointer(activity);
        String firstBankAfterAggregateReplace = sourceVersion(catalogAfterAggregateReplace, "fixture-bank");
        require(secondBankVersion.equals(sourceVersion(catalogAfterAggregateReplace, "fixture-bank-two")),
                "replacing the first bank changed the second bank's retained version");
        requireVersionDirectoryExists(activity, secondBankVersion,
                "the second source version disappeared after the first bank was replaced");
        require(!firstBankAfterMp3Replace.equals(firstBankAfterAggregateReplace),
                "second replacement did not publish a new first-source version");
        requireVersionDirectoryExists(activity, aggregateAfterPicker,
                "the first aggregate snapshot disappeared before service restart");
        requireVersionDirectoryExists(activity, aggregateAfterSecond,
                "the multi-bank aggregate snapshot disappeared before service restart");
        requireVersionDirectoryExists(activity, firstBankVersion,
                "the original source version disappeared before service restart");
        requireVersionDirectoryExists(activity, firstBankAfterMp3Replace,
                "the replaced source version disappeared before service restart");
        obsoleteVersionDirectories.add(aggregateAfterPicker);
        obsoleteVersionDirectories.add(aggregateAfterSecond);
        obsoleteVersionDirectories.add(firstBankVersion);
        obsoleteVersionDirectories.add(firstBankAfterMp3Replace);

        JSONObject restoredHealthy = new JSONObject(service.update(healthy));
        require(restoredHealthy.optBoolean("ok", false),
                "healthy predecessor could not be restored after import: " + restoredHealthy);
        JSONObject playingHealthy = new JSONObject(service.play(healthy));
        require(playingHealthy.optBoolean("ok", false) && playingHealthy.optBoolean("playing", false),
                "healthy predecessor did not start before rejection checks: " + playingHealthy);

        String[] rejectedModes = {
                "wrong-version", "missing", "corrupt", "traversal", "unsupported", "cap", "storage-cap"};
        for (String mode : rejectedModes) {
            JSONObject rejected = chooseSampleBankWithSystemPicker(activity, service, mode, true, false);
            require(!rejected.optBoolean("ok", false), mode + " fixture was accepted");
            if ("storage-cap".equals(mode)) {
                require(rejected.optString("error").contains("256 MiB"),
                        "storage-cap fixture did not hit the aggregate compact-bank limit: "
                                + rejected.optString("error"));
            }
            JSONObject state = new JSONObject(service.loadState());
            require(healthy.equals(state.optString("active"))
                            && healthy.equals(state.optString("draft"))
                            && state.optBoolean("playing", false),
                    mode + " rejection changed draft/active/playback: " + state);
        }

        JSONObject conflict = chooseSampleBankWithSystemPicker(activity, service, "valid", false, false);
        require(conflict.optBoolean("conflict", false) && !conflict.optBoolean("ok", false),
                "source conflict did not require replacement");

        String pointerBeforeCancellation = readCurrentPointer(activity).toString();
        JSONObject stateBeforeCancellation = new JSONObject(service.loadState());
        require(healthy.equals(stateBeforeCancellation.optString("active"))
                        && healthy.equals(stateBeforeCancellation.optString("draft"))
                        && stateBeforeCancellation.optBoolean("playing", false),
                "healthy predecessor was not playing before cancellation: " + stateBeforeCancellation);
        JSONObject cancelled = chooseSampleBankWithSystemPicker(activity, service, "cancel", false, true);
        require(cancelled.optBoolean("cancelled", false),
                "cancelled import was not reported as cancelled: " + cancelled);
        JSONObject stateAfterCancellation = new JSONObject(service.loadState());
        require(healthy.equals(stateAfterCancellation.optString("active"))
                        && healthy.equals(stateAfterCancellation.optString("draft"))
                        && stateAfterCancellation.optBoolean("playing", false),
                "cancelled import changed draft/active/playback: " + stateAfterCancellation);
        require(pointerBeforeCancellation.equals(readCurrentPointer(activity).toString()),
                "cancelled import changed the persisted sample catalog pointer");

        JSONObject storage = chooseSampleBankWithSystemPicker(activity, service, "storage", true, false);
        require(!storage.optBoolean("ok", false) && !storage.optString("error").isEmpty(),
                "storage failure fixture did not report a read error: " + storage);
        JSONObject finalState = new JSONObject(service.loadState());
        require(healthy.equals(finalState.optString("active"))
                        && healthy.equals(finalState.optString("draft"))
                        && finalState.optBoolean("playing", false),
                "storage failure changed draft/active/playback: " + finalState);
        JSONObject retainedMapping = new JSONObject(service.update(
                "await samples('https://bank.example.invalid/kit.json'); s('bd')"));
        require(retainedMapping.optBoolean("ok", false),
                "previously imported source mapping was lost after rejection checks: " + retainedMapping);
        JSONObject retainedSecondMapping = new JSONObject(service.update(
                "await samples('https://bank-two.example.invalid/snare.json'); s('sd')"));
        require(retainedSecondMapping.optBoolean("ok", false),
                "second source mapping was lost after rejection checks: " + retainedSecondMapping);
        JSONObject restoredAfterMapping = new JSONObject(service.update(healthy));
        require(restoredAfterMapping.optBoolean("ok", false),
                "healthy program could not be restored after mapping check: " + restoredAfterMapping);
        service.pausePlayback();
    }

    private void runSourceReferenceProof(Activity activity, MediaPlaybackService service) throws Exception {
        String originalReference = "github:mot4i/garden";
        JSONObject initial = chooseSampleBankWithSystemPicker(
                activity, service, "upstream-audio-base", true, false);
        require(!initial.optBoolean("ok", false),
                "upstream map with a distinct audio _base unexpectedly imported before reference entry: " + initial);
        require(initial.optBoolean("needsSourceReference", false),
                "upstream map did not request its original source reference: " + initial);
        completeSourceReferenceDialog(activity, originalReference);
        JSONObject completed = awaitSuccessfulImport(service);
        require(completed.optBoolean("ok", false),
                "upstream import with explicit source reference failed: " + completed);
        JSONObject resolved = new JSONObject(service.update(
                "await samples('" + originalReference + "'); s('garden_bd')"));
        require(resolved.optBoolean("ok", false),
                "unchanged source reference did not resolve after explicit association: " + resolved);
        String stored = readCurrentManifest(activity, readCurrentPointer(activity));
        require(stored.contains("\t" + originalReference + "\t"),
                "stored upstream identity was not the exact user reference: " + originalReference);

        // Use distinct fixture map names for this second source. Native catalogs
        // reject two different source identities that expose the same alias and
        // pitch group; the branch probe is about GitHub identity resolution.
        String branchReference = "github:mot4i/garden/e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13";
        JSONObject branchInitial = chooseSampleBankWithSystemPicker(
                activity, service, "upstream-audio-base-branch", true, false);
        require(!branchInitial.optBoolean("ok", false)
                        && branchInitial.optBoolean("needsSourceReference", false),
                "branch-qualified upstream map did not request its original source reference: "
                        + branchInitial);
        completeSourceReferenceDialog(activity, branchReference);
        JSONObject branchCompleted = awaitSuccessfulImport(service);
        require(branchCompleted.optBoolean("ok", false),
                "branch-qualified upstream import failed: " + branchCompleted);
        JSONObject branchResolved = new JSONObject(service.update(
                "await samples('" + branchReference + "'); s('garden_branch_bd')"));
        require(branchResolved.optBoolean("ok", false),
                "branch-qualified github source did not resolve: " + branchResolved);
        String branchRawReference =
                "https://raw.githubusercontent.com/mot4i/garden/e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13/strudel.json";
        JSONObject branchRawResolved = new JSONObject(service.update(
                "await samples('" + branchRawReference + "'); s('garden_branch_bd')"));
        require(branchRawResolved.optBoolean("ok", false),
                "branch-qualified github raw map did not resolve: " + branchRawResolved);
        String branchStored = readCurrentManifest(activity, readCurrentPointer(activity));
        require(branchStored.contains("\t" + branchReference + "\t"),
                "branch-qualified upstream identity was not retained exactly: " + branchReference);
    }

    private void runUpstreamMissingProof(Activity activity, MediaPlaybackService service) throws Exception {
        String healthy = "await samples('https://bank.example.invalid/kit.json'); s('bd')";
        JSONObject imported = chooseSampleBankWithSystemPicker(activity, service, "valid", true, false);
        require(imported.optBoolean("ok", false),
                "healthy predecessor import failed: " + imported);
        JSONObject updated = new JSONObject(service.update(healthy));
        require(updated.optBoolean("ok", false),
                "healthy predecessor update failed: " + updated);
        JSONObject playing = new JSONObject(service.play(healthy));
        require(playing.optBoolean("ok", false) && playing.optBoolean("playing", false),
                "healthy predecessor did not start before incomplete JSON import: " + playing);

        JSONObject pointerBefore = readCurrentPointer(activity);
        String pointerBeforeText = pointerBefore.toString();
        JSONObject stateBefore = new JSONObject(service.loadState());
        require(healthy.equals(stateBefore.optString("active"))
                        && healthy.equals(stateBefore.optString("draft"))
                        && stateBefore.optBoolean("playing", false),
                "healthy predecessor state was not captured before incomplete JSON import: " + stateBefore);

        JSONObject initial = chooseSampleBankWithSystemPicker(
                activity, service, "upstream-missing", true, false);
        require(!initial.optBoolean("ok", false)
                        && initial.optBoolean("needsSourceReference", false),
                "incomplete upstream JSON did not request its original source reference: " + initial);
        completeSourceReferenceDialog(
                activity, "https://raw.githubusercontent.com/mot4i/garden/main/strudel.json");
        JSONObject rejected = awaitFinishedImport(service);
        require(!rejected.optBoolean("ok", false)
                        && !rejected.optBoolean("cancelled", false)
                        && !rejected.optBoolean("conflict", false)
                        && rejected.optString("error").contains("missing payload"),
                "incomplete upstream JSON was not rejected as a missing payload: " + rejected);

        JSONObject resolved = new JSONObject(service.update(healthy));
        require(resolved.optBoolean("ok", false),
                "existing TSV source did not resolve after incomplete JSON rejection: " + resolved);
        JSONObject stateAfter = new JSONObject(service.loadState());
        require(healthy.equals(stateAfter.optString("active"))
                        && healthy.equals(stateAfter.optString("draft"))
                        && stateAfter.optBoolean("playing", false),
                "incomplete JSON rejection changed draft/active/playback: " + stateAfter);
        require(pointerBeforeText.equals(readCurrentPointer(activity).toString()),
                "incomplete JSON rejection changed the current catalog pointer");
    }

    private void runRetainedCatalogCapProof(Activity activity, MediaPlaybackService service) throws Exception {
        String healthy = "// retained catalog predecessor\nnote(\"c4\").s(\"sine\").gain(.1)";
        JSONObject healthyUpdate = new JSONObject(service.update(healthy));
        require(healthyUpdate.optBoolean("ok", false),
                "healthy retained-cap predecessor update failed: " + healthyUpdate);
        JSONObject imported = chooseSampleBankWithSystemPicker(activity, service, "valid", true, false);
        require(imported.optBoolean("ok", false),
                "healthy retained-cap predecessor import failed: " + imported);
        JSONObject mapped = new JSONObject(service.update(
                "await samples('https://bank.example.invalid/kit.json'); s('bd')"));
        require(mapped.optBoolean("ok", false),
                "healthy retained-cap source mapping failed: " + mapped);
        JSONObject restored = new JSONObject(service.update(healthy));
        require(restored.optBoolean("ok", false),
                "healthy retained-cap program could not be restored: " + restored);
        JSONObject playing = new JSONObject(service.play(healthy));
        require(playing.optBoolean("ok", false) && playing.optBoolean("playing", false),
                "healthy retained-cap predecessor did not start: " + playing);

        JSONObject pointerBefore = readCurrentPointer(activity);
        String pointerBeforeText = pointerBefore.toString();
        JSONObject stateBefore = new JSONObject(service.loadState());
        require(healthy.equals(stateBefore.optString("active"))
                        && healthy.equals(stateBefore.optString("draft"))
                        && stateBefore.optBoolean("playing", false),
                "healthy retained-cap state was not captured before the near-cap import: " + stateBefore);

        File versionsRoot = new File(new File(activity.getFilesDir(), "sample-banks"), "versions");
        require(versionsRoot.isDirectory(), "sample-bank versions root is missing before retained-cap setup");
        long existingBytes = directoryBytesForTest(versionsRoot);
        long payloadBytes = gardenPayloadBytes(activity);
        long fillerBytes = SampleBankImporter.MAX_TOTAL_BYTES - existingBytes - payloadBytes - 1L;
        require(fillerBytes > 0L,
                "retained-cap fixture requires a disposable catalog with enough free space: existing="
                        + existingBytes + " payload=" + payloadBytes);
        File filler = new File(versionsRoot, "m2-retained-cap-filler.bin");
        try {
            try (RandomAccessFile output = new RandomAccessFile(filler, "rw")) {
                // A sparse file makes directoryBytes observe the retained-size
                // boundary without allocating hundreds of MiB of blocks.
                output.setLength(fillerBytes);
            }

            String upstreamReference =
                    "https://raw.githubusercontent.com/mot4i/garden/main/strudel.json";
            JSONObject initial = chooseSampleBankWithSystemPicker(
                    activity, service, "upstream-retained-cap", true, false);
            require(!initial.optBoolean("ok", false)
                            && initial.optBoolean("needsSourceReference", false),
                    "near-cap upstream map did not request its source reference: " + initial);
            completeSourceReferenceDialog(activity, upstreamReference);
            JSONObject rejected = awaitFinishedImport(service);
            require(!rejected.optBoolean("ok", false)
                            && !rejected.optBoolean("cancelled", false)
                            && !rejected.optBoolean("conflict", false)
                            && !rejected.optBoolean("needsSourceReference", false)
                            && rejected.optString("error").contains("256 MiB"),
                    "near-cap upstream map was not rejected by retained-size accounting: " + rejected);

            JSONObject stateAfter = new JSONObject(service.loadState());
            require(healthy.equals(stateAfter.optString("active"))
                            && healthy.equals(stateAfter.optString("draft"))
                            && stateAfter.optBoolean("playing", false),
                    "near-cap upstream rejection changed draft/active/playback: " + stateAfter);
            require(pointerBeforeText.equals(readCurrentPointer(activity).toString()),
                    "near-cap upstream rejection changed the current catalog pointer");
            JSONObject retainedMapping = new JSONObject(service.update(
                    "await samples('https://bank.example.invalid/kit.json'); s('bd')"));
            require(retainedMapping.optBoolean("ok", false),
                    "healthy source mapping was lost after near-cap upstream rejection: " + retainedMapping);
            JSONObject restoredAfter = new JSONObject(service.update(healthy));
            require(restoredAfter.optBoolean("ok", false),
                    "healthy program could not be restored after near-cap rejection: " + restoredAfter);
        } finally {
            if (filler.exists() && !filler.delete()) {
                throw new AssertionError("retained-cap sparse filler could not be removed");
            }
        }
        service.pausePlayback();
    }

    private JSONObject importUpstreamWithReference(
            Activity activity, MediaPlaybackService service, String mode, String reference) throws Exception {
        JSONObject initial = chooseSampleBankWithSystemPicker(activity, service, mode, true, false);
        require(!initial.optBoolean("ok", false) && initial.optBoolean("needsSourceReference", false),
                "upstream import did not request its original source reference: " + initial);
        completeSourceReferenceDialog(activity, reference);
        JSONObject completed = awaitSuccessfulImport(service);
        require(completed.optBoolean("ok", false),
                "upstream import with explicit source reference failed: " + completed);
        return completed;
    }

    private void writeObsoleteVersionDirectories() {
        SharedPreferences preferences = getTargetContext()
                .getSharedPreferences(STATE_PREFERENCES, Context.MODE_PRIVATE);
        boolean saved = preferences.edit()
                .putStringSet(OBSOLETE_VERSIONS_KEY, new HashSet<>(obsoleteVersionDirectories))
                .commit();
        require(saved, "could not save restart-phase sample version expectations");
    }

    private Set<String> readObsoleteVersionDirectories() {
        SharedPreferences preferences = getTargetContext()
                .getSharedPreferences(STATE_PREFERENCES, Context.MODE_PRIVATE);
        Set<String> saved = preferences.getStringSet(OBSOLETE_VERSIONS_KEY, null);
        require(saved != null && !saved.isEmpty(), "restart phase has no import-phase expectations");
        return new HashSet<>(saved);
    }

    private static JSONObject readCurrentPointer(Context target) throws Exception {
        File pointer = new File(new File(target.getFilesDir(), "sample-banks"), "current.json");
        try (InputStream input = new FileInputStream(pointer);
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[4096];
            int read;
            while ((read = input.read(buffer)) != -1) {
                output.write(buffer, 0, read);
            }
            return new JSONObject(new String(output.toByteArray(), StandardCharsets.UTF_8));
        }
    }

    private static String readCurrentManifest(Context target, JSONObject pointer) throws Exception {
        File versions = new File(new File(target.getFilesDir(), "sample-banks"), "versions");
        File version = new File(versions, pointer.getString("versionDirectory"));
        File manifest = new File(version, pointer.getString("manifestPath"));
        try (InputStream input = new FileInputStream(manifest);
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[4096];
            int read;
            while ((read = input.read(buffer)) != -1) {
                output.write(buffer, 0, read);
            }
            return new String(output.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    private void completeSourceReferenceDialog(Activity activity, String reference) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        while (System.nanoTime() < deadline) {
            AccessibilityNodeInfo root = getUiAutomation().getRootInActiveWindow();
            if (root != null) {
                try {
                    if (hasText(root, "Original source reference")) {
                        require(setEditableText(root, reference),
                                "source reference dialog did not accept text input");
                        require(clickText(root, "Import"),
                                "source reference dialog did not expose an Import action");
                        return;
                    }
                } finally {
                    root.recycle();
                }
            }
            Thread.sleep(200L);
        }
        throw new AssertionError("source reference field did not appear after selecting strudel.json");
    }

    private static JSONObject awaitSuccessfulImport(MediaPlaybackService service) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        while (System.nanoTime() < deadline) {
            JSONObject status = new JSONObject(service.sampleBankStatus());
            if (!status.optBoolean("importing", false) && status.optBoolean("ok", false)) {
                return status;
            }
            Thread.sleep(200L);
        }
        throw new AssertionError("explicit source-reference import did not complete successfully: "
                + service.sampleBankStatus());
    }

    private static JSONObject awaitFinishedImport(MediaPlaybackService service) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(TIMEOUT_SECONDS);
        while (System.nanoTime() < deadline) {
            JSONObject status = new JSONObject(service.sampleBankStatus());
            if (!status.optBoolean("importing", false)) {
                return status;
            }
            Thread.sleep(200L);
        }
        throw new AssertionError("sample-bank import did not finish: " + service.sampleBankStatus());
    }

    private static boolean hasText(AccessibilityNodeInfo node, String expected) {
        if (expected.equalsIgnoreCase(String.valueOf(node.getText()).trim())
                || expected.equalsIgnoreCase(String.valueOf(node.getContentDescription()).trim())
                || expected.equalsIgnoreCase(String.valueOf(node.getHintText()).trim())) {
            return true;
        }
        for (int index = 0; index < node.getChildCount(); index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            if (child == null) {
                continue;
            }
            try {
                if (hasText(child, expected)) {
                    return true;
                }
            } finally {
                child.recycle();
            }
        }
        return false;
    }

    private static boolean setEditableText(AccessibilityNodeInfo node, String value) {
        if (node.isEditable()) {
            Bundle arguments = new Bundle();
            arguments.putCharSequence(
                    AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, value);
            return node.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, arguments);
        }
        for (int index = 0; index < node.getChildCount(); index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            if (child == null) {
                continue;
            }
            try {
                if (setEditableText(child, value)) {
                    return true;
                }
            } finally {
                child.recycle();
            }
        }
        return false;
    }

    private static long gardenPayloadBytes(Context target) throws Exception {
        String[] paths = {
                "samples/garden/garden_bd/kick01.wav",
                "samples/garden/garden_bd/kick02.wav",
                "samples/garden/garden_sd/snare01.wav",
                "samples/garden/garden_hh/hihat01.wav",
        };
        long total = 0L;
        for (String path : paths) {
            try (InputStream input = target.getAssets().open(path)) {
                byte[] buffer = new byte[8192];
                int read;
                while ((read = input.read(buffer)) != -1) {
                    total += read;
                }
            }
        }
        return total;
    }

    private static long directoryBytesForTest(File directory) throws Exception {
        if (!directory.isDirectory()) {
            return 0L;
        }
        File[] children = directory.listFiles();
        require(children != null, "retained-cap fixture could not list the versions root");
        long total = 0L;
        for (File child : children) {
            long size = child.isDirectory() ? directoryBytesForTest(child) : child.length();
            if (size > Long.MAX_VALUE - total) {
                throw new IOException("retained-cap fixture byte count overflowed");
            }
            total += size;
        }
        return total;
    }

    private static String sourceVersion(JSONObject pointer, String sourceId) throws Exception {
        org.json.JSONArray sources = pointer.optJSONArray("sources");
        require(sources != null, "current catalog pointer has no source list");
        for (int index = 0; index < sources.length(); index++) {
            JSONObject source = sources.optJSONObject(index);
            if (source != null && sourceId.equals(source.optString("sourceId"))) {
                return source.getString("versionDirectory");
            }
        }
        throw new AssertionError("current catalog pointer is missing source " + sourceId + ": " + pointer);
    }

    private static void requireVersionDirectoryExists(Context target, String name, String message) {
        require(versionDirectoryExists(target, name), message + ": " + name);
    }

    private static boolean versionDirectoryExists(Context target, String name) {
        return new File(new File(new File(target.getFilesDir(), "sample-banks"), "versions"), name).isDirectory();
    }

    private void runRestartProof(Activity activity, MediaPlaybackService service) throws Exception {
        JSONObject startupStatus = new JSONObject(service.sampleBankStatus());
        require(!startupStatus.optBoolean("playing", false),
                "fresh process restart autostarted persisted playback: " + startupStatus);
        require(!startupStatus.optBoolean("importing", false),
                "fresh process restart unexpectedly started an import: " + startupStatus);
        for (String directory : obsoleteVersionDirectories) {
            require(!versionDirectoryExists(activity, directory),
                    "startup cleanup retained obsolete sample version: " + directory);
        }
        String urlSource = "await samples('https://bank.example.invalid/kit.json'); s('bd')";
        JSONObject resolved = new JSONObject(service.update(urlSource));
        require(resolved.optBoolean("ok", false),
                "original URL source identity did not resolve after fresh process restart: " + resolved);
        String githubSource = "await samples('github:bank-owner/kit/fixture-v1/kit.json'); s('bd')";
        JSONObject githubResolved = new JSONObject(service.update(githubSource));
        require(githubResolved.optBoolean("ok", false),
                "original github source identity did not resolve after fresh process restart: "
                        + githubResolved);
        String secondUrlSource = "await samples('https://bank-two.example.invalid/snare.json'); s('sd')";
        JSONObject secondUrlResolved = new JSONObject(service.update(secondUrlSource));
        require(secondUrlResolved.optBoolean("ok", false),
                "second original URL source did not resolve after fresh process restart: " + secondUrlResolved);
        String secondGithubSource = "await samples('github:bank-owner-two/snare/fixture-v2/snare.json'); s('sd')";
        JSONObject secondGithubResolved = new JSONObject(service.update(secondGithubSource));
        require(secondGithubResolved.optBoolean("ok", false),
                "second original github source did not resolve after fresh process restart: "
                        + secondGithubResolved);
        String upstreamUrlSource =
                "await samples('https://raw.githubusercontent.com/mot4i/garden/main/strudel.json'); s('garden_bd')";
        JSONObject upstreamUrlResolved = new JSONObject(service.update(upstreamUrlSource));
        require(upstreamUrlResolved.optBoolean("ok", false),
                "upstream original URL source did not resolve after fresh process restart: "
                        + upstreamUrlResolved);
    }

    private JSONObject chooseSampleBankWithSystemPicker(
            Activity activity, MediaPlaybackService service, String mode,
            boolean replaceConflict, boolean cancelOnImport) throws Exception {
        require(SampleBankTestProvider.isKnownMode(mode), "unknown sample-bank fixture mode: " + mode);
        String previousStatus = service.sampleBankStatus();
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                .putExtra(DocumentsContract.EXTRA_INITIAL_URI, SampleBankTestProvider.treeUri(mode).uri())
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
        // This remains the real SAF picker and returns its own URI grant. The
        // initial URI avoids relying on a left-edge drawer gesture, which
        // Android's gesture navigation can consume as Back. Request code 43
        // matches MainActivity's production onActivityResult handler.
        activity.runOnUiThread(() -> activity.startActivityForResult(picker, 43));
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(PICKER_TIMEOUT_SECONDS);
        boolean folderConfirmationClicked = false;
        boolean pickerReturnedToTarget = false;
        long pickerReturnedAtNanos = 0L;
        boolean importStarted = false;
        boolean replacementChosen = false;
        boolean cancellationRequested = false;
        String lastStatus = "not started";

        while (System.nanoTime() < deadline) {
            AccessibilityNodeInfo root = getUiAutomation().getRootInActiveWindow();
            if (root != null) {
                try {
                    String activePackage = String.valueOf(root.getPackageName());
                    boolean activeTarget = activity.getPackageName().equals(activePackage);
                    if (activeTarget && !pickerReturnedToTarget) {
                        pickerReturnedAtNanos = System.nanoTime();
                    }
                    pickerReturnedToTarget = activeTarget;
                    if (!activity.getPackageName().equals(activePackage)
                            && (clickText(root, "Use this folder") || clickText(root, "Allow"))) {
                        folderConfirmationClicked = true;
                    }

                    JSONObject status = new JSONObject(service.sampleBankStatus());
                    lastStatus = status.toString();
                    if (status.optBoolean("importing", false)) {
                        importStarted = true;
                        if (cancelOnImport) {
                            // Retry while the worker is visibly importing so a
                            // picker return/import-start race cannot lose the
                            // cancellation request.
                            service.cancelSampleBankImport();
                            cancellationRequested = true;
                        }
                    } else if (status.optBoolean("conflict", false)) {
                        if (!folderConfirmationClicked || !pickerReturnedToTarget
                                || (!importStarted && status.toString().equals(previousStatus))) {
                            Thread.sleep(200L);
                            continue;
                        }
                        if (!replaceConflict) {
                            return status;
                        }
                        if (!replacementChosen && clickText(root, "Replace")) {
                            replacementChosen = true;
                        }
                    } else if ((importStarted && !status.optBoolean("importing", false))
                            || (folderConfirmationClicked && !status.toString().equals(previousStatus)
                                    && !status.optBoolean("importing", false)
                                    && (!cancelOnImport || importStarted))
                            || (replacementChosen && folderConfirmationClicked && pickerReturnedToTarget
                                    && !status.optBoolean("conflict", false))
                            || (folderConfirmationClicked && pickerReturnedToTarget
                                    && !status.toString().equals(previousStatus))
                            || (folderConfirmationClicked && pickerReturnedToTarget
                                    && pickerReturnedAtNanos != 0L
                                    && TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - pickerReturnedAtNanos)
                                            >= PICKER_CALLBACK_GRACE_MILLIS
                                    && !cancelOnImport
                                    && !status.optBoolean("conflict", false))) {
                        return status;
                    }
                } finally {
                    root.recycle();
                }
            }
            Thread.sleep(200L);
        }
        throw new AssertionError("ACTION_OPEN_DOCUMENT_TREE did not complete the " + mode
                + " sample-bank fixture; last status: " + lastStatus + ", folder confirmation clicked: "
                + folderConfirmationClicked
                + ", replacement chosen: " + replacementChosen);
    }

    private void grantNotificationPermission(Context target) {
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.TIRAMISU
                && target.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                        != PackageManager.PERMISSION_GRANTED) {
            // Keep the first-run notification prompt from covering DocumentsUI.
            // This is a permission grant only on the disposable test emulator.
            // SAF access itself still comes from the real system picker.
            getUiAutomation().grantRuntimePermission(
                    target.getPackageName(), android.Manifest.permission.POST_NOTIFICATIONS);
        }
    }

    private static boolean clickText(AccessibilityNodeInfo node, String expected) {
        if (expected.equalsIgnoreCase(String.valueOf(node.getText()).trim())
                || expected.equalsIgnoreCase(String.valueOf(node.getContentDescription()).trim())) {
            if (clickNodeOrAncestor(node)) {
                return true;
            }
        }
        for (int index = 0; index < node.getChildCount(); index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            if (child == null) {
                continue;
            }
            try {
                if (clickText(child, expected)) {
                    return true;
                }
            } finally {
                child.recycle();
            }
        }
        return false;
    }

    private static boolean clickNodeOrAncestor(AccessibilityNodeInfo node) {
        if (node.performAction(AccessibilityNodeInfo.ACTION_CLICK)) {
            return true;
        }
        AccessibilityNodeInfo ancestor = node.getParent();
        for (int depth = 0; ancestor != null && depth < 5; depth++) {
            boolean clicked = ancestor.performAction(AccessibilityNodeInfo.ACTION_CLICK);
            AccessibilityNodeInfo parent = clicked ? null : ancestor.getParent();
            ancestor.recycle();
            if (clicked) {
                return true;
            }
            ancestor = parent;
        }
        if (ancestor != null) {
            ancestor.recycle();
        }
        return false;
    }

    private Activity launchActivity(Context target) throws Exception {
        Instrumentation.ActivityMonitor monitor = new Instrumentation.ActivityMonitor(
                MainActivity.class.getName(), null, false);
        addMonitor(monitor);
        try {
            target.startActivity(new Intent(target, MainActivity.class).addFlags(
                    Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
            return monitor.waitForActivityWithTimeout(TimeUnit.SECONDS.toMillis(TIMEOUT_SECONDS));
        } finally {
            removeMonitor(monitor);
        }
    }

    private static BoundService bind(Context target) throws Exception {
        CountDownLatch latch = new CountDownLatch(1);
        AtomicReference<MediaPlaybackService> reference = new AtomicReference<>();
        ServiceConnection connection = new ServiceConnection() {
            @Override
            public void onServiceConnected(ComponentName name, IBinder service) {
                reference.set(((MediaPlaybackService.LocalBinder) service).getService());
                latch.countDown();
            }

            @Override
            public void onServiceDisconnected(ComponentName name) {
            }
        };
        boolean bound = target.bindService(new Intent(target, MediaPlaybackService.class), connection,
                Context.BIND_AUTO_CREATE);
        require(bound && latch.await(TIMEOUT_SECONDS, TimeUnit.SECONDS), "sample service did not connect");
        return new BoundService(connection, reference.get());
    }

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static String stack(Throwable throwable) {
        StringBuilder result = new StringBuilder(throwable.toString());
        for (StackTraceElement element : throwable.getStackTrace()) {
            result.append('\n').append("  at ").append(element);
        }
        return result.toString();
    }

    private static final class BoundService {
        final ServiceConnection connection;
        final MediaPlaybackService service;

        BoundService(ServiceConnection connection, MediaPlaybackService service) {
            this.connection = connection;
            this.service = service;
        }
    }
}

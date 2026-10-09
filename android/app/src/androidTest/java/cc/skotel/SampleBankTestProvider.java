package cc.skotel;

import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsProvider;

import java.io.ByteArrayOutputStream;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/** A deterministic SAF tree used by the import instrumentation scenario. */
public final class SampleBankTestProvider extends DocumentsProvider {
    static volatile String mode = "valid";

    private static final String AUTHORITY = "cc.skotel.test.samplebank";
    private static final String ROOT = "root";
    private static final String MANIFEST = "manifest";
    private static final String NOTICE = "notice";
    private static final String SAMPLE = "sample";
    private static final int RETAINED_CAP_MANIFEST_PADDING_BYTES = 2 * 1024 * 1024;
    private static final String[] MODES = {
            "valid", "mp3", "second", "upstream", "upstream-no-base", "upstream-audio-base",
            "upstream-audio-base-branch",
            "upstream-missing", "upstream-retained-cap",
            "wrong-version", "missing", "corrupt", "traversal",
            "unsupported", "cap", "storage-cap", "conflict", "cancel", "storage"};

    private byte[] wav;
    private byte[] manifest;
    private byte[] notice;
    private final Map<String, byte[]> payloads = new HashMap<>();

    @Override
    public boolean onCreate() {
        rebuild("valid");
        return true;
    }

    static UriParts treeUri(String mode) {
        String root = rootId(mode);
        return new UriParts("content://" + AUTHORITY + "/tree/" + root + "/document/" + root);
    }

    static UriParts documentUri() {
        String root = rootId("valid");
        return new UriParts("content://" + AUTHORITY + "/document/" + root);
    }

    @Override
    public Cursor queryRoots(String[] projection) {
        String[] columns = projection == null ? new String[]{
                DocumentsContract.Root.COLUMN_ROOT_ID,
                DocumentsContract.Root.COLUMN_DOCUMENT_ID,
                DocumentsContract.Root.COLUMN_TITLE,
                DocumentsContract.Root.COLUMN_MIME_TYPES,
                DocumentsContract.Root.COLUMN_FLAGS,
        } : projection;
        MatrixCursor cursor = new MatrixCursor(columns);
        for (String mode : MODES) {
            MatrixCursor.RowBuilder row = cursor.newRow();
            for (String column : columns) {
                switch (column) {
                    case DocumentsContract.Root.COLUMN_ROOT_ID: row.add(rootId(mode)); break;
                    case DocumentsContract.Root.COLUMN_DOCUMENT_ID: row.add(rootId(mode)); break;
                    case DocumentsContract.Root.COLUMN_TITLE: row.add("Sample bank fixture (" + mode + ")"); break;
                    case DocumentsContract.Root.COLUMN_MIME_TYPES: row.add("*/*"); break;
                    case DocumentsContract.Root.COLUMN_FLAGS: row.add(0); break;
                    default: row.add(null); break;
                }
            }
        }
        return cursor;
    }

    @Override
    public Cursor queryDocument(String documentId, String[] projection) {
        String mode = modeForDocument(documentId);
        if (mode == null) {
            return emptyDocumentCursor(projection);
        }
        rebuild(mode);
        return documentCursor(documentId, projection);
    }

    @Override
    public DocumentsContract.Path findDocumentPath(String parentDocumentId, String childDocumentId)
            throws FileNotFoundException {
        String mode = modeForDocument(childDocumentId);
        if (mode == null) {
            throw new FileNotFoundException("unknown sample-bank document path");
        }
        String rootId = rootId(mode);
        if (parentDocumentId == null) {
            return new DocumentsContract.Path(
                    rootId,
                    rootId.equals(childDocumentId)
                            ? Collections.singletonList(rootId)
                            : Arrays.asList(rootId, childDocumentId));
        }
        if (rootId.equals(parentDocumentId)) {
            return new DocumentsContract.Path(null, Arrays.asList(parentDocumentId, childDocumentId));
        }
        if (isDirectoryId(parentDocumentId) && isSampleId(childDocumentId)
                && samplePath(childDocumentId).startsWith(directoryPath(parentDocumentId) + "/")) {
            return new DocumentsContract.Path(null, Arrays.asList(parentDocumentId, childDocumentId));
        }
        throw new FileNotFoundException("unknown sample-bank parent document");
    }

    @Override
    public boolean isChildDocument(String parentDocumentId, String childDocumentId) {
        if (parentDocumentId == null || childDocumentId == null) {
            return false;
        }
        String parentMode = modeForDocument(parentDocumentId);
        String childMode = modeForDocument(childDocumentId);
        if (parentMode == null || !parentMode.equals(childMode)) {
            return false;
        }
        if (parentDocumentId.equals(childDocumentId)) {
            return isRootId(parentDocumentId) || isManifestId(parentDocumentId)
                    || isSampleId(parentDocumentId) || isPaddingId(parentDocumentId)
                    || isDirectoryId(parentDocumentId);
        }
        if (isRootId(parentDocumentId)) {
            return isManifestId(childDocumentId) || isNoticeId(childDocumentId) || isSampleId(childDocumentId)
                    || isPaddingId(childDocumentId) || isDirectoryId(childDocumentId);
        }
        return isDirectoryId(parentDocumentId) && isSampleId(childDocumentId)
                && samplePath(childDocumentId).startsWith(directoryPath(parentDocumentId) + "/");
    }

    @Override
    public Cursor queryChildDocuments(
            String parentDocumentId, String[] projection, String sortOrder) {
        String[] columns = projection == null ? new String[]{
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE,
        } : projection;
        MatrixCursor cursor = new MatrixCursor(columns);
        String mode = modeForDocument(parentDocumentId);
        if (mode == null || (!isRootId(parentDocumentId) && !isDirectoryId(parentDocumentId))) {
            return cursor;
        }
        rebuild(mode);
        if (isDirectoryId(parentDocumentId)) {
            String directory = directoryPath(parentDocumentId);
            for (String path : payloads.keySet()) {
                if (path.startsWith(directory + "/")) {
                    String remainder = path.substring(directory.length() + 1);
                    if (remainder.indexOf('/') < 0) {
                        addDocument(cursor, columns, sampleId(mode, path), remainder,
                                "audio/wav", payloads.get(path).length);
                    }
                }
            }
            return cursor;
        }
        addDocument(cursor, columns, manifestId(mode), isUpstreamMode(mode) ? "strudel.json" : "manifest.tsv",
                isUpstreamMode(mode) ? "application/json" : "text/tab-separated-values", manifest.length);
        if (isUpstreamMode(mode)) {
            addDocument(cursor, columns, noticeId(mode), "NOTICE.txt", "text/plain", notice.length);
        }
        if ("storage-cap".equals(mode)) {
            // Every reported file is referenced by the generated manifest.
            // The provider reports complete metadata just below the per-file
            // cap, so the aggregate import budget rejects the bank before any
            // large payload is allocated or copied.
            long paddingBytes = SampleBankImporter.MAX_ASSET_BYTES - 1L;
            for (int index = 0; index < 33; index++) {
                addDocument(cursor, columns, paddingId(mode, index),
                        "padding-" + index + ".wav", "audio/wav", paddingBytes);
            }
        } else if (isUpstreamMode(mode)) {
            addDocument(cursor, columns, directoryId(mode, "garden_bd"),
                    "garden_bd", DocumentsContract.Document.MIME_TYPE_DIR, -1);
            addDocument(cursor, columns, directoryId(mode, "garden_sd"),
                    "garden_sd", DocumentsContract.Document.MIME_TYPE_DIR, -1);
            addDocument(cursor, columns, directoryId(mode, "garden_hh"),
                    "garden_hh", DocumentsContract.Document.MIME_TYPE_DIR, -1);
        } else {
            addDocument(cursor, columns, sampleId(mode), payloadName(), mimeForPayload(), wav.length);
        }
        return cursor;
    }

    @Override
    public ParcelFileDescriptor openDocument(
            String documentId, String mode, CancellationSignal signal) {
        String fixtureMode = modeForDocument(documentId);
        if (fixtureMode == null) {
            throw new IllegalArgumentException("unknown sample fixture document");
        }
        rebuild(fixtureMode);
        byte[] bytes;
        if (isManifestId(documentId)) {
            bytes = manifest;
        } else if (isNoticeId(documentId)) {
            bytes = notice;
        } else if (isSampleId(documentId) || isPaddingId(documentId)) {
            // DocumentsUI may query another fixture root between listing and
            // opening this document. The document ID is the authoritative
            // fixture selection for this callback; do not rely on provider
            // process-global state when exercising the storage failure path.
            if ("storage".equals(fixtureMode)) {
                throw new IllegalStateException("fixture storage failure");
            }
            String path = samplePath(documentId);
            bytes = payloads.get(path);
            if (bytes == null) {
                bytes = wav;
            }
        } else {
            throw new IllegalArgumentException("unknown sample fixture document");
        }
        final byte[] payloadBytes = bytes;
        boolean delayPayloadForCancellation = "cancel".equals(fixtureMode);
        final ParcelFileDescriptor[] pipe;
        try {
            pipe = ParcelFileDescriptor.createPipe();
        } catch (IOException exception) {
            throw new IllegalStateException("could not create sample fixture pipe", exception);
        }
        new Thread(() -> {
            try (OutputStream output = new ParcelFileDescriptor.AutoCloseOutputStream(pipe[1])) {
                if (delayPayloadForCancellation) {
                    // Leave a deterministic cancellation window after the real
                    // picker returns and before the payload becomes readable.
                    Thread.sleep(2000L);
                }
                output.write(payloadBytes);
            } catch (InterruptedException exception) {
                Thread.currentThread().interrupt();
            } catch (IOException ignored) {
            }
        }, "sample-bank-provider").start();
        return pipe[0];
    }

    @Override
    public Bundle getDocumentMetadata(String documentId) {
        return null;
    }

    private Cursor documentCursor(String documentId, String[] projection) {
        String[] columns = projection == null ? new String[]{
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE,
        } : projection;
        MatrixCursor cursor = new MatrixCursor(columns);
        if (isRootId(documentId)) {
            addDocument(cursor, columns, documentId, "Sample bank fixture (" + mode + ")",
                    DocumentsContract.Document.MIME_TYPE_DIR, -1);
        } else if (isDirectoryId(documentId)) {
            addDocument(cursor, columns, documentId, directoryPath(documentId),
                    DocumentsContract.Document.MIME_TYPE_DIR, -1);
        } else if (isManifestId(documentId)) {
            addDocument(cursor, columns, documentId, isUpstreamMode(mode) ? "strudel.json" : "manifest.tsv",
                    isUpstreamMode(mode) ? "application/json" : "text/tab-separated-values", manifest.length);
        } else if (isNoticeId(documentId)) {
            addDocument(cursor, columns, documentId, "NOTICE.txt", "text/plain", notice.length);
        } else if (isSampleId(documentId)) {
            String path = samplePath(documentId);
            byte[] payload = payloads.get(path);
            String name = path.substring(path.lastIndexOf('/') + 1);
            addDocument(cursor, columns, documentId, name, "audio/wav", payload == null ? wav.length : payload.length);
        } else if (isPaddingId(documentId)) {
            int index = Integer.parseInt(documentId.substring(documentId.lastIndexOf(':') + 1));
            addDocument(cursor, columns, documentId, "padding-" + index + ".wav", "audio/wav",
                    SampleBankImporter.MAX_ASSET_BYTES - 1L);
        }
        return cursor;
    }

    private Cursor emptyDocumentCursor(String[] projection) {
        String[] columns = projection == null ? new String[]{
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE,
        } : projection;
        return new MatrixCursor(columns);
    }

    private static void addDocument(
            MatrixCursor cursor,
            String[] columns,
            String id,
            String name,
            String mime,
            long size) {
        MatrixCursor.RowBuilder row = cursor.newRow();
        for (String column : columns) {
            switch (column) {
                case DocumentsContract.Document.COLUMN_DOCUMENT_ID: row.add(id); break;
                case DocumentsContract.Document.COLUMN_DISPLAY_NAME: row.add(name); break;
                case DocumentsContract.Document.COLUMN_MIME_TYPE: row.add(mime); break;
                case DocumentsContract.Document.COLUMN_SIZE: row.add(size); break;
                case DocumentsContract.Document.COLUMN_FLAGS:
                    row.add(DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)
                            ? DocumentsContract.Document.FLAG_DIR_SUPPORTS_CREATE : 0);
                    break;
                default: row.add(null); break;
            }
        }
    }

    private void rebuild(String requestedMode) {
        if (!isKnownMode(requestedMode)) {
            throw new IllegalArgumentException("unknown sample-bank test fixture mode");
        }
        mode = requestedMode;
        payloads.clear();
        notice = null;
        wav = "mp3".equals(mode) ? tinyMp3() : tinyWav();
        if (isUpstreamMode(mode)) {
            payloads.put("garden_bd/kick01.wav", gardenAsset("samples/garden/garden_bd/kick01.wav"));
            payloads.put("garden_bd/kick02.wav", gardenAsset("samples/garden/garden_bd/kick02.wav"));
            payloads.put("garden_sd/snare01.wav", gardenAsset("samples/garden/garden_sd/snare01.wav"));
            payloads.put("garden_hh/hihat01.wav", gardenAsset("samples/garden/garden_hh/hihat01.wav"));
            manifest = "upstream-missing".equals(mode)
                    ? upstreamMissingManifest()
                    : "upstream-retained-cap".equals(mode)
                            ? paddedUpstreamManifest()
                    : upstreamManifest(upstreamBaseForMode(mode),
                            "upstream-audio-base-branch".equals(mode) ? "garden_branch" : "");
            notice = gardenAsset("samples/garden/NOTICE.txt");
            return;
        }
        payloads.put(payloadName(), wav);
        boolean second = "second".equals(mode);
        boolean cancel = "cancel".equals(mode);
        String bankName = second ? "snare-two" : (cancel ? "kit-cancel" : "kit");
        String upstream = second ? "snare" : (cancel ? "kick" : "kit");
        String alias = second ? "sd" : (cancel ? "bdc" : "bd");
        String source = second
                ? "https://bank-two.example.invalid/snare.json"
                : (cancel ? "https://bank-cancel.example.invalid/kit.json"
                        : "https://bank.example.invalid/kit.json");
        String lookup = second
                ? "github:bank-owner-two/snare/fixture-v2/snare.json"
                : (cancel ? "github:bank-owner-cancel/kit/fixture-cancel/kit.json"
                        : "github:bank-owner/kit/fixture-v1/kit.json");
        String version = second ? "fixture-v2" : (cancel ? "fixture-cancel" : "fixture-v1");
        String sourceId = second ? "fixture-bank-two" : (cancel ? "fixture-bank-cancel" : "fixture-bank");
        String hash = hex(sha256(wav));
        String payloadName = "unsupported".equals(mode)
                ? "kick.ogg" : ("mp3".equals(mode) ? "kick.mp3" : payloadName());
        String entry = "entry\t" + bankName + "\t" + upstream + "\t" + alias + "\t0\t" + payloadName
                + "\tsamples/imported/" + bankName + "/" + payloadName + "\t"
                + wav.length + "\t" + hash + "\t-\t" + source + "\t" + lookup
                + "\thttps://bank.example.invalid/\thttps://bank.example.invalid/\n";
        String header = "SKOTEL-SAMPLE-MANIFEST\t3\nsource\t" + sourceId + "\nversion\t" + version + "\n";
        String suffix = "notice\tfixture-rights\tTest fixture only.\n";
        if ("wrong-version".equals(mode)) {
            header = "SKOTEL-SAMPLE-MANIFEST\t2\nsource\tfixture-bank\nversion\t" + version + "\n";
        } else if ("missing".equals(mode)) {
            entry = entry.replace("kick.wav", "missing.wav");
        } else if ("corrupt".equals(mode)) {
            wav[40] = 1;
        } else if ("traversal".equals(mode)) {
            entry = entry.replace("kick.wav\tsamples/imported/kit/kick.wav", "../kick.wav\tsamples/imported/kit/../kick.wav");
        } else if ("unsupported".equals(mode)) {
            // The manifest and provider both expose an OGG-named payload;
            // the bytes are deliberately WAV so the codec check is explicit.
        } else if ("conflict".equals(mode)) {
            source = "https://bank.example.invalid/kit.json";
            entry = entry.replace("https://bank.example.invalid/kit.json", source);
        } else if ("storage".equals(mode)) {
            entry = entry.replace("samples/imported/" + bankName + "/", "samples/imported/"
                    + bankName + "/missing/");
        }
        if ("cap".equals(mode)) {
            StringBuilder entries = new StringBuilder();
            for (int index = 0; index < 8193; index++) {
                entries.append(entry.replace(
                        "\tkit\tkit\tbd\t0\t",
                        "\tkit" + index + "\tkit" + index + "\tbd" + index + "\t0\t"));
            }
            entry = entries.toString();
        } else if ("storage-cap".equals(mode)) {
            long paddingBytes = SampleBankImporter.MAX_ASSET_BYTES - 1L;
            String paddingHash =
                    "0000000000000000000000000000000000000000000000000000000000000000";
            StringBuilder entries = new StringBuilder();
            for (int index = 0; index < 33; index++) {
                entries.append("entry\tkit").append(index)
                        .append("\tkit").append(index)
                        .append("\tbd").append(index)
                        .append("\t0\tpadding-").append(index).append(".wav\tsamples/imported/kit/padding-")
                        .append(index).append(".wav\t").append(paddingBytes)
                        .append("\t").append(paddingHash)
                        .append("\t-\t").append(source).append("\t").append(lookup)
                        .append("\thttps://bank.example.invalid/\thttps://bank.example.invalid\n");
            }
            entry = entries.toString();
        }
        manifest = (header + entry + suffix).getBytes(StandardCharsets.UTF_8);
    }

    /**
     * Reduced Mot4i Garden fixture from commit e1e1ad2bdb2b09106d3bdd8e076f862c39e9ef13.
     * The provider exposes four locally packaged WAV files and NOTICE.txt; it
     * intentionally does not claim to import the full upstream bank.
     */
    private byte[] upstreamManifest(String audioBase) {
        return upstreamManifest(audioBase, "");
    }

    private byte[] upstreamManifest(String audioBase, String mapPrefix) {
        boolean includeBase = !audioBase.isEmpty();
        String bd = mapPrefix.isEmpty() ? "garden_bd" : mapPrefix + "_bd";
        String sd = mapPrefix.isEmpty() ? "garden_sd" : mapPrefix + "_sd";
        String hh = mapPrefix.isEmpty() ? "garden_hh" : mapPrefix + "_hh";
        return ("{\n"
                + (includeBase ? "  \"_base\": \"" + audioBase + "\",\n" : "")
                + "  \"" + bd + "\": [\"garden_bd/kick01.wav\", \"garden_bd/kick02.wav\"],\n"
                + "  \"" + sd + "\": {"
                + (includeBase ? "\"_base\": \"" + audioBase + "\", " : "")
                + "\"C3\": \"garden_sd/snare01.wav\"},\n"
                + "  \"" + hh + "\": \"garden_hh/hihat01.wav\"\n"
                + "}\n").getBytes(StandardCharsets.UTF_8);
    }

    private byte[] upstreamMissingManifest() {
        return ("{\n"
                + "  \"garden_bd\": [\"garden_bd/kick01.wav\", \"garden_bd/missing.wav\"]\n"
                + "}\n").getBytes(StandardCharsets.UTF_8);
    }

    /**
     * Keeps the logical upstream map small while making the unretained source
     * manifest much larger than the generated v3 catalog. This fixture catches
     * accounting that subtracts input JSON bytes even though only the generated
     * manifest is retained.
     */
    private byte[] paddedUpstreamManifest() {
        byte[] base = upstreamManifest(upstreamBaseForMode("upstream"));
        ByteArrayOutputStream output = new ByteArrayOutputStream(
                base.length + RETAINED_CAP_MANIFEST_PADDING_BYTES);
        try {
            output.write(base);
            byte[] padding = new byte[RETAINED_CAP_MANIFEST_PADDING_BYTES];
            Arrays.fill(padding, (byte) ' ');
            output.write(padding);
        } catch (IOException exception) {
            throw new AssertionError("could not build padded upstream fixture", exception);
        }
        return output.toByteArray();
    }

    private static String upstreamBaseForMode(String value) {
        if ("upstream-audio-base".equals(value)
                || "upstream-audio-base-branch".equals(value)) {
            return "https://cdn.example.invalid/garden-audio/";
        }
        return "upstream".equals(value) || "upstream-retained-cap".equals(value)
                ? "https://raw.githubusercontent.com/mot4i/garden/main/" : "";
    }

    private static boolean isUpstreamMode(String value) {
        return "upstream".equals(value) || "upstream-no-base".equals(value)
                || "upstream-audio-base".equals(value)
                || "upstream-audio-base-branch".equals(value)
                || "upstream-missing".equals(value)
                || "upstream-retained-cap".equals(value);
    }

    private byte[] gardenAsset(String path) {
        try {
            android.content.Context target = getContext().createPackageContext("cc.skotel", 0);
            try (InputStream input = target.getAssets().open(path);
                 ByteArrayOutputStream output = new ByteArrayOutputStream()) {
                byte[] buffer = new byte[8192];
                int read;
                while ((read = input.read(buffer)) != -1) {
                    output.write(buffer, 0, read);
                }
                return output.toByteArray();
            }
        } catch (Exception exception) {
            throw new IllegalStateException("Garden test payload could not be read: " + path, exception);
        }
    }

    private String payloadName() {
        return "unsupported".equals(mode)
                ? "kick.ogg"
                : ("mp3".equals(mode) ? "kick.mp3" : ("second".equals(mode) ? "snare.wav" : "kick.wav"));
    }

    private String mimeForPayload() {
        return "mp3".equals(mode) ? "audio/mpeg" : "audio/wav";
    }

    static boolean isKnownMode(String value) {
        for (String mode : MODES) {
            if (mode.equals(value)) {
                return true;
            }
        }
        return false;
    }

    private static String rootId(String mode) {
        if (!isKnownMode(mode)) {
            throw new IllegalArgumentException("unknown sample-bank test fixture mode");
        }
        return ROOT + ":" + mode;
    }

    private static String manifestId(String mode) {
        return MANIFEST + ":" + mode;
    }

    private static String noticeId(String mode) {
        return NOTICE + ":" + mode;
    }

    private static String sampleId(String mode) {
        return SAMPLE + ":" + mode;
    }

    private static String sampleId(String mode, String path) {
        return SAMPLE + ":" + mode + ":" + path;
    }

    private static String samplePath(String documentId) {
        String prefix = SAMPLE + ":";
        String remainder = documentId.substring(prefix.length());
        int separator = remainder.indexOf(':');
        return separator < 0 ? remainder : remainder.substring(separator + 1);
    }

    private static String directoryId(String mode, String path) {
        return "dir:" + mode + ":" + path;
    }

    private static String directoryPath(String documentId) {
        String prefix = "dir:";
        String remainder = documentId.substring(prefix.length());
        int separator = remainder.indexOf(':');
        return separator < 0 ? remainder : remainder.substring(separator + 1);
    }

    private static String paddingId(String mode, int index) {
        return "padding:" + mode + ":" + index;
    }

    private static String modeForDocument(String documentId) {
        if (documentId == null) {
            return null;
        }
        int delimiter = documentId.indexOf(':');
        if (delimiter < 0) {
            return null;
        }
        String mode = documentId.substring(delimiter + 1);
        int nextDelimiter = mode.indexOf(':');
        if (nextDelimiter >= 0) {
            mode = mode.substring(0, nextDelimiter);
        }
        return isKnownMode(mode) ? mode : null;
    }

    private static boolean isRootId(String documentId) {
        return documentId != null && documentId.startsWith(ROOT + ":");
    }

    private static boolean isManifestId(String documentId) {
        return documentId != null && documentId.startsWith(MANIFEST + ":");
    }

    private static boolean isNoticeId(String documentId) {
        return documentId != null && documentId.startsWith(NOTICE + ":");
    }

    private static boolean isSampleId(String documentId) {
        return documentId != null && documentId.startsWith(SAMPLE + ":");
    }

    private static boolean isDirectoryId(String documentId) {
        return documentId != null && documentId.startsWith("dir:");
    }

    private static boolean isPaddingId(String documentId) {
        return documentId != null && documentId.startsWith("padding:");
    }

    private static byte[] tinyWav() {
        byte[] bytes = new byte[48];
        bytes[0] = 'R'; bytes[1] = 'I'; bytes[2] = 'F'; bytes[3] = 'F';
        int riffSize = bytes.length - 8;
        putLe32(bytes, 4, riffSize);
        bytes[8] = 'W'; bytes[9] = 'A'; bytes[10] = 'V'; bytes[11] = 'E';
        bytes[12] = 'f'; bytes[13] = 'm'; bytes[14] = 't'; bytes[15] = ' ';
        putLe32(bytes, 16, 16); putLe16(bytes, 20, 1); putLe16(bytes, 22, 1);
        putLe32(bytes, 24, 48000); putLe32(bytes, 28, 96000); putLe16(bytes, 32, 2); putLe16(bytes, 34, 16);
        bytes[36] = 'd'; bytes[37] = 'a'; bytes[38] = 't'; bytes[39] = 'a'; putLe32(bytes, 40, 4);
        return bytes;
    }

    private byte[] tinyMp3() {
        try (InputStream input = getContext().getAssets().open("sample-bank-test.mp3");
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[1024];
            int read;
            while ((read = input.read(buffer)) != -1) {
                output.write(buffer, 0, read);
            }
            return output.toByteArray();
        } catch (IOException exception) {
            throw new IllegalStateException("MP3 test fixture could not be read", exception);
        }
    }

    private static void putLe16(byte[] bytes, int offset, int value) {
        bytes[offset] = (byte) value;
        bytes[offset + 1] = (byte) (value >>> 8);
    }

    private static void putLe32(byte[] bytes, int offset, int value) {
        for (int index = 0; index < 4; index++) {
            bytes[offset + index] = (byte) (value >>> (8 * index));
        }
    }

    private static byte[] sha256(byte[] bytes) {
        try {
            return MessageDigest.getInstance("SHA-256").digest(bytes);
        } catch (Exception exception) {
            throw new AssertionError(exception);
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) {
            result.append(String.format("%02x", value & 0xff));
        }
        return result.toString();
    }

    static final class UriParts {
        final String value;

        UriParts(String value) {
            this.value = value;
        }

        android.net.Uri uri() {
            return android.net.Uri.parse(value);
        }
    }
}

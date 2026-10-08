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

/** A deterministic SAF tree used by the import instrumentation scenario. */
public final class SampleBankTestProvider extends DocumentsProvider {
    static volatile String mode = "valid";

    private static final String AUTHORITY = "cc.skotel.test.samplebank";
    private static final String ROOT = "root";
    private static final String MANIFEST = "manifest";
    private static final String SAMPLE = "sample";
    private static final String[] MODES = {
            "valid", "mp3", "second", "wrong-version", "missing", "corrupt", "traversal",
            "unsupported", "cap", "storage-cap", "conflict", "cancel", "storage"};

    private byte[] wav;
    private byte[] manifest;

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
                    || isSampleId(parentDocumentId) || isPaddingId(parentDocumentId);
        }
        return isRootId(parentDocumentId)
                && (isManifestId(childDocumentId) || isSampleId(childDocumentId) || isPaddingId(childDocumentId));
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
        if (mode == null || !isRootId(parentDocumentId)) {
            return cursor;
        }
        rebuild(mode);
        addDocument(cursor, columns, manifestId(mode), "manifest.tsv", "text/tab-separated-values", manifest.length);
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
        } else if (isSampleId(documentId) || isPaddingId(documentId)) {
            if ("storage".equals(SampleBankTestProvider.mode)) {
                throw new IllegalStateException("fixture storage failure");
            }
            bytes = wav;
        } else {
            throw new IllegalArgumentException("unknown sample fixture document");
        }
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
                    Thread.sleep(500L);
                }
                output.write(bytes);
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
        } else if (isManifestId(documentId)) {
            addDocument(cursor, columns, documentId, "manifest.tsv", "text/tab-separated-values", manifest.length);
        } else if (isSampleId(documentId)) {
            addDocument(cursor, columns, documentId, payloadName(), mimeForPayload(), wav.length);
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
        wav = "mp3".equals(mode) ? tinyMp3() : tinyWav();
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

    private static String sampleId(String mode) {
        return SAMPLE + ":" + mode;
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

    private static boolean isSampleId(String documentId) {
        return documentId != null && documentId.startsWith(SAMPLE + ":");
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

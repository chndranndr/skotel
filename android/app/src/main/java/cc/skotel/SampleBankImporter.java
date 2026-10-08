package cc.skotel;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.provider.DocumentsContract;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.Charset;
import java.nio.charset.CharsetDecoder;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

/**
 * Copies and validates a versioned v3 sample catalog from a SAF tree.
 *
 * The importer never passes a content URI to native code. It resolves the
 * provider tree once, copies validated payloads into a private immutable
 * directory, and publishes a small current pointer only after validation has
 * completed. All methods doing provider or file work are intended for a
 * worker thread.
 */
final class SampleBankImporter {
    static final long MAX_MANIFEST_BYTES = 8L * 1024L * 1024L;
    static final long MAX_ASSET_BYTES = 8L * 1024L * 1024L;
    // Supported import class: compact offline banks that fit the tablet's
    // private retained-version budget. This is deliberately below the
    // multi-gigabyte canonical website census; those profiles are rejected
    // explicitly instead of being presented as fully supported imports.
    static final long MAX_TOTAL_BYTES = 256L * 1024L * 1024L;
    static final int MAX_MANIFEST_ENTRIES = 8192;
    static final int MAX_PROVIDER_FILES = 8192;
    static final int MAX_PROVIDER_DIRECTORIES = 8192;
    static final int MAX_PATH_CHARS = 512;
    static final int MAX_TREE_DEPTH = 32;

    private static final String MANIFEST_NAME = "manifest.tsv";
    private static final String MANIFEST_PATH = "samples/imported/manifest.tsv";
    private static final String AGGREGATE_MANIFEST_PATH = "manifest.tsv";
    private static final String AGGREGATE_SOURCE_ID = "skotel-imported";
    private static final String ROOT_DIRECTORY = "sample-banks";
    private static final String VERSIONS_DIRECTORY = "versions";
    private static final String STAGING_DIRECTORY = "staging";
    private static final String CURRENT_FILE = "current.json";
    private static final int MAX_IMPORTED_BANKS = 64;

    private final ContentResolver resolver;
    private final File storageRoot;
    private final File versionsRoot;
    private final File stagingRoot;
    private final File currentFile;

    SampleBankImporter(Context context) {
        Context application = context.getApplicationContext();
        resolver = application.getContentResolver();
        storageRoot = new File(application.getFilesDir(), ROOT_DIRECTORY);
        versionsRoot = new File(storageRoot, VERSIONS_DIRECTORY);
        stagingRoot = new File(storageRoot, STAGING_DIRECTORY);
        currentFile = new File(storageRoot, CURRENT_FILE);
    }

    ImportHandle newHandle() {
        return new ImportHandle();
    }

    CatalogPointer loadCurrentPointer() throws IOException {
        if (!currentFile.isFile()) {
            return null;
        }
        String record = readFile(currentFile, 64L * 1024L);
        try {
            JSONObject json = new JSONObject(record);
            String versionDirectory = json.optString("versionDirectory", "");
            String manifestPath = json.optString("manifestPath", "");
            String sourceId = json.optString("sourceId", "");
            String sourceVersion = json.optString("sourceVersion", "");
            if (!safeVersionDirectory(versionDirectory) || !safeRelativePath(manifestPath)
                    || !safeToken(sourceId) || !safeToken(sourceVersion)) {
                throw new IOException("stored sample catalog pointer is invalid");
            }
            File versionRoot = canonicalChild(versionsRoot, versionDirectory);
            File manifest = canonicalChild(versionRoot, manifestPath);
            if (!versionRoot.isDirectory() || !manifest.isFile()) {
                throw new IOException("stored sample catalog version is missing");
            }
            List<BankPointer> banks = new ArrayList<>();
            JSONArray storedBanks = json.optJSONArray("sources");
            if (storedBanks == null) {
                // Migrate the original single-bank pointer format in memory.
                banks.add(new BankPointer(versionDirectory, manifestPath, sourceId, sourceVersion));
            } else {
                if (storedBanks.length() == 0 || storedBanks.length() > MAX_IMPORTED_BANKS) {
                    throw new IOException("stored sample catalog source list is invalid");
                }
                Set<String> sourceIds = new HashSet<>();
                Set<String> sourceVersions = new HashSet<>();
                for (int index = 0; index < storedBanks.length(); index++) {
                    JSONObject storedBank = storedBanks.optJSONObject(index);
                    if (storedBank == null) {
                        throw new IOException("stored sample catalog source record is invalid");
                    }
                    BankPointer bank = bankPointerFromJson(storedBank);
                    File bankRoot = canonicalChild(versionsRoot, bank.versionDirectory);
                    if (!bankRoot.isDirectory()
                            || !canonicalChild(bankRoot, bank.manifestPath).isFile()
                            || !sourceIds.add(bank.sourceId)
                            || !sourceVersions.add(bank.versionDirectory)) {
                        throw new IOException("stored sample catalog source version is missing or duplicated");
                    }
                    banks.add(bank);
                }
            }
            return new CatalogPointer(versionDirectory, manifestPath, sourceId, sourceVersion, banks);
        } catch (IOException exception) {
            throw exception;
        } catch (Exception exception) {
            throw new IOException("stored sample catalog pointer is unreadable", exception);
        }
    }

    File rootFor(CatalogPointer pointer) throws IOException {
        if (pointer == null) {
            throw new IOException("sample catalog pointer is unavailable");
        }
        return canonicalChild(versionsRoot, pointer.versionDirectory);
    }

    /**
     * Removes versions that cannot be used by a native catalog after a
     * process restart. Call only before restoring the current catalog into a
     * newly created native engine; live engines retain their immutable roots
     * until they are destroyed.
     */
    int cleanupOrphanedVersionsBeforeRestore() throws IOException {
        if (!versionsRoot.isDirectory() && !stagingRoot.isDirectory()) {
            return 0;
        }
        File expectedVersionsRoot = new File(storageRoot.getCanonicalFile(), VERSIONS_DIRECTORY).getCanonicalFile();
        File expectedStagingRoot = new File(storageRoot.getCanonicalFile(), STAGING_DIRECTORY).getCanonicalFile();
        if (Files.isSymbolicLink(storageRoot.toPath()) || Files.isSymbolicLink(versionsRoot.toPath())
                || Files.isSymbolicLink(stagingRoot.toPath())
                || !expectedVersionsRoot.equals(versionsRoot.getCanonicalFile())
                || !expectedStagingRoot.equals(stagingRoot.getCanonicalFile())) {
            throw new IOException("sample bank cleanup refused a redirected storage root");
        }
        CatalogPointer current = loadCurrentPointer();
        Set<String> retained = new HashSet<>();
        if (current != null) {
            retained.add(current.versionDirectory);
            for (BankPointer bank : current.banks) {
                retained.add(bank.versionDirectory);
            }
        }
        int removed = 0;
        if (versionsRoot.isDirectory()) {
            File[] children = versionsRoot.listFiles();
            if (children == null) {
                throw new IOException("sample bank versions could not be listed for cleanup");
            }
            for (File child : children) {
                String name = child.getName();
                if (!child.isDirectory() || retained.contains(name)
                        || !(name.startsWith("v-") || name.startsWith("c-"))) {
                    continue;
                }
                if (Files.isSymbolicLink(child.toPath())) {
                    throw new IOException("sample bank cleanup refused a symbolic-link version");
                }
                File safeChild = canonicalChild(versionsRoot, name);
                deleteRecursivelyStrict(safeChild, versionsRoot.getCanonicalFile());
                removed++;
            }
        }
        if (stagingRoot.isDirectory()) {
            File[] stagedChildren = stagingRoot.listFiles();
            if (stagedChildren == null) {
                throw new IOException("sample bank staging versions could not be listed for cleanup");
            }
            for (File child : stagedChildren) {
                String name = child.getName();
                if (!child.isDirectory() || !(name.startsWith("v-") || name.startsWith("c-"))) {
                    continue;
                }
                if (Files.isSymbolicLink(child.toPath())) {
                    throw new IOException("sample bank cleanup refused a symbolic-link staging version");
                }
                deleteRecursivelyStrict(
                        canonicalChild(stagingRoot, name), stagingRoot.getCanonicalFile());
                removed++;
            }
        }
        return removed;
    }

    private File rootFor(BankPointer pointer) throws IOException {
        if (pointer == null) {
            throw new IOException("sample bank source pointer is unavailable");
        }
        return canonicalChild(versionsRoot, pointer.versionDirectory);
    }

    void rollback(ImportResult result) throws IOException {
        if (result == null || !result.published || result.pointer == null) {
            return;
        }
        CatalogPointer current = loadCurrentPointer();
        if (current == null || !current.versionDirectory.equals(result.pointer.versionDirectory)) {
            return;
        }
        writeCurrentPointer(result.previous);
    }

    ImportResult importTree(Uri treeUri, boolean replaceExisting, ImportHandle handle) {
        if (treeUri == null) {
            return ImportResult.failure("sample bank picker returned no directory");
        }
        File staging = null;
        File publishedVersion = null;
        File aggregateStaging = null;
        File publishedCatalog = null;
        try {
            checkCancelled(handle);
            ensureDirectories();
            CatalogDocuments documents = scanTree(treeUri, handle);
            Uri manifestUri = selectManifest(documents.files);
            byte[] manifestBytes = readProviderBytes(manifestUri, MAX_MANIFEST_BYTES, handle);
            ManifestModel model = parseManifest(manifestBytes);
            CatalogPointer previous = loadCurrentPointer();
            List<BankPointer> banks = new ArrayList<>();
            if (previous != null) {
                for (BankPointer bank : previous.banks) {
                    ManifestModel existing = readBankManifest(bank);
                    if (bank.sourceId.equals(model.sourceId)) {
                        if (!replaceExisting) {
                            return ImportResult.conflict(
                                    "a sample mapping for " + model.sourceId + " already exists; choose Replace to continue");
                        }
                        continue;
                    }
                    for (String reference : model.references) {
                        if (existing.references.contains(reference)) {
                            return ImportResult.conflict(
                                    "sample mapping identity is already owned by " + bank.sourceId);
                        }
                    }
                    banks.add(bank);
                }
            }
            if (banks.size() >= MAX_IMPORTED_BANKS) {
                return ImportResult.failure("the supported imported sample-bank limit is 64 sources");
            }

            long existingBytes = directoryBytes(versionsRoot);
            if (existingBytes > MAX_TOTAL_BYTES) {
                return ImportResult.failure("stored sample banks exceed the supported 256 MiB retained-version limit");
            }

            String versionDirectory = "v-" + UUID.randomUUID().toString().replace("-", "");
            staging = new File(stagingRoot, versionDirectory);
            if (!staging.mkdirs()) {
                throw new IOException("could not create sample bank staging directory");
            }
            long copiedBytes = copyPayloads(documents, manifestUri, model, staging, handle);
            if (existingBytes > MAX_TOTAL_BYTES - copiedBytes) {
                throw new ImportFailure("sample bank exceeds the supported 256 MiB compact-bank limit");
            }
            writeBytes(new File(staging, MANIFEST_PATH), manifestBytes, handle);
            checkCancelled(handle);

            publishedVersion = new File(versionsRoot, versionDirectory);
            if (!staging.renameTo(publishedVersion)) {
                throw new IOException("could not publish the staged sample bank version");
            }
            staging = null;
            BankPointer newBank = new BankPointer(
                    versionDirectory, MANIFEST_PATH, model.sourceId, model.sourceVersion);
            banks.add(newBank);

            String aggregateDirectory = "c-" + UUID.randomUUID().toString().replace("-", "");
            aggregateStaging = new File(stagingRoot, aggregateDirectory);
            if (!aggregateStaging.mkdirs()) {
                throw new IOException("could not create aggregate sample catalog staging directory");
            }
            buildAggregateCatalog(banks, aggregateStaging, handle);
            long aggregateBytes = directoryBytes(aggregateStaging);
            if (aggregateBytes > MAX_TOTAL_BYTES - copiedBytes
                    || existingBytes > MAX_TOTAL_BYTES - copiedBytes - aggregateBytes) {
                throw new ImportFailure("retained sample banks exceed the supported 256 MiB storage limit");
            }
            checkCancelled(handle);

            publishedCatalog = new File(versionsRoot, aggregateDirectory);
            if (!aggregateStaging.renameTo(publishedCatalog)) {
                throw new IOException("could not publish the aggregate sample catalog version");
            }
            aggregateStaging = null;
            // Validate the complete catalog through the pinned native decoder
            // before atomically publishing its pointer. The native service
            // adopts it later on its serialized worker, retaining older
            // catalog snapshots for active programs.
            checkCancelled(handle);
            String decoderResult = NativeBridge.validateSampleCatalog(
                    publishedCatalog.getAbsolutePath(), AGGREGATE_MANIFEST_PATH);
            JSONObject decoderResponse = new JSONObject(decoderResult);
            checkCancelled(handle);
            if (!decoderResponse.optBoolean("ok", false)) {
                throw new ImportFailure(decoderResponse.optString(
                        "error", "sample bank decoder validation failed"));
            }
            CatalogPointer pointer = new CatalogPointer(
                    aggregateDirectory, AGGREGATE_MANIFEST_PATH, model.sourceId, model.sourceVersion, banks);
            writeCurrentPointer(pointer);
            return ImportResult.success(previous, pointer);
        } catch (ImportCancelled exception) {
            return ImportResult.cancelled();
        } catch (ImportFailure exception) {
            return ImportResult.failure(exception.getMessage());
        } catch (SecurityException exception) {
            return ImportResult.failure("sample bank storage permission was denied");
        } catch (Exception exception) {
            if (isCancellationRequested(handle)) {
                return ImportResult.cancelled();
            }
            return ImportResult.failure(message(exception, "sample bank import failed"));
        } finally {
            if (staging != null) {
                deleteRecursively(staging);
            }
            if (aggregateStaging != null) {
                deleteRecursively(aggregateStaging);
            }
            if (publishedCatalog != null && !isCurrentVersion(publishedCatalog.getName())) {
                deleteRecursively(publishedCatalog);
            }
            if (publishedVersion != null && !isBankReferenced(publishedVersion.getName())) {
                deleteRecursively(publishedVersion);
            }
        }
    }

    private boolean isCurrentVersion(String versionDirectory) {
        try {
            CatalogPointer pointer = loadCurrentPointer();
            return pointer != null && versionDirectory.equals(pointer.versionDirectory);
        } catch (IOException ignored) {
            return false;
        }
    }

    private ManifestModel readBankManifest(BankPointer bank) throws IOException {
        byte[] bytes = readFileBytes(canonicalChild(rootFor(bank), bank.manifestPath), MAX_MANIFEST_BYTES);
        ManifestModel model = parseManifest(bytes);
        if (!bank.sourceId.equals(model.sourceId) || !bank.sourceVersion.equals(model.sourceVersion)) {
            throw new IOException("stored sample bank identity differs from its manifest");
        }
        return model;
    }

    private boolean isBankReferenced(String versionDirectory) {
        try {
            CatalogPointer pointer = loadCurrentPointer();
            if (pointer == null) {
                return false;
            }
            for (BankPointer bank : pointer.banks) {
                if (versionDirectory.equals(bank.versionDirectory)) {
                    return true;
                }
            }
        } catch (IOException ignored) {
        }
        return false;
    }

    private void buildAggregateCatalog(List<BankPointer> banks, File destination, ImportHandle handle)
            throws IOException {
        if (banks.isEmpty() || banks.size() > MAX_IMPORTED_BANKS) {
            throw new ImportFailure("aggregate sample catalog source count is invalid");
        }
        String catalogVersion = destination.getName();
        StringBuilder contents = new StringBuilder()
                .append("SKOTEL-SAMPLE-MANIFEST\t3\n")
                .append("source\t").append(AGGREGATE_SOURCE_ID).append('\n')
                .append("version\t").append(catalogVersion).append('\n');
        int aggregateSizeBytes = contents.length();
        Map<String, String> linkedMetadata = new HashMap<>();
        int entryCount = 0;
        for (BankPointer bank : banks) {
            checkCancelled(handle);
            ManifestModel model = readBankManifest(bank);
            entryCount += model.entries.size();
            if (entryCount > MAX_MANIFEST_ENTRIES) {
                throw new ImportFailure("combined sample catalog exceeds the entry limit");
            }
            String text = decodeUtf8(model.rawBytes);
            String[] lines = text.split("\\n", -1);
            int lineCount = lines.length;
            if (lineCount > 0 && lines[lineCount - 1].isEmpty()) {
                lineCount--;
            }
            File sourceRoot = rootFor(bank);
            for (int lineIndex = 3; lineIndex < lineCount; lineIndex++) {
                checkCancelled(handle);
                String line = lines[lineIndex].endsWith("\r")
                        ? lines[lineIndex].substring(0, lines[lineIndex].length() - 1)
                        : lines[lineIndex];
                String[] values = fields(line);
                if (values.length > 0 && "entry".equals(values[0])) {
                    if (values.length != 14 || !values[6].startsWith("samples/")) {
                        throw new ImportFailure("stored sample bank entry cannot be aggregated");
                    }
                    String originalPath = values[6];
                    String aggregatePath = "samples/imported/banks/" + bank.versionDirectory + "/"
                            + originalPath.substring("samples/".length());
                    if (!safeRelativePath(aggregatePath)) {
                        throw new ImportFailure("combined sample bank path is too long or unsafe");
                    }
                    values[6] = aggregatePath;
                    String metadata = values[7] + "\u001f" + values[8];
                    String priorMetadata = linkedMetadata.putIfAbsent(aggregatePath, metadata);
                    if (priorMetadata == null) {
                        File source = canonicalChild(sourceRoot, originalPath);
                        File target = safeFile(destination, aggregatePath);
                        File parent = target.getParentFile();
                        if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) {
                            throw new IOException("could not create aggregate sample catalog directory");
                        }
                        copyAggregatePayload(
                                source, target, Long.parseLong(values[7]), values[8], handle);
                    } else if (!priorMetadata.equals(metadata)) {
                        throw new ImportFailure("combined catalog path has conflicting payload metadata");
                    }
                    line = String.join("\t", values);
                }
                aggregateSizeBytes += line.getBytes(StandardCharsets.UTF_8).length + 1;
                if (aggregateSizeBytes > MAX_MANIFEST_BYTES) {
                    throw new ImportFailure("combined sample catalog manifest exceeds the size limit");
                }
                contents.append(line).append('\n');
            }
        }
        byte[] aggregateBytes = contents.toString().getBytes(StandardCharsets.UTF_8);
        if (aggregateBytes.length > MAX_MANIFEST_BYTES) {
            throw new ImportFailure("combined sample catalog manifest exceeds the size limit");
        }
        writeBytes(new File(destination, AGGREGATE_MANIFEST_PATH), aggregateBytes, handle);
    }

    private static void copyAggregatePayload(
            File source,
            File target,
            long expectedBytes,
            String expectedHash,
            ImportHandle handle) throws IOException {
        if (!source.isFile() || target.exists()) {
            throw new IOException("sample bank aggregate payload source or destination is invalid");
        }
        MessageDigest digest = sha256();
        long count = 0L;
        try (InputStream input = new BufferedInputStream(new FileInputStream(source));
             FileOutputStream rawOutput = new FileOutputStream(target);
             OutputStream output = new BufferedOutputStream(rawOutput)) {
            byte[] buffer = new byte[64 * 1024];
            int read;
            while ((read = input.read(buffer)) != -1) {
                checkCancelled(handle);
                count += read;
                if (count > MAX_ASSET_BYTES || count > expectedBytes) {
                    throw new ImportFailure("stored sample payload exceeds its declared size");
                }
                digest.update(buffer, 0, read);
                output.write(buffer, 0, read);
            }
            output.flush();
            rawOutput.getFD().sync();
        } catch (IOException exception) {
            target.delete();
            throw exception;
        } catch (SecurityException exception) {
            target.delete();
            throw new IOException("sample bank aggregate payload storage was denied", exception);
        }
        if (count != expectedBytes || !hex(digest.digest()).equalsIgnoreCase(expectedHash)) {
            target.delete();
            throw new ImportFailure("stored sample payload differs from its manifest");
        }
    }

    private long copyPayloads(
            CatalogDocuments documents,
            Uri manifestUri,
            ManifestModel model,
            File staging,
            ImportHandle handle) throws IOException {
        String manifestPath = documents.pathFor(manifestUri);
        String manifestDirectory = directoryOf(manifestPath);
        Map<String, File> copied = new HashMap<>();
        long copiedBytes = 0L;
        for (ManifestEntry entry : model.entries) {
            checkCancelled(handle);
            DocumentRef source = findPayload(documents.files, manifestDirectory, entry.relativePath);
            if (source == null) {
                throw new ImportFailure("sample bank is missing payload: " + entry.relativePath);
            }
            File target = safeFile(staging, entry.logicalPath);
            File prior = copied.get(entry.logicalPath);
            if (prior != null) {
                continue;
            }
            if (target.exists()) {
                throw new ImportFailure("sample bank has a duplicate logical path: " + entry.logicalPath);
            }
            File parent = target.getParentFile();
            if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) {
                throw new IOException("could not create sample bank payload directory");
            }
            copyAndValidate(source, target, entry, handle);
            copied.put(entry.logicalPath, target);
            copiedBytes += entry.compressedBytes;
            if (copiedBytes > MAX_TOTAL_BYTES) {
                throw new ImportFailure("sample bank exceeds the supported 256 MiB compact-bank limit");
            }
        }
        return copiedBytes + manifestBytes(model);
    }

    private long manifestBytes(ManifestModel model) {
        return model.rawBytes.length;
    }

    private void copyAndValidate(
            DocumentRef source,
            File target,
            ManifestEntry entry,
            ImportHandle handle) throws IOException {
        String codec = codecFor(entry.relativePath, entry.logicalPath);
        if (codec == null) {
            throw new ImportFailure("unsupported sample codec: " + entry.relativePath);
        }
        if (source.reportedBytes >= 0L && source.reportedBytes != entry.compressedBytes) {
            throw new ImportFailure("sample provider size differs from its manifest: " + entry.relativePath);
        }
        MessageDigest digest = sha256();
        long count = 0L;
        byte[] header = new byte[16];
        int headerBytes = 0;
        try (InputStream raw = resolver.openInputStream(source.uri)) {
            if (raw == null) {
                throw new IOException("sample payload could not be opened: " + entry.relativePath);
            }
            try (InputStream input = new BufferedInputStream(raw);
                 FileOutputStream rawOutput = new FileOutputStream(target);
                 OutputStream output = new BufferedOutputStream(rawOutput)) {
                byte[] buffer = new byte[64 * 1024];
                int read;
                while ((read = input.read(buffer)) != -1) {
                    checkCancelled(handle);
                    count += read;
                    if (count > MAX_ASSET_BYTES || count > entry.compressedBytes) {
                        throw new ImportFailure("sample payload exceeds its declared size: " + entry.relativePath);
                    }
                    digest.update(buffer, 0, read);
                    output.write(buffer, 0, read);
                    if (headerBytes < header.length) {
                        int take = Math.min(read, header.length - headerBytes);
                        System.arraycopy(buffer, 0, header, headerBytes, take);
                        headerBytes += take;
                    }
                }
                output.flush();
                rawOutput.getFD().sync();
            }
        } catch (ImportFailure exception) {
            target.delete();
            throw exception;
        } catch (SecurityException exception) {
            target.delete();
            throw new IOException("sample bank payload storage was denied", exception);
        } catch (IOException exception) {
            target.delete();
            throw exception;
        }
        if (count != entry.compressedBytes) {
            target.delete();
            throw new ImportFailure("sample payload size differs from its manifest: " + entry.relativePath);
        }
        if (!hex(digest.digest()).equalsIgnoreCase(entry.sha256)) {
            target.delete();
            throw new ImportFailure("sample payload SHA-256 differs from its manifest: " + entry.relativePath);
        }
        if (!codecHeaderMatches(codec, header, headerBytes) || !codecFileIsValid(codec, target)) {
            target.delete();
            throw new ImportFailure("sample payload is not a valid " + codec.toUpperCase(Locale.ROOT) + ": "
                    + entry.relativePath);
        }
    }

    private static DocumentRef findPayload(
            Map<String, DocumentRef> files, String manifestDirectory, String relativePath) throws IOException {
        String local = joinPath(manifestDirectory, relativePath);
        DocumentRef first = files.get(local);
        DocumentRef second = files.get(relativePath);
        if (first != null && second != null && !first.uri.equals(second.uri)) {
            throw new IOException("sample payload path is ambiguous: " + relativePath);
        }
        return first != null ? first : second;
    }

    private CatalogDocuments scanTree(Uri treeUri, ImportHandle handle) throws IOException {
        String rootDocumentId;
        try {
            rootDocumentId = DocumentsContract.getTreeDocumentId(treeUri);
        } catch (Exception exception) {
            throw new ImportFailure("selected URI is not a readable document tree");
        }
        if (rootDocumentId == null || rootDocumentId.isEmpty()) {
            throw new ImportFailure("selected document tree has no root");
        }
        CatalogDocuments documents = new CatalogDocuments();
        ArrayDeque<DirectoryRef> directories = new ArrayDeque<>();
        directories.add(new DirectoryRef(rootDocumentId, "", 0));
        Set<String> visitedDirectories = new HashSet<>();
        long reportedTotalBytes = 0L;
        while (!directories.isEmpty()) {
            checkCancelled(handle);
            DirectoryRef directory = directories.removeFirst();
            if (!visitedDirectories.add(directory.documentId)) {
                continue;
            }
            if (directory.depth > MAX_TREE_DEPTH) {
                throw new ImportFailure("sample bank directory tree is too deep");
            }
            Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, directory.documentId);
            String[] projection = new String[]{
                    DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                    DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                    DocumentsContract.Document.COLUMN_MIME_TYPE,
                    DocumentsContract.Document.COLUMN_SIZE,
            };
            try (Cursor cursor = resolver.query(childrenUri, projection, null, null, null, handle.signal)) {
                if (cursor == null) {
                    throw new IOException("selected sample bank directory could not be read");
                }
                while (cursor.moveToNext()) {
                    checkCancelled(handle);
                    String documentId = cursor.getString(0);
                    String displayName = cursor.getString(1);
                    String mimeType = cursor.getString(2);
                    long size = cursor.isNull(3) ? -1L : cursor.getLong(3);
                    validateDisplayName(displayName);
                    String path = directory.relativePath.isEmpty()
                            ? displayName : directory.relativePath + "/" + displayName;
                    if (path.length() > MAX_PATH_CHARS) {
                        throw new ImportFailure("sample bank path is too long: " + path);
                    }
                    Uri childUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, documentId);
                    if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mimeType)) {
                        if (directories.size() + visitedDirectories.size() >= MAX_PROVIDER_DIRECTORIES) {
                            throw new ImportFailure("sample bank contains too many directories");
                        }
                        directories.addLast(new DirectoryRef(documentId, path, directory.depth + 1));
                    } else {
                        if (documents.files.size() >= MAX_PROVIDER_FILES) {
                            throw new ImportFailure("sample bank contains too many files");
                        }
                        if (size > MAX_ASSET_BYTES) {
                            throw new ImportFailure("sample bank file exceeds the per-file limit: " + path);
                        }
                        if (size >= 0L) {
                            reportedTotalBytes += size;
                            if (reportedTotalBytes > MAX_TOTAL_BYTES) {
                                throw new ImportFailure("sample bank exceeds the supported 256 MiB compact-bank limit");
                            }
                        }
                        if (documents.files.put(path, new DocumentRef(path, childUri, size)) != null) {
                            throw new ImportFailure("sample bank contains duplicate path: " + path);
                        }
                    }
                }
            } catch (SecurityException exception) {
                throw new IOException("sample bank provider access was denied", exception);
            }
        }
        if (documents.files.isEmpty()) {
            throw new ImportFailure("selected sample bank directory is empty");
        }
        return documents;
    }

    private Uri selectManifest(Map<String, DocumentRef> files) throws IOException {
        Uri found = null;
        for (DocumentRef file : files.values()) {
            if (MANIFEST_NAME.equals(file.path.substring(file.path.lastIndexOf('/') + 1))) {
                if (found != null) {
                    throw new ImportFailure("sample bank contains multiple manifest.tsv files");
                }
                found = file.uri;
            }
        }
        if (found == null) {
            throw new ImportFailure("sample bank manifest.tsv is missing");
        }
        return found;
    }

    private byte[] readProviderBytes(Uri uri, long maximumBytes, ImportHandle handle) throws IOException {
        try (InputStream raw = resolver.openInputStream(uri)) {
            if (raw == null) {
                throw new IOException("sample bank manifest could not be opened");
            }
            try (InputStream input = new BufferedInputStream(raw);
                 ByteArrayOutputStream output = new ByteArrayOutputStream()) {
                byte[] buffer = new byte[64 * 1024];
                int read;
                long count = 0L;
                while ((read = input.read(buffer)) != -1) {
                    checkCancelled(handle);
                    count += read;
                    if (count > maximumBytes) {
                        throw new ImportFailure("sample bank manifest exceeds the size limit");
                    }
                    output.write(buffer, 0, read);
                }
                return output.toByteArray();
            }
        } catch (SecurityException exception) {
            throw new IOException("sample bank manifest access was denied", exception);
        }
    }

    private ManifestModel parseManifest(byte[] bytes) throws IOException {
        String text = decodeUtf8(bytes);
        String[] lines = text.split("\\n", -1);
        if (lines.length > 0 && lines[lines.length - 1].isEmpty()) {
            String[] withoutFinalEmpty = new String[lines.length - 1];
            System.arraycopy(lines, 0, withoutFinalEmpty, 0, withoutFinalEmpty.length);
            lines = withoutFinalEmpty;
        }
        if (lines.length < 4) {
            throw new ImportFailure("sample bank manifest is incomplete");
        }
        String[] header = fields(lines[0]);
        if (header.length != 2 || !"SKOTEL-SAMPLE-MANIFEST".equals(header[0]) || !"3".equals(header[1])) {
            throw new ImportFailure("unsupported sample bank manifest version; expected v3");
        }
        String[] source = fields(lines[1]);
        String[] version = fields(lines[2]);
        if (source.length != 2 || !"source".equals(source[0]) || !safeToken(source[1])
                || source[1].length() > 128
                || version.length != 2 || !"version".equals(version[0]) || !safeToken(version[1])
                || version[1].length() > 128) {
            throw new ImportFailure("sample bank source or version identity is invalid");
        }
        ManifestModel model = new ManifestModel(source[1], version[1], bytes);
        Map<String, String> identityPairs = new HashMap<>();
        Map<String, String> aliasToUpstream = new HashMap<>();
        Map<String, String> upstreamToAlias = new HashMap<>();
        Map<String, Boolean> pitchModes = new HashMap<>();
        Map<String, Integer> nextVariants = new HashMap<>();
        Map<String, String> pathMetadata = new HashMap<>();
        Set<String> entryKeys = new HashSet<>();
        Set<String> aliasMapKeys = new HashSet<>();
        for (int lineIndex = 3; lineIndex < lines.length; lineIndex++) {
            String line = lines[lineIndex].endsWith("\r")
                    ? lines[lineIndex].substring(0, lines[lineIndex].length() - 1) : lines[lineIndex];
            String[] values = fields(line);
            if (values.length == 0) {
                throw new ImportFailure("sample bank manifest contains an empty line");
            }
            if ("notice".equals(values[0])) {
                if (values.length != 3 || !safeToken(values[1]) || values[2].isEmpty()
                        || values[2].length() > 8192 || hasControl(values[2])) {
                    throw new ImportFailure("sample bank notice is invalid at line " + (lineIndex + 1));
                }
                model.hasNotice = true;
                continue;
            }
            if ("alias".equals(values[0])) {
                if (values.length < 6 || !safeReference(values[1]) || !safeReference(values[2])
                        || !safeToken(values[3]) || !("array".equals(values[4]) || "string".equals(values[4]))) {
                    throw new ImportFailure("sample bank alias map is invalid at line " + (lineIndex + 1));
                }
                if ("string".equals(values[4]) && values.length != 6) {
                    throw new ImportFailure("sample bank string alias map has too many values");
                }
                String aliasMapKey = values[1] + "\u001f" + values[2] + "\u001f"
                        + values[3].toLowerCase(Locale.ROOT);
                if (!aliasMapKeys.add(aliasMapKey)) {
                    throw new ImportFailure("sample bank alias map repeats a key");
                }
                for (int valueIndex = 5; valueIndex < values.length; valueIndex++) {
                    if (!safeToken(values[valueIndex])) {
                        throw new ImportFailure("sample bank alias value is invalid at line " + (lineIndex + 1));
                    }
                }
                registerIdentityPair(identityPairs, values[1], values[2], "alias-map");
                model.references.add(values[1]);
                model.references.add(values[2]);
                continue;
            }
            if (values.length != 14 || !"entry".equals(values[0]) || !safeToken(values[1])
                    || !safeToken(values[2]) || !safeToken(values[3]) || !unsigned(values[4])
                    || !safeRelativePath(values[5]) || !safeRelativePath(values[6])
                    || !values[6].startsWith("samples/") || !unsigned(values[7])
                    || parseLong(values[7]) <= 0L
                    || parseLong(values[7]) > MAX_ASSET_BYTES || !safeSha256(values[8])
                    || !("-".equals(values[9]) || safePitch(values[9]))
                    || !safeReference(values[10]) || !safeReference(values[11])
                    || !safeReference(values[12]) || !safeReference(values[13])) {
                throw new ImportFailure("sample bank entry is invalid at line " + (lineIndex + 1));
            }
            String pitchKey = "-".equals(values[9]) ? "" : values[9];
            String entryKey = values[3].toLowerCase(Locale.ROOT) + "\u001f" + pitchKey + "\u001f" + values[4];
            if (!entryKeys.add(entryKey)) {
                throw new ImportFailure("sample bank contains a duplicate variant mapping");
            }
            String variantGroup = values[3].toLowerCase(Locale.ROOT) + "\u001f" + pitchKey;
            int expectedVariant = nextVariants.containsKey(variantGroup) ? nextVariants.get(variantGroup) : 0;
            int actualVariant = parseInt(values[4]);
            if (actualVariant != expectedVariant) {
                throw new ImportFailure("sample bank variants are not contiguous at line " + (lineIndex + 1));
            }
            nextVariants.put(variantGroup, expectedVariant + 1);
            boolean pitchMap = !pitchKey.isEmpty();
            Boolean priorPitchMode = pitchModes.putIfAbsent(values[3].toLowerCase(Locale.ROOT), pitchMap);
            if (priorPitchMode != null && priorPitchMode != pitchMap) {
                throw new ImportFailure("sample bank mixes array and pitch-keyed variants");
            }
            String alias = values[3].toLowerCase(Locale.ROOT);
            String upstream = values[2].toLowerCase(Locale.ROOT);
            String priorUpstream = aliasToUpstream.putIfAbsent(alias, upstream);
            if (priorUpstream != null && !priorUpstream.equals(upstream)) {
                throw new ImportFailure("sample bank alias maps to conflicting upstream names");
            }
            String priorAlias = upstreamToAlias.putIfAbsent(upstream, alias);
            if (priorAlias != null && !priorAlias.equals(alias)) {
                throw new ImportFailure("sample bank upstream map resolves to conflicting aliases");
            }
            String metadata = values[7] + "\u001f" + values[8];
            String priorMetadata = pathMetadata.putIfAbsent(values[6], metadata);
            if (priorMetadata != null && !priorMetadata.equals(metadata)) {
                throw new ImportFailure("sample bank path has conflicting size or SHA-256");
            }
            registerIdentityPair(identityPairs, values[10], values[11], "sample-map");
            model.references.add(values[10]);
            model.references.add(values[11]);
            model.entries.add(new ManifestEntry(
                    values[3], values[4], values[5], values[6], parseLong(values[7]), values[8]));
            if (model.entries.size() > MAX_MANIFEST_ENTRIES) {
                throw new ImportFailure("sample bank manifest exceeds the entry limit");
            }
        }
        if (model.entries.isEmpty()) {
            throw new ImportFailure("sample bank manifest has no entries");
        }
        if (!model.hasNotice) {
            throw new ImportFailure("sample bank manifest has no attribution or notice record");
        }
        return model;
    }

    private static void registerIdentityPair(
            Map<String, String> pairs, String original, String lookup, String kind) throws IOException {
        String pair = original + "\u001f" + lookup;
        String derived = githubHttpIdentity(lookup);
        registerIdentity(pairs, original, pair, kind);
        registerIdentity(pairs, lookup, pair, kind);
        if (!derived.isEmpty()) {
            registerIdentity(pairs, derived, pair, kind);
        }
    }

    private static void registerIdentity(Map<String, String> pairs, String identity, String pair, String kind)
            throws IOException {
        String previous = pairs.putIfAbsent(identity, pair);
        if (previous != null && !previous.equals(pair)) {
            throw new ImportFailure("sample bank has conflicting " + kind + " identities");
        }
    }

    private void writeCurrentPointer(CatalogPointer pointer) throws IOException {
        if (!storageRoot.isDirectory() && !storageRoot.mkdirs()) {
            throw new IOException("could not create sample bank storage");
        }
        File temporary = new File(storageRoot, CURRENT_FILE + ".tmp");
        if (pointer == null) {
            if (temporary.exists() && !temporary.delete()) {
                throw new IOException("could not clear the sample bank pointer staging file");
            }
            if (currentFile.exists() && !currentFile.delete()) {
                throw new IOException("could not clear the sample bank pointer");
            }
            return;
        }
        try {
            JSONArray sources = new JSONArray();
            for (BankPointer bank : pointer.banks) {
                sources.put(new JSONObject()
                        .put("versionDirectory", bank.versionDirectory)
                        .put("manifestPath", bank.manifestPath)
                        .put("sourceId", bank.sourceId)
                        .put("sourceVersion", bank.sourceVersion));
            }
            JSONObject json = new JSONObject()
                    .put("versionDirectory", pointer.versionDirectory)
                    .put("manifestPath", pointer.manifestPath)
                    .put("sourceId", pointer.sourceId)
                    .put("sourceVersion", pointer.sourceVersion)
                    .put("sources", sources);
            writeBytes(temporary, json.toString().getBytes(StandardCharsets.UTF_8), null);
            // A non-atomic replacement could expose a torn or missing current
            // record after a process crash. Treat filesystems without atomic
            // rename support as a storage failure and leave the old pointer
            // untouched.
            Files.move(temporary.toPath(), currentFile.toPath(),
                    StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (AtomicMoveNotSupportedException exception) {
            temporary.delete();
            throw new IOException("sample bank storage does not support atomic pointer replacement", exception);
        } catch (Exception exception) {
            temporary.delete();
            throw new IOException("could not atomically publish the sample bank pointer", exception);
        }
    }

    private static BankPointer bankPointerFromJson(JSONObject json) throws IOException {
        String versionDirectory = json.optString("versionDirectory", "");
        String manifestPath = json.optString("manifestPath", "");
        String sourceId = json.optString("sourceId", "");
        String sourceVersion = json.optString("sourceVersion", "");
        if (!safeVersionDirectory(versionDirectory) || !safeRelativePath(manifestPath)
                || !safeToken(sourceId) || !safeToken(sourceVersion)) {
            throw new IOException("stored sample catalog source pointer is invalid");
        }
        return new BankPointer(versionDirectory, manifestPath, sourceId, sourceVersion);
    }

    private void ensureDirectories() throws IOException {
        if ((!storageRoot.isDirectory() && !storageRoot.mkdirs())
                || (!versionsRoot.isDirectory() && !versionsRoot.mkdirs())
                || (!stagingRoot.isDirectory() && !stagingRoot.mkdirs())) {
            throw new IOException("could not create private sample bank storage");
        }
    }

    private static void writeBytes(File file, byte[] bytes, ImportHandle handle) throws IOException {
        File parent = file.getParentFile();
        if (parent == null || (!parent.isDirectory() && !parent.mkdirs())) {
            throw new IOException("could not create sample bank file directory");
        }
        try (FileOutputStream output = new FileOutputStream(file)) {
            output.write(bytes);
            output.getFD().sync();
        }
        checkCancelled(handle);
    }

    private static String readFile(File file, long maximumBytes) throws IOException {
        return decodeUtf8(readFileBytes(file, maximumBytes));
    }

    private static byte[] readFileBytes(File file, long maximumBytes) throws IOException {
        try (InputStream input = new BufferedInputStream(new FileInputStream(file));
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[64 * 1024];
            int read;
            long count = 0L;
            while ((read = input.read(buffer)) != -1) {
                count += read;
                if (count > maximumBytes) {
                    throw new IOException("sample bank record exceeds its size limit");
                }
                output.write(buffer, 0, read);
            }
            return output.toByteArray();
        }
    }

    private static String decodeUtf8(byte[] bytes) throws IOException {
        CharsetDecoder decoder = StandardCharsets.UTF_8.newDecoder()
                .onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT);
        try {
            return decoder.decode(java.nio.ByteBuffer.wrap(bytes)).toString();
        } catch (CharacterCodingException exception) {
            throw new ImportFailure("sample bank manifest is not valid UTF-8");
        }
    }

    private static File safeFile(File root, String relativePath) throws IOException {
        if (!safeRelativePath(relativePath)) {
            throw new ImportFailure("sample bank contains an unsafe path: " + relativePath);
        }
        return canonicalChild(root, relativePath);
    }

    private static File canonicalChild(File root, String relativePath) throws IOException {
        File canonicalRoot = root.getCanonicalFile();
        File candidate = new File(canonicalRoot, relativePath).getCanonicalFile();
        String rootPath = canonicalRoot.getPath();
        String candidatePath = candidate.getPath();
        if (!candidatePath.equals(rootPath)
                && !candidatePath.startsWith(rootPath + File.separator)) {
            throw new IOException("sample bank path escapes its private root");
        }
        return candidate;
    }

    private static long directoryBytes(File directory) {
        if (directory == null || !directory.isDirectory()) {
            return 0L;
        }
        long total = 0L;
        File[] children = directory.listFiles();
        if (children == null) {
            return Long.MAX_VALUE;
        }
        for (File child : children) {
            if (child.isDirectory()) {
                long nested = directoryBytes(child);
                if (nested > Long.MAX_VALUE - total) {
                    return Long.MAX_VALUE;
                }
                total += nested;
            } else {
                long size = child.length();
                if (size > Long.MAX_VALUE - total) {
                    return Long.MAX_VALUE;
                }
                total += size;
            }
            if (total > MAX_TOTAL_BYTES) {
                return total;
            }
        }
        return total;
    }

    private static void deleteRecursively(File file) {
        if (file == null || !file.exists()) {
            return;
        }
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteRecursively(child);
            }
        }
        file.delete();
    }

    private static void deleteRecursivelyStrict(File file, File allowedRoot) throws IOException {
        if (Files.isSymbolicLink(file.toPath())) {
            throw new IOException("sample bank cleanup refused a symbolic link");
        }
        File canonicalFile = file.getCanonicalFile();
        String rootPath = allowedRoot.getCanonicalPath();
        String filePath = canonicalFile.getPath();
        if (!filePath.equals(rootPath) && !filePath.startsWith(rootPath + File.separator)) {
            throw new IOException("sample bank cleanup path escapes private storage");
        }
        if (canonicalFile.isDirectory()) {
            File[] children = canonicalFile.listFiles();
            if (children == null) {
                throw new IOException("sample bank version could not be listed during cleanup");
            }
            for (File child : children) {
                deleteRecursivelyStrict(child, allowedRoot);
            }
        }
        if (!canonicalFile.delete() && canonicalFile.exists()) {
            throw new IOException("could not remove an orphaned sample bank version");
        }
    }

    private static void validateDisplayName(String name) throws IOException {
        if (name == null || name.isEmpty() || ".".equals(name) || "..".equals(name)
                || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0 || hasControl(name)) {
            throw new ImportFailure("sample bank contains an unsafe document name");
        }
    }

    private static String[] fields(String line) {
        return line.split("\\t", -1);
    }

    private static boolean safeToken(String value) {
        if (value == null || value.isEmpty()) {
            return false;
        }
        for (int index = 0; index < value.length(); index++) {
            char c = value.charAt(index);
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                    || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
                return false;
            }
        }
        return true;
    }

    private static boolean safeRelativePath(String path) {
        if (path == null || path.isEmpty() || path.length() > MAX_PATH_CHARS
                || path.startsWith("/") || path.endsWith("/") || path.indexOf('\\') >= 0) {
            return false;
        }
        String[] components = path.split("/", -1);
        for (String component : components) {
            if (component.isEmpty() || ".".equals(component) || "..".equals(component) || !safeToken(component)) {
                return false;
            }
        }
        return true;
    }

    private static boolean safeReference(String value) {
        boolean https = value != null && value.startsWith("https://") && value.length() > 8;
        boolean github = value != null && value.startsWith("github:") && value.length() > 7;
        if ((!https && !github) || value.length() > 4096) {
            return false;
        }
        if (https) {
            int slash = value.indexOf('/', 8);
            int end = slash < 0 ? value.length() : slash;
            if (end == 8) {
                return false;
            }
        }
        for (int index = 0; index < value.length(); index++) {
            char c = value.charAt(index);
            if (c <= 0x20 || c == 0x7f || c == '\\' || c == '\t' || c == '\r' || c == '\n') {
                return false;
            }
        }
        return true;
    }

    private static boolean safePitch(String value) {
        if (value == null || value.isEmpty()) {
            return false;
        }
        if (value.charAt(0) == '_') {
            return safeToken(value);
        }
        char first = Character.toLowerCase(value.charAt(0));
        if (first < 'a' || first > 'g') {
            return false;
        }
        int position = 1;
        while (position < value.length()) {
            char c = value.charAt(position);
            if (c == '#' || c == 'b' || c == 's' || c == 'f') {
                position++;
            } else {
                break;
            }
        }
        if (position == value.length()) {
            return true;
        }
        if (value.charAt(position) == '-') {
            position++;
        }
        if (position == value.length()) {
            return false;
        }
        while (position < value.length()) {
            char c = value.charAt(position++);
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    }

    private static boolean safeSha256(String value) {
        if (value == null || value.length() != 64) {
            return false;
        }
        for (int index = 0; index < value.length(); index++) {
            char c = value.charAt(index);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                return false;
            }
        }
        return true;
    }

    private static boolean unsigned(String value) {
        if (value == null || value.isEmpty()) {
            return false;
        }
        for (int index = 0; index < value.length(); index++) {
            char c = value.charAt(index);
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    }

    private static long parseLong(String value) {
        try {
            return Long.parseLong(value);
        } catch (NumberFormatException exception) {
            return -1L;
        }
    }

    private static int parseInt(String value) {
        try {
            return Integer.parseInt(value);
        } catch (NumberFormatException exception) {
            return -1;
        }
    }

    private static boolean hasControl(String value) {
        for (int index = 0; index < value.length(); index++) {
            char c = value.charAt(index);
            if (c < 0x20 && c != '\t') {
                return true;
            }
        }
        return false;
    }

    private static String codecFor(String relativePath, String logicalPath) {
        String path = relativePath != null && relativePath.contains(".") ? relativePath : logicalPath;
        int dot = path.lastIndexOf('.');
        if (dot < 0 || dot == path.length() - 1) {
            return null;
        }
        String extension = path.substring(dot + 1).toLowerCase(Locale.ROOT);
        return "wav".equals(extension) || "mp3".equals(extension) ? extension : null;
    }

    private static boolean codecHeaderMatches(String codec, byte[] bytes, int length) {
        if ("wav".equals(codec)) {
            return length >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F'
                    && bytes[8] == 'W' && bytes[9] == 'A' && bytes[10] == 'V' && bytes[11] == 'E';
        }
        if ("mp3".equals(codec)) {
            return (length >= 3 && bytes[0] == 'I' && bytes[1] == 'D' && bytes[2] == '3')
                    || (length >= 2 && (bytes[0] & 0xff) == 0xff && (bytes[1] & 0xe0) == 0xe0);
        }
        return false;
    }

    private static boolean codecFileIsValid(String codec, File file) throws IOException {
        byte[] bytes = readFileBytes(file, MAX_ASSET_BYTES);
        if ("wav".equals(codec)) {
            return validWave(bytes);
        }
        if ("mp3".equals(codec)) {
            return validMp3(bytes);
        }
        return false;
    }

    private static boolean validWave(byte[] bytes) {
        if (bytes.length < 44 || bytes[0] != 'R' || bytes[1] != 'I' || bytes[2] != 'F' || bytes[3] != 'F'
                || bytes[8] != 'W' || bytes[9] != 'A' || bytes[10] != 'V' || bytes[11] != 'E') {
            return false;
        }
        long riffEnd = 8L + littleEndian32(bytes, 4);
        if (riffEnd > bytes.length || riffEnd < 12L) {
            return false;
        }
        boolean format = false;
        boolean data = false;
        int offset = 12;
        while (offset + 8 <= riffEnd) {
            long chunkSize = littleEndian32(bytes, offset + 4);
            long chunkEnd = offset + 8L + chunkSize;
            if (chunkEnd > riffEnd || chunkEnd > bytes.length) {
                return false;
            }
            if (bytes[offset] == 'f' && bytes[offset + 1] == 'm'
                    && bytes[offset + 2] == 't' && bytes[offset + 3] == ' ') {
                if (chunkSize < 16L) {
                    return false;
                }
                int formatCode = littleEndian16(bytes, offset + 8);
                int channels = littleEndian16(bytes, offset + 10);
                long sampleRate = littleEndian32(bytes, offset + 12);
                format = (formatCode == 1 || formatCode == 3) && channels > 0 && sampleRate > 0L;
            } else if (bytes[offset] == 'd' && bytes[offset + 1] == 'a'
                    && bytes[offset + 2] == 't' && bytes[offset + 3] == 'a') {
                data = chunkSize > 0L;
            }
            long paddedEnd = chunkEnd + (chunkSize & 1L);
            if (paddedEnd > riffEnd) {
                return false;
            }
            offset = (int) paddedEnd;
        }
        return format && data;
    }

    private static boolean validMp3(byte[] bytes) {
        int offset = 0;
        if (bytes.length >= 10 && bytes[0] == 'I' && bytes[1] == 'D' && bytes[2] == '3') {
            if ((bytes[6] & 0x80) != 0 || (bytes[7] & 0x80) != 0
                    || (bytes[8] & 0x80) != 0 || (bytes[9] & 0x80) != 0) {
                return false;
            }
            int tagSize = ((bytes[6] & 0x7f) << 21) | ((bytes[7] & 0x7f) << 14)
                    | ((bytes[8] & 0x7f) << 7) | (bytes[9] & 0x7f);
            offset = 10 + tagSize;
        }
        for (int index = offset; index + 1 < bytes.length; index++) {
            if ((bytes[index] & 0xff) == 0xff && (bytes[index + 1] & 0xe0) == 0xe0) {
                return true;
            }
        }
        return false;
    }

    private static int littleEndian16(byte[] bytes, int offset) {
        return (bytes[offset] & 0xff) | ((bytes[offset + 1] & 0xff) << 8);
    }

    private static long littleEndian32(byte[] bytes, int offset) {
        return (bytes[offset] & 0xffL) | ((bytes[offset + 1] & 0xffL) << 8)
                | ((bytes[offset + 2] & 0xffL) << 16) | ((bytes[offset + 3] & 0xffL) << 24);
    }

    private static String githubHttpIdentity(String identity) {
        if (identity == null || !identity.startsWith("github:")) {
            return "";
        }
        String rest = identity.substring(7);
        String[] parts = rest.split("/", -1);
        if (parts.length == 0 || parts[0].isEmpty()) {
            return "";
        }
        String repository = parts.length > 1 && !parts[1].isEmpty() ? parts[1] : "samples";
        String branch = parts.length > 2 && !parts[2].isEmpty() ? parts[2] : "main";
        StringBuilder result = new StringBuilder("https://raw.githubusercontent.com/")
                .append(parts[0]).append('/').append(repository).append('/').append(branch);
        for (int index = 3; index < parts.length; index++) {
            result.append('/').append(parts[index]);
        }
        return result.toString();
    }

    private static String hex(byte[] bytes) {
        char[] digits = "0123456789abcdef".toCharArray();
        char[] result = new char[bytes.length * 2];
        for (int index = 0; index < bytes.length; index++) {
            int value = bytes[index] & 0xff;
            result[index * 2] = digits[value >>> 4];
            result[index * 2 + 1] = digits[value & 0x0f];
        }
        return new String(result);
    }

    private static MessageDigest sha256() throws IOException {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException exception) {
            throw new IOException("SHA-256 is unavailable", exception);
        }
    }

    private static void checkCancelled(ImportHandle handle) throws ImportCancelled {
        if (isCancellationRequested(handle)) {
            throw new ImportCancelled();
        }
    }

    private static boolean isCancellationRequested(ImportHandle handle) {
        return handle != null
                && (handle.cancelled || handle.signal.isCanceled() || Thread.currentThread().isInterrupted());
    }

    private static String directoryOf(String path) {
        int slash = path.lastIndexOf('/');
        return slash < 0 ? "" : path.substring(0, slash);
    }

    private static String joinPath(String directory, String child) {
        return directory == null || directory.isEmpty() ? child : directory + "/" + child;
    }

    private static String message(Throwable exception, String fallback) {
        String message = exception.getMessage();
        return message == null || message.isEmpty() ? fallback : message;
    }

    static final class ImportHandle {
        final CancellationSignal signal = new CancellationSignal();
        volatile boolean cancelled;

        void cancel() {
            cancelled = true;
            signal.cancel();
        }
    }

    static final class ImportResult {
        final boolean ok;
        final boolean conflict;
        final boolean cancelled;
        final boolean published;
        final String error;
        final CatalogPointer previous;
        final CatalogPointer pointer;

        private ImportResult(
                boolean ok,
                boolean conflict,
                boolean cancelled,
                boolean published,
                String error,
                CatalogPointer previous,
                CatalogPointer pointer) {
            this.ok = ok;
            this.conflict = conflict;
            this.cancelled = cancelled;
            this.published = published;
            this.error = error == null ? "" : error;
            this.previous = previous;
            this.pointer = pointer;
        }

        static ImportResult success(CatalogPointer previous, CatalogPointer pointer) {
            return new ImportResult(true, false, false, true, "", previous, pointer);
        }

        static ImportResult conflict(String error) {
            return new ImportResult(false, true, false, false, error, null, null);
        }

        static ImportResult cancelled() {
            return new ImportResult(false, false, true, false, "sample bank import was cancelled", null, null);
        }

        static ImportResult failure(String error) {
            return new ImportResult(false, false, false, false, error, null, null);
        }
    }

    static final class CatalogPointer {
        final String versionDirectory;
        final String manifestPath;
        final String sourceId;
        final String sourceVersion;
        final List<BankPointer> banks;

        CatalogPointer(
                String versionDirectory,
                String manifestPath,
                String sourceId,
                String sourceVersion,
                List<BankPointer> banks) {
            this.versionDirectory = versionDirectory;
            this.manifestPath = manifestPath;
            this.sourceId = sourceId;
            this.sourceVersion = sourceVersion;
            this.banks = new ArrayList<>(banks);
        }
    }

    private static final class BankPointer {
        final String versionDirectory;
        final String manifestPath;
        final String sourceId;
        final String sourceVersion;

        BankPointer(String versionDirectory, String manifestPath, String sourceId, String sourceVersion) {
            this.versionDirectory = versionDirectory;
            this.manifestPath = manifestPath;
            this.sourceId = sourceId;
            this.sourceVersion = sourceVersion;
        }
    }

    private static final class CatalogDocuments {
        final Map<String, DocumentRef> files = new HashMap<>();

        String pathFor(Uri uri) {
            for (DocumentRef file : files.values()) {
                if (file.uri.equals(uri)) {
                    return file.path;
                }
            }
            return MANIFEST_NAME;
        }
    }

    private static final class DirectoryRef {
        final String documentId;
        final String relativePath;
        final int depth;

        DirectoryRef(String documentId, String relativePath, int depth) {
            this.documentId = documentId;
            this.relativePath = relativePath;
            this.depth = depth;
        }
    }

    private static final class DocumentRef {
        final String path;
        final Uri uri;
        final long reportedBytes;

        DocumentRef(String path, Uri uri, long reportedBytes) {
            this.path = path;
            this.uri = uri;
            this.reportedBytes = reportedBytes;
        }
    }

    private static final class ManifestModel {
        final String sourceId;
        final String sourceVersion;
        final byte[] rawBytes;
        final List<ManifestEntry> entries = new ArrayList<>();
        final Set<String> references = new HashSet<>();
        boolean hasNotice;

        ManifestModel(String sourceId, String sourceVersion, byte[] rawBytes) {
            this.sourceId = sourceId;
            this.sourceVersion = sourceVersion;
            this.rawBytes = rawBytes;
        }
    }

    private static final class ManifestEntry {
        final String alias;
        final String variant;
        final String relativePath;
        final String logicalPath;
        final long compressedBytes;
        final String sha256;

        ManifestEntry(
                String alias,
                String variant,
                String relativePath,
                String logicalPath,
                long compressedBytes,
                String sha256) {
            this.alias = alias;
            this.variant = variant;
            this.relativePath = relativePath;
            this.logicalPath = logicalPath;
            this.compressedBytes = compressedBytes;
            this.sha256 = sha256;
        }
    }

    private static final class ImportFailure extends IOException {
        ImportFailure(String message) {
            super(message);
        }
    }

    private static final class ImportCancelled extends IOException {
    }

    private static boolean safeVersionDirectory(String value) {
        return value != null && value.matches("[A-Za-z0-9_-]{8,96}");
    }
}

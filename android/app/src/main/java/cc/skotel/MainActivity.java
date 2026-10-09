package cc.skotel;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Toast;
import android.webkit.MimeTypeMap;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;

public final class MainActivity extends Activity {
    private static final String LOCAL_PAGE = "https://skotel.local/index.html";
    private static final int REQUEST_SAMPLE_BANK = 43;

    private WebView webView;
    private MediaPlaybackService playbackService;
    private boolean serviceBound;

    private final ServiceConnection serviceConnection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
            playbackService = ((MediaPlaybackService.LocalBinder) service).getService();
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            playbackService = null;
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        startPlaybackService();

        webView = new WebView(this);
        configureWebView(webView);
        webView.addJavascriptInterface(new SkotelJavaScriptBridge(this, () -> playbackService), "Skotel");
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.addView(webView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));
        Button importButton = new Button(this);
        importButton.setText("Import sample bank");
        importButton.setContentDescription("Import sample bank from a local folder");
        importButton.setOnClickListener(view -> openSampleBankPicker());
        root.addView(importButton, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(root);
        webView.loadDataWithBaseURL(
                LOCAL_PAGE, readIndex(), "text/html", StandardCharsets.UTF_8.name(), null);

        bindService(new Intent(this, MediaPlaybackService.class), serviceConnection, BIND_AUTO_CREATE);
        serviceBound = true;
        requestNotificationPermission();
    }

    @Override
    protected void onDestroy() {
        if (webView != null) {
            webView.removeJavascriptInterface("Skotel");
            webView.destroy();
            webView = null;
        }
        if (serviceBound) {
            unbindService(serviceConnection);
            serviceBound = false;
        }
        // Playback belongs to MediaPlaybackService, so Activity teardown never pauses it.
        super.onDestroy();
    }

    void openSampleBankPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
        startActivityForResult(intent, REQUEST_SAMPLE_BANK);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_SAMPLE_BANK) {
            return;
        }
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            Toast.makeText(this, "Sample bank import cancelled", Toast.LENGTH_SHORT).show();
            return;
        }
        Uri treeUri = data.getData();
        try {
            int takeFlags = data.getFlags() &
                    (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            getContentResolver().takePersistableUriPermission(treeUri, takeFlags);
        } catch (SecurityException ignored) {
            // Some local providers grant a one-shot read permission only. The
            // importer copies the tree immediately and does not persist the URI.
        }
        if (playbackService == null) {
            Toast.makeText(this, "Playback service is unavailable", Toast.LENGTH_LONG).show();
            return;
        }
        startSampleBankImport(treeUri, false);
    }

    private void startSampleBankImport(Uri treeUri, boolean replaceExisting) {
        startSampleBankImport(treeUri, replaceExisting, "");
    }

    private void startSampleBankImport(Uri treeUri, boolean replaceExisting, String sourceReference) {
        MediaPlaybackService service = playbackService;
        if (service == null) {
            Toast.makeText(this, "Playback service is unavailable", Toast.LENGTH_LONG).show();
            return;
        }
        Toast.makeText(this, "Importing sample bank…", Toast.LENGTH_SHORT).show();
        service.importSampleBank(treeUri, replaceExisting, sourceReference, result -> {
            if (result.needsSourceReference) {
                showSourceReferenceDialog(treeUri, replaceExisting);
            } else if (result.conflict) {
                new AlertDialog.Builder(this)
                        .setTitle("Sample mapping already exists")
                        .setMessage(result.error)
                        .setNegativeButton("Cancel", null)
                        .setPositiveButton("Replace", (dialog, which) ->
                                startSampleBankImport(treeUri, true, sourceReference))
                        .show();
            } else if (result.ok) {
                Toast.makeText(this, "Sample bank imported", Toast.LENGTH_LONG).show();
            } else {
                Toast.makeText(this, result.error, Toast.LENGTH_LONG).show();
            }
        });
    }

    private void showSourceReferenceDialog(Uri treeUri, boolean replaceExisting) {
        EditText input = new EditText(this);
        input.setSingleLine(true);
        input.setHint("github:owner/repository or https://…");
        input.setContentDescription("Original source reference");
        input.setInputType(android.text.InputType.TYPE_CLASS_TEXT
                | android.text.InputType.TYPE_TEXT_VARIATION_URI);
        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle("Original source reference")
                .setMessage("Enter the exact URL or github: reference used by compositions. "
                        + "Skotel copies the selected local files and does not download them.")
                .setView(input)
                .setNegativeButton("Cancel", null)
                .setPositiveButton("Import", null)
                .create();
        dialog.setOnShowListener(ignored -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(view -> {
                    String reference = input.getText() == null ? "" : input.getText().toString().trim();
                    if (reference.isEmpty()) {
                        input.setError("Enter the source URL or github: reference used by compositions");
                        return;
                    }
                    dialog.dismiss();
                    startSampleBankImport(treeUri, replaceExisting, reference);
                }));
        dialog.show();
    }

    private void startPlaybackService() {
        Intent intent = new Intent(this, MediaPlaybackService.class);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(intent);
        } else {
            startService(intent);
        }
    }

    private void requestNotificationPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 42);
        }
    }

    private void configureWebView(WebView view) {
        WebSettings settings = view.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setAllowFileAccessFromFileURLs(false);
        settings.setAllowUniversalAccessFromFileURLs(false);
        settings.setBlockNetworkLoads(true);
        settings.setMediaPlaybackRequiresUserGesture(true);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        view.setWebViewClient(new LocalWebViewClient());
    }

    private String readIndex() {
        try (InputStream input = getAssets().open("index.html")) {
            byte[] bytes = new byte[input.available()];
            int offset = 0;
            int count;
            while (offset < bytes.length && (count = input.read(bytes, offset, bytes.length - offset)) != -1) {
                offset += count;
            }
            return new String(bytes, 0, offset, StandardCharsets.UTF_8);
        } catch (IOException exception) {
            return "<!doctype html><meta charset=\"utf-8\"><title>Skotel</title>"
                    + "<p>Offline web assets are unavailable.</p>";
        }
    }

    private static boolean isTrustedPage(Uri uri) {
        return "https".equalsIgnoreCase(uri.getScheme())
                && "skotel.local".equalsIgnoreCase(uri.getHost());
    }

    private final class LocalWebViewClient extends WebViewClient {
        @Override
        public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
            return !isTrustedPage(request.getUrl());
        }

        @Override
        @SuppressWarnings("deprecation")
        public boolean shouldOverrideUrlLoading(WebView view, String url) {
            return !isTrustedPage(Uri.parse(url));
        }

        @Override
        public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
            return serve(request.getUrl());
        }

        @Override
        @SuppressWarnings("deprecation")
        public WebResourceResponse shouldInterceptRequest(WebView view, String url) {
            return serve(Uri.parse(url));
        }

        private WebResourceResponse serve(Uri uri) {
            if (!isTrustedPage(uri)) {
                return blocked();
            }
            String path = uri.getPath();
            if (path == null || path.length() < 2) {
                return blocked();
            }
            String assetPath = Uri.decode(path.substring(1));
            if (assetPath.contains("..") || assetPath.startsWith("/")) {
                return blocked();
            }
            try {
                InputStream input = getAssets().open(assetPath);
                String extension = MimeTypeMap.getFileExtensionFromUrl(assetPath);
                String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
                if (mime == null) {
                    mime = "application/octet-stream";
                }
                String encoding = mime.startsWith("text/") || mime.contains("javascript")
                        || mime.contains("json") || mime.contains("svg") ? "UTF-8" : null;
                return new WebResourceResponse(mime, encoding, input);
            } catch (IOException exception) {
                return blocked();
            }
        }

        private WebResourceResponse blocked() {
            return new WebResourceResponse(
                    "text/plain", "UTF-8", 403, "Blocked",
                    Collections.singletonMap("Cache-Control", "no-store"),
                    new ByteArrayInputStream("blocked".getBytes(StandardCharsets.UTF_8)));
        }
    }
}

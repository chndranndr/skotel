package cc.skotel;

import android.webkit.JavascriptInterface;

public final class SkotelJavaScriptBridge {
    interface ServiceProvider {
        MediaPlaybackService service();
    }

    private final StateStore localStore;
    private final ServiceProvider serviceProvider;
    private final MainActivity activity;

    SkotelJavaScriptBridge(MainActivity activity, ServiceProvider serviceProvider) {
        this.activity = activity;
        localStore = new StateStore(activity);
        this.serviceProvider = serviceProvider;
    }

    @JavascriptInterface
    public String load() {
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? localStore.localState() : service.loadState();
    }

    @JavascriptInterface
    public void saveDraft(String source) {
        localStore.saveDraft(source);
        MediaPlaybackService service = serviceProvider.service();
        if (service != null) {
            service.saveDraft(source);
        }
    }

    @JavascriptInterface
    public String update(String source) {
        localStore.saveDraft(source);
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? error("playback service is not connected") : service.update(source);
    }

    @JavascriptInterface
    public String play(String source) {
        localStore.saveDraft(source);
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? error("playback service is not connected") : service.play(source);
    }

    @JavascriptInterface
    public String pause() {
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? error("playback service is not connected") : service.pausePlayback();
    }

    @JavascriptInterface
    public String status() {
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? error("playback service is not connected") : service.status();
    }

    @JavascriptInterface
    public void importSampleBank() {
        if (activity != null) {
            activity.runOnUiThread(activity::openSampleBankPicker);
        }
    }

    @JavascriptInterface
    public String sampleBankStatus() {
        MediaPlaybackService service = serviceProvider.service();
        return service == null ? "{\"ok\":false,\"importing\":false,\"error\":\"playback service is not connected\"}"
                : service.sampleBankStatus();
    }

    @JavascriptInterface
    public void cancelSampleBankImport() {
        MediaPlaybackService service = serviceProvider.service();
        if (service != null) {
            service.cancelSampleBankImport();
        }
    }

    private String error(String message) {
        return "{\"ok\":false,\"error\":\"" + message.replace("\\", "\\\\").replace("\"", "\\\"")
                + "\",\"playing\":false,\"cycle\":0,\"active\":\""
                + localStore.active().replace("\\", "\\\\").replace("\"", "\\\"") + "\"}";
    }
}

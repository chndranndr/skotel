package cc.skotel;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONException;
import org.json.JSONObject;

final class StateStore {
    private static final String PREFS = "skotel_state";
    private static final String DRAFT = "draft";
    private static final String ACTIVE = "active";
    private static final String ERROR = "error";
    private static final String DEFAULT_DRAFT = "// 🌀\n$: note(\"c3 e3 g3 c4\").s(\"sine\").gain(0.2)";

    private final SharedPreferences preferences;

    StateStore(Context context) {
        preferences = context.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    synchronized String draft() {
        return preferences.getString(DRAFT, DEFAULT_DRAFT);
    }

    synchronized String active() {
        return preferences.getString(ACTIVE, "");
    }

    synchronized String error() {
        return preferences.getString(ERROR, "");
    }

    synchronized void saveDraft(String source) {
        preferences.edit().putString(DRAFT, source == null ? "" : source).commit();
    }

    synchronized void activate(String source) {
        preferences.edit()
                .putString(ACTIVE, source == null ? "" : source)
                .remove(ERROR)
                .commit();
    }

    synchronized void saveError(String error) {
        preferences.edit().putString(ERROR, error == null ? "" : error).commit();
    }

    synchronized String localState() {
        try {
            return new JSONObject()
                    .put("draft", draft())
                    .put("active", active())
                    .put("playing", false)
                    .put("cycle", 0)
                    .put("error", error())
                    .toString();
        } catch (JSONException exception) {
            return "{\"draft\":\"\",\"active\":\"\",\"playing\":false,\"cycle\":0,\"error\":\"state unavailable\"}";
        }
    }
}

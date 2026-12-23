package rgt.embed;

import org.json.JSONObject;

import java.util.Locale;

/** The menu's texts in the phone's language, English where it has none. */
final class Texts {
    final Locale locale = Locale.getDefault();
    private final JSONObject standard, own;

    Texts(JSONObject languages) {
        standard = languages.optJSONObject("");
        own = languages.optJSONObject(locale.getLanguage());
    }

    /** "@name" is looked up; anything else is the text itself. */
    String get(String text) {
        if (!text.startsWith("@")) return text;
        String name = text.substring(1), found = own == null ? "" : own.optString(name);
        return found.isEmpty() ? standard.optString(name) : found;
    }
}

package rgt.embed;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

/** One entry of menu.json, as a list of positions: what is stored at each and what is shown. */
final class Setting {
    final String key, type, title, note, when;
    final boolean launch;
    final List<String> stored = new ArrayList<>(), shown = new ArrayList<>();
    private final int standard;
    private final int longSide;

    Setting(JSONObject json, Texts texts, int width, int height) {
        key = json.optString("key");
        type = json.optString("type");
        title = texts.get(json.optString("title"));
        note = texts.get(json.optString("note"));
        when = json.optString("when");
        launch = json.optBoolean("launch");
        longSide = Math.max(width, height);
        String fallback = json.optString("default", "false");
        if (type.equals("switch")) {
            add("false", "");
            add("true", "");
        } else if (type.equals("choice")) {
            JSONArray values = json.optJSONArray("values");
            for (int i = 0; values != null && i < values.length(); i++) add(values.optJSONArray(i), texts);
        } else {
            boolean percent = type.equals("resolution");
            add(json.optJSONArray("first"), texts);
            JSONArray values = json.optJSONArray("values");
            for (int i = 0; values != null && i < values.length(); i++) add(values.optJSONArray(i), texts);
            int step = Math.max(1, json.optInt("step", 1)), most = json.optInt("max");
            for (int value = json.optInt("min"); values == null && value <= most; value += step) {
                String text = json.optString("prefix") + value + json.optString("suffix");
                if (!percent) add(Integer.toString(value), text);
                else if (value >= 100) add("Default", text);
                else add((int) (width * value / 100.0) + "x" + (int) (height * value / 100.0), text);
            }
            add(json.optJSONArray("last"), texts);
            if (percent) fallback = "Default";
        }
        standard = Math.max(0, stored.indexOf(fallback));
    }

    private void add(JSONArray pair, Texts texts) {
        if (pair != null) add(pair.optString(0), texts.get(pair.optString(1)));
    }

    private void add(String value, String text) {
        stored.add(value);
        shown.add(text);
    }

    /** The position of the saved value; the nearest one when a number lies between two. */
    int position(Properties saved) {
        String value = saved.getProperty(key);
        if (value == null) return standard;
        for (int i = 0; i < stored.size(); i++) if (stored.get(i).equalsIgnoreCase(value.trim())) return i;
        double wanted = number(value), least = Double.MAX_VALUE;
        int nearest = standard;
        for (int i = 0; i < stored.size() && wanted == wanted; i++) {
            double off = Math.abs(number(stored.get(i)) - wanted);
            if (off < least) {
                least = off;
                nearest = i;
            }
        }
        return nearest;
    }

    private double number(String value) {
        try {
            if (!type.equals("resolution")) return Double.parseDouble(value.trim());
            if (value.equals("Default")) return longSide;
            String[] sides = value.trim().split("\\s*[xX]\\s*");
            return Math.max(Integer.parseInt(sides[0]), Integer.parseInt(sides[1]));
        } catch (RuntimeException notANumber) {
            return Double.NaN;
        }
    }
}

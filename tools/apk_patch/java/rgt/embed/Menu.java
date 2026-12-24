package rgt.embed;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Process;
import android.text.TextUtils;
import android.util.Log;
import android.view.ContextThemeWrapper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Properties;

/**
 * The floating button and settings of one activity. They are windows of the game's own activity,
 * so no overlay permission is needed. What they show comes from assets/rgt/menu.json.
 */
final class Menu {
    private static final int CARD = Color.rgb(15, 23, 42), EDGE = Color.rgb(71, 85, 105), ACCENT = Color.rgb(99, 102, 241);
    private static final int TEXT = Color.rgb(248, 250, 252), FAINT = Color.rgb(148, 163, 184);

    final Activity activity;
    private final Context context;
    private final WindowManager windows;
    private final SharedPreferences place;
    private final List<Runnable> conditions = new ArrayList<>();
    private final Map<String, Setting> settings = new HashMap<>();
    private Properties saved;
    private Texts texts;
    private View bubble, card;
    private TextView counter, notice;
    private WindowManager.LayoutParams at;
    private boolean detached;
    private final Runnable count = this::count;

    Menu(Activity activity) {
        this.activity = activity;
        context = new ContextThemeWrapper(activity, android.R.style.Theme_Material);
        windows = activity.getWindowManager();
        place = activity.getSharedPreferences("rgt_menu", Context.MODE_PRIVATE);
    }

    void attach() {
        activity.getWindow().getDecorView().post(this::showBubble);
    }

    void detach() {
        detached = true;
        remove(bubble);
        remove(card);
        remove(counter);
        bubble = card = counter = null;
    }

    private void showBubble() {
        if (detached || bubble != null || activity.getWindow().getDecorView().getWindowToken() == null) return;
        View button = new IconView(context, IconView.SPEED, TEXT);
        button.setBackground(shape(Color.rgb(67, 56, 202), Color.rgb(165, 180, 252), 24));
        at = window(dp(48), dp(48));
        at.x = place.getInt("x", dp(12));
        at.y = place.getInt("y", dp(120));
        button.setOnTouchListener(new Drag());
        if (!add(button, at)) return;
        bubble = button;
        appear(button);
        count();
    }

    private final class Drag implements View.OnTouchListener {
        private float fromX, fromY;
        private int startX, startY;
        private boolean moved;

        @Override
        public boolean onTouch(View view, MotionEvent event) {
            float x = event.getRawX() - fromX, y = event.getRawY() - fromY;
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    fromX = event.getRawX();
                    fromY = event.getRawY();
                    startX = at.x;
                    startY = at.y;
                    moved = false;
                    view.animate().scaleX(0.9f).scaleY(0.9f).setDuration(80);
                    break;
                case MotionEvent.ACTION_MOVE:
                    moved |= Math.hypot(x, y) > ViewConfiguration.get(context).getScaledTouchSlop();
                    if (!moved) break;
                    View screen = activity.getWindow().getDecorView();
                    at.x = Math.max(0, Math.min(screen.getWidth() - at.width, startX + (int) x));
                    at.y = Math.max(0, Math.min(screen.getHeight() - at.height, startY + (int) y));
                    windows.updateViewLayout(view, at);
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    view.animate().scaleX(1f).scaleY(1f).setDuration(120);
                    if (moved) place.edit().putInt("x", at.x).putInt("y", at.y).apply();
                    else if (event.getActionMasked() == MotionEvent.ACTION_UP) toggle();
                    break;
            }
            return true;
        }
    }

    private void toggle() {
        if (card != null) {
            close();
            return;
        }
        try {
            open();
        } catch (Exception error) {
            Log.e(Engine.TAG, "Could not open the menu", error);
        }
    }

    private void open() throws Exception {
        JSONObject menu = new JSONObject(asset("rgt/menu.json"));
        texts = new Texts(menu.getJSONObject("texts"));
        saved = Profile.read();
        conditions.clear();
        settings.clear();
        View screen = activity.getWindow().getDecorView();
        android.util.DisplayMetrics real = new android.util.DisplayMetrics();
        windows.getDefaultDisplay().getRealMetrics(real);

        LinearLayout column = column();
        column.setPadding(dp(16), dp(8), dp(12), dp(12));
        column.setLayoutDirection(TextUtils.getLayoutDirectionFromLocale(texts.locale));
        LinearLayout heading = row();
        TextView title = text("", 18, TEXT, true);
        heading.addView(title, new LinearLayout.LayoutParams(0, -2, 1f));
        View close = new IconView(context, IconView.CLOSE, TEXT);
        close.setContentDescription(texts.get("@embed_close"));
        close.setOnClickListener(view -> close());
        heading.addView(close, new LinearLayout.LayoutParams(dp(44), dp(44)));
        column.addView(heading);
        ScrollView scroll = new ScrollView(context);
        column.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1f));

        LinearLayout bar = column();
        bar.setGravity(Gravity.CENTER_HORIZONTAL);
        bar.setPadding(0, dp(8), 0, dp(8));
        JSONArray groups = menu.getJSONArray("groups");
        int first = Math.min(place.getInt("section", 0), groups.length() - 1);
        for (int g = 0; g < groups.length(); g++) {
            JSONObject group = groups.getJSONObject(g);
            String name = texts.get(group.getString("title"));
            LinearLayout content = column();
            JSONArray entries = group.getJSONArray("settings");
            for (int i = 0; i < entries.length(); i++) {
                Setting setting = new Setting(entries.getJSONObject(i), texts, real.widthPixels, real.heightPixels);
                settings.put(setting.key, setting);
                content.addView(entry(setting));
            }
            int section = g;
            View icon = new IconView(context, IconView.named(group.optString("icon")), TEXT);
            icon.setContentDescription(name);
            icon.setOnClickListener(view -> {
                for (int other = 0; other < bar.getChildCount(); other++) bar.getChildAt(other).setBackground(other == section ? shape(ACCENT, ACCENT, 14) : null);
                title.setText(name);
                scroll.removeAllViews();
                scroll.addView(content);
                scroll.scrollTo(0, 0);
                appear(content);
                place.edit().putInt("section", section).apply();
            });
            LinearLayout.LayoutParams apart = new LinearLayout.LayoutParams(dp(44), dp(44));
            apart.bottomMargin = dp(4);
            bar.addView(icon, apart);
            if (g == first) icon.performClick();
        }
        for (Runnable condition : conditions) condition.run();

        // The bar stays at the left in every language.
        LinearLayout sides = new LinearLayout(context);
        sides.setLayoutDirection(View.LAYOUT_DIRECTION_LTR);
        ScrollView barScroll = new ScrollView(context);
        barScroll.setVerticalScrollBarEnabled(false);
        barScroll.setBackground(shape(Color.rgb(30, 41, 59), EDGE, 20));
        barScroll.addView(bar);
        sides.addView(barScroll, new LinearLayout.LayoutParams(dp(56), -1));
        sides.addView(column, new LinearLayout.LayoutParams(0, -1, 1f));
        FrameLayout panel = new FrameLayout(context);
        panel.setBackground(shape(CARD, EDGE, 20));
        panel.addView(sides);
        notice = text(texts.get("@embed_restart"), 13, CARD, true);
        notice.setPadding(dp(14), dp(9), dp(14), dp(9));
        notice.setBackground(shape(TEXT, TEXT, 14));
        notice.setAlpha(0f);
        FrameLayout.LayoutParams top = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        top.topMargin = dp(10);
        panel.addView(notice, top);

        int width = Math.min(dp(400), screen.getWidth() - dp(16)), height = Math.min(dp(360), screen.getHeight() - dp(16));
        WindowManager.LayoutParams where = window(width, height);
        int right = at.x + at.width + dp(8);
        where.x = right + width <= screen.getWidth() ? right : Math.max(dp(8), at.x - width - dp(8));
        where.y = Math.max(dp(8), Math.min(at.y, screen.getHeight() - height - dp(8)));
        if (!add(panel, where)) return;
        card = panel;
        appear(panel);
    }

    private void close() {
        View old = card;
        card = null;
        old.animate().alpha(0f).scaleX(0.95f).scaleY(0.95f).setDuration(120).withEndAction(() -> remove(old));
    }

    private View entry(Setting setting) {
        LinearLayout block = column();
        block.setPadding(0, dp(6), 0, dp(6));
        LinearLayout line = row();
        TextView name = text(setting.title, 14, TEXT, false);
        line.addView(name, new LinearLayout.LayoutParams(0, -2, 1f));
        String more = setting.launch ? (setting.note + "\n" + texts.get("@embed_restart")).trim() : setting.note;
        if (!more.isEmpty()) {
            TextView note = text(more, 12, FAINT, false);
            note.setVisibility(View.GONE);
            View info = new IconView(context, IconView.INFO, FAINT);
            View.OnClickListener show = view -> {
                boolean open = note.getVisibility() != View.VISIBLE;
                note.setVisibility(open ? View.VISIBLE : View.GONE);
                if (open) appear(note);
            };
            info.setOnClickListener(show);
            name.setOnClickListener(show);
            line.addView(info, new LinearLayout.LayoutParams(dp(36), dp(36)));
            block.addView(line);
            block.addView(note);
        } else {
            block.addView(line);
        }
        int position = setting.position(saved);
        if (setting.type.equals("switch")) toggle(setting, line, position);
        else if (setting.type.equals("choice")) choice(setting, block, position);
        else slider(setting, line, block, position);
        if (!setting.when.isEmpty()) conditions.add(() -> {
            boolean met = met(setting.when);
            if (met && block.getVisibility() != View.VISIBLE) appear(block);
            block.setVisibility(met ? View.VISIBLE : View.GONE);
        });
        return block;
    }

    private void toggle(Setting setting, LinearLayout line, int position) {
        Switch button = new Switch(context);
        button.setChecked(position == 1);
        button.setMinHeight(dp(40));
        button.setOnCheckedChangeListener((view, on) -> save(setting, on ? 1 : 0));
        line.addView(button);
    }

    private void slider(Setting setting, LinearLayout line, LinearLayout block, int position) {
        TextView value = text(setting.shown.get(position), 14, Color.rgb(165, 180, 252), true);
        line.addView(value);
        SeekBar bar = new SeekBar(context);
        bar.setMax(setting.stored.size() - 1);
        bar.setProgress(position);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar view, int now, boolean byUser) { value.setText(setting.shown.get(now)); }
            @Override public void onStartTrackingTouch(SeekBar view) {}
            @Override public void onStopTrackingTouch(SeekBar view) { save(setting, view.getProgress()); }
        });
        block.addView(bar, new LinearLayout.LayoutParams(-1, dp(36)));
    }

    private void choice(Setting setting, LinearLayout block, int position) {
        LinearLayout chips = row();
        for (int i = 0; i < setting.stored.size(); i++) {
            int chosen = i;
            TextView chip = chip(setting.shown.get(i), i == position);
            chip.setOnClickListener(view -> {
                for (int other = 0; other < chips.getChildCount(); other++) paint((TextView) chips.getChildAt(other), other == chosen);
                save(setting, chosen);
            });
            LinearLayout.LayoutParams share = new LinearLayout.LayoutParams(0, -2, 1f);
            if (i > 0) share.setMarginStart(dp(6));
            chips.addView(chip, share);
        }
        block.addView(chips, new LinearLayout.LayoutParams(-1, -2));
    }

    /** Shown at the top of the menu for two seconds, then fades. */
    private void needsRestart() {
        TextView view = notice;
        view.animate().cancel();
        view.animate().alpha(1f).setStartDelay(0).setDuration(150).withEndAction(() -> view.animate().alpha(0f).setStartDelay(2000).setDuration(450));
    }

    private void save(Setting setting, int position) {
        String value = setting.stored.get(position);
        if (!Profile.save(setting.key, value)) {
            Toast.makeText(context, texts.get("@embed_save_failed"), Toast.LENGTH_LONG).show();
            return;
        }
        saved.setProperty(setting.key, value);
        if (setting.launch) needsRestart();
        for (Runnable condition : conditions) condition.run();
    }

    /** "KEY" (a switch that is on) or "KEY=value". */
    private boolean met(String condition) {
        String[] parts = condition.split("=", 2);
        Setting other = settings.get(parts[0]);
        return other == null || other.stored.get(other.position(saved)).equals(parts.length > 1 ? parts[1] : "true");
    }

    // The engine writes its counters beside the profile once a second.
    private void count() {
        if (detached || bubble == null) return;
        if ("true".equals(Profile.read().getProperty("VIRTUAL_FPS_OVERLAY"))) {
            if (counter == null) {
                TextView view = text("", 13, TEXT, true);
                view.setPadding(dp(10), dp(5), dp(10), dp(5));
                view.setBackground(shape(Color.argb(200, 15, 23, 42), EDGE, 10));
                view.setLayoutDirection(View.LAYOUT_DIRECTION_LTR);
                WindowManager.LayoutParams where = window(-2, -2);
                where.flags |= WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
                where.x = where.y = dp(8);
                if (add(view, where)) counter = view;
            }
            if (counter != null) counter.setText(rates());
        } else if (counter != null) {
            remove(counter);
            counter = null;
        }
        bubble.postDelayed(count, 1000);
    }

    private static String rates() {
        try (BufferedReader reader = new BufferedReader(new FileReader(Profile.path() + ".fps." + Process.myPid()))) {
            String[] numbers = reader.readLine().split(" ");
            return numbers[0] + (numbers[1].equals("0") ? "" : " + " + numbers[1]) + " FPS";
        } catch (IOException | RuntimeException none) {
            return "- FPS";
        }
    }

    private WindowManager.LayoutParams window(int width, int height) {
        WindowManager.LayoutParams where = new WindowManager.LayoutParams(width, height, WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        where.gravity = Gravity.TOP | Gravity.LEFT;
        where.token = activity.getWindow().getDecorView().getWindowToken();
        return where;
    }

    private boolean add(View view, WindowManager.LayoutParams where) {
        try {
            windows.addView(view, where);
            return true;
        } catch (RuntimeException error) {
            Log.e(Engine.TAG, "Could not add a menu window", error);
            return false;
        }
    }

    private void remove(View view) {
        if (view == null || !view.isAttachedToWindow()) return;
        view.animate().cancel();
        try {
            windows.removeViewImmediate(view);
        } catch (RuntimeException error) {
            Log.w(Engine.TAG, "Could not remove a menu window", error);
        }
    }

    private static void appear(View view) {
        view.setAlpha(0f);
        view.setScaleX(0.95f);
        view.setScaleY(0.95f);
        view.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(160);
    }

    private String asset(String name) throws IOException {
        try (InputStream input = activity.getAssets().open(name)) {
            ByteArrayOutputStream all = new ByteArrayOutputStream();
            byte[] block = new byte[8192];
            for (int size; (size = input.read(block)) > 0; ) all.write(block, 0, size);
            return all.toString("UTF-8");
        }
    }

    private LinearLayout column() {
        LinearLayout layout = new LinearLayout(context);
        layout.setOrientation(LinearLayout.VERTICAL);
        return layout;
    }

    private LinearLayout row() {
        LinearLayout layout = new LinearLayout(context);
        layout.setGravity(Gravity.CENTER_VERTICAL);
        return layout;
    }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(size);
        view.setTextColor(color);
        if (bold) view.setTypeface(Typeface.DEFAULT_BOLD);
        return view;
    }

    private TextView chip(String value, boolean chosen) {
        TextView view = text(value, 13, TEXT, false);
        view.setGravity(Gravity.CENTER);
        view.setSingleLine(true);
        view.setEllipsize(TextUtils.TruncateAt.END);
        view.setPadding(dp(4), dp(9), dp(4), dp(9));
        paint(view, chosen);
        return view;
    }

    private void paint(TextView chip, boolean chosen) {
        chip.setBackground(shape(chosen ? ACCENT : Color.rgb(30, 41, 59), chosen ? ACCENT : EDGE, 12));
    }

    private GradientDrawable shape(int color, int edge, int radius) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(color);
        drawable.setCornerRadius(dp(radius));
        drawable.setStroke(dp(1), edge);
        return drawable;
    }

    private int dp(int value) { return Math.round(value * context.getResources().getDisplayMetrics().density); }
}

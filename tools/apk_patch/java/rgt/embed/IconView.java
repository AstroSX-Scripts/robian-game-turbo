package rgt.embed;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;

/** Line icons of the menu. */
final class IconView extends View {
    static final int SPEED = 0, CLOSE = 1, INFO = 2, FRAMES = 3, GRAPHICS = 4, SCREEN = 5, COLORS = 6, INTERFACE = 7, NEW = 8;
    private final int icon;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    IconView(Context context, int icon, int color) {
        super(context);
        this.icon = icon;
        paint.setColor(color);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeCap(Paint.Cap.ROUND);
    }

    /** The icon a group of settings.json names. */
    static int named(String name) {
        switch (name) {
            case "frames": return FRAMES;
            case "graphics": return GRAPHICS;
            case "screen": return SCREEN;
            case "colors": return COLORS;
            case "interface": return INTERFACE;
            default: return NEW;
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float x = getWidth() / 2f, y = getHeight() / 2f, r = Math.min(x, y) * 0.5f;
        paint.setStrokeWidth(r * 0.2f);
        if (icon == CLOSE) {
            canvas.drawLine(x - r * 0.7f, y - r * 0.7f, x + r * 0.7f, y + r * 0.7f, paint);
            canvas.drawLine(x - r * 0.7f, y + r * 0.7f, x + r * 0.7f, y - r * 0.7f, paint);
        } else if (icon == INFO) {
            canvas.drawCircle(x, y, r, paint);
            canvas.drawLine(x, y - r * 0.05f, x, y + r * 0.5f, paint);
            canvas.drawPoint(x, y - r * 0.45f, paint);
        } else if (icon == FRAMES) {
            canvas.drawRect(x - r, y - r * 0.4f, x + r * 0.4f, y + r, paint);
            canvas.drawLine(x - r * 0.4f, y - r, x + r, y - r, paint);
            canvas.drawLine(x + r, y - r, x + r, y + r * 0.4f, paint);
        } else if (icon == GRAPHICS) {
            float side = r * 0.87f;
            float[] cube = {x, y - r, x + side, y - r / 2, x + side, y - r / 2, x + side, y + r / 2, x + side, y + r / 2, x, y + r,
                    x, y + r, x - side, y + r / 2, x - side, y + r / 2, x - side, y - r / 2, x - side, y - r / 2, x, y - r,
                    x, y, x + side, y - r / 2, x, y, x - side, y - r / 2, x, y, x, y + r};
            canvas.drawLines(cube, paint);
        } else if (icon == SCREEN) {
            canvas.drawRoundRect(x - r, y - r * 0.65f, x + r, y + r * 0.65f, r * 0.2f, r * 0.2f, paint);
            canvas.drawLine(x + r * 0.65f, y - r * 0.15f, x + r * 0.65f, y + r * 0.15f, paint);
        } else if (icon == COLORS) {
            canvas.drawCircle(x, y - r * 0.4f, r * 0.55f, paint);
            canvas.drawCircle(x - r * 0.42f, y + r * 0.35f, r * 0.55f, paint);
            canvas.drawCircle(x + r * 0.42f, y + r * 0.35f, r * 0.55f, paint);
        } else if (icon == INTERFACE) {
            canvas.drawRect(x - r, y - r, x - r * 0.15f, y + r * 0.2f, paint);
            canvas.drawRect(x + r * 0.15f, y - r * 0.2f, x + r, y + r, paint);
            canvas.drawLine(x - r, y + r * 0.8f, x - r * 0.15f, y + r * 0.8f, paint);
            canvas.drawLine(x + r * 0.15f, y - r * 0.8f, x + r, y - r * 0.8f, paint);
        } else if (icon == NEW) {
            canvas.drawLine(x - r * 0.7f, y, x + r * 0.7f, y, paint);
            canvas.drawLine(x, y - r * 0.7f, x, y + r * 0.7f, paint);
        } else {
            canvas.drawArc(x - r, y - r * 0.8f, x + r, y + r * 1.2f, 160f, 220f, false, paint);
            canvas.drawLine(x, y + r * 0.2f, x + r * 0.5f, y - r * 0.35f, paint);
        }
    }
}

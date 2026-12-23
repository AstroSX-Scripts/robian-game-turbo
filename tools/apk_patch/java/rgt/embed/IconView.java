package rgt.embed;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;

/** Line icons of the menu. */
final class IconView extends View {
    static final int SPEED = 0, CLOSE = 1, INFO = 2;
    private final int icon;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    IconView(Context context, int icon, int color) {
        super(context);
        this.icon = icon;
        paint.setColor(color);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeCap(Paint.Cap.ROUND);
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
        } else {
            canvas.drawArc(x - r, y - r * 0.8f, x + r, y + r * 1.2f, 160f, 220f, false, paint);
            canvas.drawLine(x, y + r * 0.2f, x + r * 0.5f, y - r * 0.35f, paint);
        }
    }
}

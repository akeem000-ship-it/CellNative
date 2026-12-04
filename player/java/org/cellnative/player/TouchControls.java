package org.cellnative.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * On-screen PS3 controller, drawn over the game: two sticks, d-pad, the four face
 * buttons, L1/L2/R1/R2, L3/R3, SELECT and START. Multi-touch; a finger can slide
 * from one button to the next. Every change goes to the game as pad port 0
 * through {@link Listener}, which GameActivity forwards to the runtime.
 *
 * Hidden controls draw nothing but still see touches, so "Automatic" mode can
 * bring them back with a tap after a physical controller hid them.
 */
final class TouchControls extends View {
    // CELL_PAD_CTRL_* (libs/input/cellPad.h)
    static final int SELECT = 1, L3 = 1 << 1, R3 = 1 << 2, START = 1 << 3, UP = 1 << 4, RIGHT = 1 << 5,
            DOWN = 1 << 6, LEFT = 1 << 7, L2 = 1 << 8, R2 = 1 << 9, L1 = 1 << 10, R1 = 1 << 11,
            TRIANGLE = 1 << 12, CIRCLE = 1 << 13, CROSS = 1 << 14, SQUARE = 1 << 15;

    interface Listener { void onPad(int buttons, int lx, int ly, int rx, int ry); }

    /** A round or rounded-rectangle button. */
    private static final class Button {
        final int bit; final String label; final int color; final boolean round;
        float cx, cy, w, h;
        Button(int bit, String label, int color, boolean round) {
            this.bit = bit; this.label = label; this.color = color; this.round = round;
        }
        boolean hit(float x, float y, float slack) {
            return Math.abs(x - cx) <= w / 2 + slack && Math.abs(y - cy) <= h / 2 + slack;
        }
    }

    /** A stick (value 0..255 per axis, 128 centred) or the d-pad (direction bits). */
    private static final class Pad {
        final boolean dpad;
        float cx, cy, r;
        int pointer = -1;
        float kx, ky;     // knob offset, -1..1
        Pad(boolean dpad) { this.dpad = dpad; }
        boolean hit(float x, float y) { float dx = x - cx, dy = y - cy; return dx * dx + dy * dy <= r * r * 1.7f; }
        void move(float x, float y) {
            float dx = (x - cx) / r, dy = (y - cy) / r;
            float len = (float) Math.sqrt(dx * dx + dy * dy);
            if (len > 1) { dx /= len; dy /= len; }
            kx = dx; ky = dy;
        }
        void release() { pointer = -1; kx = ky = 0; }
        int axis(float v) { return Math.max(0, Math.min(255, Math.round(128 + v * 127.5f))); }
        int dirs() {
            if (pointer < 0 || kx * kx + ky * ky < 0.09f) return 0;
            double a = Math.toDegrees(Math.atan2(-ky, kx));   // 0 = right, 90 = up
            if (a < 0) a += 360;
            int sector = (int) Math.round(a / 45) % 8;        // 8 directions, diagonals included
            final int[] map = { RIGHT, RIGHT | UP, UP, UP | LEFT, LEFT, LEFT | DOWN, DOWN, DOWN | RIGHT };
            return map[sector];
        }
    }

    private final List<Button> buttons = new ArrayList<>();
    private final Pad left = new Pad(false), right = new Pad(false), dpad = new Pad(true);
    private final android.util.SparseArray<Button> fingerOn = new android.util.SparseArray<>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Listener listener;
    private final boolean haptics;
    private float scale = 1f;
    private int alpha = 150;
    private boolean shown = true;
    private int lastButtons = -1, lastLx = -1, lastLy = -1, lastRx = -1, lastRy = -1;
    Runnable onTouchWhileHidden;

    TouchControls(Context c, Listener listener, boolean haptics) {
        super(c);
        this.listener = listener;
        this.haptics = haptics;
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        buttons.add(new Button(TRIANGLE, "△", 0xFF4FD1B0, true));
        buttons.add(new Button(CIRCLE, "○", 0xFFFF6B6B, true));
        buttons.add(new Button(CROSS, "✕", 0xFF7FA7FF, true));
        buttons.add(new Button(SQUARE, "□", 0xFFF29AD8, true));
        buttons.add(new Button(L1, "L1", Color.WHITE, false));
        buttons.add(new Button(L2, "L2", Color.WHITE, false));
        buttons.add(new Button(R1, "R1", Color.WHITE, false));
        buttons.add(new Button(R2, "R2", Color.WHITE, false));
        buttons.add(new Button(SELECT, "SELECT", Color.WHITE, false));
        buttons.add(new Button(START, "START", Color.WHITE, false));
        buttons.add(new Button(L3, "L3", Color.WHITE, true));
        buttons.add(new Button(R3, "R3", Color.WHITE, true));
    }

    /** size: 0.8 small … 1.25 large; opacity 0..100. */
    void configure(float size, int opacityPercent) {
        scale = size;
        alpha = Math.max(30, Math.min(255, opacityPercent * 255 / 100));
        requestLayout();
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean visibleNow() { return shown; }

    void setShown(boolean s) {
        if (shown == s) return;
        shown = s;
        if (!s) releaseAll();
        invalidate();
    }

    void releaseAll() {
        fingerOn.clear();
        left.release(); right.release(); dpad.release();
        send();
        invalidate();
    }

    private float dp(float v) { return v * getResources().getDisplayMetrics().density * scale; }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        layoutControls(w, h);
    }

    private void place(int bit, float cx, float cy, float w, float h) {
        for (Button b : buttons) if (b.bit == bit) { b.cx = cx; b.cy = cy; b.w = w; b.h = h; }
    }

    private void layoutControls(int w, int h) {
        if (w == 0 || h == 0) return;
        float edge = dp(22);
        // Left hand: d-pad above the left stick; right hand: face buttons above the right stick.
        float padR = dp(62), stickR = dp(58), face = dp(44);
        dpad.r = padR;
        dpad.cx = edge + padR + dp(8);
        dpad.cy = h - edge - stickR * 2 - dp(24) - padR;
        left.r = stickR;
        left.cx = dpad.cx + padR + dp(14);
        left.cy = h - edge - stickR;
        float fx = w - edge - padR - dp(8), fy = dpad.cy, off = dp(50);
        place(TRIANGLE, fx, fy - off, face, face);
        place(CIRCLE, fx + off, fy, face, face);
        place(CROSS, fx, fy + off, face, face);
        place(SQUARE, fx - off, fy, face, face);
        right.r = stickR;
        right.cx = fx - padR - dp(14);
        right.cy = h - edge - stickR;
        // Shoulders above each hand.
        float sw = dp(64), sh = dp(36), sy = dpad.cy - padR - dp(36) - sh * 1.5f;
        place(L2, edge + sw / 2, sy, sw, sh);
        place(L1, edge + sw / 2, sy + sh + dp(10), sw, sh);
        place(R2, w - edge - sw / 2, sy, sw, sh);
        place(R1, w - edge - sw / 2, sy + sh + dp(10), sw, sh);
        // SELECT / START at the top centre (clear of the sticks on the narrow cover screen),
        // L3 / R3 beside the sticks.
        float bw = dp(70), bh = dp(30), by = edge + bh / 2;
        place(SELECT, w / 2f - bw / 2 - dp(10), by, bw, bh);
        place(START, w / 2f + bw / 2 + dp(10), by, bw, bh);
        float l3 = dp(38);
        place(L3, left.cx + stickR + l3 / 2 + dp(14), h - edge - l3 / 2, l3, l3);
        place(R3, right.cx - stickR - l3 / 2 - dp(14), h - edge - l3 / 2, l3, l3);
    }

    // ------------------------------------------------------------------ touch
    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (!shown) {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && onTouchWhileHidden != null) onTouchWhileHidden.run();
            return shown;   // when shown by that tap, the rest of the gesture arrives here
        }
        int action = e.getActionMasked();
        int idx = e.getActionIndex();
        int id = e.getPointerId(idx);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = e.getX(idx), y = e.getY(idx);
                Pad p = padAt(x, y);
                if (p != null && p.pointer < 0) { p.pointer = id; p.move(x, y); }
                else fingerOn.put(id, buttonAt(x, y, 0));
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int pid = e.getPointerId(i);
                    float x = e.getX(i), y = e.getY(i);
                    Pad p = padOf(pid);
                    if (p != null) { p.move(x, y); continue; }
                    Button now = buttonAt(x, y, 0), was = fingerOn.get(pid);
                    if (now != was) fingerOn.put(pid, now);
                }
                break;
            case MotionEvent.ACTION_POINTER_UP: {
                Pad p = padOf(id);
                if (p != null) p.release();
                fingerOn.remove(id);
                break;
            }
            case MotionEvent.ACTION_UP:        // the last finger: nothing is held any more
            case MotionEvent.ACTION_CANCEL:
                fingerOn.clear();
                left.release(); right.release(); dpad.release();
                break;
        }
        int before = lastButtons;
        send();
        if (lastButtons != before && (lastButtons & ~before) != 0) tick();
        invalidate();
        return true;
    }

    private void tick() {
        if (haptics) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
    }

    private Pad padAt(float x, float y) {
        if (dpad.hit(x, y)) return dpad;
        if (left.hit(x, y)) return left;
        if (right.hit(x, y)) return right;
        return null;
    }

    private Pad padOf(int pointer) {
        if (dpad.pointer == pointer) return dpad;
        if (left.pointer == pointer) return left;
        if (right.pointer == pointer) return right;
        return null;
    }

    private Button buttonAt(float x, float y, float slack) {
        Button best = null;
        float bestD = Float.MAX_VALUE;
        for (Button b : buttons) {
            if (!b.hit(x, y, dp(10))) continue;
            float d = (x - b.cx) * (x - b.cx) + (y - b.cy) * (y - b.cy);
            if (d < bestD) { bestD = d; best = b; }
        }
        return best;
    }

    private void send() {
        int bits = dpad.dirs();
        for (int i = 0; i < fingerOn.size(); i++) { Button b = fingerOn.valueAt(i); if (b != null) bits |= b.bit; }
        int lx = left.axis(left.kx), ly = left.axis(left.ky), rx = right.axis(right.kx), ry = right.axis(right.ky);
        if (bits == lastButtons && lx == lastLx && ly == lastLy && rx == lastRx && ry == lastRy) return;
        lastButtons = bits; lastLx = lx; lastLy = ly; lastRx = rx; lastRy = ry;
        if (listener != null) listener.onPad(bits, lx, ly, rx, ry);
    }

    // ------------------------------------------------------------------ drawing
    @Override
    protected void onDraw(Canvas c) {
        if (!shown) return;
        int pressed = Math.max(lastButtons, 0);
        drawStick(c, left);
        drawStick(c, right);
        drawDpad(c, pressed);
        for (Button b : buttons) drawButton(c, b, (pressed & b.bit) != 0);
    }

    private int a(int color, int al) { return (color & 0x00FFFFFF) | (al << 24); }

    private void drawButton(Canvas c, Button b, boolean down) {
        fill.setColor(a(down ? 0xFFFFFFFF : 0xFF000000, down ? alpha * 2 / 3 : alpha * 2 / 3));
        line.setColor(a(b.color, alpha));
        line.setStrokeWidth(dp(2));
        if (b.round) {
            float r = b.w / 2;
            c.drawCircle(b.cx, b.cy, r, fill);
            c.drawCircle(b.cx, b.cy, r, line);
        } else {
            rect.set(b.cx - b.w / 2, b.cy - b.h / 2, b.cx + b.w / 2, b.cy + b.h / 2);
            c.drawRoundRect(rect, b.h / 2, b.h / 2, fill);
            c.drawRoundRect(rect, b.h / 2, b.h / 2, line);
        }
        text.setColor(a(down ? 0xFF000000 : b.color, Math.min(255, alpha + 60)));
        boolean symbol = b.label.length() == 1;
        text.setTextSize(symbol ? b.h * 0.55f : b.label.length() > 2 ? b.h * 0.38f : b.h * 0.45f);
        Paint.FontMetrics fm = text.getFontMetrics();
        c.drawText(b.label, b.cx, b.cy - (fm.ascent + fm.descent) / 2, text);
    }

    private void drawStick(Canvas c, Pad p) {
        fill.setColor(a(0xFF000000, alpha / 2));
        line.setColor(a(0xFFFFFFFF, alpha * 2 / 3));
        line.setStrokeWidth(dp(2));
        c.drawCircle(p.cx, p.cy, p.r, fill);
        c.drawCircle(p.cx, p.cy, p.r, line);
        fill.setColor(a(p.pointer >= 0 ? 0xFFFFFFFF : 0xFFBBBBBB, alpha));
        c.drawCircle(p.cx + p.kx * p.r * 0.6f, p.cy + p.ky * p.r * 0.6f, p.r * 0.45f, fill);
    }

    private void drawDpad(Canvas c, int pressed) {
        float r = dpad.r, arm = r * 0.33f;
        final int[] bits = { UP, RIGHT, DOWN, LEFT };
        final float[][] dir = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
        for (int i = 0; i < 4; i++) {
            boolean down = (pressed & bits[i]) != 0;
            float cx = dpad.cx + dir[i][0] * r * 0.62f, cy = dpad.cy + dir[i][1] * r * 0.62f;
            rect.set(cx - arm, cy - arm, cx + arm, cy + arm);
            fill.setColor(a(down ? 0xFFFFFFFF : 0xFF000000, alpha * 2 / 3));
            line.setColor(a(0xFFFFFFFF, alpha));
            line.setStrokeWidth(dp(2));
            c.drawRoundRect(rect, dp(8), dp(8), fill);
            c.drawRoundRect(rect, dp(8), dp(8), line);
            // arrow
            text.setColor(a(down ? 0xFF000000 : 0xFFFFFFFF, Math.min(255, alpha + 60)));
            text.setTextSize(arm);
            Paint.FontMetrics fm = text.getFontMetrics();
            c.drawText(new String[] { "▲", "▶", "▼", "◀" }[i], cx, cy - (fm.ascent + fm.descent) / 2, text);
        }
    }
}

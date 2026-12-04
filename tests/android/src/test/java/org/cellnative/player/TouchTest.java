package org.cellnative.player;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
@Config(sdk = 35, manifest = Config.NONE, qualifiers = "w760dp-h480dp-land-xxhdpi")
public class TouchTest {
    int[] last = new int[5];
    int calls;

    static MotionEvent ev(int action, float x, float y) {
        long t = SystemClock.uptimeMillis();
        return MotionEvent.obtain(t, t, action, x, y, 0);
    }
    static MotionEvent ev2(int action, int idx, float[] xs, float[] ys) {
        long t = SystemClock.uptimeMillis();
        int n = xs.length;
        MotionEvent.PointerProperties[] pp = new MotionEvent.PointerProperties[n];
        MotionEvent.PointerCoords[] pc = new MotionEvent.PointerCoords[n];
        for (int i = 0; i < n; i++) {
            pp[i] = new MotionEvent.PointerProperties(); pp[i].id = i; pp[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
            pc[i] = new MotionEvent.PointerCoords(); pc[i].x = xs[i]; pc[i].y = ys[i];
        }
        return MotionEvent.obtain(t, t, action | (idx << MotionEvent.ACTION_POINTER_INDEX_SHIFT), n, pp, pc, 0, 0, 1, 1, 0, 0, 0, 0);
    }

    @Test public void controls() throws Exception {
        TouchControls tc = new TouchControls(RuntimeEnvironment.getApplication(), (b, lx, ly, rx, ry) -> {
            last = new int[] { b, lx, ly, rx, ry }; calls++;
        }, false);
        int W = 1972, H = 1248;
        tc.measure(View.MeasureSpec.makeMeasureSpec(W, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(H, View.MeasureSpec.EXACTLY));
        tc.layout(0, 0, W, H);
        Bitmap bm = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
        tc.draw(new Canvas(bm));
        float d = RuntimeEnvironment.getApplication().getResources().getDisplayMetrics().density;
        // positions as laid out in TouchControls (scale 1)
        float edge = 22 * d, padR = 62 * d, stickR = 58 * d;
        float dpx = edge + padR + 8 * d, dpy = H - edge - stickR * 2 - 24 * d - padR;
        float fx = W - edge - padR - 8 * d, off = 50 * d;
        // Cross
        assertTrue(tc.onTouchEvent(ev(MotionEvent.ACTION_DOWN, fx, dpy + off)));
        assertEquals(TouchControls.CROSS, last[0]);
        // slide to Circle
        tc.onTouchEvent(ev(MotionEvent.ACTION_MOVE, fx + off, dpy));
        assertEquals(TouchControls.CIRCLE, last[0]);
        tc.onTouchEvent(ev(MotionEvent.ACTION_UP, fx + off, dpy));
        assertEquals(0, last[0]);
        // d-pad up-left diagonal plus second finger on Triangle
        tc.onTouchEvent(ev2(MotionEvent.ACTION_DOWN, 0, new float[] { dpx - padR * .6f }, new float[] { dpy - padR * .6f }));
        assertEquals(TouchControls.UP | TouchControls.LEFT, last[0]);
        tc.onTouchEvent(ev2(MotionEvent.ACTION_POINTER_DOWN, 1, new float[] { dpx - padR * .6f, fx }, new float[] { dpy - padR * .6f, dpy - off }));
        assertEquals(TouchControls.UP | TouchControls.LEFT | TouchControls.TRIANGLE, last[0]);
        tc.onTouchEvent(ev2(MotionEvent.ACTION_POINTER_UP, 0, new float[] { dpx, fx }, new float[] { dpy, dpy - off }));
        assertEquals(TouchControls.TRIANGLE, last[0]);
        tc.onTouchEvent(ev2(MotionEvent.ACTION_UP, 0, new float[] { fx }, new float[] { dpy - off }));
        assertEquals(0, last[0]);
        // left stick full right
        float lsx = dpx + padR + 14 * d, lsy = H - edge - stickR;
        tc.onTouchEvent(ev(MotionEvent.ACTION_DOWN, lsx, lsy));
        tc.onTouchEvent(ev(MotionEvent.ACTION_MOVE, lsx + stickR * 2, lsy));
        assertEquals(255, last[1]); assertEquals(128, last[2]);
        tc.onTouchEvent(ev(MotionEvent.ACTION_UP, lsx + stickR * 2, lsy));
        assertEquals(128, last[1]);
        // START
        tc.onTouchEvent(ev(MotionEvent.ACTION_DOWN, W / 2f + 45 * d, edge + 15 * d));
        assertEquals(TouchControls.START, last[0]);
        tc.onTouchEvent(ev(MotionEvent.ACTION_UP, W / 2f + 45 * d, edge + 15 * d));
        // hidden: touch not consumed, callback restores
        final boolean[] asked = { false };
        tc.setShown(false);
        tc.onTouchWhileHidden = () -> asked[0] = true;
        assertFalse(tc.onTouchEvent(ev(MotionEvent.ACTION_DOWN, fx, dpy)));
        assertTrue(asked[0]);
        java.io.FileOutputStream o = new java.io.FileOutputStream("/tmp/touch.png");
        bm.compress(Bitmap.CompressFormat.PNG, 100, o); o.close();
    }
}

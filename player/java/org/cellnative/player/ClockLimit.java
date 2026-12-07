package org.cellnative.player;

import android.content.Context;
import android.os.Handler;
import android.os.HandlerThread;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.lang.reflect.Method;

/**
 * Heat test (docs/heat.md): a limit on how fast the phone may clock its CPU and its GPU while a
 * game runs, through the performance service Samsung phones carry.
 *
 * A Galaxy phone has Samsung's "Galaxy Performance SDK" in its own system files
 * (/system/framework/perfsdk.jar, with the perfsdkserver daemon behind it), and an app may
 * load it from there, which is how Samsung's own sample for the SDK does it. Nothing of the
 * SDK is in this app: its classes are looked up by name when a game asks for a limit, and a
 * phone without them says so in the game's log and runs as before.
 *
 * Off unless the game's Extra settings or CellNative/settings/<ID>.txt hold one of:
 *
 *   CELLNATIVE_SPERF_CPU_MAX=2    the CPU's highest clock: one of the service's levels, 0 to 4
 *   CELLNATIVE_SPERF_GPU_MAX=2    the same for the GPU
 *   CELLNATIVE_SPERF_MS=4000      how long one request lasts. It is made again at half that
 *                                 time, so a limit ends by itself soon after the game does.
 *                                 0: one request with no end.
 *   CELLNATIVE_SPERF_PROBE=1      first ask for each CPU level in turn, 2.5 s each, and log the
 *                                 clock limits the cores show then: what a level means in MHz
 *                                 is the phone's business and is not documented
 *
 * Every request's answer and the limits the cores show a second later go to the game's log
 * ("[clock-limit]"); the [heat] lines there show the limits every 15 s.
 */
final class ClockLimit {
    interface Log { void line(String s); }

    private static final String JAR = "/system/framework/perfsdk.jar";
    private static final String PKG = "com.samsung.sdk.sperf.";

    private final Context ctx;
    private final Log log;
    private final int cpu, gpu, ms;
    private final boolean probe;
    private final Handler h;
    private Class<?> paramsClass;
    private Object manager;
    private Method add, start, stop;
    private int typeCpuMax, typeGpuMax;
    private int lastAdd = Integer.MIN_VALUE, lastStart = Integer.MIN_VALUE, requests;
    private volatile boolean ended;

    /** Null when no setting asks for a limit. */
    static ClockLimit begin(Context ctx, String cpu, String gpu, String ms, String probe, Log log) {
        final int c = number(cpu, -1), g = number(gpu, -1);
        final boolean p = "1".equals(probe);
        if (c < 0 && g < 0 && !p) return null;
        ClockLimit l = new ClockLimit(ctx, c, g, Math.max(0, number(ms, 4000)), p, log);
        l.h.postDelayed(l::open, 3000);          // the game's log is there by then
        return l;
    }

    private ClockLimit(Context ctx, int cpu, int gpu, int ms, boolean probe, Log log) {
        this.ctx = ctx.getApplicationContext();
        this.cpu = cpu; this.gpu = gpu; this.ms = ms; this.probe = probe; this.log = log;
        HandlerThread t = new HandlerThread("clock-limit");     // the SDK talks to its daemon over a socket
        t.start();
        h = new Handler(t.getLooper());
    }

    /** The game is closing: give the clocks back. */
    void end() {
        ended = true;
        h.post(() -> {
            try { if (manager != null) stop.invoke(manager); } catch (Throwable ignored) { }
            h.getLooper().quitSafely();
        });
    }

    private void open() {
        if (ended) return;
        try {
            if (!new File(JAR).exists()) {
                log.line("[clock-limit] this phone has no " + JAR + ": no clock limit (CELLNATIVE_SPERF_*)");
                return;
            }
            ClassLoader cl = new dalvik.system.PathClassLoader(JAR, ClassLoader.getSystemClassLoader());
            Class<?> sperf = cl.loadClass(PKG + "SPerf");
            sperf.getMethod("setDebugModeEnabled", boolean.class).invoke(null, true);   // its own lines go to logcat
            Object ok = sperf.getMethod("initialize", Context.class).invoke(null, ctx);
            Object version = sperf.getMethod("getVersionName").invoke(null);
            Class<?> managerClass = cl.loadClass(PKG + "PerformanceManager");
            paramsClass = cl.loadClass(PKG + "CustomParams");
            Method getInstance = managerClass.getMethod("getInstance");
            for (int i = 0; i < 30 && manager == null; i++) {       // the SDK connects on a thread of its own
                manager = getInstance.invoke(null);
                if (manager == null) Thread.sleep(100);
            }
            if (manager == null) {
                log.line("[clock-limit] the phone's performance service gave no manager (initialize said " + ok
                        + ", version " + version + "): no clock limit");
                return;
            }
            add = paramsClass.getMethod("add", int.class, int.class, int.class);
            start = managerClass.getMethod("start", paramsClass);
            stop = managerClass.getMethod("stop");
            typeCpuMax = paramsClass.getField("TYPE_CPU_MAX").getInt(null);
            typeGpuMax = paramsClass.getField("TYPE_GPU_MAX").getInt(null);
            log.line("[clock-limit] Samsung performance service " + version + " (initialize said " + ok
                    + "); clock limits before any request: " + limits());
            if (probe) probe(0); else request();
        } catch (Throwable t) {
            log.line("[clock-limit] not available: " + why(t));
        }
    }

    /** Each CPU level in turn, to see what it does to the cores' limits. */
    private void probe(final int level) {
        if (ended) return;
        try {
            if (level > 4) {
                stop.invoke(manager);
                if (cpu >= 0 || gpu >= 0) h.postDelayed(this::request, 1000);
                else log.line("[clock-limit] probe done; no level is set (CELLNATIVE_SPERF_CPU_MAX, CELLNATIVE_SPERF_GPU_MAX)");
                return;
            }
            Object p = paramsClass.getDeclaredConstructor().newInstance();
            final Object a = add.invoke(p, typeCpuMax, level, 3000);
            final Object s = start.invoke(manager, p);
            h.postDelayed(() -> {
                log.line("[clock-limit] probe: CPU level " + level + " (add " + a + ", start " + s
                        + "; 0 is accepted), 2.5 s later: " + limits());
                probe(level + 1);
            }, 2500);
        } catch (Throwable t) {
            log.line("[clock-limit] probe of CPU level " + level + " failed: " + why(t));
        }
    }

    /** Ask for the limits; again at half the time a request lasts. */
    private void request() {
        if (ended) return;
        try {
            Object p = paramsClass.getDeclaredConstructor().newInstance();
            int a = 0;
            if (cpu >= 0) a |= (Integer) add.invoke(p, typeCpuMax, cpu, ms);
            if (gpu >= 0) a |= (Integer) add.invoke(p, typeGpuMax, gpu, ms);
            final int added = a, started = (Integer) start.invoke(manager, p);
            requests++;
            if (added != lastAdd || started != lastStart) { // the first one, and whenever the service changes its mind
                lastAdd = added;
                lastStart = started;
                final int n = requests;
                h.postDelayed(() -> log.line("[clock-limit] request " + n + ": "
                        + (cpu >= 0 ? "CPU level " + cpu + " " : "") + (gpu >= 0 ? "GPU level " + gpu + " " : "")
                        + "for " + (ms > 0 ? ms + " ms, asked again every " + Math.max(250, ms / 2) + " ms" : "as long as the game runs")
                        + ": add " + added + ", start " + started
                        + " (0 is accepted); a second later: " + limits()), 1000);
            }
        } catch (Throwable t) {
            if (lastStart != Integer.MAX_VALUE) log.line("[clock-limit] request failed: " + why(t));
            lastStart = Integer.MAX_VALUE;
        }
        if (ms > 0) h.postDelayed(this::request, Math.max(250, ms / 2));
    }

    /** The clock limit each group of cores has now, and the GPU's where an app may read it. */
    private static String limits() {
        StringBuilder b = new StringBuilder();
        File[] groups = new File("/sys/devices/system/cpu/cpufreq").listFiles();
        if (groups != null) {
            java.util.Arrays.sort(groups);
            for (File g : groups) {
                if (!g.getName().startsWith("policy")) continue;
                long now = read(new File(g, "scaling_max_freq")), full = read(new File(g, "cpuinfo_max_freq"));
                if (now <= 0 || full <= 0) continue;
                if (b.length() > 0) b.append(", ");
                b.append("cores from ").append(g.getName().substring(6)).append(' ').append(now / 1000)
                        .append(" of ").append(full / 1000).append(" MHz");
            }
        }
        long gpuNow = read(new File("/sys/class/kgsl/kgsl-3d0/max_gpuclk"));
        if (gpuNow > 0) b.append(b.length() > 0 ? ", " : "").append("GPU ").append(gpuNow / 1000000).append(" MHz");
        return b.length() > 0 ? b.toString() : "not readable";
    }

    private static long read(File f) {
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            return Long.parseLong(r.readLine().trim());
        } catch (Throwable t) {
            return -1;
        }
    }

    private static int number(String s, int otherwise) {
        try { return s == null ? otherwise : Integer.parseInt(s.trim()); } catch (NumberFormatException e) { return otherwise; }
    }

    private static String why(Throwable t) {
        while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
        return t.toString();
    }
}

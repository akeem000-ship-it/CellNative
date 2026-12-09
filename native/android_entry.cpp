/*
 * CellNative - Android entry point for a recompiled PS3 title.
 *
 * SDLActivity loads libSDL2.so and libmain.so, then calls SDL_main on its own
 * thread with the arguments GameActivity.getArguments() returns:
 *
 *   argv[1]  the decrypted PPU ELF the lift was made from
 *   argv[2]  the guest filesystem root: a writable folder in the app's private
 *            storage. Saves and caches are written there; the game's own
 *            files are overlaid on it from the APKs (apkfs.cpp)
 *   argv[3]  the log file
 *   argv[4]  APK files holding game data (base and splits), ':'-separated, or ""
 *   argv[5]  other game data sources for apkfs.cpp, one per line:
 *            "dir:<game folder>" or "iso:<image>[|<disc key>]"
 *   argv[6]  settings from the app, "NAME=value" per line, set as environment
 *            variables before the game starts (PS3_LANG, PS3_MUTE,
 *            PS3RECOMP_FPS_CAP, PS3RECOMP_VK_FPS, ...)
 *
 * The template's main.cpp is compiled with main renamed to cellnative_port_main
 * (see cellnative.cmake), so the boot path is exactly the desktop one.
 */
#include <android/log.h>
#include <jni.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sched.h>
#include <linux/sched.h>
#include <linux/sched/types.h>
#include <sys/syscall.h>
#include <unwind.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <dirent.h>
#include <time.h>
#include <map>
#include <set>
#include <vector>
#include <algorithm>

int cellnative_port_main(int argc, char** argv);
extern "C" int cellnative_apkfs_init(const char* root, const char* apk_list, char* msg, size_t msgcap);
extern "C" int cellnative_vfs_init(const char* root, const char* sources, char* msg, size_t msgcap);

static const char* kTag = "CellNative";

/* Live numbers for the app's performance overlay, from the Vulkan backend's
 * once-a-second "[RSX FPS] display=.. guest=.. avg_ms=.. p95_ms=.." line. */
static volatile float s_fps_display = -1.f, s_fps_guest = -1.f, s_ms_avg = -1.f, s_ms_p95 = -1.f,
                      s_ms_gpu_wait = -1.f;

static void note_line(const char* line)
{
    if (strncmp(line, "[RSX FPS]", 9) != 0) return;
    float d, g, a, p;
    if (sscanf(line, "[RSX FPS] display=%f guest=%f avg_ms=%f p95_ms=%f", &d, &g, &a, &p) == 4) {
        s_fps_display = d; s_fps_guest = g; s_ms_avg = a; s_ms_p95 = p;
        /* gpu_wait_ms: time per frame the CPU side waited on the GPU or the display */
        const char* w = strstr(line, "gpu_wait_ms=");
        float gw;
        if (w && sscanf(w, "gpu_wait_ms=%f", &gw) == 1) s_ms_gpu_wait = gw;
    }
}

/* In the Vulkan backend of packs made by CellNative 0.6.7+; weak so older runtimes still link. */
extern "C" void ps3recomp_vk_set_fps_cap(double fps) __attribute__((weak));

/* GameActivity.nativeSetFpsCap(fps): change the frame-rate cap while playing (0 = off).
 * Returns false if this game's runtime predates the live cap. */
extern "C" JNIEXPORT jboolean JNICALL
Java_org_cellnative_player_GameActivity_nativeSetFpsCap(JNIEnv*, jclass, jfloat fps)
{
    if (!ps3recomp_vk_set_fps_cap) return JNI_FALSE;
    ps3recomp_vk_set_fps_cap((double)fps);
    printf("[cellnative] frame-rate cap now %s\n", fps >= 1.f ? std::to_string((int)fps).c_str() : "off");
    return JNI_TRUE;
}

/* In the draw engine of packs made by CellNative 0.6.28+. */
extern "C" void rsx_draw_engine_capture_frame(const char* dir) __attribute__((weak));

/* GameActivity.nativeCaptureFrame(dir): write the next frame pass by pass (images of every
 * render target, passes.txt, draws.txt, then done.txt) into dir, for a graphics bug report.
 * False if this game's runtime predates it. */
extern "C" JNIEXPORT jboolean JNICALL
Java_org_cellnative_player_GameActivity_nativeCaptureFrame(JNIEnv* env, jclass, jstring jdir)
{
    if (!rsx_draw_engine_capture_frame || !jdir) return JNI_FALSE;
    const char* dir = env->GetStringUTFChars(jdir, NULL);
    if (!dir) return JNI_FALSE;
    rsx_draw_engine_capture_frame(dir);
    printf("[cellnative] graphics capture of the next frame into %s\n", dir);
    env->ReleaseStringUTFChars(jdir, dir);
    return JNI_TRUE;
}

extern "C" void ps3recomp_touch_pad_set(unsigned buttons, unsigned lx, unsigned ly,
                                        unsigned rx, unsigned ry) __attribute__((weak));

/* ---- unattended runs (docs/unattended-runs.md) -------------------------------------
 * The on-screen controls' input, recorded to a file and played back, so that two runs of a
 * test get the same input with nobody at the phone; a run that ends itself, and one that
 * ends itself when the phone gets too hot. All off unless a setting asks for them:
 *   CELLNATIVE_INPUT_RECORD=<name>   write every pad change to CellNative/input/<name>.pad
 *   CELLNATIVE_INPUT_REPLAY=<name>   play that file back on port 0
 *   CELLNATIVE_INPUT_CLOCK=frames    replay by the game's flip count instead of milliseconds
 *   CELLNATIVE_RUN_SECONDS=<n>       end the game cleanly n s after the process started
 *   CELLNATIVE_ABORT_LEVEL=<n>, CELLNATIVE_ABORT_LEVEL_SECONDS=<s> (10), CELLNATIVE_ABORT_HEADROOM=<f>
 *   CELLNATIVE_SAVE_SNAPSHOT=<name>  start every run from the same save (see save_snapshot)
 * Only the on-screen controls pass through here: a Bluetooth pad or a keyboard is merged in
 * the runtime (cellPad.c) and is neither recorded nor overridden.
 * Time 0 of a recording is the game's first flip (the runtime reports each of the game's own
 * flips through ps3recomp_game_flip), so a replay lines up with the game, not with how long the
 * pack took to load: the renderer presents from 0.1 s after the start, long before the game's
 * first frame (run62: its flips began about 20 s later). Each line also carries the flip count. */
static struct timespec s_run_t0;                     /* process start (SDL_main) */
static volatile long long s_first_frame_ns = 0;      /* CLOCK_MONOTONIC of the game's first flip */
static volatile unsigned s_frames;                   /* the game's flips so far */
static pthread_mutex_t s_in_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE* s_rec;                                  /* recording, or NULL */
static unsigned s_rec_last[5] = { 0, 128, 128, 128, 128 };
static long long s_rec_last_ms = -100000;
static int s_rep_on;                                 /* a replay is running */
static unsigned s_rep_state[5] = { 0, 128, 128, 128, 128 };
static int s_person_held;                            /* a person holds the on-screen controls */
static unsigned s_takeovers;

static long long mono_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static long long ms_since_first_frame(void)
{
    const long long f = s_first_frame_ns;
    return f ? (mono_ns() - f) / 1000000LL : -1;
}

static void pad_apply(const unsigned v[5])
{
    if (ps3recomp_touch_pad_set) ps3recomp_touch_pad_set(v[0], v[1], v[2], v[3], v[4]);
}

/* Under s_in_mu. */
static void rec_write(const unsigned v[5], long long ms)
{
    if (!s_rec) return;
    fprintf(s_rec, "%lld %u %u %u %u %u %u\n", ms, v[0], v[1], v[2], v[3], v[4], s_frames);
    memcpy(s_rec_last, v, sizeof s_rec_last);
    s_rec_last_ms = ms;
}

/* The end of a run (self-exit, a hot abort, the game's own exit): close the recording and say
 * how far a replay got. Safe to call more than once. */
static void input_finish(void)
{
    pthread_mutex_lock(&s_in_mu);
    if (s_rec) {
        const long long ms = ms_since_first_frame();
        rec_write(s_rec_last, ms);
        fprintf(s_rec, "# end %lld\n", ms);
        fclose(s_rec);
        s_rec = NULL;
        printf("[input] recording closed at %lld ms\n", ms);
    }
    if (s_rep_on) {
        printf("[input] replay stopped at %lld ms before its script ended: this run did not complete it\n",
               ms_since_first_frame());
        s_rep_on = 0;
    }
    if (s_takeovers) { printf("[input] a person took over the controls %u times during the replay\n", s_takeovers); s_takeovers = 0; }
    pthread_mutex_unlock(&s_in_mu);
    fflush(stdout);
}

static bool pad_held(unsigned b, unsigned lx, unsigned ly, unsigned rx, unsigned ry)
{
    /* off centre as cellPad.c counts it (pad_touch_axis) */
    auto off = [](unsigned a) { return a < 112 || a > 144; };
    return b || off(lx) || off(ly) || off(rx) || off(ry);
}

/* GameActivity.nativeSetPad(): the on-screen controls, as PS3 pad port 0 (CELL_PAD_CTRL_*
 * buttons, sticks 0..255 with 128 centred). False if the runtime predates touch input. */
extern "C" JNIEXPORT jboolean JNICALL
Java_org_cellnative_player_GameActivity_nativeSetPad(JNIEnv*, jclass, jint buttons,
                                                     jint lx, jint ly, jint rx, jint ry)
{
    if (!ps3recomp_touch_pad_set) return JNI_FALSE;
    const unsigned v[5] = { (unsigned)buttons, (unsigned)lx, (unsigned)ly, (unsigned)rx, (unsigned)ry };
    pthread_mutex_lock(&s_in_mu);
    if (s_rep_on) {
        /* A person wins for as long as they hold something; the replay's state comes back when
         * they let go. A run a person touched is not a clean run, and the log says so. */
        if (pad_held(v[0], v[1], v[2], v[3], v[4])) {
            if (!s_person_held) {
                s_takeovers++;
                printf("[input] a person took over the controls at %lld ms\n", ms_since_first_frame());
            }
            s_person_held = 1;
            pad_apply(v);
        } else {
            if (s_person_held) printf("[input] the person let go at %lld ms; the replay goes on\n", ms_since_first_frame());
            s_person_held = 0;
            pad_apply(s_rep_state);
        }
    } else {
        pad_apply(v);
        if (s_rec) rec_write(v, ms_since_first_frame());
    }
    pthread_mutex_unlock(&s_in_mu);
    return JNI_TRUE;
}

/* Called by the runtime (cellGcmSys.c) at each of the game's own flip requests, on the game's
 * thread; the walker's flips are not counted. */
extern "C" __attribute__((visibility("default"))) void ps3recomp_game_flip(void)
{
    if (!s_first_frame_ns) {
        s_first_frame_ns = mono_ns();
        printf("[run] the game's first flip %lld ms after the start\n",
               (s_first_frame_ns - ((long long)s_run_t0.tv_sec * 1000000000LL + s_run_t0.tv_nsec)) / 1000000LL);
    }
    __atomic_add_fetch(&s_frames, 1u, __ATOMIC_RELAXED);
}

struct PadEvent { long long t; unsigned v[5]; };

static void* input_thread(void* arg)
{
    std::vector<PadEvent>* ev = (std::vector<PadEvent>*)arg;
    prctl(PR_SET_NAME, "cn input", 0, 0, 0);
    const char* ck = getenv("CELLNATIVE_INPUT_CLOCK");
    const bool by_frames = ck && strcmp(ck, "frames") == 0;
    size_t i = 0;
    while (!s_first_frame_ns) usleep(20000);
    for (;;) {
        pthread_mutex_lock(&s_in_mu);
        const bool rec = s_rec != NULL, rep = s_rep_on != 0;
        if (rec) {
            /* a keepalive line a second, so a missing tail shows */
            const long long ms = ms_since_first_frame();
            if (ms - s_rec_last_ms >= 1000) { const unsigned v[5] = { s_rec_last[0], s_rec_last[1], s_rec_last[2], s_rec_last[3], s_rec_last[4] }; rec_write(v, ms); fflush(s_rec); }
        }
        if (rep && ev) {
            const long long now = by_frames ? (long long)s_frames : ms_since_first_frame();
            while (i < ev->size() && (*ev)[i].t <= now) {
                memcpy(s_rep_state, (*ev)[i].v, sizeof s_rep_state);
                if (!s_person_held) pad_apply(s_rep_state);
                i++;
            }
            if (i >= ev->size()) {
                const unsigned rest[5] = { 0, 128, 128, 128, 128 };
                memcpy(s_rep_state, rest, sizeof s_rep_state);
                if (!s_person_held) pad_apply(s_rep_state);
                s_rep_on = 0;
                printf("[input] replay finished at %lld ms (flip %u)\n", ms_since_first_frame(), s_frames);
                fflush(stdout);
            }
        }
        const bool more = s_rec != NULL || s_rep_on;
        pthread_mutex_unlock(&s_in_mu);
        if (!more) break;
        usleep(rep ? 1000 : 200000);
    }
    delete ev;
    return NULL;
}

static bool input_name_ok(const char* n)
{
    if (!n || !*n || strlen(n) > 64) return false;
    for (const char* c = n; *c; c++)
        if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.') || (c == n && *c == '.')) return false;
    return true;
}

static void start_input(const char* game_id)
{
    const char* rec = getenv("CELLNATIVE_INPUT_RECORD");
    const char* rep = getenv("CELLNATIVE_INPUT_REPLAY");
    if (!rec && !rep) return;
    if (rec && rep) { printf("[input] both RECORD and REPLAY set: neither is done\n"); return; }
    const char* name = rec ? rec : rep;
    if (!input_name_ok(name)) { printf("[input] '%s' is not a usable name (letters, digits, - _ .)\n", name); return; }
    const std::string dir = "/storage/emulated/0/CellNative/input";
    const std::string path = dir + "/" + name + ".pad";
    std::vector<PadEvent>* ev = NULL;
    if (rec) {
        mkdir("/storage/emulated/0/CellNative", 0770);
        mkdir(dir.c_str(), 0770);
        FILE* f = fopen(path.c_str(), "w");
        if (!f) { printf("[input] cannot write %s: %s\n", path.c_str(), strerror(errno)); return; }
        fprintf(f, "# cellnative pad 1\n# game %s\n# ms buttons lx ly rx ry flip (from the game's first flip)\n", game_id);
        s_rec = f;
        printf("[input] recording the on-screen controls into %s\n", path.c_str());
    } else {
        FILE* f = fopen(path.c_str(), "r");
        if (!f) { printf("[input] cannot read %s: %s; no replay\n", path.c_str(), strerror(errno)); return; }
        const char* ck = getenv("CELLNATIVE_INPUT_CLOCK");
        const bool by_frames = ck && strcmp(ck, "frames") == 0;
        ev = new std::vector<PadEvent>();
        char line[256];
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#') continue;
            long long ms; unsigned b, lx, ly, rx, ry, fr = 0;
            const int n = sscanf(line, "%lld %u %u %u %u %u %u", &ms, &b, &lx, &ly, &rx, &ry, &fr);
            if (n < 6 || (by_frames && n < 7)) continue;
            PadEvent e = { by_frames ? (long long)fr : ms, { b, lx, ly, rx, ry } };
            ev->push_back(e);
        }
        fclose(f);
        if (ev->empty()) { printf("[input] %s has no events; no replay\n", path.c_str()); delete ev; return; }
        std::stable_sort(ev->begin(), ev->end(), [](const PadEvent& a, const PadEvent& b) { return a.t < b.t; });
        s_rep_on = 1;
        printf("[input] replay %s: %zu events, %lld %s\n", name, ev->size(), ev->back().t, by_frames ? "frames" : "ms");
    }
    pthread_t t;
    if (pthread_create(&t, NULL, input_thread, ev) == 0) pthread_detach(t);
    else { printf("[input] no thread: %s\n", strerror(errno)); delete ev; s_rep_on = 0; }
}

/* GameActivity.nativeStats(): {display fps, game fps, average ms, p95 ms, GPU wait ms},
 * -1 until known. (Packs before 0.6.27 return the first four.) */
extern "C" JNIEXPORT jfloatArray JNICALL
Java_org_cellnative_player_GameActivity_nativeStats(JNIEnv* env, jclass)
{
    jfloatArray out = env->NewFloatArray(5);
    if (out) {
        const jfloat v[5] = { s_fps_display, s_fps_guest, s_ms_avg, s_ms_p95, s_ms_gpu_wait };
        env->SetFloatArrayRegion(out, 0, 5, v);
    }
    return out;
}
static FILE* s_log_file;
static volatile int s_pump_done;

/* stdout and stderr go nowhere on Android. Both are pointed at a pipe; this
 * thread copies each line to logcat and to the log file the player shows. */
static void* log_pump(void* arg)
{
    const int fd = (int)(intptr_t)arg;
    char buf[4096];
    size_t used = 0;
    for (;;) {
        const ssize_t n = read(fd, buf + used, sizeof buf - 1 - used);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        used += (size_t)n;
        buf[used] = 0;
        char* start = buf;
        char* nl;
        while ((nl = strchr(start, '\n')) != NULL) {
            *nl = 0;
            note_line(start);
            __android_log_write(ANDROID_LOG_INFO, kTag, start);
            if (s_log_file) { fputs(start, s_log_file); fputc('\n', s_log_file); fflush(s_log_file); }
            start = nl + 1;
        }
        used = (size_t)(buf + used - start);
        memmove(buf, start, used);
        if (used == sizeof buf - 1) {           /* one over-long line: flush it as is */
            __android_log_write(ANDROID_LOG_INFO, kTag, buf);
            used = 0;
        }
    }
    if (used) {
        buf[used] = 0;
        __android_log_write(ANDROID_LOG_INFO, kTag, buf);
        if (s_log_file) fputs(buf, s_log_file);
    }
    if (s_log_file) fflush(s_log_file);
    s_pump_done = 1;
    return NULL;
}


/* ---------------------------------------------------------------------------
 * Direct log lines: written straight to the log file and logcat with write(),
 * never through stdio, so they land even when stdio is buffered, locked or the
 * process is about to die. Safe enough to use from a crash handler.
 * -------------------------------------------------------------------------*/
static int s_log_fd = -1;

static void direct(const char* fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    __android_log_write(ANDROID_LOG_WARN, kTag, line);
    line[n++] = '\n';
    if (s_log_fd >= 0) (void)!write(s_log_fd, line, (size_t)n);
}

static const char* thread_name(char* buf)
{
    buf[0] = 0;
    prctl(PR_GET_NAME, buf, 0, 0, 0);
    return buf[0] ? buf : "?";
}

/* ---------------------------------------------------------------------------
 * Crash report: signal, address, thread, and a backtrace as offsets into each
 * library. libmain.so ships stripped; the converter keeps the unstripped copy
 * of the same build, which turns these offsets back into function names.
 * -------------------------------------------------------------------------*/
struct bt_state { int depth; };

static _Unwind_Reason_Code bt_step(struct _Unwind_Context* uc, void* arg)
{
    bt_state* st = (bt_state*)arg;
    uintptr_t pc = _Unwind_GetIP(uc);
    if (!pc) return _URC_END_OF_STACK;
    Dl_info di;
    if (dladdr((void*)pc, &di) && di.dli_fname) {
        const char* lib = strrchr(di.dli_fname, '/');
        direct("[crash]   #%02d %s+0x%zx%s%s", st->depth, lib ? lib + 1 : di.dli_fname,
               (size_t)(pc - (uintptr_t)di.dli_fbase),
               di.dli_sname ? "  " : "", di.dli_sname ? di.dli_sname : "");
    } else {
        direct("[crash]   #%02d 0x%zx", st->depth, (size_t)pc);
    }
    return ++st->depth < 40 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

static struct sigaction s_prev_action[32];

extern "C" int ps3recomp_crash_guest_state(uintptr_t host_fault, char* line1, char* line2,
                                           size_t cap) __attribute__((weak));

static void on_crash(int sig, siginfo_t* si, void* uctx)
{
    char tn[32];
    direct("[crash] signal %d (%s) at address %p on thread '%s' (tid %d)", sig, strsignal(sig),
           si ? si->si_addr : NULL, thread_name(tn), gettid());
    Dl_info self;
    if (dladdr((void*)&on_crash, &self)) direct("[crash] libmain.so loaded at %p", self.dli_fbase);
#if defined(__aarch64__)
    if (uctx) {
        const ucontext_t* uc = (const ucontext_t*)uctx;
        uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc, lr = (uintptr_t)uc->uc_mcontext.regs[30];
        Dl_info di;
        if (dladdr((void*)pc, &di) && di.dli_fname)
            direct("[crash] pc %s+0x%zx", strrchr(di.dli_fname, '/') ? strrchr(di.dli_fname, '/') + 1 : di.dli_fname,
                   (size_t)(pc - (uintptr_t)di.dli_fbase));
        if (dladdr((void*)lr, &di) && di.dli_fname)
            direct("[crash] lr %s+0x%zx", strrchr(di.dli_fname, '/') ? strrchr(di.dli_fname, '/') + 1 : di.dli_fname,
                   (size_t)(lr - (uintptr_t)di.dli_fbase));
    }
#endif
    /* The guest side, when the crash was on a PPU thread: which object the lifted code
     * was working on (the runtime formats it; absent in older runtimes). */
    if (ps3recomp_crash_guest_state) {
        char g1[400], g2[400];
        if (ps3recomp_crash_guest_state((uintptr_t)(si ? si->si_addr : NULL), g1, g2, sizeof g1)) {
            direct("[crash] guest %s", g1);
            if (g2[0]) direct("[crash] guest %s", g2);
        }
    }
    direct("[crash] backtrace:");
    bt_state st = { 0 };
    _Unwind_Backtrace(bt_step, &st);
    /* Best effort: get out what the run printed into the 64 KB stdio buffer
     * before the crash. Not async-signal-safe (the crashing thread may hold
     * the stdout lock), so an alarm ends a stuck flush after 2 s. */
    alarm(2);
    fflush(stdout);
    fflush(stderr);
    for (int i = 0; i < 20; i++) usleep(10 * 1000);    /* let the pump write it */
    direct("[crash] (lines printed before the crash appear above or below this report)");
    /* Hand the signal on (the runtime's own handlers, then Android's crash reporter). */
    sigaction(sig, &s_prev_action[sig], NULL);
    raise(sig);
}

static void install_crash_report(void)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP };
    static char alt[64 * 1024];
    stack_t ss = {};
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    sigaltstack(&ss, NULL);
    for (int s : sigs) {
        struct sigaction sa = {};
        sa.sa_sigaction = on_crash;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        sigaction(s, &sa, &s_prev_action[s]);
    }
}

/* ---------------------------------------------------------------------------
 * exit(): every exit() inside libmain.so lands here first (linked with
 * --wrap=exit). It records the request directly, arms a watchdog in case the
 * exit handlers hang, then runs them as usual; leave_quietly() is the last.
 * -------------------------------------------------------------------------*/
extern "C" void __real_exit(int);
static volatile int s_exit_code;
static void pgo_write_at_exit(void);     /* counting builds: save the play data (below) */

static void* exit_watchdog(void*)
{
    sleep(3);
    direct("[cellnative] exit handlers still running after 3 s: hung; closing the game");
    _exit(s_exit_code);
    return NULL;
}

extern "C" __attribute__((visibility("default"))) void __wrap_exit(int code)
{
    char tn[32];
    s_exit_code = code;
    direct("[cellnative] exit(%d) requested on thread '%s'", code, thread_name(tn));
    pgo_write_at_exit();
    pthread_t t;
    if (pthread_create(&t, NULL, exit_watchdog, NULL) == 0) pthread_detach(t);
    __real_exit(code);
}

/* ---------------------------------------------------------------------------
 * _exit(): the runtime and test harnesses end the process with _exit straight
 * after printing (a verdict, a fatal error). The text is in the pipe at that
 * point but the pump thread has not written it to the log yet, so every
 * _exit inside libmain.so (--wrap=_exit) drains the pipe first.
 * -------------------------------------------------------------------------*/
extern "C" void __real__exit(int);

static void drain_log(void)
{
    static int drained;
    if (__atomic_exchange_n(&drained, 1, __ATOMIC_ACQ_REL)) return;
    fflush(stdout);
    fflush(stderr);
    close(STDOUT_FILENO);               /* the pump reads to EOF once both write ends close */
    close(STDERR_FILENO);
    for (int i = 0; i < 100 && !s_pump_done; i++) usleep(10 * 1000);   /* at most 1 s */
}

extern "C" __attribute__((visibility("default"))) void __wrap__exit(int code)
{
    pgo_write_at_exit();
    drain_log();
    __real__exit(code);
}

static void redirect_output(const char* log_path)
{
    if (log_path && *log_path) s_log_file = fopen(log_path, "w");
    if (s_log_file) {
        s_log_fd = fileno(s_log_file);
        /* the pump's lines and direct() lines share the file: append both */
        fcntl(s_log_fd, F_SETFL, fcntl(s_log_fd, F_GETFL) | O_APPEND);
    }
    int fds[2];
    if (pipe(fds) != 0) return;
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    pthread_t t;
    pthread_create(&t, NULL, log_pump, (void*)(intptr_t)fds[0]);
    pthread_detach(t);
}

/*
 * A title ends with sys_process_exit -> exit(). On Android a plain exit() then
 * runs every C++ static destructor while SDL's Java side, the Vulkan swapchain
 * and the runtime's own threads are still live, which crashes the process (the
 * "app stopped" dialog) and cuts off the end of the log.
 *
 * This handler is registered first, so it runs last: after the runtime's own
 * atexit work (its stdio flush, a harness verdict). It drains the log, then
 * leaves with _exit, skipping the destructors. GameActivity runs in its own
 * process (":game"), so this ends the game and returns to the launcher.
 */
static void leave_quietly(void)
{
    direct("[cellnative] exit handlers done; game closed with status %d", s_exit_code);
    _exit(s_exit_code);                 /* -> __wrap__exit: drains the log first */
}

/* ---- ADPF performance hints ---------------------------------------------------------
 * Android's governor sets CPU clocks from recent load, and a game that waits on itself
 * (PPU on SPU, SPU on PPU) looks half idle to it, so clocks sag and frames run long.
 * A performance-hint session (ADPF, Android 13+) fixes that: each frame the Vulkan
 * backend tells us how long the frame's work took (ps3recomp_vk_frame_work), we pass it
 * on against the target (33.3 ms, or the frame cap), and the system raises clocks or
 * moves the session's threads to bigger cores when frames run over. The session holds
 * the busiest threads, refreshed every 5 s by the CPU report. Loaded with dlsym so the
 * app still starts on phones without it. CELLNATIVE_ADPF=0 turns it off. */
struct APerformanceHintManager;
struct APerformanceHintSession;
static struct {
    APerformanceHintManager* (*get_manager)();
    APerformanceHintSession* (*create)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
    int (*update_target)(APerformanceHintSession*, int64_t);
    int (*report)(APerformanceHintSession*, int64_t);
    int (*set_threads)(APerformanceHintSession*, const pid_t*, size_t);   /* Android 14+ */
    void (*close)(APerformanceHintSession*);
    int (*prefer_efficiency)(APerformanceHintSession*, bool);             /* Android 15+ */
    APerformanceHintManager* mgr;
    APerformanceHintSession* session;
    int64_t target_ns;
    int off;
    int efficient;                          /* CELLNATIVE_ADPF_EFFICIENT=1 */
    unsigned long frames, over;
} s_adpf;
static pthread_mutex_t s_adpf_mu = PTHREAD_MUTEX_INITIALIZER;

static const int64_t kAdpfDefaultTarget = 33333333;

static void adpf_init()
{
    const char* e = getenv("CELLNATIVE_ADPF");
    if (e && e[0] == '0') { s_adpf.off = 1; return; }
    void* h = dlopen("libandroid.so", RTLD_NOW);
    if (!h) { s_adpf.off = 1; return; }
    *(void**)&s_adpf.get_manager   = dlsym(h, "APerformanceHint_getManager");
    *(void**)&s_adpf.create        = dlsym(h, "APerformanceHint_createSession");
    *(void**)&s_adpf.update_target = dlsym(h, "APerformanceHint_updateTargetWorkDuration");
    *(void**)&s_adpf.report        = dlsym(h, "APerformanceHint_reportActualWorkDuration");
    *(void**)&s_adpf.set_threads   = dlsym(h, "APerformanceHint_setThreads");
    *(void**)&s_adpf.close         = dlsym(h, "APerformanceHint_closeSession");
    *(void**)&s_adpf.prefer_efficiency = dlsym(h, "APerformanceHint_setPreferPowerEfficiency");
    { const char* pe = getenv("CELLNATIVE_ADPF_EFFICIENT"); s_adpf.efficient = pe && pe[0] == '1'; }
    if (!s_adpf.get_manager || !s_adpf.create || !s_adpf.report || !s_adpf.update_target) {
        printf("[adpf] performance hints not available on this phone\n");
        s_adpf.off = 1;
        return;
    }
    s_adpf.mgr = s_adpf.get_manager();
    if (!s_adpf.mgr) { printf("[adpf] no performance hint manager\n"); s_adpf.off = 1; }
}

/* Heat test (docs/heat.md, item 15): CELLNATIVE_ADPF_EFFICIENT=1 tells the system that the
 * session's threads may be placed and clocked for power efficiency rather than for speed.
 * What a phone does with that is its own business; the [heat] lines and heat.py show it.
 * Called with the session's lock held, after a session is made. */
static void adpf_prefer_efficiency()
{
    if (!s_adpf.efficient || !s_adpf.session) return;
    static bool said;
    if (!s_adpf.prefer_efficiency) {
        if (!said) printf("[adpf] this Android has no power-efficiency preference for a hint session (CELLNATIVE_ADPF_EFFICIENT)\n");
        said = true;
        return;
    }
    const int r = s_adpf.prefer_efficiency(s_adpf.session, true);
    if (!said) printf("[adpf] the session's threads may be scheduled for power efficiency: %s (CELLNATIVE_ADPF_EFFICIENT)\n",
                      r == 0 ? "accepted" : strerror(r > 0 ? r : -r));
    said = true;
}

/* Called by the CPU report with the busiest threads, busiest first. */
static void adpf_set_threads(const std::vector<int32_t>& tids)
{
    if (s_adpf.off || tids.empty()) return;
    pthread_mutex_lock(&s_adpf_mu);
    if (!s_adpf.session) {
        s_adpf.target_ns = kAdpfDefaultTarget;
        s_adpf.session = s_adpf.create(s_adpf.mgr, tids.data(), tids.size(), s_adpf.target_ns);
        printf("[adpf] performance hint session %s for %zu threads\n", s_adpf.session ? "on" : "refused", tids.size());
        if (!s_adpf.session) s_adpf.off = 1;
        adpf_prefer_efficiency();
    } else if (s_adpf.set_threads) {
        std::vector<pid_t> p(tids.begin(), tids.end());
        s_adpf.set_threads(s_adpf.session, p.data(), p.size());
    } else if (s_adpf.close) {        /* Android 13: no setThreads, so start a new session */
        s_adpf.close(s_adpf.session);
        s_adpf.session = s_adpf.create(s_adpf.mgr, tids.data(), tids.size(), s_adpf.target_ns);
        if (!s_adpf.session) s_adpf.off = 1;
        adpf_prefer_efficiency();
    }
    pthread_mutex_unlock(&s_adpf_mu);
}

extern "C" __attribute__((visibility("default")))
void ps3recomp_vk_frame_work(long long work_ns, long long target_ns)
{
    /* Called on the thread that submits to the GPU and waits for it. That thread is not a
     * game thread by name, so it was left at normal priority below six busy SPU threads,
     * and every wake-up from a GPU wait queued behind them. Once: name it and put it above
     * them. CELLNATIVE_PRIO=0 leaves it alone. */
    static thread_local bool s_render_prio;
    if (!s_render_prio) {
        s_render_prio = true;
        const char* e = getenv("CELLNATIVE_PRIO");
        if (!(e && e[0] == '0')) {
            char old_name[32] = "";
            prctl(PR_GET_NAME, old_name, 0, 0, 0);
            const int rc = setpriority(PRIO_PROCESS, (id_t)gettid(), -10);
            if (strncmp(old_name, "ppu ", 4) != 0 && strncmp(old_name, "spu", 3) != 0)
                prctl(PR_SET_NAME, "rsx render", 0, 0, 0);
            fprintf(stderr, "[cellnative] render thread '%s' (tid %d): priority raised above the game's threads%s\n",
                    old_name, (int)gettid(), rc == 0 ? "" : " -- refused by the system");
        }
    }
    if (s_adpf.off || !s_adpf.session || work_ns <= 0) return;
    if (work_ns > 2000000000LL) return;              /* a load stall, not a frame */
    const int64_t target = target_ns > 0 ? target_ns : kAdpfDefaultTarget;
    if (pthread_mutex_trylock(&s_adpf_mu) != 0) return;
    if (s_adpf.session) {
        if (target != s_adpf.target_ns && s_adpf.update_target(s_adpf.session, target) == 0)
            s_adpf.target_ns = target;
        s_adpf.report(s_adpf.session, work_ns);
        s_adpf.frames++;
        if (work_ns > target) s_adpf.over++;
    }
    pthread_mutex_unlock(&s_adpf_mu);
}

/* ---- CPU report -----------------------------------------------------------------
 * Every 5 s, one log line with the busiest threads and how much of a core each used
 * ("ppu LoopRender 97%"). A game thread near 100% means its code is too slow for the
 * frame; game threads far below while the frame rate is low mean they are waiting on
 * each other. Reads /proc, which costs well under a millisecond. CELLNATIVE_CPU=0 turns
 * it off. */
/* The runtime's count of the game's SPU job programs (weak: older runtimes lack it). */
extern "C" __attribute__((weak)) void spu_module_stats(unsigned* registered, unsigned* seen, unsigned long long* claims);
/* The runtime's report of where every game thread is (weak: older runtimes lack it). */
extern "C" __attribute__((weak)) void ppu_report_threads(const char* why);

/* The runtime's dump of guest memory as words (weak, as above). */
extern "C" __attribute__((weak)) void ppu_report_peek(uint32_t ea, uint32_t len);
/* The runtime's write of one word of guest memory (weak, as above). */
extern "C" __attribute__((weak)) void ppu_report_poke(uint32_t ea, uint32_t value);
/* The runtime's PS3_PATCH32 patches: tried again here, once a second (weak, as above). */
extern "C" __attribute__((weak)) void ppu_guest_patches_apply(void);

/* Requests from the PC to a running game, for one that has frozen or gone quiet: lines
 * written to CellNative/request.txt on the phone's storage are carried out within a second
 * and answered in the log.
 *     adb shell "echo threads > /sdcard/CellNative/request.txt"
 *     adb shell "echo peek 1B85C50 40 > /sdcard/CellNative/request.txt"
 * `threads`: where every game thread is ([threads] lines: the call each is inside and its
 * callers). `peek ADDR [LEN]`, in hex: that guest memory as words ([peek] lines).
 * `poke ADDR VALUE`, in hex: write one word ([poke] line with the old value). The file
 * is removed afterwards; one that cannot be removed is not carried out twice.
 * The same thread retries the runtime's PS3_PATCH32 patches once a second. */
static void* request_thread(void*)
{
    prctl(PR_SET_NAME, "cn requests", 0, 0, 0);
    static const char* const kFile = "/storage/emulated/0/CellNative/request.txt";
    struct timespec seen = {0, 0};
    ino_t seen_ino = 0;
    for (;;) {
        sleep(1);
        if (ppu_guest_patches_apply) ppu_guest_patches_apply();
        struct stat st;
        if (stat(kFile, &st) != 0 || st.st_size == 0) continue;   /* empty: still being written */
        if (st.st_mtim.tv_sec == seen.tv_sec && st.st_mtim.tv_nsec == seen.tv_nsec && st.st_ino == seen_ino)
            continue;
        seen = st.st_mtim;
        seen_ino = st.st_ino;
        char buf[2048];
        const int fd = open(kFile, O_RDONLY);
        const ssize_t n = fd >= 0 ? read(fd, buf, sizeof buf - 1) : -1;
        if (fd >= 0) close(fd);
        unlink(kFile);
        if (n <= 0) continue;
        buf[n] = 0;
        char* save = NULL;
        for (char* line = strtok_r(buf, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            unsigned ea = 0, len = 0;
            if (!strncmp(line, "threads", 7)) {
                if (ppu_report_threads) ppu_report_threads("requested");
            } else if (sscanf(line, "peek %x %x", &ea, &len) >= 1) {
                if (ppu_report_peek) ppu_report_peek(ea, len);
            } else if (sscanf(line, "poke %x %x", &ea, &len) == 2) {
                if (ppu_report_poke) ppu_report_poke(ea, len);
            } else {
                printf("[cellnative] request not understood: %s\n", line);
            }
        }
    }
    return NULL;
}

static void start_request_thread()
{
    if (!ppu_report_threads && !ppu_report_peek && !ppu_guest_patches_apply) return;
    pthread_t t;
    if (pthread_create(&t, NULL, request_thread, NULL) == 0) pthread_detach(t);
}

/* Heat tests (docs/heat.md): which cores the game's threads run on and how much clock they
 * ask for. Nothing is set unless asked for, except the core split below (core_split_default):
 * on a phone laid out like the Galaxy Z Fold8 the defaults are CELLNATIVE_CORES=4-7 and
 * CELLNATIVE_CORES_SPU=0-3.
 *
 *   CELLNATIVE_CORES=0-5          the cores the game's threads may use (0,1,2 and 0-3,6 work too)
 *   CELLNATIVE_CLOCK_CAP=70       they ask for at most 70% of the fastest core's full speed
 *   CELLNATIVE_CORES_SPU=6-7      the same two things for the SPU threads only
 *   CELLNATIVE_CLOCK_CAP_SPU=100
 *
 * The first two are set on the game's first thread before it starts any other. A thread
 * begins with the cores and the cap of the thread that made it, so every game thread gets
 * them; the app's own screen threads exist already and keep what they had. The SPU ones are
 * set by the report thread when it first sees a thread named "spu...", so up to 5 s after
 * that thread began.
 *
 * The cap is the scheduler's utilisation clamp (sched_setattr, "uclamp max"). The system
 * picks a core's clock from how busy the threads on it are, and a capped thread counts as no
 * busier than its cap. 100 is the fastest core at full clock; on the Galaxy Z Fold8 cores
 * 0-5 at their full 3.63 GHz are 72 (capacity 741 of 1024), so a cap above 72 only limits
 * cores 6 and 7. It is a request: cores that share a clock (0-5 do, and 6-7) run at what the
 * busiest thread on any of them asks for, other apps' threads included, and whether this
 * phone's governor ("walt") follows it is what the first test is for. */
static bool parse_cores(const char* s, cpu_set_t* set)
{
    CPU_ZERO(set);
    int n = 0;
    for (const char* p = s; *p;) {
        char* q;
        const long a = strtol(p, &q, 10);
        if (q == p) break;
        long b = a;
        if (*q == '-') { const char* r = q + 1; b = strtol(r, &q, 10); if (q == r) break; }
        for (long c = a; c <= b && c < CPU_SETSIZE; c++)
            if (c >= 0) { CPU_SET((int)c, set); n++; }
        if (*q != ',') break;
        p = q + 1;
    }
    return n > 0;
}

/* The core split, on by default since 7 December 2026 (docs/heat.md, run45 to run49): the six SPU
 * threads on cores 0-3, every other game thread on 4-7. In the tutorial the picture went from 11 to
 * 25 fps to a steady 30, on a Galaxy Z Fold8 (cores 0-5 one cluster, 6-7 the faster one). Only on
 * a phone laid out like that: 8 cores, and cores 6 and 7 faster than core 0. A CELLNATIVE_CORES or
 * CELLNATIVE_CORES_SPU setting still wins; CELLNATIVE_CORE_SPLIT=0 turns the default off. */
static long cpu_max_khz(int cpu)
{
    char path[96];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
    FILE* f = fopen(path, "r");
    long khz = 0;
    if (f) { if (fscanf(f, "%ld", &khz) != 1) khz = 0; fclose(f); }
    return khz;
}

static bool core_split_default(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("CELLNATIVE_CORE_SPLIT");
        /* The Fold8's layout: cores 0-5 one group at one top clock, 6-7 a faster one. A phone of
         * 8 cores with little cores at 0-3 (1+3+4, 3+4+1 and the like) would put the six SPU
         * kernels on its little cores, so every core of 0-5 must have core 0's top clock. */
        bool same = true;
        const long c0 = cpu_max_khz(0), c6 = cpu_max_khz(6), c7 = cpu_max_khz(7);
        for (int c = 1; c < 6; c++) if (cpu_max_khz(c) != c0) same = false;
        on = !(e && e[0] == '0') && sysconf(_SC_NPROCESSORS_CONF) == 8 && c0 > 0 && same && c6 > c0 && c7 > c0;
    }
    return on == 1;
}

/* Thread tid (0: the calling thread) asks for at most this share of the fastest core. */
static bool set_clock_cap(pid_t tid, int percent)
{
    struct sched_attr a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.sched_flags = SCHED_FLAG_KEEP_ALL | SCHED_FLAG_UTIL_CLAMP_MAX;    /* policy and priority stay */
    a.sched_util_max = percent >= 100 ? 1024u : (uint32_t)(percent < 1 ? 1 : percent) * 1024u / 100u;
    return syscall(__NR_sched_setattr, tid, &a, 0) == 0;
}

/* The cap thread tid has, as a percentage; -1 if it cannot be read. */
static int get_clock_cap(pid_t tid)
{
    struct sched_attr a;
    memset(&a, 0, sizeof a);
    if (syscall(__NR_sched_getattr, tid, &a, sizeof a, 0) != 0) return -1;
    return (int)((a.sched_util_max * 100u + 512u) / 1024u);
}

static void* cpu_report_thread(void* arg)
{
    prctl(PR_SET_NAME, "cn cpu report", 0, 0, 0);
    const bool show = arg != NULL;          /* print [cpu] lines; off still feeds ADPF */
    const char* pe = getenv("CELLNATIVE_PRIO");
    const bool prio = !(pe && pe[0] == '0');
    std::vector<int32_t> adpf_tids;
    cpu_set_t spu_cores;
    const char* spu_cores_s = getenv("CELLNATIVE_CORES_SPU");
    /* The core split's default, only when it also chose the other threads' cores: with
     * CELLNATIVE_CORES set by hand (older settings files) the SPU threads stay with them. */
    if (!spu_cores_s && !getenv("CELLNATIVE_CORES") && core_split_default()) spu_cores_s = "0-3";
    const bool spu_cores_on = spu_cores_s && parse_cores(spu_cores_s, &spu_cores);
    const char* const spu_cap_s = getenv("CELLNATIVE_CLOCK_CAP_SPU");
    const int spu_cap = spu_cap_s ? atoi(spu_cap_s) : 0;
    std::set<int> spu_set;                  /* the SPU threads that have theirs */
    /* CELLNATIVE_CORES_SPU_TOGGLE=<s> with CELLNATIVE_CORES_SPU_ALT=<cores>: the SPU threads on their cores and
     * on the other set in turn, windows of that many seconds (their own first), moved at this thread's 5 s
     * ticks; the log marks each move with its time. An A/B of the placement on one stretch of play. */
    const char* const tog_s = getenv("CELLNATIVE_CORES_SPU_TOGGLE");
    const char* const alt_s = getenv("CELLNATIVE_CORES_SPU_ALT");
    cpu_set_t spu_alt;
    const int tog = tog_s ? atoi(tog_s) : 0;
    const bool tog_on = tog > 0 && spu_cores_on && alt_s && parse_cores(alt_s, &spu_alt);
    int tog_window = 0;
    double tog_since = 0;
    /* CELLNATIVE_PRIO_HANDOUT=<nice>: the four PPU threads that hand the SPU jobs out ("ppu Job Manager", the
     * proxy, both "ppu Job Thread" and "ppu Audio Job Thread") at that nice instead of the game's -4: on the
     * first course the proxy waited 180 to 220 ms a second for a core and woke 0.1 to 14 ms late after 6% of
     * the SPUs' events (run93). With CELLNATIVE_PRIO_HANDOUT_TOGGLE=<s>: -4 and that nice in turn, windows of
     * that many seconds (-4 first), set at this thread's 5 s ticks; the log marks each change. */
    const char* const ho_s = getenv("CELLNATIVE_PRIO_HANDOUT");
    const char* const ho_tog_s = getenv("CELLNATIVE_PRIO_HANDOUT_TOGGLE");
    const bool ho_on = prio && ho_s && *ho_s;
    const int ho_nice = ho_on ? atoi(ho_s) : -4;
    const int ho_tog = ho_on && ho_tog_s ? atoi(ho_tog_s) : 0;
    int ho_window = 0;
    double ho_since = 0;
    std::set<int> ho_set;                   /* the hand-out threads seen */
    auto handout_name = [](const std::string& nm) {
        return nm.compare(0, 8, "ppu Job ") == 0 || nm.compare(0, 13, "ppu Audio Job") == 0;
    };
    auto handout_nice = [&]() { return (ho_tog > 0 && !(ho_window & 1)) ? -4 : ho_nice; };
    /* CELLNATIVE_HANDOUT_CORES=<cores>: the same four threads on those cores. On the first course (run95,
     * sampled from /proc) both job threads sat on core 4 or 5 and the proxy and the Audio Job Thread on 4-5
     * about 80% of the time, while 6-7 carried little but the renderer: the scheduler packs them onto
     * the mid cores, and nice did not change their wait (run96). With CELLNATIVE_HANDOUT_CORES_TOGGLE=<s>:
     * the cores each thread had at first sight and those cores in turn, windows of that many seconds
     * (their own first), moved at this thread's 5 s ticks; the log marks each move. */
    const char* const hc_s = getenv("CELLNATIVE_HANDOUT_CORES");
    const char* const hc_tog_s = getenv("CELLNATIVE_HANDOUT_CORES_TOGGLE");
    cpu_set_t hc_set;
    const bool hc_on = hc_s && parse_cores(hc_s, &hc_set);
    const int hc_tog = hc_on && hc_tog_s ? atoi(hc_tog_s) : 0;
    int hc_window = 0;
    double hc_since = 0;
    std::map<int, cpu_set_t> hc_own;        /* the hand-out threads seen, with the cores they had */
    auto hc_mine = [&]() { return !(hc_tog > 0 && !(hc_window & 1)); };
    const long hz = sysconf(_SC_CLK_TCK) > 0 ? sysconf(_SC_CLK_TCK) : 100;
    std::map<int, unsigned long long> last;
    const char* const runq_s = getenv("CELLNATIVE_RUNQ");
    const bool runq = !(runq_s && runq_s[0] == '0');
    std::map<int, std::pair<unsigned long long, unsigned long long>> rq_last;   /* tid: run ns, wait ns */
    bool runq_said_none = false;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        sleep(5);
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const double secs = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        t0 = t1;
        if (ho_tog > 0) {
            ho_since += secs;
            const int w = (int)(ho_since / ho_tog);
            if (w != ho_window) {
                ho_window = w;
                int set = 0;
                for (int tid : ho_set) set += setpriority(PRIO_PROCESS, (id_t)tid, handout_nice()) == 0;
                printf("[cellnative] hand-out priority at %.0f s: %d threads at nice %d (window %d)\n",
                       (mono_ns() - ((long long)s_run_t0.tv_sec * 1000000000LL + s_run_t0.tv_nsec)) / 1e9, set, handout_nice(), w);
            }
        }
        if (hc_tog > 0) {
            hc_since += secs;
            const int w = (int)(hc_since / hc_tog);
            if (w != hc_window) {
                hc_window = w;
                int moved = 0;
                for (auto& kv : hc_own) moved += sched_setaffinity(kv.first, sizeof(cpu_set_t), hc_mine() ? &hc_set : &kv.second) == 0;
                printf("[cellnative] hand-out cores at %.0f s: %d threads on %s (window %d)\n",
                       (mono_ns() - ((long long)s_run_t0.tv_sec * 1000000000LL + s_run_t0.tv_nsec)) / 1e9, moved,
                       hc_mine() ? hc_s : "their own cores", w);
            }
        }
        if (tog_on) {
            tog_since += secs;
            const int w = (int)(tog_since / tog);
            if (w != tog_window) {
                tog_window = w;
                const cpu_set_t* set = (w & 1) ? &spu_alt : &spu_cores;
                int moved = 0;
                for (int tid : spu_set) moved += sched_setaffinity(tid, sizeof *set, set) == 0;
                printf("[cellnative] core toggle at %.0f s: %d SPU threads on cores %s (window %d)\n",
                       (mono_ns() - ((long long)s_run_t0.tv_sec * 1000000000LL + s_run_t0.tv_nsec)) / 1e9, moved, (w & 1) ? alt_s : spu_cores_s, w);
            }
        }
        std::vector<std::pair<double, std::string>> rows;
        std::map<int, unsigned long long> now;
        double total = 0, runq_total = 0;
        std::vector<std::pair<double, int32_t>> busy;
        std::map<int, std::pair<unsigned long long, unsigned long long>> rq_now;
        struct RunqRow { double wait; std::string name; double run; };
        std::vector<RunqRow> runq_rows;
        bool runq_read = false;
        DIR* d = opendir("/proc/self/task");
        if (!d) return NULL;
        while (struct dirent* e = readdir(d)) {
            const int tid = atoi(e->d_name);
            if (tid <= 0) continue;
            char path[64], buf[512];
            snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
            int fd = open(path, O_RDONLY);
            if (fd < 0) continue;
            ssize_t n = read(fd, buf, sizeof buf - 1);
            close(fd);
            if (n <= 0) continue;
            buf[n] = 0;
            char* lp = strchr(buf, '('), *rp = strrchr(buf, ')');
            if (!lp || !rp) continue;
            std::string name(lp + 1, rp - lp - 1);
            unsigned long long ut = 0, st = 0;
            /* after ") ": state(3) ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime(14) stime(15) */
            sscanf(rp + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &ut, &st);
            const unsigned long long ticks = ut + st;
            now[tid] = ticks;
            auto it = last.find(tid);
            const double pct = it == last.end() ? 0.0 : 100.0 * (double)(ticks - it->second) / hz / secs;
            total += pct;
            /* Priorities, once per thread: the game's own threads (PPU, SPU) a little above
             * normal, this app's helpers (report, profiler, log) below, so a helper never takes
             * a core from the frame. CELLNATIVE_PRIO=0 leaves every thread as it is. */
            if (prio && it == last.end()) {
                const bool game = name.compare(0, 4, "ppu ") == 0 || name.compare(0, 3, "spu") == 0;
                const bool own = name.compare(0, 3, "cn ") == 0;
                if (game || own) setpriority(PRIO_PROCESS, (id_t)tid, game ? -4 : 10);
            }
            if (ho_on && handout_name(name) && ho_set.insert(tid).second) {
                const int nv = handout_nice();
                const bool ok = setpriority(PRIO_PROCESS, (id_t)tid, nv) == 0;
                printf("[cellnative] %s (tid %d): hand-out thread at nice %d%s%s (CELLNATIVE_PRIO_HANDOUT)\n", name.c_str(), tid, nv,
                       ok ? "" : " refused: ", ok ? "" : strerror(errno));
            }
            if (hc_on && handout_name(name) && !hc_own.count(tid)) {
                cpu_set_t own;
                if (sched_getaffinity(tid, sizeof own, &own) != 0) CPU_ZERO(&own);
                if (CPU_COUNT(&own) == 0) for (int c = 0; c < CPU_SETSIZE && c < 64; c++) CPU_SET(c, &own);
                hc_own[tid] = own;
                const bool ok = !hc_mine() || sched_setaffinity(tid, sizeof hc_set, &hc_set) == 0;
                printf("[cellnative] %s (tid %d): hand-out thread on %s%s%s (CELLNATIVE_HANDOUT_CORES)\n", name.c_str(), tid,
                       hc_mine() ? hc_s : "its own cores", ok ? "" : " refused: ", ok ? "" : strerror(errno));
            }
            if ((spu_cores_on || spu_cap > 0) && name.compare(0, 3, "spu") == 0 && spu_set.insert(tid).second) {
                const cpu_set_t* const cs = (tog_on && (tog_window & 1)) ? &spu_alt : &spu_cores;
                const bool c_ok = !spu_cores_on || sched_setaffinity(tid, sizeof *cs, cs) == 0;
                const int c_err = errno;
                const bool k_ok = spu_cap <= 0 || set_clock_cap(tid, spu_cap);
                const int k_err = errno;
                char how[160] = "";
                if (spu_cores_on) snprintf(how, sizeof how, " cores %s%s%s", spu_cores_s, c_ok ? "" : " refused: ", c_ok ? "" : strerror(c_err));
                if (spu_cap > 0) snprintf(how + strlen(how), sizeof how - strlen(how), " clock cap %d%%%s%s", spu_cap,
                                          k_ok ? "" : " refused: ", k_ok ? "" : strerror(k_err));
                printf("[cellnative] %s:%s (CELLNATIVE_CORES_SPU, CELLNATIVE_CLOCK_CAP_SPU)\n", name.c_str(), how);
            }
            /* Run-queue wait (`[runq]`): the second number of schedstat is the time the thread
             * was runnable but not on a core, in ns. CELLNATIVE_RUNQ=0 turns it off. */
            if (runq) {
                snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
                fd = open(path, O_RDONLY);
                if (fd >= 0) {
                    char sb[96];
                    ssize_t m = read(fd, sb, sizeof sb - 1);
                    close(fd);
                    unsigned long long run_ns = 0, wait_ns = 0;
                    bool good = false;
                    if (m > 0) { sb[m] = 0; good = sscanf(sb, "%llu %llu", &run_ns, &wait_ns) == 2; }
                    if (good) runq_read = true;
                    if (good) rq_now[tid] = { run_ns, wait_ns };     /* a failed read is not a zero */
                    auto rq = rq_last.find(tid);
                    if (good && rq != rq_last.end() && wait_ns >= rq->second.second && run_ns >= rq->second.first) {
                        const double w = (double)(wait_ns - rq->second.second) / 1e6 / secs;   /* ms a second */
                        const double r = (double)(run_ns - rq->second.first) / 1e6 / secs;
                        const bool handout = name.find("Job") != std::string::npos || name.find("Audio") != std::string::npos ||
                                             name.find("Proxy") != std::string::npos;
                        if (name.compare(0, 3, "cn ") != 0) runq_total += w;
                        if (w >= 1.0 || handout) runq_rows.push_back({ w, name + (handout ? "*" : ""), r });
                    }
                }
            }
            if (it == last.end()) continue;
            if (pct >= 3.0) rows.push_back({ pct, name });
            if (pct >= 10.0 && name.compare(0, 3, "cn ") != 0) busy.push_back({ pct, tid });
        }
        closedir(d);
        last.swap(now);
        rq_last.swap(rq_now);
        if (!busy.empty()) {
            std::sort(busy.begin(), busy.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::vector<int32_t> tids;
            for (size_t i = 0; i < busy.size() && i < 8; i++) tids.push_back(busy[i].second);
            if (tids != adpf_tids) { adpf_set_threads(tids); adpf_tids = tids; }
        }
        if (!s_adpf.off && s_adpf.session && s_adpf.frames) {
            if (show) printf("[adpf] %lu frames reported, %lu over the %.1f ms target\n",
                             s_adpf.frames, s_adpf.over, s_adpf.target_ns / 1e6);
            s_adpf.frames = s_adpf.over = 0;
        }
        if (!show) continue;
        if (rows.empty() && total == 0) continue;
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string line;
        char item[96];
        for (size_t i = 0; i < rows.size() && i < 12; i++) {
            snprintf(item, sizeof item, "%s%s %.0f%%", i ? " | " : "", rows[i].second.c_str(), rows[i].first);
            line += item;
        }
        printf("[cpu] total %.0f%% of one core: %s\n", total, line.c_str());
        if (runq && !runq_read && !runq_said_none) {
            printf("[runq] no run-queue figures: /proc/self/task/<tid>/schedstat could not be read\n");
            runq_said_none = true;
        }
        if (runq && !runq_rows.empty()) {
            std::sort(runq_rows.begin(), runq_rows.end(), [](const RunqRow& a, const RunqRow& b) { return a.wait > b.wait; });
            std::string rl;
            char ri[128];
            for (size_t i = 0; i < runq_rows.size() && i < 16; i++) {
                snprintf(ri, sizeof ri, "%s%s %.1f (ran %.0f)", i ? " | " : "", runq_rows[i].name.c_str(), runq_rows[i].wait, runq_rows[i].run);
                rl += ri;
            }
            printf("[runq] ms a second each thread was ready but had no core (game threads %.0f in all; * hands out jobs): %s\n",
                   runq_total, rl.c_str());
        }
        /* Job programs: how many of the game's translated ones have been seen running
         * compiled so far (said when the number changes). */
        if (spu_module_stats) {
            static unsigned said_seen = ~0u;
            unsigned reg = 0, seen = 0; unsigned long long claims = 0;
            spu_module_stats(&reg, &seen, &claims);
            if (reg && seen != said_seen) {
                said_seen = seen;
                printf("[spu-module] %u of %u job programs have run as compiled code (%llu loads recognised)\n",
                       seen, reg, claims);
            }
        }
        fflush(stdout);
    }
    return NULL;
}

/* ---- CPU profile ------------------------------------------------------------------
 * Opt-in (game page > Performance > CPU profile, CELLNATIVE_PROFILE=1): SIGPROF every 2 ms
 * of the process's CPU time lands on whichever thread is using the CPU, and the handler
 * records where it was. Every 10 s a [prof] line names the busiest functions -- the game's
 * own (func_XXXXXXXX: PPU code, spu_func_XXXXX: SPU code) and the runtime's -- and the
 * running totals, merged with earlier sessions, go to CELLNATIVE_PROFILE_FILE, which the PC
 * converter fetches to compile the busiest game functions with more optimisation.
 *
 * Off by default: a signal can cut a sleep short (nanosleep returns early), which the
 * runtime tolerates but which is not free. */
#include <ucontext.h>
#include <sys/time.h>
#include <sys/syscall.h>
#include <atomic>
#include <unordered_map>

enum { PROF_RING = 1 << 17, PROF_DEPTH = 6 };
/* Per sample: the pc, then the callers -- the link register (a leaf function has not saved
 * it yet) and the frame-pointer chain -- so time inside libc, the linker or an unnamed static
 * function can be credited to the first named function that called it. */
static uintptr_t s_prof_pc[PROF_RING][PROF_DEPTH];
static int s_prof_tid[PROF_RING];
static std::atomic<uint32_t> s_prof_w{0};

static void prof_signal(int, siginfo_t*, void* ucv)
{
    const int saved = errno;
    const ucontext_t* uc = (const ucontext_t*)ucv;
    uintptr_t st[PROF_DEPTH] = { 0 };
#if defined(__aarch64__)
    st[0] = (uintptr_t)uc->uc_mcontext.pc;
    st[1] = (uintptr_t)uc->uc_mcontext.regs[30];
    uintptr_t fp = (uintptr_t)uc->uc_mcontext.regs[29];
    const uintptr_t sp = (uintptr_t)uc->uc_mcontext.sp;
#elif defined(__x86_64__)
    st[0] = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uintptr_t fp = (uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
    const uintptr_t sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    st[1] = sp ? *(const uintptr_t*)sp : 0;     /* a frameless leaf's return address (best effort) */
#else
    uintptr_t fp = 0;
    const uintptr_t sp = 0;
#endif
    /* Walk saved frames only while they look like this thread's stack: above sp, aligned,
     * within 1 MB, each one higher than the last. */
    for (int d = 2; d < PROF_DEPTH && fp; d++) {
        if ((fp & 7) || fp < sp || fp - sp > (1u << 20)) break;
        const uintptr_t next = ((const uintptr_t*)fp)[0];
        st[d] = ((const uintptr_t*)fp)[1];
        if (next <= fp) break;
        fp = next;
    }
    const uint32_t i = s_prof_w.fetch_add(1, std::memory_order_relaxed) & (PROF_RING - 1);
    for (int d = 0; d < PROF_DEPTH; d++) s_prof_pc[i][d] = st[d];
    s_prof_tid[i] = (int)syscall(SYS_gettid);
    errno = saved;
}

struct ProfSym { std::string name, kind; };

static std::string prof_short(const char* sname)
{
    std::string n = sname;
    /* Lifted PPU functions are C++: _Z13func_00F4FDE4P11ppu_context -> func_00F4FDE4,
     * the name the converter's hot-function list looks for. */
    if (n.compare(0, 2, "_Z") == 0) {
        const size_t f = n.find("func_");
        if (f != std::string::npos && f + 13 <= n.size()) return n.substr(f, 13);
    }
    const size_t k = n.find("_spu_func_");
    /* A job program's function keeps its program: m025_spu_func_00001150 -> spu_func_00001150@m025
     * (354 programs share the same addresses; without it the profile cannot say which one is busy).
     * spu_<image hash>_spu_func_X -> spu_func_X. */
    if (k == 4 && n[0] == 'm' && isdigit((unsigned char)n[1]) && isdigit((unsigned char)n[2]) && isdigit((unsigned char)n[3]))
        return n.substr(k + 1) + "@" + n.substr(0, 4);
    if (k != std::string::npos) return n.substr(k + 1);
    return n;
}

static std::string prof_kind(const std::string& name, const char* file)
{
    if (name.compare(0, 5, "func_") == 0) return "game PPU code";
    if (name.compare(0, 9, "spu_func_") == 0) return "game SPU code";
    std::string f = file ? file : "";
    if (f.find("libgame") != std::string::npos) return "runtime";
    if (f.find("libc.so") != std::string::npos || f.find("libm.so") != std::string::npos) return "libc";
    if (f.find("vulkan") != std::string::npos || f.find("adreno") != std::string::npos
        || f.find("libgsl") != std::string::npos || f.find("llvm") != std::string::npos) return "GPU driver";
    if (f.find("SDL") != std::string::npos) return "SDL";
    return "other";
}

/* Names for code dladdr cannot name: static functions have no dynamic symbol, but the
 * converter keeps libgame.so's full symbol table (.symtab; only debug info is stripped),
 * so read it from the file once and look the address up there. Other libraries
 * (libc, the driver) ship without one and stay "[libc.so]". */
#include <elf.h>
#include <sys/mman.h>
struct ElfFuncs { std::vector<std::pair<uintptr_t, uint32_t>> at; std::vector<std::string> names; std::vector<uint64_t> size; };
static const ElfFuncs* prof_elf_funcs(const char* path)
{
    static std::map<std::string, ElfFuncs*> cache;
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    ElfFuncs* out = new ElfFuncs;
    cache[path] = out;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return out;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(Elf64_Ehdr)) { close(fd); return out; }
    void* m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return out;
    const uint8_t* b = (const uint8_t*)m;
    const size_t len = (size_t)st.st_size;
    const Elf64_Ehdr* eh = (const Elf64_Ehdr*)b;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) == 0 && eh->e_ident[EI_CLASS] == ELFCLASS64
        && eh->e_shoff && eh->e_shoff + (size_t)eh->e_shnum * sizeof(Elf64_Shdr) <= len) {
        const Elf64_Shdr* sh = (const Elf64_Shdr*)(b + eh->e_shoff);
        for (int i = 0; i < eh->e_shnum; i++) {
            if (sh[i].sh_type != SHT_SYMTAB || sh[i].sh_link >= eh->e_shnum) continue;
            const Elf64_Shdr& strs = sh[sh[i].sh_link];
            if (sh[i].sh_offset + sh[i].sh_size > len || strs.sh_offset + strs.sh_size > len) continue;
            const Elf64_Sym* sy = (const Elf64_Sym*)(b + sh[i].sh_offset);
            const size_t n = sh[i].sh_size / sizeof(Elf64_Sym);
            for (size_t k = 0; k < n; k++) {
                if (ELF64_ST_TYPE(sy[k].st_info) != STT_FUNC || !sy[k].st_value || sy[k].st_name >= strs.sh_size) continue;
                out->at.push_back({ (uintptr_t)sy[k].st_value, (uint32_t)out->names.size() });
                out->names.push_back((const char*)(b + strs.sh_offset + sy[k].st_name));
                out->size.push_back(sy[k].st_size);
            }
        }
    }
    munmap(m, len);
    std::sort(out->at.begin(), out->at.end());
    printf("[prof] %zu function names read from %s\n", out->at.size(), path);
    return out;
}

/* The name of the function holding pc (an offset from the library's load address), or NULL. */
static const char* prof_elf_name(const ElfFuncs* f, uintptr_t off)
{
    auto it = std::upper_bound(f->at.begin(), f->at.end(), std::make_pair(off, UINT32_MAX));
    if (it == f->at.begin()) return NULL;
    --it;
    const uint64_t sz = f->size[it->second];
    if (sz ? off >= it->first + sz : off - it->first > 4096) return NULL;
    return f->names[it->second].c_str();
}

static std::string prof_thread_name(int tid)
{
    char path[64], buf[32] = {0};
    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return "?";
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;
    return n > 0 ? std::string(buf) : std::string("?");
}

static void* prof_thread(void*)
{
    prctl(PR_SET_NAME, "cn profiler", 0, 0, 0);
    const char* file = getenv("CELLNATIVE_PROFILE_FILE");
    std::unordered_map<uintptr_t, int> pc_sym;          /* pc -> symbol index */
    std::vector<ProfSym> syms;
    std::unordered_map<std::string, int> sym_index;
    std::unordered_map<std::string, unsigned long long> total;   /* name -> samples, all sessions */
    std::unordered_map<std::string, std::string> top_thread;     /* name -> busiest thread seen */
    std::unordered_map<int, std::string> tnames;
    if (file && *file) {                                   /* earlier sessions */
        FILE* f = fopen(file, "r");
        if (f) {
            char line[512], name[384], th[64];
            unsigned long long n;
            while (fgets(line, sizeof line, f)) {
                if (line[0] == '#') continue;
                th[0] = 0;
                if (sscanf(line, "%llu %383s %63[^\n]", &n, name, th) >= 2) {
                    total[name] += n;
                    if (th[0]) top_thread[name] = th;
                }
            }
            fclose(f);
        }
    }
    const ElfFuncs* self_funcs = NULL;
    uintptr_t self_base = 0;
    std::string self_file;
    {
        Dl_info me;
        if (dladdr((void*)&prof_thread_name, &me) && me.dli_fname && me.dli_fbase) {
            self_file = me.dli_fname;
            self_base = (uintptr_t)me.dli_fbase;
            self_funcs = prof_elf_funcs(me.dli_fname);
            if (self_funcs->at.empty()) self_funcs = NULL;   /* stripped: dladdr only */
        }
    }
    uint32_t r = s_prof_w.load(std::memory_order_acquire);
    unsigned long long session = 0;
    for (;;) {
        sleep(10);
        const uint32_t w = s_prof_w.load(std::memory_order_acquire);
        uint32_t n = w - r;
        if (n > PROF_RING) { r = w - PROF_RING; n = PROF_RING; }
        std::unordered_map<int, unsigned> counts;                   /* symbol -> samples (interval) */
        std::unordered_map<int, unsigned> credited;                 /* first named caller -> samples */
        std::unordered_map<int, std::unordered_map<int, unsigned>> credit_thread;
        std::unordered_map<std::string, unsigned> kinds;
        std::unordered_map<int, std::unordered_map<int, unsigned>> by_thread;
        auto symbol_of = [&](uintptr_t pc) -> int {
            int si;
            auto it = pc_sym.find(pc);
            if (it != pc_sym.end()) return it->second;
            {
                Dl_info info;
                std::string name, kind;
                const char* own = NULL;
                /* This library's own code (most samples): its symbol table, a binary
                 * search, instead of dladdr, which walks every symbol each time. */
                if (self_funcs && pc >= self_base) own = prof_elf_name(self_funcs, pc - self_base);
                if (own) {
                    name = prof_short(own);
                    kind = prof_kind(name, self_file.c_str());
                } else if (pc && dladdr((void*)pc, &info) && info.dli_sname) {
                    name = prof_short(info.dli_sname);
                    kind = prof_kind(name, info.dli_fname);
                } else if (pc && dladdr((void*)pc, &info) && info.dli_fname) {
                    const char* b = strrchr(info.dli_fname, '/');
                    const char* local = NULL;
                    if (strstr(info.dli_fname, "libgame") || strstr(info.dli_fname, "libmain"))
                        local = prof_elf_name(prof_elf_funcs(info.dli_fname), pc - (uintptr_t)info.dli_fbase);
                    if (local) {
                        name = prof_short(local);
                        kind = prof_kind(name, info.dli_fname);
                    } else {
                        name = std::string("[") + (b ? b + 1 : info.dli_fname) + "]";
                        kind = prof_kind(name, info.dli_fname);
                    }
                } else {
                    name = "[unknown]";
                    kind = "other";
                }
                auto si_it = sym_index.find(name);
                if (si_it == sym_index.end()) {
                    si = (int)syms.size();
                    syms.push_back({ name, kind });
                    sym_index[name] = si;
                } else si = si_it->second;
                if (pc_sym.size() < 2000000) pc_sym[pc] = si;
            }
            return si;
        };
        for (uint32_t k = 0; k < n; k++, r++) {
            const uint32_t i = r & (PROF_RING - 1);
            const int si = symbol_of(s_prof_pc[i][0]);
            counts[si]++;
            kinds[syms[si].kind]++;
            by_thread[si][s_prof_tid[i]]++;
            /* Credit: the first frame whose function has a name and is not libc, the linker,
             * the GPU driver or other system code. */
            int ci = -1;
            for (int d = 0; d < PROF_DEPTH && ci < 0; d++) {
                if (!s_prof_pc[i][d]) continue;
                const int fi = d == 0 ? si : symbol_of(s_prof_pc[i][d]);
                const ProfSym& f = syms[fi];
                if (f.name[0] != '[' && (f.kind == "runtime" || f.kind == "game PPU code" || f.kind == "game SPU code"))
                    ci = fi;
            }
            if (ci < 0) ci = si;
            credited[ci]++;
            credit_thread[ci][s_prof_tid[i]]++;
        }
        if (!n) continue;
        session += n;
        std::vector<std::pair<unsigned, int>> order;
        for (auto& kv : counts) order.push_back({ kv.second, kv.first });
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string line;
        char item[256];
        for (size_t k = 0; k < order.size(); k++) {
            const int si = order[k].second;
            int best_tid = 0; unsigned best = 0;
            for (auto& t : by_thread[si]) if (t.second > best) { best = t.second; best_tid = t.first; }
            auto tn = tnames.find(best_tid);
            if (tn == tnames.end()) tn = tnames.emplace(best_tid, prof_thread_name(best_tid)).first;
            total[syms[si].name] += order[k].first;
            top_thread[syms[si].name] = tn->second;
            if (k < 15) {
                snprintf(item, sizeof item, "%s%.1f%% %s [%s]", k ? " | " : "", 100.0 * order[k].first / n,
                         syms[si].name.c_str(), tn->second.c_str());
                line += item;
            }
        }
        std::string kline;
        std::vector<std::pair<unsigned, std::string>> korder;
        for (auto& kv : kinds) korder.push_back({ kv.second, kv.first });
        std::sort(korder.begin(), korder.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t k = 0; k < korder.size(); k++) {
            snprintf(item, sizeof item, "%s%s %.0f%%", k ? ", " : "", korder[k].second.c_str(), 100.0 * korder[k].first / n);
            kline += item;
        }
        printf("[prof] %u samples in 10 s: %s\n", n, kline.c_str());
        printf("[prof] busiest: %s\n", line.c_str());
        {   /* the same, with time in libc / the linker / unnamed code credited to its caller */
            std::vector<std::pair<unsigned, int>> cord;
            for (auto& kv : credited) cord.push_back({ kv.second, kv.first });
            std::sort(cord.begin(), cord.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::string cl;
            for (size_t k = 0; k < cord.size() && k < 12; k++) {
                const int ci = cord[k].second;
                int best_tid = 0; unsigned best = 0;
                for (auto& t : credit_thread[ci]) if (t.second > best) { best = t.second; best_tid = t.first; }
                auto tn = tnames.find(best_tid);
                if (tn == tnames.end()) tn = tnames.emplace(best_tid, prof_thread_name(best_tid)).first;
                snprintf(item, sizeof item, "%s%.1f%% %s [%s]", k ? " | " : "", 100.0 * cord[k].first / n,
                         syms[ci].name.c_str(), tn->second.c_str());
                cl += item;
            }
            printf("[prof] including what they call: %s\n", cl.c_str());
        }
        fflush(stdout);
        if (file && *file) {
            std::vector<std::pair<unsigned long long, std::string>> all;
            for (auto& kv : total) all.push_back({ kv.second, kv.first });
            std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::string tmp = std::string(file) + ".tmp";
            FILE* f = fopen(tmp.c_str(), "w");
            if (f) {
                fprintf(f, "# CellNative CPU profile: samples, function, busiest thread (all sessions)\n");
                for (size_t k = 0; k < all.size() && k < 5000; k++)
                    fprintf(f, "%llu %s %s\n", all[k].first, all[k].second.c_str(), top_thread[all[k].second].c_str());
                fclose(f);
                rename(tmp.c_str(), file);
            } else {
                static int said = 0;
                if (!said) { said = 1; printf("[prof] cannot write %s: %s\n", file, strerror(errno)); }
            }
        }
    }
    return NULL;
}

static void start_profiler()
{
    const char* e = getenv("CELLNATIVE_PROFILE");
    if (!e || e[0] != '1') return;
    /* With the profile on, also list every 10 s the firmware calls made most often
     * and the sleep calls that spin (by thread and calling address): together with
     * the [prof] lines they say what a busy thread is doing, not just where. */
    setenv("PS3_HLE_TOP", "10", 0);
    setenv("PS3_POLLTOP", "10", 0);
    setenv("PS3RECOMP_VK_GPU_TIME", "1", 0);        /* [RSX gpu]: what the GPU's time goes on */
    setenv("PS3RECOMP_RSX_TARGET_CHURN", "1", 0);   /* render targets remade while playing */

    const char* file = getenv("CELLNATIVE_PROFILE_FILE");
    if (file && *file) {                                   /* mkdir -p of its folder */
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", file);
        char* slash = strrchr(dir, '/');
        if (slash) {
            *slash = 0;
            for (char* p = dir + 1; *p; p++)
                if (*p == '/') { *p = 0; mkdir(dir, 0775); *p = '/'; }
            mkdir(dir, 0775);
        }
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = prof_signal;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, NULL);
    pthread_t t;
    if (pthread_create(&t, NULL, prof_thread, NULL) != 0) return;
    pthread_detach(t);
    struct itimerval it;
    it.it_interval.tv_sec = 0; it.it_interval.tv_usec = 2000;
    it.it_value = it.it_interval;
    setitimer(ITIMER_PROF, &it, NULL);
    printf("[cellnative] CPU profile on (sampling every 2 ms of CPU time)%s%s\n",
           file && *file ? ", saved to " : "", file && *file ? file : "");
}

/* ---- Counting build (profile-guided optimisation) ---------------------------------
 * A pack the converter built with "Counting build" (-fprofile-generate) counts every
 * branch and call. The counts go to CELLNATIVE_PGO_FILE (the app sets it to
 * /sdcard/CellNative/profiles/<ID>.profraw), written every 30 s and at exit, so closing
 * the game any way keeps them; the next Convert fetches the file and compiles with it.
 * In a normal build these symbols are absent and none of this runs. */
extern "C" int  __llvm_profile_write_file(void) __attribute__((weak));
extern "C" void __llvm_profile_set_filename(const char*) __attribute__((weak));
static pthread_mutex_t s_pgo_mu = PTHREAD_MUTEX_INITIALIZER;
static int s_pgo_on;

static void pgo_write(const char* why)
{
    if (!s_pgo_on) return;
    pthread_mutex_lock(&s_pgo_mu);
    const int rc = __llvm_profile_write_file();
    pthread_mutex_unlock(&s_pgo_mu);
    if (why) printf("[pgo] play data %s (%s)\n", rc == 0 ? "saved" : "could NOT be saved", why);
}

static void pgo_write_at_exit(void)
{
    static int done;
    if (__atomic_exchange_n(&done, 1, __ATOMIC_ACQ_REL)) return;
    pgo_write("the game closed");
}

static void* pgo_thread(void*)
{
    prctl(PR_SET_NAME, "cn pgo", 0, 0, 0);
    for (unsigned n = 1;; n++) {
        sleep(30);
        pgo_write(n % 10 == 0 ? "every 30 s" : NULL);
    }
    return NULL;
}

static void start_pgo()
{
    if (!__llvm_profile_write_file || !__llvm_profile_set_filename) return;
    const char* f = getenv("CELLNATIVE_PGO_FILE");
    std::string path = f && *f ? f : "";
    if (path.empty()) {                       /* an app before 0.6.27: next to the CPU profile */
        const char* pf = getenv("CELLNATIVE_PROFILE_FILE");
        if (pf && *pf) {
            path = pf;
            const size_t dot = path.rfind('.');
            path = (dot != std::string::npos ? path.substr(0, dot) : path) + ".profraw";
        }
    }
    if (path.empty()) {
        printf("[pgo] counting build, but the app gave no place to save the play data "
               "(update the CellNative app); nothing will be saved\n");
        return;
    }
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path.c_str());
    if (char* slash = strrchr(dir, '/')) {
        *slash = 0;
        for (char* p = dir + 1; *p; p++)
            if (*p == '/') { *p = 0; mkdir(dir, 0775); *p = '/'; }
        mkdir(dir, 0775);
    }
    __llvm_profile_set_filename(path.c_str());
    s_pgo_on = 1;
    printf("[pgo] counting build: the game runs slower while it counts. Play the parts you want fast, "
           "then Convert again with the phone connected. Play data: %s\n", path.c_str());
    pthread_t t;
    if (pthread_create(&t, NULL, pgo_thread, NULL) == 0) pthread_detach(t);
}

/* ---- heat ---------------------------------------------------------------------------
 * Every 15 s a [heat] line says how hot the phone is and how far it is holding the game
 * back, in the same log as the lines that say what was loading it ([cpu], [RSX gpu],
 * [RSX FPS]). tools/heat.py report puts them side by side; docs/heat.md keeps the runs.
 * What an app is told:
 *   - the throttle level (0 none, 1 light, 2 moderate, 3 severe, 4 critical) and the
 *     headroom: how far the phone's skin is on the way to severe throttling. Android
 *     counts 30 C from 0.0 to 1.0, so (1 - headroom) * 30 is the degrees left. The
 *     temperature itself an app is not told.
 *   - the battery's temperature and, when the phone is not plugged in, the power it
 *     gives: all of that ends as heat.
 *   - how far each group of cores is held down: the highest clock it is allowed, as a
 *     share of what it can do.
 * What each sensor reads (the chip, the skin) needs the PC: tools/heat.py watch.
 * CELLNATIVE_HEAT=0 turns the line off. */
struct HeatThreshold { float headroom; int status; };   /* AThermalHeadroomThreshold */
struct HeatBattery { int ok, deci_c, mv, plugged, has_current; long current; };

/* The battery, from the system's last battery report (no file an app may read has it).
 * Framework classes only, so it works from this thread. Any failure leaves ok = 0. */
static void heat_read_battery(void* (*get_env)(void), void* (*get_activity)(void), HeatBattery* b)
{
    memset(b, 0, sizeof *b);
    JNIEnv* env = get_env ? (JNIEnv*)get_env() : NULL;
    if (!env) return;
    if (env->PushLocalFrame(24) != 0) { env->ExceptionClear(); return; }
    do {
        jobject ctx = get_activity ? (jobject)get_activity() : NULL;
        if (!ctx || env->ExceptionCheck()) break;
        jclass c_ctx = env->FindClass("android/content/Context");
        if (!c_ctx) break;
        jclass c_filter = env->FindClass("android/content/IntentFilter");
        if (!c_filter) break;
        jclass c_intent = env->FindClass("android/content/Intent");
        if (!c_intent) break;
        jmethodID m_new = env->GetMethodID(c_filter, "<init>", "(Ljava/lang/String;)V");
        if (!m_new) break;
        jmethodID m_reg = env->GetMethodID(c_ctx, "registerReceiver",
            "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;");
        if (!m_reg) break;
        jmethodID m_int = env->GetMethodID(c_intent, "getIntExtra", "(Ljava/lang/String;I)I");
        if (!m_int) break;
        jstring action = env->NewStringUTF("android.intent.action.BATTERY_CHANGED");
        if (!action) break;
        jobject filter = env->NewObject(c_filter, m_new, action);
        if (!filter || env->ExceptionCheck()) break;
        /* No receiver: this only reads the report the system keeps. */
        jobject intent = env->CallObjectMethod(ctx, m_reg, (jobject)NULL, filter);
        if (env->ExceptionCheck() || !intent) break;
        jstring k_temp = env->NewStringUTF("temperature");
        if (!k_temp) break;
        jstring k_volt = env->NewStringUTF("voltage");
        if (!k_volt) break;
        jstring k_plug = env->NewStringUTF("plugged");
        if (!k_plug) break;
        const jint deci_c = env->CallIntMethod(intent, m_int, k_temp, (jint)-10000);
        if (env->ExceptionCheck()) break;
        const jint mv = env->CallIntMethod(intent, m_int, k_volt, (jint)0);
        if (env->ExceptionCheck()) break;
        const jint plugged = env->CallIntMethod(intent, m_int, k_plug, (jint)0);
        if (env->ExceptionCheck()) break;
        if (deci_c == -10000) break;
        b->deci_c = deci_c; b->mv = mv; b->plugged = plugged;
        b->ok = 1;
        /* The current in or out of the battery, for the power. */
        jmethodID m_svc = env->GetMethodID(c_ctx, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        if (!m_svc) break;
        jclass c_bm = env->FindClass("android/os/BatteryManager");
        if (!c_bm) break;
        jmethodID m_prop = env->GetMethodID(c_bm, "getIntProperty", "(I)I");
        if (!m_prop) break;
        jstring k_svc = env->NewStringUTF("batterymanager");
        if (!k_svc) break;
        jobject bm = env->CallObjectMethod(ctx, m_svc, k_svc);
        if (env->ExceptionCheck() || !bm) break;
        const jint cur = env->CallIntMethod(bm, m_prop, (jint)2);      /* BATTERY_PROPERTY_CURRENT_NOW */
        if (env->ExceptionCheck() || cur == INT32_MIN) break;
        b->current = cur; b->has_current = 1;
    } while (0);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(NULL);
}

static long heat_read_long(const char* dir, const char* name, char* text, size_t cap)
{
    char path[160];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    char buf[96];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    if (text) { snprintf(text, cap, "%s", buf); char* nl = strchr(text, '\n'); if (nl) *nl = 0; }
    return atol(buf);
}

/* "cores 0-5 held to 86%, cores 6-7 at full clock"; empty when the phone does not say. */
static std::string heat_cpu_caps()
{
    std::string out;
    const char* base = "/sys/devices/system/cpu/cpufreq";
    DIR* d = opendir(base);
    if (!d) return out;
    std::vector<int> pol;
    while (struct dirent* e = readdir(d))
        if (strncmp(e->d_name, "policy", 6) == 0) pol.push_back(atoi(e->d_name + 6));
    closedir(d);
    std::sort(pol.begin(), pol.end());
    for (size_t i = 0; i < pol.size(); i++) {
        char dir[96], cpus[64] = "", item[64];
        snprintf(dir, sizeof dir, "%s/policy%d", base, pol[i]);
        const long cap = heat_read_long(dir, "scaling_max_freq", NULL, 0);
        const long top = heat_read_long(dir, "cpuinfo_max_freq", NULL, 0);
        if (cap <= 0 || top <= 0) continue;
        heat_read_long(dir, "related_cpus", cpus, sizeof cpus);
        const int first = cpus[0] ? atoi(cpus) : pol[i];
        const char* sp = strrchr(cpus, ' ');
        const int last = sp ? atoi(sp + 1) : first;
        const int pct = (int)(100.0 * cap / top + 0.5);
        int n = first == last ? snprintf(item, sizeof item, "%score %d ", out.empty() ? "" : ", ", first)
                              : snprintf(item, sizeof item, "%scores %d-%d ", out.empty() ? "" : ", ", first, last);
        if (pct >= 100) snprintf(item + n, sizeof item - n, "at full clock");
        else            snprintf(item + n, sizeof item - n, "held to %d%%", pct);
        out += item;
    }
    return out;
}

static void* heat_thread(void*)
{
    prctl(PR_SET_NAME, "cn heat", 0, 0, 0);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    static const char* const kLevel[] = { "none", "light", "moderate", "severe", "critical",
                                          "emergency", "shutdown" };
    void* (*acquire)(void) = NULL;
    int (*level_now)(void*) = NULL;
    float (*headroom_in)(void*, int) = NULL;
    int (*thresholds)(void*, const HeatThreshold**, size_t*) = NULL;
    void* mgr = NULL;
    if (void* h = dlopen("libandroid.so", RTLD_NOW)) {
        *(void**)&acquire     = dlsym(h, "AThermal_acquireManager");
        *(void**)&level_now   = dlsym(h, "AThermal_getCurrentThermalStatus");
        *(void**)&headroom_in = dlsym(h, "AThermal_getThermalHeadroom");
        *(void**)&thresholds  = dlsym(h, "AThermal_getThermalHeadroomThresholds");   /* Android 15 */
    }
    if (acquire) mgr = acquire();
    void* (*get_env)(void) = NULL;
    void* (*get_activity)(void) = NULL;
    if (void* h = dlopen("libSDL2.so", RTLD_NOW)) {
        *(void**)&get_env      = dlsym(h, "SDL_AndroidGetJNIEnv");
        *(void**)&get_activity = dlsym(h, "SDL_AndroidGetActivity");
    }
    if (mgr && thresholds) {
        const HeatThreshold* th = NULL;
        size_t n = 0;
        if (thresholds(mgr, &th, &n) == 0 && th && n) {
            std::string line;
            char item[64];
            for (size_t i = 0; i < n; i++) {
                if (th[i].headroom != th[i].headroom) continue;          /* not set */
                if (th[i].status < 1 || th[i].status > 6) continue;
                snprintf(item, sizeof item, "%s%s at %.2f", line.empty() ? "" : ", ",
                         kLevel[th[i].status], th[i].headroom);
                line += item;
            }
            if (!line.empty()) printf("[heat] this phone's throttle levels, by headroom: %s\n", line.c_str());
        }
    }
    sleep(5);
    for (;;) {
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const time_t wall = time(NULL);
        struct tm tm;
        localtime_r(&wall, &tm);
        std::string line;
        char item[160];
        snprintf(item, sizeof item, "%ld s (%02d:%02d:%02d, epoch %lld):", (long)(t1.tv_sec - t0.tv_sec),
                 tm.tm_hour, tm.tm_min, tm.tm_sec, (long long)wall);
        line += item;
        const char* sep = " ";
        if (mgr && level_now) {
            const int lv = level_now(mgr);
            if (lv >= 0 && lv <= 6) {
                snprintf(item, sizeof item, "%slevel %d (%s)", sep, lv, kLevel[lv]);
                line += item; sep = ", ";
            }
        }
        if (mgr && headroom_in) {
            const float h = headroom_in(mgr, 0);
            if (h == h) {
                snprintf(item, sizeof item, "%sheadroom %.2f, %.1f C %s severe throttling", sep, h,
                         h <= 1.f ? (1.f - h) * 30.f : (h - 1.f) * 30.f, h <= 1.f ? "below" : "past");
                line += item;
            }
        }
        HeatBattery b;
        heat_read_battery(get_env, get_activity, &b);
        if (b.ok) {
            snprintf(item, sizeof item, "; battery %.1f C", b.deci_c / 10.0);
            line += item;
            if (b.plugged) line += ", plugged in";
            else if (b.has_current && b.mv > 0) {
                /* Microamps by the book; some phones give milliamps, and no phone runs a
                 * game on under 20 mA or draws over 20 A. The sign differs too. */
                double ua = b.current < 0 ? -(double)b.current : (double)b.current;
                if (ua < 20000.0) ua *= 1000.0;
                snprintf(item, sizeof item, ", %.1f W from the battery", ua * b.mv / 1e9);
                line += item;
            } else line += ", on battery";
        }
        const std::string caps = heat_cpu_caps();
        if (!caps.empty()) { line += "; "; line += caps; }
        printf("[heat] %s\n", line.c_str());
        fflush(stdout);
        sleep(15);
    }
    return NULL;
}

/* ---- the run's own end (docs/unattended-runs.md) -----------------------------------
 * The app stops itself: nothing outside it (a script on the PC, a cable) has to be alive for a
 * test run to end. Once a second this thread checks:
 *   CELLNATIVE_RUN_SECONDS=<n>: n s since the process started (not since the first frame, so
 *     a game that never draws still ends);
 *   CELLNATIVE_ABORT_LEVEL=<n>: the throttle level at n or above for
 *     CELLNATIVE_ABORT_LEVEL_SECONDS (10) in a row;
 *   CELLNATIVE_ABORT_HEADROOM=<f>: the thermal headroom at f or above (read every 2 s; the
 *     system may answer NaN to reads closer than 1 s, which are skipped).
 * Then it closes the input file, logs why, and calls exit(0): the same quiet exit as the game's
 * own (__wrap_exit: handlers, a 3 s watchdog, the log drained, leave_quietly). */
static void* run_guard_thread(void*)
{
    prctl(PR_SET_NAME, "cn run guard", 0, 0, 0);
    const char* e;
    const int run_s = (e = getenv("CELLNATIVE_RUN_SECONDS")) ? atoi(e) : 0;
    const int ab_level = (e = getenv("CELLNATIVE_ABORT_LEVEL")) ? atoi(e) : 0;
    int ab_level_s = (e = getenv("CELLNATIVE_ABORT_LEVEL_SECONDS")) ? atoi(e) : 10;
    if (ab_level_s < 1) ab_level_s = 1;
    const float ab_head = (e = getenv("CELLNATIVE_ABORT_HEADROOM")) ? (float)atof(e) : 0.f;
    void* (*acquire)(void) = NULL;
    int (*level_now)(void*) = NULL;
    float (*headroom_in)(void*, int) = NULL;
    void* mgr = NULL;
    if ((ab_level > 0 || ab_head > 0.f)) {
        if (void* h = dlopen("libandroid.so", RTLD_NOW)) {
            *(void**)&acquire     = dlsym(h, "AThermal_acquireManager");
            *(void**)&level_now   = dlsym(h, "AThermal_getCurrentThermalStatus");
            *(void**)&headroom_in = dlsym(h, "AThermal_getThermalHeadroom");
        }
        if (acquire) mgr = acquire();
        if (!mgr) printf("[run] no thermal manager on this phone: the hot abort cannot work\n");
    }
    long long hot_since = -1;
    int lv = -1;
    float hr = -1.f;
    for (int tick = 0;; tick++) {
        sleep(1);
        const long long el = (mono_ns() - ((long long)s_run_t0.tv_sec * 1000000000LL + s_run_t0.tv_nsec)) / 1000000000LL;
        const char* why = NULL;
        char msg[160];
        if (mgr && level_now) lv = level_now(mgr);
        if (mgr && headroom_in && (tick & 1)) { const float h = headroom_in(mgr, 0); if (h == h) hr = h; }
        if (ab_level > 0 && lv >= ab_level) {
            if (hot_since < 0) hot_since = el;
            if (el - hot_since >= ab_level_s) why = "level";
        } else hot_since = -1;
        if (ab_head > 0.f && hr >= ab_head) why = "headroom";
        if (why) {
            snprintf(msg, sizeof msg, "[run] aborted hot at %llds, level %d, headroom %.2f (by the %s limit)",
                     el, lv, hr, why);
        } else if (run_s > 0 && el >= run_s) {
            snprintf(msg, sizeof msg, "[run] complete after %llds (the game flipped %u times)", el, s_frames);
        } else continue;
        input_finish();
        printf("%s\n", msg);
        fflush(stdout);
        exit(0);
    }
    return NULL;
}

static void start_run_guard()
{
    if (!getenv("CELLNATIVE_RUN_SECONDS") && !getenv("CELLNATIVE_ABORT_LEVEL") && !getenv("CELLNATIVE_ABORT_HEADROOM"))
        return;
    printf("[run] this run ends itself: %s s, abort at level %s for %s s, headroom %s\n",
           getenv("CELLNATIVE_RUN_SECONDS") ? getenv("CELLNATIVE_RUN_SECONDS") : "no limit",
           getenv("CELLNATIVE_ABORT_LEVEL") ? getenv("CELLNATIVE_ABORT_LEVEL") : "-",
           getenv("CELLNATIVE_ABORT_LEVEL_SECONDS") ? getenv("CELLNATIVE_ABORT_LEVEL_SECONDS") : "10",
           getenv("CELLNATIVE_ABORT_HEADROOM") ? getenv("CELLNATIVE_ABORT_HEADROOM") : "-");
    pthread_t t;
    if (pthread_create(&t, NULL, run_guard_thread, NULL) == 0) pthread_detach(t);
    else printf("[run] no guard thread (%s): this run will NOT end itself\n", strerror(errno));
}

/* ---- the same save for every run -----------------------------------------------------
 * CELLNATIVE_SAVE_SNAPSHOT=<name>: a replay is only the same run twice if the game starts from
 * the same save, and SSX saves while it plays. The first run with a name copies the save folder
 * to <root>/.cellnative_snapshots/<name>; every later run with that name puts the copy back
 * before the game starts, keeping what it replaced in <name>.replaced (one, the last). Remove
 * the setting to play on from the save as it is. */
static int copy_tree(const std::string& from, const std::string& to, int depth)
{
    if (depth > 8) return -1;
    DIR* d = opendir(from.c_str());
    if (!d) return -1;
    mkdir(to.c_str(), 0700);
    int n = 0;
    while (struct dirent* de = readdir(d)) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        const std::string a = from + "/" + de->d_name, b = to + "/" + de->d_name;
        struct stat st;
        if (lstat(a.c_str(), &st) != 0) { n = -1; break; }
        if (S_ISDIR(st.st_mode)) { const int k = copy_tree(a, b, depth + 1); if (k < 0) { n = -1; break; } n += k; continue; }
        if (!S_ISREG(st.st_mode)) continue;
        FILE* in = fopen(a.c_str(), "rb");
        FILE* out = in ? fopen(b.c_str(), "wb") : NULL;
        bool ok = in && out;
        char buf[65536];
        size_t r;
        while (ok && (r = fread(buf, 1, sizeof buf, in)) > 0) ok = fwrite(buf, 1, r, out) == r;
        if (in) fclose(in);
        if (out && fclose(out) != 0) ok = false;
        if (!ok) { n = -1; break; }
        n++;
    }
    closedir(d);
    return n;
}

static void remove_tree(const std::string& path, int depth)
{
    if (depth > 8) return;
    if (DIR* d = opendir(path.c_str())) {
        while (struct dirent* de = readdir(d)) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            const std::string a = path + "/" + de->d_name;
            struct stat st;
            if (lstat(a.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) remove_tree(a, depth + 1);
            else unlink(a.c_str());
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

static void save_snapshot(const char* root)
{
    const char* name = getenv("CELLNATIVE_SAVE_SNAPSHOT");
    if (!name) return;
    if (!input_name_ok(name) || !root || !*root) { printf("[run] save snapshot: '%s' is not a usable name\n", name); return; }
    /* where cellSaveData.c keeps the saves: PS3_GAMEDATA_ROOT, or ./gamedata under the root */
    const char* gd = getenv("PS3_GAMEDATA_ROOT");
    const std::string saves = (gd && *gd ? std::string(gd) : std::string(root) + "/gamedata") +
                              "/dev_hdd0/home/00000001/savedata";
    const std::string dir = std::string(root) + "/.cellnative_snapshots";
    const std::string snap = dir + "/" + name;
    mkdir(dir.c_str(), 0700);
    struct stat st;
    if (stat(snap.c_str(), &st) != 0) {
        if (stat(saves.c_str(), &st) != 0) { printf("[run] save snapshot %s: no save folder at %s; nothing kept\n", name, saves.c_str()); return; }
        const int n = copy_tree(saves, snap, 0);
        if (n < 0) { remove_tree(snap, 0); printf("[run] save snapshot %s: the copy failed (%s); nothing kept\n", name, strerror(errno)); return; }
        printf("[run] save snapshot %s taken: %d files from %s; every run with this name starts from it\n", name, n, saves.c_str());
        return;
    }
    const std::string old = snap + ".replaced";
    remove_tree(old, 0);
    if (stat(saves.c_str(), &st) == 0 && rename(saves.c_str(), old.c_str()) != 0) {
        printf("[run] save snapshot %s: could not move the current save aside (%s); the save is left as it is\n", name, strerror(errno));
        return;
    }
    const int n = copy_tree(snap, saves, 0);
    if (n < 0) {
        remove_tree(saves, 0);
        rename(old.c_str(), saves.c_str());
        printf("[run] save snapshot %s: the copy back failed; the save is left as it was\n", name);
        return;
    }
    printf("[run] save snapshot %s put back: %d files; the save it replaced is in %s\n", name, n, old.c_str());
}

static void start_heat_report()
{
    const char* e = getenv("CELLNATIVE_HEAT");
    if (e && e[0] == '0') return;
    pthread_t t;
    if (pthread_create(&t, NULL, heat_thread, NULL) == 0) pthread_detach(t);
}

static void start_cpu_report()
{
    const char* e = getenv("CELLNATIVE_CPU");
    const bool show = !(e && e[0] == '0');
    adpf_init();
    /* The thread also moves the SPU threads to their cores (the core split, CELLNATIVE_CORES_SPU,
     * CELLNATIVE_CLOCK_CAP_SPU): without it they would stay on the other threads' cores. */
    const bool place_spu = getenv("CELLNATIVE_CORES_SPU") || getenv("CELLNATIVE_CLOCK_CAP_SPU") ||
                           (!getenv("CELLNATIVE_CORES") && core_split_default());
    if (!show && s_adpf.off && !place_spu) return;
    pthread_t t;
    if (pthread_create(&t, NULL, cpu_report_thread, show ? (void*)1 : NULL) == 0) pthread_detach(t);
}

extern "C" __attribute__((visibility("default")))
int SDL_main(int argc, char** argv)
{
    clock_gettime(CLOCK_MONOTONIC, &s_run_t0);
    redirect_output(argc > 3 ? argv[3] : NULL);
    install_crash_report();
    atexit(leave_quietly);
    atexit(input_finish);               /* registered after, so it runs before leave_quietly */
    if (argc < 2 || !argv[1] || !*argv[1]) {
        printf("[cellnative] no ELF given\n");
        return 1;
    }

    /* The Vulkan backend renders offscreen unless asked for a window; on a
     * phone the window is the whole screen. */
    setenv("PS3RECOMP_VK_WINDOW", "1", 0);
    /* Run the game's own PS3 shaders (translated to SPIR-V with glslang) instead of the
     * fixed-function fallback; a runtime built without glslang ignores this. */
    setenv("PS3RECOMP_VK_GUEST_PROGRAMS", "1", 0);
    setenv("PS3RECOMP_FULLSCREEN", "1", 0);
    /* The runtime logs every wait when stderr is not a terminal, which on a phone is
     * always: hundreds of thousands of lines a minute through one lock slow the game
     * down. Quiet by default; PS3_VERBOSE=1 in a game's Extra settings brings it back. */
    setenv("PS3_VERBOSE", "0", 0);
    /* Each SPU thread remembers its own MFC engine instead of taking the shared
     * registry lock on every channel access (six SPU threads bounced that lock). */
    setenv("SPU_MFC_LOOKUP_CACHE", "1", 0);
    /* SPU code runs with the CPU rounding toward zero and flushing denormals, as an SPU
     * does, so each single-precision float op is one native instruction instead of a
     * corrected sequence (about three times the throughput). Results are bit-identical:
     * checked on arm64 against the exact reference (test_spu_float_neon / _exact). */
    setenv("SPU_FLOAT_RZ", "1", 0);
    /* Draws are recorded into one command buffer and submitted together. Unbatched, the
     * Vulkan backend submits every draw on its own and waits for the GPU each time: cheap
     * on a desktop card, 1-2 ms a draw on a phone (SSX's home screen: 67 waits and 100 ms
     * a frame). VK_DRAW_BATCH=0 in Extra settings goes back to one submit per draw. */
    setenv("VK_DRAW_BATCH", "1", 0);
    /* Every couple of seconds, what the sound output is doing: which blocks of the game's
     * audio ring hold sound and the loudest sample mixed (0 = the game sends silence). */
    setenv("AUDIO_PEAK", "1", 0);
    setenv("AUDIO_RATE", "1", 0);
    if (argc > 6 && argv[6] && *argv[6]) {
        std::string all = argv[6];
        size_t start = 0;
        while (start < all.size()) {
            size_t end = all.find('\n', start);
            if (end == std::string::npos) end = all.size();
            std::string kv = all.substr(start, end - start);
            start = end + 1;
            size_t eq = kv.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            setenv(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str(), 1);
            printf("[cellnative] setting %s\n", kv.c_str());
        }
    }
    /* Settings sent from the PC, for testing with the phone on USB: NAME=value lines in
     * CellNative/settings/<ID>.txt on the phone's storage (the ID is the log's name) are
     * applied after the game's Extra settings and win over them, so a test does not have
     * to go through the screen:
     *     adb push BLUS30849.txt /sdcard/CellNative/settings/
     * Lines starting with # are skipped. Delete the file to go back to the app's own. */
    if (argc > 3 && argv[3] && *argv[3]) {
        std::string id = argv[3];
        const size_t slash = id.find_last_of('/');
        if (slash != std::string::npos) id = id.substr(slash + 1);
        const size_t dot = id.rfind('.');
        if (dot != std::string::npos) id = id.substr(0, dot);
        /* <ID>.once.txt (a test run from the PC) is applied after <ID>.txt and wins over it,
         * for this start only: it is renamed to <ID>.once.used.txt before the game starts, so
         * a later start, by anybody, with the phone on USB or not, never runs with a test's
         * settings (a replay, a save snapshot put back, a self-exit). */
        const char* const names[2] = { ".txt", ".once.txt" };
        for (int which = 0; which < 2; which++) {
            const std::string name = id + names[which];
            const std::string path = "/storage/emulated/0/CellNative/settings/" + name;
            FILE* f = fopen(path.c_str(), "r");
            if (!f) continue;
            if (which == 1) {
                const std::string used = "/storage/emulated/0/CellNative/settings/" + id + ".once.used.txt";
                if (rename(path.c_str(), used.c_str()) == 0)
                    printf("[cellnative] the settings for one run, %s, are used now (renamed to %s.once.used.txt)\n",
                           name.c_str(), id.c_str());
                else if (unlink(path.c_str()) == 0)
                    printf("[cellnative] the settings for one run, %s, are used now (deleted)\n", name.c_str());
                else
                    printf("[cellnative] WARNING: %s could not be renamed or deleted (%s): the next start "
                           "will use it again\n", name.c_str(), strerror(errno));
            }
            char line[1024];
            while (fgets(line, sizeof line, f)) {
                std::string kv = line;
                while (!kv.empty() && (kv.back() == '\n' || kv.back() == '\r' || kv.back() == ' ')) kv.pop_back();
                const size_t eq = kv.find('=');
                if (kv.empty() || kv[0] == '#' || eq == std::string::npos || eq == 0) continue;
                setenv(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str(), 1);
                printf("[cellnative] setting %s (from CellNative/settings/%s)\n", kv.c_str(), name.c_str());
            }
            fclose(f);
        }
    }
    start_run_guard();                  /* first: the run ends itself whatever comes next */
    /* Heat tests: the cores and the clock cap of the game's threads (see parse_cores). Here,
     * before this thread starts any other of the game's. */
    const char* cores_s = getenv("CELLNATIVE_CORES");
    if (!cores_s && core_split_default()) {
        cores_s = "4-7";
        const char* sc = getenv("CELLNATIVE_CORES_SPU");
        printf("[cellnative] the core split (the default on this phone): SPU threads on cores %s, the "
               "other game threads on 4-7 (CELLNATIVE_CORE_SPLIT=0 turns it off)\n", sc ? sc : "0-3");
    }
    if (const char* cs = cores_s) {
        cpu_set_t set;
        const bool any = parse_cores(cs, &set);
        if (any && sched_setaffinity(0, sizeof set, &set) == 0)
            printf("[cellnative] the game's threads are kept to cores %s (%d of them; CELLNATIVE_CORES)\n", cs, CPU_COUNT(&set));
        else
            printf("[cellnative] CELLNATIVE_CORES=%s was not applied: %s\n", cs, any ? strerror(errno) : "no cores in it");
    }
    if (const char* ks = getenv("CELLNATIVE_CLOCK_CAP")) {
        const int pct = atoi(ks);
        if (pct > 0 && set_clock_cap(0, pct))
            printf("[cellnative] the game's threads ask for at most %d%% of the fastest core's full speed "
                   "(CELLNATIVE_CLOCK_CAP; the system reads it back as %d%%)\n", pct, get_clock_cap(0));
        else
            printf("[cellnative] CELLNATIVE_CLOCK_CAP=%s was not applied: %s\n", ks, pct > 0 ? strerror(errno) : "not a percentage");
    }
    const char* root = argc > 2 ? argv[2] : "";
    if (root && *root) {
        /* Every PS3 device maps under this root, and cellFs's relative
         * "gamedata/..." paths resolve against the working directory: both
         * must be the writable folder, never the read-only "/" Android starts in. */
        char tmp[1024];
        snprintf(tmp, sizeof tmp, "%s", root);
        for (char* p = tmp + 1; *p; p++)
            if (*p == '/') { *p = 0; mkdir(tmp, 0700); *p = '/'; }
        mkdir(tmp, 0700);
        if (chdir(root) != 0) printf("[cellnative] chdir(%s) failed: %s\n", root, strerror(errno));
        setenv("PS3_VFS_ROOT", root, 1);
        /* Shader caches, kept between runs so each shader's translation and the GPU driver's
         * compile happen once ever, not once per run (a hitch each time). A dot name: no
         * PS3 path can map here. */
        std::string sc = std::string(root) + "/.cellnative_shadercache";
        mkdir(sc.c_str(), 0700);
        mkdir((sc + "/spirv").c_str(), 0700);
        setenv("PS3RECOMP_SPIRV_CACHE", (sc + "/spirv").c_str(), 0);
        setenv("PS3RECOMP_VK_PIPELINE_CACHE", (sc + "/vk_pipelines.bin").c_str(), 0);
    }

    printf("[cellnative] ELF:      %s\n", argv[1]);
    printf("[cellnative] VFS root: %s\n", root && *root ? root : "(from ELF path)");
    const bool have_apks = argc > 4 && argv[4] && *argv[4];
    const bool have_sources = argc > 5 && argv[5] && *argv[5];
    if (have_apks || have_sources) {
        char msg[1024];
        std::string spec;
        if (have_apks) {
            std::string list = argv[4];
            size_t start = 0;
            while (start <= list.size()) {
                size_t end = list.find(':', start);
                if (end == std::string::npos) end = list.size();
                if (end > start) spec += "apk:" + list.substr(start, end - start) + "\n";
                start = end + 1;
            }
        }
        if (have_sources) spec += argv[5];
        const int n = cellnative_vfs_init(root, spec.c_str(), msg, sizeof msg);
        printf("[cellnative] game data: %s\n", n > 0 ? msg : n == 0 ? "none packed in this app" : msg);
        if (n < 0) {
            printf("[cellnative] cannot read the game data packed in this app; stopping\n");
            fflush(stdout);
            exit(2);
        }
    }

    {
        std::string gid = argc > 3 && argv[3] ? argv[3] : "";
        const size_t sl = gid.find_last_of('/');
        if (sl != std::string::npos) gid = gid.substr(sl + 1);
        const size_t dt = gid.rfind('.');
        if (dt != std::string::npos) gid = gid.substr(0, dt);
        save_snapshot(root);
        start_input(gid.c_str());
    }
    start_cpu_report();
    start_heat_report();
    start_request_thread();
    start_profiler();
    start_pgo();
    char* args[] = { argv[0], argv[1], NULL };
    const int rc = cellnative_port_main(2, args);
    printf("[cellnative] title returned %d\n", rc);
    exit(rc);                           /* the same quiet exit as sys_process_exit */
}

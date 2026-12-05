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
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/resource.h>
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

/* GameActivity.nativeSetPad(): the on-screen controls, as PS3 pad port 0 (CELL_PAD_CTRL_*
 * buttons, sticks 0..255 with 128 centred). False if the runtime predates touch input. */
extern "C" JNIEXPORT jboolean JNICALL
Java_org_cellnative_player_GameActivity_nativeSetPad(JNIEnv*, jclass, jint buttons,
                                                     jint lx, jint ly, jint rx, jint ry)
{
    if (!ps3recomp_touch_pad_set) return JNI_FALSE;
    ps3recomp_touch_pad_set((unsigned)buttons, (unsigned)lx, (unsigned)ly, (unsigned)rx, (unsigned)ry);
    return JNI_TRUE;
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
    APerformanceHintManager* mgr;
    APerformanceHintSession* session;
    int64_t target_ns;
    int off;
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
    if (!s_adpf.get_manager || !s_adpf.create || !s_adpf.report || !s_adpf.update_target) {
        printf("[adpf] performance hints not available on this phone\n");
        s_adpf.off = 1;
        return;
    }
    s_adpf.mgr = s_adpf.get_manager();
    if (!s_adpf.mgr) { printf("[adpf] no performance hint manager\n"); s_adpf.off = 1; }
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
    } else if (s_adpf.set_threads) {
        std::vector<pid_t> p(tids.begin(), tids.end());
        s_adpf.set_threads(s_adpf.session, p.data(), p.size());
    } else if (s_adpf.close) {        /* Android 13: no setThreads, so start a new session */
        s_adpf.close(s_adpf.session);
        s_adpf.session = s_adpf.create(s_adpf.mgr, tids.data(), tids.size(), s_adpf.target_ns);
        if (!s_adpf.session) s_adpf.off = 1;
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

static void* cpu_report_thread(void* arg)
{
    prctl(PR_SET_NAME, "cn cpu report", 0, 0, 0);
    const bool show = arg != NULL;          /* print [cpu] lines; off still feeds ADPF */
    const char* pe = getenv("CELLNATIVE_PRIO");
    const bool prio = !(pe && pe[0] == '0');
    std::vector<int32_t> adpf_tids;
    const long hz = sysconf(_SC_CLK_TCK) > 0 ? sysconf(_SC_CLK_TCK) : 100;
    std::map<int, unsigned long long> last;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        sleep(5);
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const double secs = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        t0 = t1;
        std::vector<std::pair<double, std::string>> rows;
        std::map<int, unsigned long long> now;
        double total = 0;
        std::vector<std::pair<double, int32_t>> busy;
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
            if (it == last.end()) continue;
            if (pct >= 3.0) rows.push_back({ pct, name });
            if (pct >= 10.0 && name.compare(0, 3, "cn ") != 0) busy.push_back({ pct, tid });
        }
        closedir(d);
        last.swap(now);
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
    if (k != std::string::npos) return n.substr(k + 1);          /* spu_<image hash>_spu_func_X -> spu_func_X */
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

static void start_cpu_report()
{
    const char* e = getenv("CELLNATIVE_CPU");
    const bool show = !(e && e[0] == '0');
    adpf_init();
    if (!show && s_adpf.off) return;
    pthread_t t;
    if (pthread_create(&t, NULL, cpu_report_thread, show ? (void*)1 : NULL) == 0) pthread_detach(t);
}

extern "C" __attribute__((visibility("default")))
int SDL_main(int argc, char** argv)
{
    redirect_output(argc > 3 ? argv[3] : NULL);
    install_crash_report();
    atexit(leave_quietly);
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

    start_cpu_report();
    start_profiler();
    start_pgo();
    char* args[] = { argv[0], argv[1], NULL };
    const int rc = cellnative_port_main(2, args);
    printf("[cellnative] title returned %d\n", rc);
    exit(rc);                           /* the same quiet exit as sys_process_exit */
}

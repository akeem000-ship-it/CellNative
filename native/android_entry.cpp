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
static volatile float s_fps_display = -1.f, s_fps_guest = -1.f, s_ms_avg = -1.f, s_ms_p95 = -1.f;

static void note_line(const char* line)
{
    if (strncmp(line, "[RSX FPS]", 9) != 0) return;
    float d, g, a, p;
    if (sscanf(line, "[RSX FPS] display=%f guest=%f avg_ms=%f p95_ms=%f", &d, &g, &a, &p) == 4) {
        s_fps_display = d; s_fps_guest = g; s_ms_avg = a; s_ms_p95 = p;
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

/* GameActivity.nativeStats(): {display fps, game fps, average ms, p95 ms}, -1 until known. */
extern "C" JNIEXPORT jfloatArray JNICALL
Java_org_cellnative_player_GameActivity_nativeStats(JNIEnv* env, jclass)
{
    jfloatArray out = env->NewFloatArray(4);
    if (out) {
        const jfloat v[4] = { s_fps_display, s_fps_guest, s_ms_avg, s_ms_p95 };
        env->SetFloatArrayRegion(out, 0, 4, v);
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

/* ---- CPU report -----------------------------------------------------------------
 * Every 5 s, one log line with the busiest threads and how much of a core each used
 * ("ppu LoopRender 97%"). A game thread near 100% means its code is too slow for the
 * frame; game threads far below while the frame rate is low mean they are waiting on
 * each other. Reads /proc, which costs well under a millisecond. CELLNATIVE_CPU=0 turns
 * it off. */
static void* cpu_report_thread(void*)
{
    prctl(PR_SET_NAME, "cn cpu report", 0, 0, 0);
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
            if (it == last.end()) continue;
            const double pct = 100.0 * (double)(ticks - it->second) / hz / secs;
            total += pct;
            if (pct >= 3.0) rows.push_back({ pct, name });
        }
        closedir(d);
        last.swap(now);
        if (rows.empty() && total == 0) continue;
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string line;
        char item[96];
        for (size_t i = 0; i < rows.size() && i < 12; i++) {
            snprintf(item, sizeof item, "%s%s %.0f%%", i ? " | " : "", rows[i].second.c_str(), rows[i].first);
            line += item;
        }
        printf("[cpu] total %.0f%% of one core: %s\n", total, line.c_str());
        fflush(stdout);
    }
    return NULL;
}

static void start_cpu_report()
{
    const char* e = getenv("CELLNATIVE_CPU");
    if (e && e[0] == '0') return;
    pthread_t t;
    if (pthread_create(&t, NULL, cpu_report_thread, NULL) == 0) pthread_detach(t);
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
    char* args[] = { argv[0], argv[1], NULL };
    const int rc = cellnative_port_main(2, args);
    printf("[cellnative] title returned %d\n", rc);
    exit(rc);                           /* the same quiet exit as sys_process_exit */
}

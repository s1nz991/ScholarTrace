#ifndef ST_PLATFORM_H
#define ST_PLATFORM_H

/*
 * Cross-platform OS abstraction for ScholarTrace (POSIX Linux/macOS + Native Windows 10/11).
 * Uses native Win32 SRWLOCK, _beginthreadex, CreateProcessA (CREATE_NO_WINDOW), and Winsock2
 * on Windows so no POSIX emulation layer (WSL/Cygwin) or libwinpthread DLL is required.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <io.h>
#include <process.h>
#include <psapi.h>
#include <sys/stat.h>

#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#ifndef strncasecmp
#define strncasecmp _strnicmp
#endif

static inline int st_mkdir_one(const char *path) {
    return _mkdir(path);
}

static inline int st_getpid(void) {
    return _getpid();
}

static inline int st_unlink_file(const char *path) {
    return _unlink(path);
}

static inline void st_gmtime_utc(const time_t *t, struct tm *out_tm) {
    memset(out_tm, 0, sizeof(*out_tm));
    gmtime_s(out_tm, t);
}

static inline long long st_monotonic_ms(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (freq.QuadPart > 0) {
        return (long long)((now.QuadPart * 1000LL) / freq.QuadPart);
    }
    return (long long)GetTickCount64();
}

static inline double st_monotonic_ms_f64(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (freq.QuadPart > 0) {
        return ((double)now.QuadPart * 1000.0) / (double)freq.QuadPart;
    }
    return (double)GetTickCount64();
}

static inline uint64_t st_realtime_entropy_u64(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui;
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return (uint64_t)ui.QuadPart;
}

static inline void st_sleep_ms(long ms) {
    if (ms > 0) Sleep((DWORD)ms);
}

/* Native Win32 SRWLOCK mutex (static zero-init safe, zero external DLLs) */
typedef SRWLOCK st_mutex_t;
#define ST_MUTEX_INITIALIZER SRWLOCK_INIT

static inline void st_mutex_init(st_mutex_t *m) { InitializeSRWLock(m); }
static inline void st_mutex_lock(st_mutex_t *m) { AcquireSRWLockExclusive(m); }
static inline void st_mutex_unlock(st_mutex_t *m) { ReleaseSRWLockExclusive(m); }
static inline void st_mutex_destroy(st_mutex_t *m) { (void)m; }

typedef HANDLE st_thread_t;

typedef struct {
    void *(*fn)(void *);
    void *arg;
} StWinThreadTrampoline;

static unsigned __stdcall st_win_thread_entry(void *raw) {
    StWinThreadTrampoline *tr = (StWinThreadTrampoline *)raw;
    void *(*fn)(void *) = tr->fn;
    void *arg = tr->arg;
    free(tr);
    fn(arg);
    return 0;
}

static inline int st_thread_create(st_thread_t *tid, void *(*fn)(void *), void *arg) {
    StWinThreadTrampoline *tr = (StWinThreadTrampoline *)malloc(sizeof(StWinThreadTrampoline));
    if (!tr) return -1;
    tr->fn = fn;
    tr->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, st_win_thread_entry, tr, 0, NULL);
    if (h == 0) {
        free(tr);
        return -1;
    }
    *tid = (HANDLE)h;
    return 0;
}

static inline void st_thread_join(st_thread_t tid) {
    if (tid) {
        WaitForSingleObject(tid, INFINITE);
        CloseHandle(tid);
    }
}

static inline int st_thread_create_detached(void *(*fn)(void *), void *arg) {
    st_thread_t tid = NULL;
    if (st_thread_create(&tid, fn, arg) != 0) return -1;
    CloseHandle(tid);
    return 0;
}

static inline void st_net_init_once(void) {
    static volatile LONG inited = 0;
    if (InterlockedCompareExchange(&inited, 1, 0) == 0) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
}

/* Create a uniquely named empty temp file in %TEMP% */
static inline int st_create_temp_file(const char *prefix, char *out_path, size_t out_sz) {
    if (!out_path || out_sz < MAX_PATH) return -1;
    char tmp_dir[MAX_PATH];
    DWORD dlen = GetTempPathA((DWORD)sizeof(tmp_dir), tmp_dir);
    if (dlen == 0 || dlen >= sizeof(tmp_dir)) {
        snprintf(tmp_dir, sizeof(tmp_dir), ".");
    }
    char pfx[4] = "stx";
    if (prefix && prefix[0]) {
        pfx[0] = prefix[0];
        pfx[1] = prefix[1] ? prefix[1] : 'x';
        pfx[2] = (prefix[1] && prefix[2]) ? prefix[2] : '0';
        pfx[3] = '\0';
    }
    if (GetTempFileNameA(tmp_dir, pfx, 0, out_path) == 0) {
        return -1;
    }
    return 0;
}

/* Escape one argument per Windows CreateProcess / CommandLineToArgvW quoting rules */
static inline int st_win32_append_arg(char **buf, size_t *len, size_t *cap, const char *arg, bool first) {
    if (!arg) arg = "";
    size_t alen = strlen(arg);
    bool needs_quotes = (alen == 0);
    for (size_t i = 0; i < alen; i++) {
        if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"' || arg[i] == '\n' || arg[i] == '\v') {
            needs_quotes = true;
            break;
        }
    }

    size_t worst = *len + alen * 2 + 8;
    if (worst >= *cap) {
        size_t next = (*cap == 0) ? 512 : *cap;
        while (next <= worst) next *= 2;
        char *g = (char *)realloc(*buf, next);
        if (!g) return -1;
        *buf = g;
        *cap = next;
    }

    if (!first) (*buf)[(*len)++] = ' ';
    if (!needs_quotes) {
        memcpy(*buf + *len, arg, alen);
        *len += alen;
    } else {
        (*buf)[(*len)++] = '"';
        size_t bs = 0;
        for (size_t i = 0; i < alen; i++) {
            if (arg[i] == '\\') {
                bs++;
            } else if (arg[i] == '"') {
                for (size_t k = 0; k < bs * 2 + 1; k++) (*buf)[(*len)++] = '\\';
                (*buf)[(*len)++] = '"';
                bs = 0;
            } else {
                for (size_t k = 0; k < bs; k++) (*buf)[(*len)++] = '\\';
                bs = 0;
                (*buf)[(*len)++] = arg[i];
            }
        }
        for (size_t k = 0; k < bs * 2; k++) (*buf)[(*len)++] = '\\';
        (*buf)[(*len)++] = '"';
    }
    (*buf)[*len] = '\0';
    return 0;
}

/* Run an external executable directly via Win32 CreateProcessA (zero shell, CREATE_NO_WINDOW).
 * Returns 0 on wait completion (exit code stored in *out_exit_code), or -1 on spawn/cancel/timeout failure.
 */
static inline int st_win32_run_process(
    const char *const *argv,
    const char *stdout_path,
    const char *stderr_path,
    int timeout_sec,
    const volatile int *cancel_flag,
    int *out_exit_code,
    bool *out_timed_out,
    bool *out_cancelled
) {
    if (out_exit_code) *out_exit_code = -1;
    if (out_timed_out) *out_timed_out = false;
    if (out_cancelled) *out_cancelled = false;
    if (!argv || !argv[0]) return -1;

    char *cmdline = NULL;
    size_t clen = 0, ccap = 0;
    for (size_t i = 0; argv[i] != NULL; i++) {
        if (st_win32_append_arg(&cmdline, &clen, &ccap, argv[i], i == 0) != 0) {
            free(cmdline);
            return -1;
        }
    }

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hOut = INVALID_HANDLE_VALUE;
    HANDLE hErr = INVALID_HANDLE_VALUE;
    HANDLE hNul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    if (stdout_path && stdout_path[0]) {
        hOut = CreateFileA(stdout_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (stderr_path && stderr_path[0]) {
        hErr = CreateFileA(stderr_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = (hNul != INVALID_HANDLE_VALUE) ? hNul : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = (hOut != INVALID_HANDLE_VALUE) ? hOut : ((hNul != INVALID_HANDLE_VALUE) ? hNul : GetStdHandle(STD_OUTPUT_HANDLE));
    si.hStdError = (hErr != INVALID_HANDLE_VALUE) ? hErr : ((hNul != INVALID_HANDLE_VALUE) ? hNul : GetStdHandle(STD_ERROR_HANDLE));

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    BOOL ok = CreateProcessA(
        NULL,
        cmdline,
        NULL,
        NULL,
        TRUE,
        CREATE_NO_WINDOW,
        NULL,
        NULL,
        &si,
        &pi
    );

    free(cmdline);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        if (out_exit_code) *out_exit_code = 127;
        return -1;
    }

    long long start_ms = st_monotonic_ms();
    long long limit_ms = (timeout_sec > 0) ? ((long long)timeout_sec * 1000LL) : 0LL;

    for (;;) {
        DWORD wr = WaitForSingleObject(pi.hProcess, 25);
        if (wr == WAIT_OBJECT_0) {
            DWORD ec = 0;
            GetExitCodeProcess(pi.hProcess, &ec);
            if (out_exit_code) *out_exit_code = (int)ec;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 0;
        }
        if (cancel_flag && *cancel_flag) {
            if (out_cancelled) *out_cancelled = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return -1;
        }
        if (limit_ms > 0 && (st_monotonic_ms() - start_ms) > limit_ms) {
            if (out_timed_out) *out_timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return -1;
        }
    }
}

#else /* POSIX (Ubuntu / Linux / macOS) */

#include <pthread.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static inline int st_mkdir_one(const char *path) {
    return mkdir(path, 0755);
}

static inline int st_getpid(void) {
    return (int)getpid();
}

static inline int st_unlink_file(const char *path) {
    return unlink(path);
}

static inline void st_gmtime_utc(const time_t *t, struct tm *out_tm) {
    memset(out_tm, 0, sizeof(*out_tm));
    gmtime_r(t, out_tm);
}

static inline long long st_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static inline double st_monotonic_ms_f64(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static inline uint64_t st_realtime_entropy_u64(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ((uint64_t)ts.tv_sec << 20) ^ (uint64_t)ts.tv_nsec;
}

static inline void st_sleep_ms(long ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;
    nanosleep(&ts, NULL);
}

typedef pthread_mutex_t st_mutex_t;
#define ST_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER

static inline void st_mutex_init(st_mutex_t *m) { pthread_mutex_init(m, NULL); }
static inline void st_mutex_lock(st_mutex_t *m) { pthread_mutex_lock(m); }
static inline void st_mutex_unlock(st_mutex_t *m) { pthread_mutex_unlock(m); }
static inline void st_mutex_destroy(st_mutex_t *m) { pthread_mutex_destroy(m); }

typedef pthread_t st_thread_t;

static inline int st_thread_create(st_thread_t *tid, void *(*fn)(void *), void *arg) {
    return pthread_create(tid, NULL, fn, arg);
}

static inline void st_thread_join(st_thread_t tid) {
    pthread_join(tid, NULL);
}

static inline int st_thread_create_detached(void *(*fn)(void *), void *arg) {
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&tid, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc;
}

static inline void st_net_init_once(void) {
    /* No-op on POSIX */
}

static inline int st_create_temp_file(const char *prefix, char *out_path, size_t out_sz) {
    if (!out_path || out_sz < 32) return -1;
    const char *tmp_dir = getenv("TMPDIR");
    if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
    size_t dlen = strlen(tmp_dir);
    while (dlen > 1 && tmp_dir[dlen - 1] == '/') dlen--;
    int n = snprintf(out_path, out_sz, "%.*s/%s_XXXXXX", (int)dlen, tmp_dir, (prefix && *prefix) ? prefix : "st_tmp");
    if (n < 0 || (size_t)n >= out_sz) return -1;
    int fd = mkstemp(out_path);
    if (fd < 0) return -1;
    close(fd);
    return 0;
}

#endif /* _WIN32 */

/* Cross-platform path separator helper */
static inline bool st_is_path_sep(char c) {
    return c == '/' || c == '\\';
}

#endif /* ST_PLATFORM_H */

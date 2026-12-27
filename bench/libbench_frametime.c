#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/*
 * libbench_frametime.so: LD_PRELOAD ground-truth frame presentation hook.
 *
 * Intercepts eglSwapBuffers, glXSwapBuffers, and vkQueuePresentKHR both via
 * direct PLT symbol interposition and dynamic loader lookup wrappers
 * (eglGetProcAddress, glXGetProcAddress, glXGetProcAddressARB,
 * vkGetDeviceProcAddr, vkGetInstanceProcAddr).
 *
 * Environment variables:
 *   BENCH_FRAMETIME_CSV      Output CSV path. If unset, hook is passive.
 *   BENCH_FRAMETIME_PER_PID  If "1", append ".<pid>" before ".csv" so
 *                            multi-process apps (Electron/Chromium) never
 *                            clobber each other's output.
 *   BENCH_FRAMETIME_LOG      If "1", print a summary line to stderr on exit.
 */

#define BUF_CAP 65536
#define FLUSH_FRAMES 32

typedef unsigned int (*pfn_eglSwapBuffers)(void *dpy, void *surface);
typedef void (*pfn_glXSwapBuffers)(void *dpy, unsigned long drawable);
typedef int (*pfn_vkQueuePresentKHR)(void *queue, const void *pPresentInfo);
typedef void *(*pfn_glFenceSync)(unsigned int condition, unsigned int flags);

typedef void *(*pfn_eglGetProcAddress)(const char *procname);
typedef void *(*pfn_glXGetProcAddress)(const char *procname);
typedef void *(*pfn_vkGetDeviceProcAddr)(void *device, const char *pName);
typedef void *(*pfn_vkGetInstanceProcAddr)(void *instance, const char *pName);

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_fd = -1;
static int g_init_done = 0;
static int g_enabled = 0;
static int g_log_summary = 0;
static int g_hook_fence_sync = 0;

static uint64_t g_start_ns = 0;
static uint64_t g_first_frame_ns = 0;
static uint64_t g_last_ns = 0;
static uint64_t g_frame_count = 0;

static char g_out_path[512];
static char g_buf[BUF_CAP];
static size_t g_buf_len = 0;
static uint64_t g_since_flush = 0;

static _Atomic(pfn_eglSwapBuffers) g_real_eglSwapBuffers = NULL;
static _Atomic(pfn_glXSwapBuffers) g_real_glXSwapBuffers = NULL;
static _Atomic(pfn_vkQueuePresentKHR) g_real_vkQueuePresentKHR = NULL;
static _Atomic(pfn_glFenceSync) g_real_glFenceSync = NULL;

static _Atomic(pfn_eglGetProcAddress) g_real_eglGetProcAddress = NULL;
static _Atomic(pfn_glXGetProcAddress) g_real_glXGetProcAddress = NULL;
static _Atomic(pfn_glXGetProcAddress) g_real_glXGetProcAddressARB = NULL;
static _Atomic(pfn_vkGetDeviceProcAddr) g_real_vkGetDeviceProcAddr = NULL;
static _Atomic(pfn_vkGetInstanceProcAddr) g_real_vkGetInstanceProcAddr = NULL;

static struct sigaction g_prev_sigterm;
static struct sigaction g_prev_sigint;

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void write_all_raw(int fd, const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

static void flush_locked(void) {
    if (g_fd >= 0 && g_buf_len > 0) {
        write_all_raw(g_fd, g_buf, g_buf_len);
        g_buf_len = 0;
        g_since_flush = 0;
    }
}

static void open_output_locked(void) {
    if (g_init_done) return;
    g_init_done = 1;

    const char *csv = getenv("BENCH_FRAMETIME_CSV");
    if (!csv || !csv[0]) return;

    const char *log_env = getenv("BENCH_FRAMETIME_LOG");
    if (log_env && strcmp(log_env, "1") == 0) g_log_summary = 1;

    const char *per_pid = getenv("BENCH_FRAMETIME_PER_PID");
    if (per_pid && strcmp(per_pid, "1") == 0) {
        const char *dot = strrchr(csv, '.');
        if (dot && strcmp(dot, ".csv") == 0) {
            size_t base_len = (size_t)(dot - csv);
            if (base_len + 32 < sizeof(g_out_path)) {
                snprintf(g_out_path, sizeof(g_out_path), "%.*s.pid%d.csv",
                         (int)base_len, csv, (int)getpid());
            } else {
                snprintf(g_out_path, sizeof(g_out_path), "%s.pid%d", csv, (int)getpid());
            }
        } else {
            snprintf(g_out_path, sizeof(g_out_path), "%s.pid%d", csv, (int)getpid());
        }
    } else {
        snprintf(g_out_path, sizeof(g_out_path), "%s", csv);
    }

    g_fd = open(g_out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (g_fd < 0) return;

    g_enabled = 1;
    const char *hdr = "frame_idx,timestamp_ns,dt_ns,api,since_start_ms\n";
    write_all_raw(g_fd, hdr, strlen(hdr));
}

static void record_frame(const char *api) {
    if (!g_init_done) {
        pthread_mutex_lock(&g_mu);
        open_output_locked();
        pthread_mutex_unlock(&g_mu);
    }
    if (!g_enabled) return;

    uint64_t ts = now_monotonic_ns();
    pthread_mutex_lock(&g_mu);
    if (g_fd < 0) {
        pthread_mutex_unlock(&g_mu);
        return;
    }

    uint64_t idx = g_frame_count++;
    uint64_t dt = (g_last_ns > 0 && ts >= g_last_ns) ? (ts - g_last_ns) : 0;
    if (g_first_frame_ns == 0) g_first_frame_ns = ts;
    g_last_ns = ts;

    double since_start_ms = (ts >= g_start_ns)
                                ? (double)(ts - g_start_ns) / 1000000.0
                                : 0.0;

    char line[160];
    int n = snprintf(line, sizeof(line), "%llu,%llu,%llu,%s,%.3f\n",
                     (unsigned long long)idx,
                     (unsigned long long)ts,
                     (unsigned long long)dt,
                     api,
                     since_start_ms);
    if (n > 0) {
        size_t len = (size_t)n;
        if (g_buf_len + len >= BUF_CAP) {
            flush_locked();
        }
        if (len < BUF_CAP) {
            memcpy(g_buf + g_buf_len, line, len);
            g_buf_len += len;
        }
        g_since_flush++;
        if (idx < 4 || g_since_flush >= FLUSH_FRAMES) {
            flush_locked();
        }
    }
    pthread_mutex_unlock(&g_mu);
}

static void bench_flush_and_report(void) {
    if (pthread_mutex_trylock(&g_mu) == 0) {
        flush_locked();
        int fd = g_fd;
        uint64_t frames = g_frame_count;
        uint64_t first = g_first_frame_ns;
        uint64_t last = g_last_ns;
        int log_it = g_log_summary;
        char path_copy[512];
        memcpy(path_copy, g_out_path, sizeof(path_copy));
        pthread_mutex_unlock(&g_mu);

        if (fd >= 0 && log_it && frames > 0) {
            double dur_s = (last > first) ? (double)(last - first) / 1e9 : 0.0;
            double fps = (dur_s > 0.0 && frames > 1) ? (double)(frames - 1) / dur_s : 0.0;
            char msg[700];
            int m = snprintf(msg, sizeof(msg),
                             "[bench_frametime] pid=%d frames=%llu dur=%.3fs avg_fps=%.2f csv=%s\n",
                             (int)getpid(), (unsigned long long)frames, dur_s, fps, path_copy);
            if (m > 0) write_all_raw(STDERR_FILENO, msg, (size_t)m);
        }
    } else if (g_fd >= 0 && g_buf_len > 0) {
        write_all_raw(g_fd, g_buf, g_buf_len);
    }
}

static void bench_signal_handler(int sig) {
    bench_flush_and_report();
    struct sigaction *prev = (sig == SIGTERM) ? &g_prev_sigterm : &g_prev_sigint;
    if (prev->sa_handler == SIG_DFL || prev->sa_handler == NULL) {
        signal(sig, SIG_DFL);
        raise(sig);
    } else if (prev->sa_handler == SIG_IGN) {
        return;
    } else if ((prev->sa_flags & SA_SIGINFO) == 0) {
        prev->sa_handler(sig);
    } else {
        signal(sig, SIG_DFL);
        raise(sig);
    }
}

__attribute__((constructor))
static void bench_ctor(void) {
    g_start_ns = now_monotonic_ns();
    const char *csv = getenv("BENCH_FRAMETIME_CSV");
    if (!csv || !csv[0]) return;
    const char *fs = getenv("BENCH_FRAMETIME_GLFENCESYNC");
    if (fs && strcmp(fs, "1") == 0) g_hook_fence_sync = 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = bench_signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, &g_prev_sigterm);
    sigaction(SIGINT, &sa, &g_prev_sigint);
}

__attribute__((destructor))
static void bench_dtor(void) {
    bench_flush_and_report();
    if (g_fd >= 0) {
        close(g_fd);
        g_fd = -1;
    }
}

/* Public wrappers */

static void *resolve_sym(const char *sym, const char *soname) {
    void *fn = dlsym(RTLD_NEXT, sym);
    if (fn) return fn;
    /* Fallback for libraries loaded dynamically via dlopen(RTLD_LOCAL). */
    void *handle = dlopen(soname, RTLD_LAZY | RTLD_NOLOAD);
    if (!handle) handle = dlopen(soname, RTLD_LAZY);
    if (handle) fn = dlsym(handle, sym);
    return fn;
}

unsigned int eglSwapBuffers(void *dpy, void *surface) {
    pfn_eglSwapBuffers real = g_real_eglSwapBuffers;
    if (!real) {
        real = (pfn_eglSwapBuffers)resolve_sym("eglSwapBuffers", "libEGL.so.1");
        if (real) g_real_eglSwapBuffers = real;
    }
    if (!real) return 0;
    unsigned int rc = real(dpy, surface);
    record_frame("egl");
    return rc;
}

void glXSwapBuffers(void *dpy, unsigned long drawable) {
    pfn_glXSwapBuffers real = g_real_glXSwapBuffers;
    if (!real) {
        real = (pfn_glXSwapBuffers)resolve_sym("glXSwapBuffers", "libGLX.so.0");
        if (real) g_real_glXSwapBuffers = real;
    }
    if (!real) return;
    real(dpy, drawable);
    record_frame("glx");
}

int vkQueuePresentKHR(void *queue, const void *pPresentInfo) {
    pfn_vkQueuePresentKHR real = g_real_vkQueuePresentKHR;
    if (!real) {
        real = (pfn_vkQueuePresentKHR)resolve_sym("vkQueuePresentKHR", "libvulkan.so.1");
        if (real) g_real_vkQueuePresentKHR = real;
    }
    if (!real) return -1;
    int rc = real(queue, pPresentInfo);
    record_frame("vk");
    return rc;
}

static unsigned int wrap_eglSwapBuffers_dyn(void *dpy, void *surface) {
    pfn_eglSwapBuffers real = g_real_eglSwapBuffers;
    if (!real) return 0;
    unsigned int rc = real(dpy, surface);
    record_frame("egl");
    return rc;
}

static void wrap_glXSwapBuffers_dyn(void *dpy, unsigned long drawable) {
    pfn_glXSwapBuffers real = g_real_glXSwapBuffers;
    if (!real) return;
    real(dpy, drawable);
    record_frame("glx");
}

static int wrap_vkQueuePresentKHR_dyn(void *queue, const void *pPresentInfo) {
    pfn_vkQueuePresentKHR real = g_real_vkQueuePresentKHR;
    if (!real) return -1;
    int rc = real(queue, pPresentInfo);
    record_frame("vk");
    return rc;
}

static void *wrap_glFenceSync_dyn(unsigned int condition, unsigned int flags) {
    pfn_glFenceSync real = g_real_glFenceSync;
    if (!real) return NULL;
    void *rc = real(condition, flags);
    if (g_hook_fence_sync) record_frame("egl-fence");
    return rc;
}

void *glFenceSync(unsigned int condition, unsigned int flags) {
    pfn_glFenceSync real = g_real_glFenceSync;
    if (!real) {
        real = (pfn_glFenceSync)resolve_sym("glFenceSync", "libGLESv2.so.2");
        if (!real) real = (pfn_glFenceSync)resolve_sym("glFenceSync", "libGL.so.1");
        if (real) g_real_glFenceSync = real;
    }
    if (!real) return NULL;
    void *rc = real(condition, flags);
    if (g_hook_fence_sync) record_frame("egl-fence");
    return rc;
}

void *eglGetProcAddress(const char *procname) {
    pfn_eglGetProcAddress real = g_real_eglGetProcAddress;
    if (!real) {
        real = (pfn_eglGetProcAddress)resolve_sym("eglGetProcAddress", "libEGL.so.1");
        if (real) g_real_eglGetProcAddress = real;
    }
    if (!real) return NULL;
    void *fn = real(procname);
    if (fn && procname) {
        if (strcmp(procname, "eglSwapBuffers") == 0) {
            g_real_eglSwapBuffers = (pfn_eglSwapBuffers)fn;
            return (void *)wrap_eglSwapBuffers_dyn;
        }
        if (g_hook_fence_sync && strcmp(procname, "glFenceSync") == 0) {
            g_real_glFenceSync = (pfn_glFenceSync)fn;
            return (void *)wrap_glFenceSync_dyn;
        }
    }
    return fn;
}

void *glXGetProcAddress(const char *procname) {
    pfn_glXGetProcAddress real = g_real_glXGetProcAddress;
    if (!real) {
        real = (pfn_glXGetProcAddress)resolve_sym("glXGetProcAddress", "libGLX.so.0");
        if (real) g_real_glXGetProcAddress = real;
    }
    if (!real) return NULL;
    void *fn = real(procname);
    if (fn && procname) {
        if (strcmp(procname, "glXSwapBuffers") == 0) {
            g_real_glXSwapBuffers = (pfn_glXSwapBuffers)fn;
            return (void *)wrap_glXSwapBuffers_dyn;
        }
        if (g_hook_fence_sync && strcmp(procname, "glFenceSync") == 0) {
            g_real_glFenceSync = (pfn_glFenceSync)fn;
            return (void *)wrap_glFenceSync_dyn;
        }
    }
    return fn;
}

void *glXGetProcAddressARB(const char *procname) {
    pfn_glXGetProcAddress real = g_real_glXGetProcAddressARB;
    if (!real) {
        real = (pfn_glXGetProcAddress)resolve_sym("glXGetProcAddressARB", "libGLX.so.0");
        if (real) g_real_glXGetProcAddressARB = real;
    }
    if (!real) return NULL;
    void *fn = real(procname);
    if (fn && procname) {
        if (strcmp(procname, "glXSwapBuffers") == 0) {
            g_real_glXSwapBuffers = (pfn_glXSwapBuffers)fn;
            return (void *)wrap_glXSwapBuffers_dyn;
        }
        if (g_hook_fence_sync && strcmp(procname, "glFenceSync") == 0) {
            g_real_glFenceSync = (pfn_glFenceSync)fn;
            return (void *)wrap_glFenceSync_dyn;
        }
    }
    return fn;
}

void *vkGetDeviceProcAddr(void *device, const char *pName) {
    pfn_vkGetDeviceProcAddr real = g_real_vkGetDeviceProcAddr;
    if (!real) {
        real = (pfn_vkGetDeviceProcAddr)resolve_sym("vkGetDeviceProcAddr", "libvulkan.so.1");
        if (real) g_real_vkGetDeviceProcAddr = real;
    }
    if (!real) return NULL;
    void *fn = real(device, pName);
    if (fn && pName && strcmp(pName, "vkQueuePresentKHR") == 0) {
        g_real_vkQueuePresentKHR = (pfn_vkQueuePresentKHR)fn;
        return (void *)wrap_vkQueuePresentKHR_dyn;
    }
    return fn;
}

void *vkGetInstanceProcAddr(void *instance, const char *pName) {
    pfn_vkGetInstanceProcAddr real = g_real_vkGetInstanceProcAddr;
    if (!real) {
        real = (pfn_vkGetInstanceProcAddr)resolve_sym("vkGetInstanceProcAddr", "libvulkan.so.1");
        if (real) g_real_vkGetInstanceProcAddr = real;
    }
    if (!real) return NULL;
    void *fn = real(instance, pName);
    if (fn && pName) {
        if (strcmp(pName, "vkQueuePresentKHR") == 0) {
            g_real_vkQueuePresentKHR = (pfn_vkQueuePresentKHR)fn;
            return (void *)wrap_vkQueuePresentKHR_dyn;
        }
        if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
            g_real_vkGetDeviceProcAddr = (pfn_vkGetDeviceProcAddr)fn;
            return (void *)vkGetDeviceProcAddr;
        }
    }
    return fn;
}

// The NDK libraries the engine links: libandroid, libmediandk, libOpenSLES,
// libEGL and libGLESv2.
#include "posix.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- assets: the APK's assets/ directory, unpacked to the SD card

typedef struct {
    int fd;
    int64_t size, at;
    char* bytes;
} Asset;

static void* a_manager(void* env, void* obj) { return (void*)1; }

static Asset* a_open(void* m, const char* name, int mode) {
    char path[FS_MAX_PATH];
    if (snprintf(path, sizeof path, WITCHBREW_DIR "/assets/%s", name) >= (int)sizeof path) return NULL;
    int64_t fd = k_open(path, 0, 0);
    if (fd < 0) {
        logf_("asset %s: not found", name);
        return NULL;
    }
    Asset* a = calloc(1, sizeof *a);
    if (!a) return k_close((int)fd), NULL;
    a->fd = (int)fd;
    a->size = k_lseek(a->fd, 0, 2);
    k_lseek(a->fd, 0, 0);
    return a;
}
static int64_t a_length(Asset* a) { return a->size; }
static const void* a_buffer(Asset* a) {
    if (a->bytes) return a->bytes;
    char* p = malloc(a->size ? a->size : 1);
    int64_t n = 0, r = 1;
    k_lseek(a->fd, 0, 0);
    while (p && n < a->size && (r = k_read(a->fd, p + n, a->size - n)) > 0) n += r;
    if (!p || n < a->size) {
        logf_("asset: read %lld of %lld bytes", (long long)n, (long long)a->size);
        free(p);
        return NULL;
    }
    return a->bytes = p;
}
static int a_descriptor(Asset* a, int64_t* start, int64_t* len) {
    // The caller closes it, and the asset too: give it the asset's own.
    int fd = a->fd;
    a->fd = -1;
    *start = 0;
    *len = a->size;
    return fd;
}
static void a_close(Asset* a) {
    if (a->fd >= 0) k_close(a->fd);
    free(a->bytes);
    free(a);
}

// ---- configuration

typedef struct {
    char lang[2], country[2];
} Config;

static int display_height(void) { return appletGetOperationMode() == AppletOperationMode_Console ? 1080 : 720; }

static Config* c_new(void) { return calloc(1, sizeof(Config)); }
static void c_delete(Config* c) { free(c); }
static void c_from_assets(Config* c, void* m) {
    u64 code = 0;
    memcpy(c, "enUS", 4);
    if (R_FAILED(setInitialize())) return;
    if (R_SUCCEEDED(setGetSystemLanguage(&code))) {  // "en-US", "ru", "zh-Hans"
        const char* s = (const char*)&code;
        memcpy(c->lang, s, 2);
        if (s[2] == '-' && s[3] >= 'A' && s[3] <= 'Z' && s[4] >= 'A' && s[4] <= 'Z') memcpy(c->country, s + 3, 2);
        else memset(c->country, 0, 2);
    }
    setExit();
}
static void c_language(Config* c, char* o) { memcpy(o, c->lang, 2); }
static void c_country(Config* c, char* o) { memcpy(o, c->country, 2); }
static int c_nav_hidden(Config* c) { return 1; }  // ACONFIGURATION_NAVHIDDEN_NO
static int c_screen_size(Config* c) { return 4; }  // XLARGE, as crates/witchbrew-runtime's config.rs
static int c_width_dp(Config* c) { return display_height() * 16 / 9; }
static int c_height_dp(Config* c) { return display_height(); }

// ---- looper

enum { L_WAKE = -1, L_CALLBACK = -2, L_TIMEOUT = -3, L_ERROR = -4 };

typedef struct {
    int fd, ident, events;
    int (*cb)(int, int, void*);
    void* data;
} Watch;
typedef struct {
    Mutex lock;
    int refs, wake;
    Watch w[64];
    int n;
} Looper;

static __thread Looper* g_looper;

static void l_acquire(Looper* l) { __atomic_fetch_add(&l->refs, 1, __ATOMIC_RELAXED); }
static void l_release(Looper* l) {
    if (__atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL)) return;
    k_close(l->wake);
    free(l);
}
static Looper* l_for_thread(void) { return g_looper; }
static Looper* l_prepare(int opts) {
    if (g_looper) return g_looper;
    Looper* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    int64_t fd = k_eventfd(0, LO_NONBLOCK);
    if (fd < 0) return free(l), NULL;
    l->refs = 1;
    l->wake = (int)fd;
    return g_looper = l;
}
static void l_poke(Looper* l) {
    uint64_t one = 1;
    k_write(l->wake, &one, 8);
}
static int l_remove(Looper* l, int fd) {
    int found = 0;
    mutexLock(&l->lock);
    for (int i = 0; i < l->n; i++)
        if (l->w[i].fd == fd) {
            l->w[i] = l->w[--l->n];
            found = 1;
            break;
        }
    mutexUnlock(&l->lock);
    return found;
}
static int l_add(Looper* l, int fd, int ident, int events, int (*cb)(int, int, void*), void* data) {
    if (!cb && ident < 0) return -1;
    l_remove(l, fd);
    int ok = -1;
    mutexLock(&l->lock);
    if (l->n < 64) {
        l->w[l->n++] = (Watch){fd, cb ? L_CALLBACK : ident, events, cb, data};
        ok = 1;
    }
    mutexUnlock(&l->lock);
    l_poke(l);  // a poll already asleep has to see it
    return ok;
}
static int l_poll_once(int timeout_ms, int* fd, int* events, void** data) {
    Looper* l = g_looper;
    if (!l) return L_ERROR;
    LinuxPoll p[65];
    Watch w[64];
    // ALOOPER_EVENT_*: INPUT 1, OUTPUT 2, ERROR 4, HANGUP 8, INVALID 16.
    mutexLock(&l->lock);
    int n = l->n;
    memcpy(w, l->w, n * sizeof *w);
    mutexUnlock(&l->lock);
    p[0] = (LinuxPoll){l->wake, 1, 0};
    for (int i = 0; i < n; i++) p[i + 1] = (LinuxPoll){w[i].fd, (int16_t)((w[i].events & 1) | (w[i].events & 2) << 1), 0};
    int64_t r = k_poll(p, n + 1, timeout_ms < 0 ? -1 : timeout_ms * 1000000ll);
    if (r < 0) return L_ERROR;
    if (!r) return L_TIMEOUT;
    int out = L_WAKE;
    if (p[0].revents) {
        uint64_t v;
        k_read(l->wake, &v, 8);
    }
    for (int i = 0; i < n; i++) {
        int v = p[i + 1].revents;
        if (!v) continue;
        int e = (v & 1) | (v & 4) >> 1 | (v & 8) >> 1 | (v & 16) >> 1 | (v & 32) >> 1;
        if (w[i].cb) {
            if (!w[i].cb(w[i].fd, e, w[i].data)) l_remove(l, w[i].fd);
            out = L_CALLBACK;
        } else if (out != L_CALLBACK) {
            if (fd) *fd = w[i].fd;
            if (events) *events = e;
            if (data) *data = w[i].data;
            return w[i].ident;
        }
    }
    return out;
}

bool android_looper_prepare(void) { return l_prepare(0); }
void android_looper_poll(int timeout_ms) { l_poll_once(timeout_ms, NULL, NULL, NULL); }

// ---- window: libnx's own, which is what Mesa's EGL takes

static void* w_from_surface(void* env, void* surface) { return surface ? nwindowGetDefault() : NULL; }
static void w_ref(void* w) {}
static int w_width(NWindow* w) {
    u32 x = 0, y = 0;
    return R_SUCCEEDED(nwindowGetDimensions(w, &x, &y)) ? (int)x : -1;
}
static int w_height(NWindow* w) {
    u32 x = 0, y = 0;
    return R_SUCCEEDED(nwindowGetDimensions(w, &x, &y)) ? (int)y : -1;
}

// native/opensles.cpp, over audio.cpp
extern const void *SL_IID_ENGINE, *SL_IID_PLAY, *SL_IID_RECORD, *SL_IID_VOLUME, *SL_IID_BUFFERQUEUE,
    *SL_IID_ANDROIDSIMPLEBUFFERQUEUE, *SL_IID_ANDROIDCONFIGURATION;
uint32_t slCreateEngine(void);

// ---- EGL and GLES: Mesa's, when built with WITCHBREW_MESA

#ifdef WITCHBREW_MESA
#include <EGL/egl.h>
#define E(f) {#f, (const void*)f}
static const struct { const char* name; const void* p; } g_egl[] = {
    E(eglBindAPI), E(eglChooseConfig), E(eglCreateContext), E(eglCreatePbufferSurface), E(eglCreateWindowSurface),
    E(eglDestroyContext), E(eglDestroySurface), E(eglGetConfigAttrib), E(eglGetConfigs), E(eglGetCurrentContext),
    E(eglGetCurrentDisplay), E(eglGetCurrentSurface), E(eglGetDisplay), E(eglGetError), E(eglGetProcAddress),
    E(eglInitialize), E(eglMakeCurrent), E(eglQueryContext), E(eglQueryString), E(eglQuerySurface), E(eglReleaseThread),
    E(eglSurfaceAttrib), E(eglSwapBuffers), E(eglSwapInterval), E(eglTerminate), E(eglWaitClient), E(eglWaitGL),
};
static void* gl_lookup(const char* name) {
    for (size_t i = 0; i < sizeof g_egl / sizeof *g_egl; i++)
        if (!strcmp(g_egl[i].name, name)) return (void*)g_egl[i].p;
    return !strncmp(name, "gl", 2) || !strncmp(name, "egl", 3) ? (void*)eglGetProcAddress(name) : NULL;
}
#else
static void* gl_lookup(const char* name) { return NULL; }
#endif

#define A(name, f) {name, (const void*)(f)}
static const struct { const char* name; const void* p; } g_table[] = {
    A("AAssetManager_fromJava", a_manager), A("AAssetManager_open", a_open), A("AAsset_close", a_close),
    A("AAsset_getBuffer", a_buffer), A("AAsset_getLength", a_length), A("AAsset_openFileDescriptor", a_descriptor),
    A("AConfiguration_new", c_new), A("AConfiguration_delete", c_delete), A("AConfiguration_fromAssetManager", c_from_assets),
    A("AConfiguration_getLanguage", c_language), A("AConfiguration_getCountry", c_country),
    A("AConfiguration_getNavHidden", c_nav_hidden), A("AConfiguration_getScreenSize", c_screen_size),
    A("AConfiguration_getScreenWidthDp", c_width_dp), A("AConfiguration_getScreenHeightDp", c_height_dp),
    A("ALooper_acquire", l_acquire), A("ALooper_wake", l_poke), A("ALooper_release", l_release), A("ALooper_forThread", l_for_thread),
    A("ALooper_prepare", l_prepare), A("ALooper_addFd", l_add), A("ALooper_removeFd", l_remove), A("ALooper_pollOnce", l_poll_once),
    A("ANativeWindow_fromSurface", w_from_surface), A("ANativeWindow_acquire", w_ref), A("ANativeWindow_release", w_ref),
    A("ANativeWindow_getWidth", w_width), A("ANativeWindow_getHeight", w_height),
    A("slCreateEngine", slCreateEngine), A("SL_IID_ENGINE", &SL_IID_ENGINE), A("SL_IID_PLAY", &SL_IID_PLAY),
    A("SL_IID_RECORD", &SL_IID_RECORD), A("SL_IID_VOLUME", &SL_IID_VOLUME), A("SL_IID_BUFFERQUEUE", &SL_IID_BUFFERQUEUE),
    A("SL_IID_ANDROIDSIMPLEBUFFERQUEUE", &SL_IID_ANDROIDSIMPLEBUFFERQUEUE),
    A("SL_IID_ANDROIDCONFIGURATION", &SL_IID_ANDROIDCONFIGURATION),
};

void* android_lookup(const char* name) {
    for (size_t i = 0; i < sizeof g_table / sizeof *g_table; i++)
        if (!strcmp(g_table[i].name, name)) return (void*)g_table[i].p;
    void* m = media_lookup(name);
    return m ? m : gl_lookup(name);
}

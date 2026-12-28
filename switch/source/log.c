// One log, on the SD card and on the screen. Flushed per line: the line before
// a crash is the one that matters.
#include "witchbrew.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static FILE* g_file;
static RMutex g_lock;
static bool g_console;

__attribute__((weak)) void screen_init(void) {}
__attribute__((weak)) void screen_flush(void) {}
__attribute__((weak)) void screen_hold(void) {}
__attribute__((weak)) void screen_exit(void) {}
__attribute__((weak)) void screen_dialog(const char* text) {}

void log_open(void) {
    mkdir("sdmc:/switch", 0777);
    mkdir(WITCHBREW_DIR, 0777);
    g_file = fopen(WITCHBREW_DIR "/witchbrew.log", "w");
    screen_init();
    g_console = true;
}

void log_leave_screen(void) {
    rmutexLock(&g_lock);
    if (g_console) screen_exit();
    g_console = false;
    rmutexUnlock(&g_lock);
}

FILE* log_file(void) { return g_file ? g_file : stderr; }

void logv_(const char* fmt, va_list ap) {
    char line[1024];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    if (n < 0) return;
    rmutexLock(&g_lock);
    svcOutputDebugString(line, strlen(line));
    if (g_file) {
        fprintf(g_file, "[%8llu] %s\n", (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000), line);
        fflush(g_file);
    }
    if (g_console) {
        puts(line);
        screen_flush();
    }
    rmutexUnlock(&g_lock);
}

void logf_(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv_(fmt, ap);
    va_end(ap);
}

void log_close(void) {
    if (g_file) fclose(g_file);
    g_file = NULL;
}

void fatal_(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logf_("%s", line);
    log_close();
    if (g_console) screen_hold();
    else screen_dialog(line);
    // Not exit(): other engine threads are still running in memory it would free.
    svcExitProcess();
    __builtin_unreachable();
}

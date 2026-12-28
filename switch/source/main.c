// Startup: load the engine, run its constructors, call JNI_OnLoad. start.cpp
// goes on from there.
#include "posix.h"
#include <stdio.h>

void screen_init(void) { consoleInit(NULL); }
void screen_flush(void) { consoleUpdate(NULL); }
void screen_hold(void) {
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    puts("\nPress + to leave. The log is sdmc:/switch/witchbrew/witchbrew.log");
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
    }
}

void screen_exit(void) { consoleExit(NULL); }
void screen_dialog(const char* text) {
    ErrorApplicationConfig c;
    if (R_SUCCEEDED(errorApplicationCreate(&c, "Witchbrew stopped. The log is sdmc:/switch/witchbrew/witchbrew.log", text))) errorApplicationShow(&c);
}

static void need(bool ok, const char* what) {
    if (!ok) fatal_("%s", what);
}

// The engine's main thread: Android gives it 8 MB of stack, the loader 1 MB.
static void engine_main(void* arg) {
    log_open();
    logf_("Witchbrew for Horizon %u.%u.%u%s", HOSVER_MAJOR(hosversionGet()), HOSVER_MINOR(hosversionGet()),
          HOSVER_MICRO(hosversionGet()), hosversionIsAtmosphere() ? ", Atmosphere" : "");
    u64 total = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    logf_("%llu MB for the process", (unsigned long long)(total >> 20));

    if (EMULATOR) logf_("built for an emulator: memory is backed when it is mapped");
    need(own_process() != INVALID_HANDLE,
         "The loader gave no process handle. Use hbloader from Atmosphere. For an emulator, build with --emulator.");
    need(EMULATOR || (envIsSyscallHinted(0x73) && envIsSyscallHinted(0x77) && envIsSyscallHinted(0x78)),
         "The loader does not allow mapping code. Start the homebrew menu over a game, holding R.");
    // 72 MB of code, its data and the heap: an applet's share does not hold it.
    need(total > 1024ull << 20, EMULATOR ? "The emulator gives this program too little memory." : "Started as an applet, which has too little memory. Start the homebrew menu over a game, holding R.");

    vmem_init();
    fd_init();
    files_make_dirs();
    guest_attach();
    Result rc = socketInitializeDefault();
    if (R_FAILED(rc)) logf_("no network: socketInitialize: %#x", rc);

    Module* engine = module_load(WITCHBREW_DIR "/lib/libroblox.so", import_lookup);
    if (!engine) fatal_("Copy lib/arm64-v8a/libroblox.so from your own Roblox APK to " WITCHBREW_DIR "/lib/");
    module_run_constructors(engine);
    uint64_t reserved, committed;
    vmem_stats(&reserved, &committed);
    logf_("after constructors: %llu MB reserved, %llu MB backed", (unsigned long long)(reserved >> 20), (unsigned long long)(committed >> 20));

    void* onload = module_symbol(engine, "JNI_OnLoad");
    if (!onload) fatal_("the engine has no JNI_OnLoad");
    if (!jni_create_vm()) fatal_("no JavaVM");
    char err[256] = "";
    int v = jni_call_onload(onload, err, sizeof err);
    if (v < 0) fatal_("JNI_OnLoad failed: %s", err);
    logf_("JNI_OnLoad returned %#x", v);
    start_engine(engine);
}

int main(int argc, char** argv) {
    static Thread t;
    Result rc = threadCreate(&t, engine_main, NULL, NULL, 8 << 20, 0x2C, 0);
    if (R_SUCCEEDED(rc)) rc = threadStart(&t);
    if (R_FAILED(rc)) fatal_("no thread for the engine: %#x", rc);
    threadWaitForExit(&t);
}

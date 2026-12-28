// Everything after JNI_OnLoad: the order and the arguments of
// crates/witchbrew-runtime/src/bin/load/{activity,configure,bootstrap,app_bridge,
// late_post,session}.rs, over the same native/ entry points, with this
// machine's pad, touch screen and keyboard. See docs/switch.md.
#include <switch.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "session.h"

extern "C" {
#include "witchbrew.h"

struct WitchbrewTouchContact {
    int id;
    float x, y;
};
#define ERR char *err, size_t err_len
long witchbrew_game_activity_init(void*, const char*, const char*, const char*, ERR);
int witchbrew_game_activity_start(long, int, int, int, ERR);
int witchbrew_game_activity_lifecycle(long, const char*, ERR);
int witchbrew_game_activity_window_focus(long, int, ERR);
int witchbrew_game_activity_set_input_connection(long, ERR);
int witchbrew_game_activity_touch_multi(long, int, const WitchbrewTouchContact*, int, long long, long long, int*, ERR);
int witchbrew_input_pass_input(void*, int, float, float, int, int, int, ERR);
int witchbrew_input_pass_text(void*, long long, const char*, int, int, ERR);
int witchbrew_input_sync_textbox(void*, const char*, int, ERR);
int witchbrew_input_return_pressed(void*, long long, ERR);
int witchbrew_input_gamepad_connect(void*, int, int, ERR);
int witchbrew_input_gamepad_disconnect(void*, int, ERR);
int witchbrew_input_gamepad_button(void*, int, int, int, ERR);
int witchbrew_input_gamepad_axis(void*, int, int, float, float, float, ERR);
int witchbrew_input_gamepad_supported_key(void*, int, int, int, int, ERR);
int witchbrew_input_gamepad_supported_motion(void*, int, int, int, int, int, ERR);
size_t witchbrew_build_user_agent(char*, size_t);
int witchbrew_set_init_params(void*, const char*, int, int, ERR);
int witchbrew_asset_manager_init(void*, ERR);
int witchbrew_storage_init(void*, const char*, const char*, ERR);
int witchbrew_init_storage_manager(void*, const char*, const char*, ERR);
int witchbrew_call_static_strings(void*, const char*, const char* const*, size_t, ERR);
int witchbrew_call_static_bool_string(void*, const char*, int, const char*, ERR);
int witchbrew_set_device_info(void*, int, int, ERR);
int witchbrew_call_bare(void*, ERR);
int witchbrew_init_flags(void*, const char*, ERR);
int witchbrew_pass_current_refresh_rate(void*, float, ERR);
int witchbrew_pass_supported_refresh_rates(void*, const float*, size_t, ERR);
int witchbrew_read_local_flags(void*, ERR);
int witchbrew_init_client_settings(void*, const char*, const char*, const char*, int*, ERR);
int witchbrew_post_client_settings_loaded(void*, ERR);
int witchbrew_appbridge_init(void*, const char*, int, int, ERR);
int witchbrew_appbridge_call_bare(void*, ERR);
int witchbrew_appbridge_start_app(void*, const char*, int, int, ERR);
int witchbrew_appbridge_update_surface_app(void*, const char*, int, int, ERR);
int witchbrew_appbridge_update_surface_game(void*, const char*, int, int, ERR);
int witchbrew_activity_lifecycle(void*, const char*, ERR);
int witchbrew_local_storage_set_platform_impl(void*, ERR);
int witchbrew_update_screen_orientation(void*, int, int, ERR);
void witchbrew_set_bootstrap(void (*)());
void witchbrew_set_ui_mode_night(int);
void witchbrew_set_touchscreen_present(int);
void witchbrew_set_display_size(int, int);
void witchbrew_set_display_physical_mm(int, int);
unsigned witchbrew_flags_failed(void);
long long witchbrew_textbox_handle();
unsigned witchbrew_textbox_generation();
int witchbrew_textbox_text(char* buf, int n);

extern const char native_flag_names[];
}

// crates/witchbrew-runtime/src/native-flag-names.txt, as `include_str!` has it.
__asm__(
    ".section .rodata\n.global native_flag_names\nnative_flag_names:\n"
    ".incbin \"" FLAG_NAMES_FILE "\"\n.byte 0\n.previous\n");

namespace {

#define GL "Java_com_roblox_engine_jni_NativeGLInterface_"
#define SET "Java_com_roblox_engine_jni_NativeSettingsInterface_"
#define IN "Java_com_roblox_engine_jni_NativeInputInterface_"
#define MAIN "Java_com_roblox_client_startup_MainGameActivity_"
constexpr const char* SETTINGS = "com/roblox/engine/jni/NativeSettingsInterface";
constexpr const char* GL_CLASS = "com/roblox/engine/jni/NativeGLInterface";

// As the engine names them; files.c puts them on the card.
constexpr const char* FILES = "/data/data/com.roblox.client/files";
constexpr const char* CACHE = "/data/data/com.roblox.client/cache";
constexpr const char* EXTERNAL = "/data/data/com.roblox.client/external";
constexpr const char* ASSETS = "/data/data/com.roblox.client/assets/content";

// The touch panel reports in this space, and it is what the engine renders at.
constexpr int W = 1280, H = 720;

Module* g_engine;
long g_activity;
std::string g_settings;
bool g_delivered;

// Runs one native entry point; the log says which one failed and why.
template <class F>
bool call(const char* symbol, F f) {
    const char* name = strrchr(symbol, '_') + 1;
    void* fn = module_symbol(g_engine, symbol);
    if (!fn) return logf_("%s: not exported by this build", name), false;
    char err[256] = "";
    if (int r = f(fn, err, sizeof err)) return logf_("%s failed (%d): %s", name, r, err), false;
    logf_("%s ok", name);
    return true;
}
void strings(const char* symbol, const char* cls, std::initializer_list<const char*> a) {
    call(symbol, [&](void* f, ERR) { return witchbrew_call_static_strings(f, cls, a.begin(), a.size(), err, err_len); });
}
std::string read_text(const char* path) {
    std::string out;
    if (FILE* f = fopen(path, "rb")) {
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f));) out.append(buf, n);
        fclose(f);
    }
    return out;
}

// Called by the engine from inside initializeNativeCode, as bootstrapTheApp.
void bootstrap() {
    if (g_delivered) return;
    g_delivered = true;
    call(GL "nativeInitClientSettings", [](void* f, ERR) {
        int code = -1;
        int r = witchbrew_init_client_settings(f, g_settings.c_str(), "", "", &code, err, err_len);
        logf_("client settings: %zu bytes, the engine answered %d%s", g_settings.size(), code, code ? " (refused)" : "");
        return r;
    });
    call("Java_com_roblox_client_flags_FlagJniInterface_nativeInitializeNativeFlags",
         [](void* f, ERR) { return witchbrew_init_flags(f, native_flag_names, err, err_len); });
}

void set_directories() {
    strings(SET "nativeSetFilesDirectory", SETTINGS, {FILES});
    strings(SET "nativeSetCacheDirectory", SETTINGS, {CACHE});
    strings(SET "nativeSetExternalDirectory", SETTINGS, {EXTERNAL});
    strings(SET "nativeSetBaseDataDirectories", SETTINGS, {FILES, CACHE});
}

void configure(const std::string& version) {
    witchbrew_set_display_size(W, H);
    witchbrew_set_display_physical_mm(137, 77);  // the 6.2" panel
    call(SET "nativeSetDeviceInfo", [](void* f, ERR) { return witchbrew_set_device_info(f, W, H, err, err_len); });
    call(GL "nativePassSupportedRefreshRates", [](void* f, ERR) {
        float hz = 60;
        return witchbrew_pass_supported_refresh_rates(f, &hz, 1, err, err_len);
    });
    call(GL "nativePassCurrentDisplayRefreshRate", [](void* f, ERR) { return witchbrew_pass_current_refresh_rate(f, 60, err, err_len); });
    call("Java_com_roblox_client_LocalStorageManager_initStorageManagerNativeV3",
         [](void* f, ERR) { return witchbrew_init_storage_manager(f, FILES, CACHE, err, err_len); });

    strings(SET "nativeSetDefaultAppPolicyFile", SETTINGS, {"content/guac/defaultConfigs/GuacDefaultPolicy-GlobalDist.json"});
    strings(SET "nativeSetPreferencesFile", SETTINGS, {"/data/data/com.roblox.client/files/appData/GlobalBasicSettings_13.xml"});
    strings(MAIN "nativeSetAssetPath", "com/roblox/client/startup/MainGameActivity", {ASSETS});
    strings(SET "nativeSetRobloxVersion", SETTINGS, {version.c_str()});
    strings(SET "nativeOverrideChannelPlatformName", SETTINGS, {"GoogleAndroidApp"});
    strings(SET "nativeSetRobloxChannel", SETTINGS, {"production"});
    set_directories();
    // Skip setWebviewUserAgent here: calling it in configure() raises SIGTRAP on
    // engine 2.750.0.2046, and InitParams.userAgent already supplies the agent.
    logf_("calling JNIAAssetManagerSetup_initNative");
    call("Java_com_roblox_client_JNIAAssetManagerSetup_initNative", witchbrew_asset_manager_init);
    call("Java_com_roblox_client_LocalStorageManager_initStorageManagerNativeV3",
         [](void* f, ERR) { return witchbrew_storage_init(f, FILES, CACHE, err, err_len); });
    call("Java_com_roblox_protocols_localstorageplatforminterface_generated_ILocalStorageHandlerCore_setPlatformImpl",
         witchbrew_local_storage_set_platform_impl);
    call(MAIN "nativeAppBridgeSetInitParams", [](void* f, ERR) { return witchbrew_set_init_params(f, ASSETS, W, H, err, err_len); });
    call(IN "nativeUpdateScreenOrientation", [](void* f, ERR) { return witchbrew_update_screen_orientation(f, W, H, err, err_len); });
}

void lifecycle_callbacks() {
    for (const char* stage : {"nativeOnPreCreated", "nativeOnCreated", "nativeOnPostCreated", "nativeOnPreStarted", "nativeOnStarted",
                              "nativeOnPostStarted", "nativeOnPreResumed", "nativeOnResumed", "nativeOnPostResumed"}) {
        std::string s = std::string("Java_com_roblox_universalapp_activitylifecyclecallbacks_JNIActivityLifecycleCallbacks_") + stage;
        call(s.c_str(), [](void* f, ERR) { return witchbrew_activity_lifecycle(f, "com.roblox.client.ActivityNativeMain", err, err_len); });
    }
}

void app_bridge() {
    call(GL "nativeAppBridgeV2InitWithParams", [](void* f, ERR) { return witchbrew_appbridge_init(f, ASSETS, W, H, err, err_len); });
    session_restore(g_engine);
    call(GL "nativeAppBridgeStartLuaAppDM", witchbrew_appbridge_call_bare);
    call(GL "setTaskSchedulerBackgroundMode",
         [](void* f, ERR) { return witchbrew_call_static_bool_string(f, GL_CLASS, 0, "ASMA.start", err, err_len); });
    call(GL "nativeAppBridgeV2StartAppWithParams", [](void* f, ERR) { return witchbrew_appbridge_start_app(f, ASSETS, W, H, err, err_len); });
    call(GL "nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams",
         [](void* f, ERR) { return witchbrew_appbridge_update_surface_app(f, ASSETS, W, H, err, err_len); });
    call(GL "nativeAppBridgeV2UpdateSurfaceGameWithPlatformParams",
         [](void* f, ERR) { return witchbrew_appbridge_update_surface_game(f, ASSETS, W, H, err, err_len); });
}

// The second half of the settings handshake has to come after the engine's
// first render step (post_gate.rs). That waits for a line in the engine's log;
// here it is a fixed time, that gate's own upper limit.
void late_post(void*) {
    guest_attach();
    svcSleepThread(250'000'000ll);
    if (witchbrew_flags_failed()) svcSleepThread(3'000'000'000ll);
    call(GL "nativePostClientSettingsLoadedInitialization3", witchbrew_post_client_settings_loaded);
    call(MAIN "nativeRetryInit", witchbrew_appbridge_call_bare);
}

// ---- input

long long now_ms() { return armTicksToNs(armGetSystemTick()) / 1000000; }

// android/gamepad.rs. Android's names go by position, Xbox's way round, so the
// key on the right, A here, is BUTTON_B there. Roblox confirms with BUTTON_A,
// which is this pad's B.
constexpr struct {
    u64 pad;
    int key;
} BUTTONS[] = {
    {HidNpadButton_B, 96},       {HidNpadButton_A, 97},     {HidNpadButton_Y, 99},      {HidNpadButton_X, 100},
    {HidNpadButton_L, 102},      {HidNpadButton_R, 103},    {HidNpadButton_ZL, 104},    {HidNpadButton_ZR, 105},
    {HidNpadButton_StickL, 106}, {HidNpadButton_StickR, 107}, {HidNpadButton_Plus, 108}, {HidNpadButton_Minus, 109},
};
constexpr int AXES[] = {0, 1, 11, 14, 15, 16, 17, 18};
constexpr int AXIS_X = 0, AXIS_Z = 11, HAT_X = 15, HAT_Y = 16, LTRIGGER = 17, RTRIGGER = 18;
constexpr int SOURCE = 0x401 | 0x1000010;

struct Pad {
    void *connect, *disconnect, *button, *axis, *key, *motion;
    PadState state;
    bool on;
    float l[2], r[2], hat[2], trigger[2];
    char err[128];

    void open() {
        auto s = [](const char* n) { return module_symbol(g_engine, (std::string(IN) + n).c_str()); };
        connect = s("nativeGamepadConnectEventWithGamepadType"), disconnect = s("nativeGamepadDisconnectEvent");
        button = s("nativeGamepadButtonEvent"), axis = s("nativeGamepadAxisEvent");
        key = s("nativeSetGamepadSupportedKeyWithGamepadType"), motion = s("nativeSetGamepadSupportedMotionWithGamepadType");
        if (!connect || !disconnect || !button || !axis || !key || !motion) {
            logf_("no gamepad: this build does not export its natives");
            connect = nullptr;
        }
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&state);
    }
    void send(int a, float x, float y, float z) { witchbrew_input_gamepad_axis(axis, 0, a, x, y, z, err, sizeof err); }
    void stick(int a, float (&was)[2], HidAnalogStickState s) {
        float x = s.x / 32767.f, y = s.y / 32767.f;
        if (x * x + y * y < 0.01f) x = y = 0;
        if (x == was[0] && y == was[1]) return;
        was[0] = x, was[1] = y;
        send(a, x, y, 0);  // up is positive, on this pad and in the call
    }
    void poll() {
        padUpdate(&state);
        if (!connect) return;
        if (bool now = padIsConnected(&state); now != on) {
            on = now;
            if (!on) {
                witchbrew_input_gamepad_disconnect(disconnect, 0, err, sizeof err);
                return;
            }
            witchbrew_input_gamepad_connect(connect, 0, 0, err, sizeof err);
            for (auto& b : BUTTONS) witchbrew_input_gamepad_supported_key(key, 0, b.key, 1, 0, err, sizeof err);
            for (int a : AXES) witchbrew_input_gamepad_supported_motion(motion, 0, a, SOURCE, 1, 0, err, sizeof err);
        }
        if (!on) return;
        u64 down = padGetButtonsDown(&state), up = padGetButtonsUp(&state), held = padGetButtons(&state);
        for (auto& b : BUTTONS)
            if ((down | up) & b.pad) witchbrew_input_gamepad_button(button, 0, b.key, down & b.pad ? 0 : 1, err, sizeof err);
        stick(AXIS_X, l, padGetStickPos(&state, 0));
        stick(AXIS_Z, r, padGetStickPos(&state, 1));
        float hx = !!(held & HidNpadButton_Right) - !!(held & HidNpadButton_Left);
        float hy = !!(held & HidNpadButton_Down) - !!(held & HidNpadButton_Up);
        bool mx = hx != hat[0], my = hy != hat[1];
        hat[0] = hx, hat[1] = hy;
        if (mx) send(HAT_X, hx, hy, hx);
        if (my) send(HAT_Y, hx, hy, 0.f - hy);
        for (int i = 0; i < 2; i++) {
            float t = !!(held & (i ? HidNpadButton_ZR : HidNpadButton_ZL));
            if (t != trigger[i]) trigger[i] = t, send(i ? RTRIGGER : LTRIGGER, 0, 0, t);
        }
    }
};

// android/input/touch.rs: every contact in each event, and nativePassInput
// beside it for the finger that changed.
struct Touch {
    struct Finger {
        u32 id;
        WitchbrewTouchContact c;
    };
    std::vector<Finger> f;
    long long down_at = 0;
    void* pass = nullptr;

    void open() {
        hidInitializeTouchScreen();
        pass = module_symbol(g_engine, IN "nativePassInput");
    }
    void send(int action, size_t which, int pass_action) {
        WitchbrewTouchContact c[16];
        for (size_t i = 0; i < f.size(); i++) c[i] = f[i].c;
        char err[128];
        int used = 0;
        if (g_activity)
            witchbrew_game_activity_touch_multi(g_activity, action, c, (int)f.size(), now_ms(), down_at, &used, err, sizeof err);
        if (pass) witchbrew_input_pass_input(pass, c[which].id, c[which].x, c[which].y, pass_action, W, H, err, sizeof err);
    }
    void poll() {
        HidTouchScreenState s = {};
        if (!hidGetTouchScreenStates(&s, 1)) return;
        auto still = [&](u32 id) -> HidTouchState* {
            for (int i = 0; i < s.count; i++)
                if (s.touches[i].finger_id == id) return &s.touches[i];
            return nullptr;
        };
        for (size_t i = f.size(); i--;)
            if (!still(f[i].id)) {
                send(f.size() == 1 ? 1 : 6 | (int)i << 8, i, 2);
                f.erase(f.begin() + i);
            }
        for (size_t i = 0; i < f.size(); i++) {
            HidTouchState* t = still(f[i].id);
            if ((float)t->x == f[i].c.x && (float)t->y == f[i].c.y) continue;
            f[i].c.x = t->x, f[i].c.y = t->y;
            send(2, i, 1);
        }
        for (int i = 0; i < s.count && f.size() < 16; i++) {
            bool known = false;
            for (auto& x : f) known |= x.id == s.touches[i].finger_id;
            if (known) continue;
            int id = 0;
            for (size_t k = 0; k < f.size(); k++)
                if (f[k].c.id == id) id++, k = (size_t)-1;
            if (f.empty()) down_at = now_ms();
            f.push_back({s.touches[i].finger_id, {id, (float)s.touches[i].x, (float)s.touches[i].y}});
            size_t at = f.size() - 1;
            send(at ? 5 | (int)at << 8 : 0, at, 0);
        }
    }
};

// A text box took focus: the system keyboard, then the text and Return.
void keyboard() {
    static unsigned seen;
    unsigned g = witchbrew_textbox_generation();
    if (g == seen) return;
    seen = g;
    long long box = witchbrew_textbox_handle();
    if (!box) return;
    char text[1024] = "", out[1024] = "", err[128];
    witchbrew_textbox_text(text, sizeof text);
    SwkbdConfig k;
    if (Result rc = swkbdCreate(&k, 0); R_FAILED(rc)) return logf_("no keyboard: %#x", rc);
    swkbdConfigMakePresetDefault(&k);
    swkbdConfigSetInitialText(&k, text);
    swkbdConfigSetStringLenMax(&k, 200);
    Result rc = swkbdShow(&k, out, sizeof out);
    swkbdClose(&k);
    if (R_FAILED(rc)) return;  // cancelled
    int caret = 0;
    for (const char* p = out; *p; p++) caret += (*p & 0xC0) != 0x80;
    void* sync = module_symbol(g_engine, GL "syncTextboxTextAndCursorPosition2");
    void* done = module_symbol(g_engine, GL "nativeReturnPressedFromOnScreenKeyboard");
    void* pass = module_symbol(g_engine, GL "nativePassText");
    if (sync) witchbrew_input_sync_textbox(sync, out, caret, err, sizeof err);
    if (done) witchbrew_input_return_pressed(done, box, err, sizeof err);
    if (pass) witchbrew_input_pass_text(pass, box, out, 1, caret, err, sizeof err);
}

}  // namespace

extern "C" void start_engine(Module* engine) {
    g_engine = engine;
    if (!android_looper_prepare()) fatal_("no looper for the main thread");
    g_settings = read_text(WITCHBREW_DIR "/client-settings.json");
    if (g_settings.empty()) fatal_("%s", WITCHBREW_DIR "/client-settings.json is missing: switch/prepare.py puts it there");
    std::string version = read_text(WITCHBREW_DIR "/engine-version");
    while (!version.empty() && version.back() <= ' ') version.pop_back();
    if (version.empty()) fatal_("%s", WITCHBREW_DIR "/engine-version is missing: switch/prepare.py puts it there");
    setenv("WITCHBREW_ENGINE_VERSION", version.c_str(), 1);
    setenv("WITCHBREW_FILES_DIR", FILES, 1);
    logf_("engine %s", version.c_str());

    session_open();
    strings(SET "nativeSetBaseUrl", SETTINGS, {"https://www.roblox.com/", "https://api.roblox.com/"});
    set_directories();
    witchbrew_set_bootstrap(bootstrap);
    ColorSetId theme = ColorSetId_Light;
    if (R_SUCCEEDED(setsysInitialize())) setsysGetColorSetId(&theme), setsysExit();
    witchbrew_set_ui_mode_night(theme == ColorSetId_Dark);
    witchbrew_set_touchscreen_present(appletGetOperationMode() == AppletOperationMode_Handheld);

    // The text console and EGL cannot share the window.
    log_leave_screen();
    if (Result rc = nwindowSetDimensions(nwindowGetDefault(), W, H); R_FAILED(rc)) logf_("nwindowSetDimensions: %#x", rc);

    char err[256] = "";
    void* init = module_symbol(engine, "Java_com_google_androidgamesdk_GameActivity_initializeNativeCode");
    if (!init) fatal_("the engine does not export initializeNativeCode");
    g_activity = witchbrew_game_activity_init(init, FILES, FILES, FILES, err, sizeof err);
    if (!g_activity) fatal_("initializeNativeCode failed: %s", err);
    logf_("initializeNativeCode ok");
    for (int i = 0; i < 2500 && !g_delivered; i++) svcSleepThread(2'000'000);
    if (!g_delivered) {
        logf_("bootstrapTheApp was not called; delivering the settings from here");
        bootstrap();
    }

    configure(version);
    session_listen(engine);
    call(GL "readLocalFlags", witchbrew_read_local_flags);
    call(MAIN "nativeRetryInit", witchbrew_call_bare);
    lifecycle_callbacks();
    call(GL "nativeGameGlobalInit", witchbrew_appbridge_call_bare);
    call(GL "nativeUpdateAdapterInit", witchbrew_appbridge_call_bare);
    app_bridge();
    if (witchbrew_game_activity_start(g_activity, W, H, 1 /* RGBA_8888 */, err, sizeof err)) fatal_("the surface was refused: %s", err);
    logf_("surface handed to the engine");

    static Thread late;
    if (Result rc = threadCreate(&late, late_post, nullptr, nullptr, 1 << 20, 0x3B, 1); R_FAILED(rc) || R_FAILED(threadStart(&late)))
        fatal_("no thread for the late post: %#x", rc);
    if (witchbrew_game_activity_set_input_connection(g_activity, err, sizeof err) < 0) logf_("no input connection: %s", err);

    static Pad pad;
    static Touch touch;
    pad.open();
    touch.open();
    bool focused = true;
    long long saved = now_ms();
    while (appletMainLoop()) {
        bool now = appletGetFocusState() == AppletFocusState_InFocus;
        if (now != focused) witchbrew_game_activity_window_focus(g_activity, focused = now, err, sizeof err);
        if (now) {
            pad.poll();
            touch.poll();
            keyboard();
        }
        android_looper_poll(4);
        if (now_ms() - saved > 30'000) session_save(engine), saved = now_ms();
    }
    session_save(engine);  // the jar is in the engine: before it is told to stop
    // Android's order, so the engine writes out what it holds.
    witchbrew_game_activity_lifecycle(g_activity, "onPauseNative", err, sizeof err);
    witchbrew_game_activity_lifecycle(g_activity, "onStopNative", err, sizeof err);
    svcSleepThread(500'000'000);
    log_close();
    svcExitProcess();
}

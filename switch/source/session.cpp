// Who is signed in, kept across a restart: the engine holds both halves in
// memory only. crates/witchbrew-runtime/src/{identity,cookies}.rs, whose comments
// have the contract with the engine. Neither a cookie nor a name is ever logged.
//
// Both are files on the SD card, in the clear: Horizon gives homebrew no
// keyring. Whoever has the card has the session; docs/switch.md says so.
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "session.h"

extern "C" {
#include "witchbrew.h"

void witchbrew_identity_publish(long long, const char*, const char*, long long, int, int);
void witchbrew_identity_clear();
void witchbrew_identity_set_sinks(void (*)(const char*), void (*)());
void witchbrew_cookies_set_host_sink(void (*)(const char*));
int witchbrew_cookies_register_handler(void*, char*, size_t);
int witchbrew_cookies_get_for_domain(void*, const char*, const char*, char*, size_t, size_t*, char*, size_t);
int witchbrew_call_static_strings(void*, const char*, const char* const*, size_t, char*, size_t);
}

namespace {

#define SET "Java_com_roblox_engine_jni_NativeSettingsInterface_"
constexpr const char* SETTINGS = "com/roblox/engine/jni/NativeSettingsInterface";
constexpr const char* IDENTITY = WITCHBREW_DIR "/data/secure/identity";
constexpr const char* COOKIES = WITCHBREW_DIR "/data/secure/cookies";

std::mutex g_lock;  // the sinks run on the engine's threads
long long g_user;
bool g_signed_out;  // since the start, or since the last sign-in
std::set<std::string> g_hosts = {"roblox.com", ".roblox.com", "apis.roblox.com", "auth.roblox.com"};
std::string g_saved;  // what the cookie file holds

std::string load(const char* path) {
    std::string out;
    if (FILE* f = fopen(path, "rb")) {
        char buf[1024];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f));) out.append(buf, n);
        fclose(f);
    }
    return out;
}
bool save(const char* path, const std::string& s) {
    mkdir(WITCHBREW_DIR "/data/secure", 0700);
    std::string next = std::string(path) + ".new";
    FILE* f = fopen(next.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    ok = !fclose(f) && ok;
    if (ok) unlink(path);  // FAT does not rename over a file
    return ok && !rename(next.c_str(), path);
}

void utf8(std::string& o, unsigned c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) o += (char)(0xC0 | c >> 6), o += (char)(0x80 | (c & 63));
    else if (c < 0x10000) o += (char)(0xE0 | c >> 12), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
    else o += (char)(0xF0 | c >> 18), o += (char)(0x80 | (c >> 12 & 63)), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
}

// One member of the outermost object of a JSON text: a string unescaped, any
// other value as written. False when it is absent or the text is cut short.
bool json_member(const std::string& s, const char* key, std::string& out) {
    size_t i = 0;
    int depth = 0;
    auto string = [&](std::string& to) {
        for (i++; i < s.size() && s[i] != '"'; i++) {
            if (s[i] != '\\') { to += s[i]; continue; }
            if (++i >= s.size()) return false;
            switch (s[i]) {
                case 'n': to += '\n'; break;
                case 't': to += '\t'; break;
                case 'r': to += '\r'; break;
                case 'b': to += '\b'; break;
                case 'f': to += '\f'; break;
                case 'u': {
                    if (i + 4 >= s.size()) return false;
                    unsigned c = strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (c >> 10 == 0x36 && s.compare(i + 1, 2, "\\u") == 0 && i + 6 < s.size()) {
                        c = 0x10000 + ((c & 0x3FF) << 10) + (strtoul(s.substr(i + 3, 4).c_str(), nullptr, 16) & 0x3FF);
                        i += 6;
                    }
                    utf8(to, c);
                    break;
                }
                default: to += s[i];
            }
        }
        return i++ < s.size();
    };
    auto space = [&] { while (i < s.size() && strchr(" \t\r\n", s[i])) i++; };
    while (i < s.size()) {
        char c = s[i];
        if (c == '"') {
            std::string name;
            if (!string(name)) return false;
            space();
            if (depth != 1 || i >= s.size() || s[i] != ':' || name != key) continue;
            i++, space();
            out.clear();
            if (i < s.size() && s[i] == '"') return string(out);
            while (i < s.size() && !strchr(",}] \t\r\n", s[i])) out += s[i++];
            return i < s.size() && !out.empty();
        }
        depth += (c == '{' || c == '[') - (c == '}' || c == ']');
        i++;
    }
    return false;
}

// Publishes the identity in a login notification, which is also the file.
bool publish(const std::string& json) {
    std::string id, name, shown, member, under, plus;
    if (!json_member(json, "userId", id) || !json_member(json, "username", name) || name.empty()) return false;
    long long user = strtoll(id.c_str(), nullptr, 10);
    if (!user) return false;
    json_member(json, "displayName", shown);
    json_member(json, "membershipType", member);
    json_member(json, "isUnder13", under);
    json_member(json, "hasRobloxSubscription", plus);
    witchbrew_identity_publish(user, name.c_str(), shown.c_str(), strtoll(member.c_str(), nullptr, 10), under == "true", plus == "true");
    std::lock_guard<std::mutex> l(g_lock);
    g_user = user, g_signed_out = false;
    return true;
}

void on_login(const char* data) {
    if (!data) return;
    if (!publish(data)) return logf_("a login notification of %zu bytes had no usable identity", strlen(data));
    logf_("signed in%s", save(IDENTITY, data) ? "" : ", but the identity was not saved");
}
void on_logout() {
    witchbrew_identity_clear();
    std::lock_guard<std::mutex> l(g_lock);
    if (g_user) logf_("signed out");
    g_user = 0, g_signed_out = true;
    if (unlink(IDENTITY) && errno != ENOENT) logf_("the saved identity could not be removed");
}
void on_host(const char* host) {
    std::lock_guard<std::mutex> l(g_lock);
    if (host && *host) g_hosts.insert(host);
}

// The engine gives Netscape records joined by "; " and takes name=value pairs.
std::string settable(const std::string& jar) {
    std::string out;
    for (size_t at = 0; at <= jar.size();) {
        size_t end = jar.find("; ", at);
        std::string r = jar.substr(at, end == std::string::npos ? end : end - at);
        at = end == std::string::npos ? jar.size() + 1 : end + 2;
        size_t tabs = 0;
        for (char c : r) tabs += c == '\t';
        if (tabs < 6) continue;
        size_t value = r.rfind('\t'), name = r.rfind('\t', value - 1);
        if (value - name <= 1) continue;
        out += (out.empty() ? "" : "; ") + r.substr(name + 1, value - name - 1) + "=" + r.substr(value + 1);
    }
    return out;
}

}  // namespace

void session_open() {
    witchbrew_identity_set_sinks(on_login, on_logout);
    std::string id = load(IDENTITY);
    if (!id.empty()) logf_("a saved identity: %s", publish(id) ? "restored" : "unreadable, ignored");
}

void session_listen(Module* engine) {
    char err[256] = "";
    witchbrew_cookies_set_host_sink(on_host);
    void* f = module_symbol(engine, "Java_com_roblox_universalapp_cookie_JNICookieProtocol_updateOnSetCookieHandler");
    if (!f) logf_("updateOnSetCookieHandler is not exported; only the usual hosts are saved");
    else if (witchbrew_cookies_register_handler(f, err, sizeof err)) logf_("updateOnSetCookieHandler failed: %s", err);
}

// After nativeAppBridgeV2InitWithParams, which makes the jar, and before
// StartLuaAppDM, which sends the first request.
void session_restore(Module* engine) {
    char err[256] = "";
    int n = 0;
    void* set = module_symbol(engine, SET "nativeSetMultipleCookies");
    g_saved = load(COOKIES);
    if (!set) logf_("nativeSetMultipleCookies is not exported; a saved session cannot be restored");
    // host TAB cookies, a line each
    for (size_t at = 0; set && at < g_saved.size();) {
        size_t end = g_saved.find('\n', at), tab = g_saved.find('\t', at);
        if (end == std::string::npos) break;
        if (tab < end) {
            std::string host = g_saved.substr(at, tab - at), jar = g_saved.substr(tab + 1, end - tab - 1);
            on_host(host.c_str());
            const char* a[] = {host.c_str(), jar.c_str()};
            if (witchbrew_call_static_strings(set, SETTINGS, a, 2, err, sizeof err)) logf_("cookies for %s: %s", host.c_str(), err);
            else n++;
        }
        at = end + 1;
    }
    logf_("cookies restored for %d hosts", n);

    std::string user;
    {
        std::lock_guard<std::mutex> l(g_lock);
        if (g_user) user = std::to_string(g_user);
    }
    if (user.empty()) return;
    void* id = module_symbol(engine, SET "nativeSetUserId");
    const char* a[] = {user.c_str()};
    if (!id) logf_("nativeSetUserId is not exported; the engine will not know who is signed in");
    else if (witchbrew_call_static_strings(id, SETTINGS, a, 1, err, sizeof err)) logf_("nativeSetUserId failed: %s", err);
}

// On the engine's main thread. Writes only when the jar differs from the file.
void session_save(Module* engine) {
    static std::vector<char> buf(256 << 10);
    char err[256] = "";
    void* get = module_symbol(engine, SET "nativeGetCookiesForDomain");
    if (!get) return;
    std::set<std::string> hosts;
    bool signed_out;
    {
        std::lock_guard<std::mutex> l(g_lock);
        hosts = g_hosts, signed_out = g_signed_out;
    }
    std::string out;
    for (auto& host : hosts) {
        size_t need = 0;
        if (witchbrew_cookies_get_for_domain(get, SETTINGS, host.c_str(), buf.data(), buf.size(), &need, err, sizeof err)) {
            // A partial save would drop a host that still has a session.
            return logf_("cookies for %s: %s; nothing saved", host.c_str(), err);
        }
        std::string jar = settable(buf.data());
        if (jar.empty() || (host + jar).find_first_of("\t\n") != std::string::npos) continue;
        out += host + "\t" + jar + "\n";
    }
    if (out == g_saved) return;
    if (out.empty()) {
        // No cookies at all: after signing out the file must go too. Otherwise
        // the engine has not answered yet, and the saved session stays.
        if (signed_out && (!unlink(COOKIES) || errno == ENOENT)) g_saved.clear();
        else if (signed_out) logf_("the saved session could not be removed");
        return;
    }
    if (save(COOKIES, out)) g_saved = out;
    else logf_("the session was not saved");
}

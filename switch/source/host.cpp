// What native/ expects of the Rust side: the log, the list of unimplemented
// calls, and the store behind native/local_storage.cpp.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include "witchbrew_log.h"

extern "C" {
#include "witchbrew.h"
}

extern "C" {
bool witchbrew_log_enabled(int level, const char*) { return level <= WITCHBREW_LOG_INFO; }
void witchbrew_log(int level, const char* target, const char* message) {
    static const char* const names[] = {"", "error", "warn", "info", "debug", "trace"};
    logf_("%s %s: %s", level >= 1 && level <= 5 ? names[level] : "?", target, message);
}

void witchbrew_unimplemented_record(unsigned, const char* detail) {
    static std::mutex lock;
    static std::set<std::string> seen;
    if (!detail) return;
    std::lock_guard<std::mutex> l(lock);
    if (seen.insert(detail).second) logf_("unimplemented: %s", detail);
}

// One file per value, data/secure/<user>/<key in hex>. Values are account
// secrets, in the clear as every homebrew's are: they are never logged.
static std::mutex g_store;
static std::string user_dir(long long user) { return WITCHBREW_DIR "/data/secure/" + std::to_string(user); }
static std::string value_path(long long user, const char* key) {
    std::string p = user_dir(user) + "/";
    for (const char* k = key; *k; k++) {
        char h[3];
        snprintf(h, sizeof h, "%02x", (unsigned char)*k);
        p += h;
    }
    return p;
}

int witchbrew_local_storage_get(long long user, const char* key, char* out, size_t cap, int* found, size_t* len) {
    if (!key || !out || !found || !len) return -1;
    std::lock_guard<std::mutex> l(g_store);
    *found = 0, *len = 0;
    FILE* f = fopen(value_path(user, key).c_str(), "rb");
    if (!f) return errno == ENOENT ? 0 : -1;
    size_t n = fread(out, 1, cap, f);
    bool bad = ferror(f);
    fclose(f);
    if (bad) return -1;
    *len = n;
    if (n == cap) {
        logf_("local storage: %s does not fit; treated as absent", key);
        return 0;
    }
    out[n] = 0;
    *found = 1;
    return 0;
}

int witchbrew_local_storage_set(long long user, const char* key, const char* value, size_t n) {
    if (!key || !value) return -1;
    std::lock_guard<std::mutex> l(g_store);
    mkdir(WITCHBREW_DIR "/data/secure", 0700);
    mkdir(user_dir(user).c_str(), 0700);
    std::string path = value_path(user, key), next = path + ".new";
    FILE* f = fopen(next.c_str(), "wb");
    if (!f) return -1;
    bool ok = fwrite(value, 1, n, f) == n;
    ok = !fclose(f) && ok;
    // FAT does not rename over a file.
    if (ok) unlink(path.c_str());
    if (ok && !rename(next.c_str(), path.c_str())) return 0;
    unlink(next.c_str());
    logf_("local storage: %s was not saved", key);
    return -1;
}

int witchbrew_local_storage_delete(long long user, const char* key) {
    if (!key) return -1;
    std::lock_guard<std::mutex> l(g_store);
    return !unlink(value_path(user, key).c_str()) || errno == ENOENT ? 0 : -1;
}

int witchbrew_local_storage_delete_user(long long user) {
    std::lock_guard<std::mutex> l(g_store);
    std::string dir = user_dir(user);
    DIR* d = opendir(dir.c_str());
    if (!d) return errno == ENOENT ? 0 : -1;
    int rc = 0;
    while (dirent* e = readdir(d))
        if (e->d_name[0] != '.' && unlink((dir + "/" + e->d_name).c_str())) rc = -1;
    closedir(d);
    return rc;
}
}

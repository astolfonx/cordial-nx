// C++ logs through the client's one subscriber and its `WITCHBREW_LOG` filter
// (ADR-075). Both functions are defined in Rust, in
// `crates/witchbrew-runtime/src/log_ffi.rs`; a test executable that compiles a
// file using them without the runtime has to supply its own.
//
// A target the Rust side does not list is logged as `native`, with its name at
// the front of the message, so add a new target there as well as here.
#pragma once

#include <cstdarg>
#include <cstdio>

enum {
    WITCHBREW_LOG_ERROR = 1,
    WITCHBREW_LOG_WARN = 2,
    WITCHBREW_LOG_INFO = 3,
    WITCHBREW_LOG_DEBUG = 4,
    WITCHBREW_LOG_TRACE = 5,
};

extern "C" void witchbrew_log(int level, const char* target, const char* message);
extern "C" bool witchbrew_log_enabled(int level, const char* target);

// printf-style, and formats nothing unless the line would print.
__attribute__((format(printf, 3, 4))) inline void witchbrew_logf(int level, const char* target,
                                                               const char* fmt, ...) {
    if (!witchbrew_log_enabled(level, target)) {
        return;
    }
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    witchbrew_log(level, target, buf);
}

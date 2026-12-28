// `witchbrew_log.h`'s two functions for the hand-built audio probes, which do not
// link the runtime. Stderr, because `tools/audio-switch-e2e.py` reads the
// probe's stdout. Include from exactly one file of a program.
#pragma once

#include "witchbrew_log.h"

extern "C" void witchbrew_log(int, const char* target, const char* message) {
    std::fprintf(stderr, "%s: %s\n", target, message);
}
extern "C" bool witchbrew_log_enabled(int level, const char*) { return level < WITCHBREW_LOG_TRACE; }

#pragma once

#include "cpu.hpp"
#include "memory.hpp"
#include "nro.hpp"
#include "svc.hpp"

#include <cstdint>
#include <string>

namespace cauldron {

class Console;

class Runtime {
public:
    explicit Runtime(Console& console);

    void set_trace_svc(bool enabled) { svc_.set_trace(enabled); }

    // Maps NRO segments (.text, .rodata, .data, .bss), stack, and TLS into guest memory.
    bool load(const NroImage& nro, std::string& error);

    // Executes guest code from entry point for up to max_steps instructions.
    CpuRunResult run(uint64_t max_steps = 10000);

    MemorySpace& memory() { return mem_; }
    CpuBackend& cpu() { return cpu_; }

private:
    Console& console_;
    MemorySpace mem_;
    SvcDispatcher svc_;
    CpuBackend cpu_;
    bool loaded_ = false;
};

}  // namespace cauldron

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace cauldron {

class MemorySpace;

struct CpuState {
    std::array<uint64_t, 31> x{};  // X0..X30 (X30 = LR)
    std::array<std::array<uint64_t, 2>, 32> v{};  // V0..V31 (128-bit NEON/FP)
    uint64_t sp = 0;
    uint64_t pc = 0;
    uint64_t pstate = 0;  // bits: N=31, Z=30, C=29, V=28
    uint64_t tpidrro_el0 = 0;
    uint64_t tpidr_el0 = 0;
    uint64_t cntfrq_el0 = 19200000ULL;  // Switch system tick rate: 19.2 MHz
    uint64_t cntpct_el0 = 0;

    // Host-side notification used by the SVC dispatcher when it switches the
    // active guest thread.  This is not a guest register.
    bool context_switched = false;
};

enum class CpuStopReason {
    Ok,
    Exited,
    UnimplementedInstruction,
    MemoryFault,
    StepLimit,
    BackendUnavailable,
};

struct CpuRunResult {
    CpuStopReason reason = CpuStopReason::Ok;
    uint64_t steps = 0;
    uint64_t fault_addr = 0;
    uint32_t opcode = 0;
    std::string message;
};

using SvcCallback = std::function<bool(uint32_t svc_id, CpuState& state)>;

// Abstract AArch64 execution backend.
// Currently provides a minimal built-in decoder (SVC, RET, NOP, BRK) for
// smoke-testing the runtime, plus a hook point for Unicorn/Dynarmic.
class CpuBackend {
public:
    explicit CpuBackend(MemorySpace& mem);
    virtual ~CpuBackend() = default;

    CpuState& state() { return state_; }
    const CpuState& state() const { return state_; }

    void set_svc_callback(SvcCallback cb) { on_svc_ = std::move(cb); }

    const char* name() const;

    // Runs guest code starting at state().pc for up to max_steps instructions.
    CpuRunResult run(uint64_t max_steps);

private:
    MemorySpace& mem_;
    CpuState state_{};
    SvcCallback on_svc_;
};

}  // namespace cauldron

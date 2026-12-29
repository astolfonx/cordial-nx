#include "runtime.hpp"

#include "console.hpp"

#include <cstdio>

namespace cauldron {

Runtime::Runtime(Console& console) : console_(console), svc_(mem_, console), cpu_(mem_) {
    cpu_.set_svc_callback([this](uint32_t svc_id, CpuState& state) {
        return svc_.dispatch(svc_id, state);
    });
}

bool Runtime::load(const NroImage& nro, std::string& error) {
    const uint64_t code_base = MemorySpace::kCodeBase;

    auto map_and_copy = [&](const NroSegment& seg, uint64_t base_offset, MemoryState state,
                            uint32_t perm, const char* name) -> bool {
        if (seg.size == 0) return true;
        const uint64_t aligned_size = MemorySpace::align_up(seg.size);
        const uint64_t addr = code_base + base_offset;
        if (!mem_.map_region(addr, aligned_size, state, perm, error)) {
            error = std::string("failed to map ") + name + ": " + error;
            return false;
        }
        if (seg.offset + seg.size > nro.bytes.size()) {
            error = std::string("NRO segment ") + name + " exceeds file size";
            return false;
        }
        if (!mem_.write(addr, nro.bytes.data() + seg.offset, seg.size)) {
            error = std::string("failed to copy ") + name + " into guest memory";
            return false;
        }
        return true;
    };

    if (!map_and_copy(nro.text, nro.text.offset, MemoryState::Code, PermRX, ".text")) {
        return false;
    }
    if (!map_and_copy(nro.rodata, nro.rodata.offset, MemoryState::Code, PermR, ".rodata")) {
        return false;
    }
    if (!map_and_copy(nro.data, nro.data.offset, MemoryState::CodeData, PermRW, ".data")) {
        return false;
    }

    if (nro.bss_size > 0) {
        const uint64_t bss_addr = code_base + MemorySpace::align_up(nro.data.offset + nro.data.size);
        const uint64_t bss_size = MemorySpace::align_up(nro.bss_size);
        if (!mem_.map_region(bss_addr, bss_size, MemoryState::CodeData, PermRW, error)) {
            error = "failed to map .bss: " + error;
            return false;
        }
    }

    if (!mem_.map_region(MemorySpace::kStackBase, MemorySpace::kStackSize, MemoryState::Stack,
                         PermRW, error)) {
        error = "failed to map stack: " + error;
        return false;
    }

    // Map a zeroed guard page block right above the stack so tail LDP Q reads don't fault.
    if (!mem_.map_region(MemorySpace::kStackBase + MemorySpace::kStackSize, 0x10000,
                         MemoryState::Normal, PermRW, error)) {
        error = "failed to map stack guard: " + error;
        return false;
    }

    if (!mem_.map_region(MemorySpace::kTlsBase, MemorySpace::kTlsSize, MemoryState::ThreadLocal,
                         PermRW, error)) {
        error = "failed to map TLS: " + error;
        return false;
    }
    if (!mem_.map_region(MemorySpace::kThreadTlsBase, MemorySpace::kThreadTlsSize,
                         MemoryState::ThreadLocal, PermRW, error)) {
        error = "failed to map thread-local regions: " + error;
        return false;
    }

    CpuState& st = cpu_.state();
    st = CpuState{};
    st.pc = code_base + nro.text.offset;
    st.sp = MemorySpace::kStackBase + MemorySpace::kStackSize - 0x4000;
    st.tpidrro_el0 = MemorySpace::kTlsBase;
    st.tpidr_el0 = MemorySpace::kTlsBase + 0x200;
    st.x[0] = 0;  // config pointer (0 = direct execution)
    // This is the main *thread* handle, not CUR_PROCESS_HANDLE (0xFFFF8001).
    // Libnx reserves bit 30 in mutex tags (HANDLE_WAIT_MASK), so using the
    // process handle here makes mutexIsLockedByCurrentThread() fail and makes
    // virtmemFindAslr()/shmemMap() return a null mapping address.
    st.x[1] = 0x00010001ULL;

    loaded_ = true;
    char buf[128];
    std::snprintf(buf, sizeof(buf),
                  "loaded NRO into guest memory: pc=0x%llx sp=0x%llx backend=%s",
                  static_cast<unsigned long long>(st.pc),
                  static_cast<unsigned long long>(st.sp),
                  cpu_.name());
    console_.info(buf);
    return true;
}

CpuRunResult Runtime::run(uint64_t max_steps) {
    if (!loaded_) {
        CpuRunResult res;
        res.reason = CpuStopReason::MemoryFault;
        res.message = "no NRO loaded";
        return res;
    }
    return cpu_.run(max_steps);
}

}  // namespace cauldron

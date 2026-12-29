#pragma once

#include "cpu.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cauldron {

class Console;
class MemorySpace;

// Minimal Horizon OS SVC dispatcher for Witchbrew bring-up.
class SvcDispatcher {
public:
    SvcDispatcher(MemorySpace& mem, Console& console);

    void set_trace(bool enabled) { trace_ = enabled; }
    bool trace() const { return trace_; }

    // Dispatches SVC #id. Returns true to continue execution, false to stop.
    bool dispatch(uint32_t svc_id, CpuState& state);

private:
    struct TransferMemory {
        uint64_t source = 0;
        uint64_t size = 0;
        uint32_t permission = 0;
    };

    struct GuestThread {
        uint32_t handle = 0;
        bool main = false;
        bool started = false;
        bool exited = false;
        bool waiting = false;
        uint32_t wait_svc = 0;
        uint32_t wait_handle = 0;
        std::vector<uint32_t> wait_handles;
        uint32_t wait_index = 0;
        uint64_t wake_tick = 0;
        bool wait_timeout = false;
        CpuState state{};
    };

    bool handle_ipc(CpuState& state, uint64_t buf_addr);
    void ensure_main_thread();
    GuestThread* find_thread(uint32_t handle);
    const GuestThread* find_thread(uint32_t handle) const;
    bool handle_signaled(uint32_t handle) const;
    void wake_waiter(GuestThread& thread, bool timed_out = false);
    void signal_handle(uint32_t handle);
    bool switch_to(size_t index, CpuState& state);
    bool yield_to_ready(CpuState& state);
    bool block_and_schedule(CpuState& state, uint32_t svc_id, uint32_t handle,
                            uint64_t wake_tick, bool timeout_result = false,
                            std::vector<uint32_t> handles = {});

    MemorySpace& mem_;
    Console& console_;
    bool trace_ = false;
    uint32_t thread_priority_ = 0x2C;
    uint32_t next_handle_ = 0x100;
    uint32_t next_object_id_ = 2;
    uint64_t ticks_ = 0;
    uint64_t schedule_tick_ = 0;
    size_t next_thread_tls_ = 0;
    std::vector<GuestThread> threads_;
    size_t current_thread_ = 0;
    std::unordered_set<uint32_t> signaled_handles_;
    std::unordered_set<uint32_t> domain_handles_;
    std::unordered_map<uint32_t, std::string> service_names_;
    std::unordered_map<uint32_t, std::string> session_roles_;
    // Domain object IDs are distinct from session handles, even when their
    // numeric values coincide.  Keep their interface roles separate so a
    // reply can be tailored to the command without confusing the two namespaces.
    std::unordered_map<uint32_t, std::string> domain_object_roles_;
    std::unordered_map<uint32_t, std::string> domain_object_services_;
    std::unordered_set<uint32_t> shared_memory_handles_;
    std::unordered_map<uint32_t, TransferMemory> transfer_memories_;
};

}  // namespace cauldron

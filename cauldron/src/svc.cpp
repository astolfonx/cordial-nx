#include "svc.hpp"

#include "console.hpp"
#include "cpu.hpp"
#include "memory.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace cauldron {

namespace {

constexpr uint32_t kResultSuccess = 0x0;
constexpr uint32_t kResultNotImplemented = 0x1E01;
constexpr uint32_t kResultInvalidAddress = 0xCC01;
constexpr uint32_t kResultInvalidSize = 0xCA01;
constexpr uint32_t kResultInvalidCurrentMemory = 0xD401;
constexpr uint32_t kResultOutOfMemory = 0xCE01;

// Horizon SVC numbers (AArch64).
constexpr uint32_t kSvcSetHeapSize = 0x01;
constexpr uint32_t kSvcSetMemoryPermission = 0x02;
constexpr uint32_t kSvcSetMemoryAttribute = 0x03;
constexpr uint32_t kSvcMapMemory = 0x04;
constexpr uint32_t kSvcUnmapMemory = 0x05;
constexpr uint32_t kSvcQueryMemory = 0x06;
constexpr uint32_t kSvcExitProcess = 0x07;
constexpr uint32_t kSvcCreateThread = 0x08;
constexpr uint32_t kSvcStartThread = 0x09;
constexpr uint32_t kSvcExitThread = 0x0A;
constexpr uint32_t kSvcSleepThread = 0x0B;
constexpr uint32_t kSvcSignalEvent = 0x11;
constexpr uint32_t kSvcClearEvent = 0x12;
constexpr uint32_t kSvcMapSharedMemory = 0x13;
constexpr uint32_t kSvcUnmapSharedMemory = 0x14;
constexpr uint32_t kSvcCreateTransferMemory = 0x15;
constexpr uint32_t kSvcGetThreadPriority = 0x0C;
constexpr uint32_t kSvcSetThreadPriority = 0x0D;
constexpr uint32_t kSvcCloseHandle = 0x16;
constexpr uint32_t kSvcResetSignal = 0x17;
constexpr uint32_t kSvcWaitSynchronization = 0x18;
constexpr uint32_t kSvcCancelSynchronization = 0x19;
constexpr uint32_t kSvcArbitrateLock = 0x1A;
constexpr uint32_t kSvcArbitrateUnlock = 0x1B;
constexpr uint32_t kSvcWaitProcessWideKeyAtomic = 0x1C;
constexpr uint32_t kSvcSignalProcessWideKey = 0x1D;
constexpr uint32_t kSvcGetSystemTick = 0x1E;
constexpr uint32_t kSvcConnectToNamedPort = 0x1F;
constexpr uint32_t kSvcSendSyncRequest = 0x21;
constexpr uint32_t kSvcSendSyncRequestWithUserBuffer = 0x22;
constexpr uint32_t kSvcGetThreadId = 0x25;
constexpr uint32_t kSvcBreak = 0x26;
constexpr uint32_t kSvcOutputDebugString = 0x27;
constexpr uint32_t kSvcGetInfo = 0x29;
constexpr uint32_t kSvcMapProcessCodeMemory = 0x4B;
constexpr uint32_t kSvcUnmapProcessCodeMemory = 0x4C;
constexpr uint32_t kSvcGetProcessId = 0x0F;
constexpr uint32_t kSvcDuplicateHandle = 0x10;
constexpr uint32_t kSvcSendSyncRequestLarge = 0x20;
constexpr uint32_t kSvcGetProcessId2 = 0x23;
constexpr uint32_t kSvcGetThreadId2 = 0x24;
constexpr uint32_t kSvcGetSystemInfo = 0x28;
constexpr uint32_t kSvcOpenSession = 0x2A;
constexpr uint32_t kSvcLaunchProcess = 0x2B;
constexpr uint32_t kSvcGetNextTimeout = 0x30;
constexpr uint32_t kSvcGetSystemTime = 0x31;
constexpr uint32_t kSvcGetSystemTimeWide = 0x32;
constexpr uint32_t kSvcInitializeResourceLimit = 0x40;
constexpr uint32_t kSvcAllocateResource = 0x41;
constexpr uint32_t kSvcReleaseResource = 0x42;
constexpr uint32_t kSvcGetProcessResourceLimit = 0x48;
constexpr uint32_t kSvcSetProcessResourceLimit = 0x49;
constexpr uint32_t kSvcCreateSession = 0x50;
constexpr uint32_t kSvcCreateSessionEndpoint = 0x51;
constexpr uint32_t kSvcGetObjectInfo = 0x60;
constexpr uint32_t kSvcGetObjectInfo2 = 0x61;
constexpr uint32_t kSvcGetKernelInfo = 0x70;
constexpr uint32_t kSvcGetKernelInfo2 = 0x71;
constexpr uint32_t kSvcGetKernelInfo3 = 0x72;
constexpr uint32_t kSvcGetKernelInfo4 = 0x73;
constexpr uint32_t kSvcGetKernelInfo5 = 0x74;
constexpr uint32_t kSvcGetKernelInfo6 = 0x75;
constexpr uint32_t kSvcGetKernelInfo7 = 0x76;
constexpr uint32_t kSvcGetKernelInfo8 = 0x77;
constexpr uint32_t kSvcGetKernelInfo9 = 0x78;
constexpr uint32_t kSvcGetKernelInfoA = 0x79;
constexpr uint32_t kSvcGetKernelInfoB = 0x7A;
constexpr uint32_t kSvcGetKernelInfoC = 0x7B;
constexpr uint32_t kSvcGetKernelInfoD = 0x7C;
constexpr uint32_t kSvcGetKernelInfoE = 0x7D;
constexpr uint32_t kSvcGetKernelInfoF = 0x7E;
constexpr uint32_t kSvcGetKernelInfo10 = 0x7F;
constexpr uint32_t kSvcGetKernelInfo11 = 0x90;
constexpr uint32_t kSvcGetKernelInfo12 = 0x91;

std::string hex64(uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

const char* svc_name(uint32_t id) {
    switch (id) {
        case kSvcSetHeapSize: return "SetHeapSize";
        case kSvcSetMemoryPermission: return "SetMemoryPermission";
        case kSvcSetMemoryAttribute: return "SetMemoryAttribute";
        case kSvcMapMemory: return "MapMemory";
        case kSvcUnmapMemory: return "UnmapMemory";
        case kSvcQueryMemory: return "QueryMemory";
        case kSvcExitProcess: return "ExitProcess";
        case kSvcCreateThread: return "CreateThread";
        case kSvcStartThread: return "StartThread";
        case kSvcExitThread: return "ExitThread";
        case kSvcSleepThread: return "SleepThread";
        case kSvcSignalEvent: return "SignalEvent";
        case kSvcClearEvent: return "ClearEvent";
        case kSvcMapSharedMemory: return "MapSharedMemory";
        case kSvcUnmapSharedMemory: return "UnmapSharedMemory";
        case kSvcCreateTransferMemory: return "CreateTransferMemory";
        case kSvcGetThreadPriority: return "GetThreadPriority";
        case kSvcSetThreadPriority: return "SetThreadPriority";
        case kSvcCloseHandle: return "CloseHandle";
        case kSvcWaitSynchronization: return "WaitSynchronization";
        case kSvcCancelSynchronization: return "CancelSynchronization";
        case kSvcResetSignal: return "ResetSignal";
        case kSvcArbitrateLock: return "ArbitrateLock";
        case kSvcArbitrateUnlock: return "ArbitrateUnlock";
        case kSvcWaitProcessWideKeyAtomic: return "WaitProcessWideKeyAtomic";
        case kSvcSignalProcessWideKey: return "SignalProcessWideKey";
        case kSvcGetSystemTick: return "GetSystemTick";
        case kSvcConnectToNamedPort: return "ConnectToNamedPort";
        case kSvcSendSyncRequest: return "SendSyncRequest";
        case kSvcSendSyncRequestWithUserBuffer: return "SendSyncRequestWithUserBuffer";
        case kSvcGetThreadId: return "GetThreadId";
        case kSvcBreak: return "Break";
        case kSvcOutputDebugString: return "OutputDebugString";
        case kSvcGetInfo: return "GetInfo";
        case kSvcMapProcessCodeMemory: return "MapProcessCodeMemory";
        case kSvcUnmapProcessCodeMemory: return "UnmapProcessCodeMemory";
        case kSvcGetProcessId: return "GetProcessId";
        case kSvcDuplicateHandle: return "DuplicateHandle";
        case kSvcSendSyncRequestLarge: return "SendSyncRequestLarge";
        case kSvcGetProcessId2: return "GetProcessId2";
        case kSvcGetThreadId2: return "GetThreadId2";
        case kSvcGetSystemInfo: return "GetSystemInfo";
        case kSvcOpenSession: return "OpenSession";
        case kSvcLaunchProcess: return "LaunchProcess";
        case kSvcGetNextTimeout: return "GetNextTimeout";
        case kSvcGetSystemTime: return "GetSystemTime";
        case kSvcGetSystemTimeWide: return "GetSystemTimeWide";
        case kSvcInitializeResourceLimit: return "InitializeResourceLimit";
        case kSvcAllocateResource: return "AllocateResource";
        case kSvcReleaseResource: return "ReleaseResource";
        case kSvcGetProcessResourceLimit: return "GetProcessResourceLimit";
        case kSvcSetProcessResourceLimit: return "SetProcessResourceLimit";
        case kSvcCreateSession: return "CreateSession";
        case kSvcCreateSessionEndpoint: return "CreateSessionEndpoint";
        case kSvcGetObjectInfo: return "GetObjectInfo";
        case kSvcGetObjectInfo2: return "GetObjectInfo2";
        case kSvcGetKernelInfo: return "GetKernelInfo";
        case kSvcGetKernelInfo2: return "GetKernelInfo2";
        case kSvcGetKernelInfo3: return "GetKernelInfo3";
        case kSvcGetKernelInfo4: return "GetKernelInfo4";
        case kSvcGetKernelInfo5: return "GetKernelInfo5";
        case kSvcGetKernelInfo6: return "GetKernelInfo6";
        case kSvcGetKernelInfo7: return "GetKernelInfo7";
        case kSvcGetKernelInfo8: return "GetKernelInfo8";
        case kSvcGetKernelInfo9: return "GetKernelInfo9";
        case kSvcGetKernelInfoA: return "GetKernelInfoA";
        case kSvcGetKernelInfoB: return "GetKernelInfoB";
        case kSvcGetKernelInfoC: return "GetKernelInfoC";
        case kSvcGetKernelInfoD: return "GetKernelInfoD";
        case kSvcGetKernelInfoE: return "GetKernelInfoE";
        case kSvcGetKernelInfoF: return "GetKernelInfoF";
        case kSvcGetKernelInfo10: return "GetKernelInfo10";
        case kSvcGetKernelInfo11: return "GetKernelInfo11";
        case kSvcGetKernelInfo12: return "GetKernelInfo12";
        default: return "Unknown";
    }
}

struct IpcResponse {
    uint32_t result = 0;
    bool domain = false;
    std::vector<uint32_t> data;
    std::vector<uint32_t> objects;
    std::vector<uint32_t> copy_handles;
    std::vector<uint32_t> move_handles;
};

void store_u32(std::vector<uint8_t>& buffer, size_t offset, uint32_t value) {
    buffer[offset + 0] = static_cast<uint8_t>(value);
    buffer[offset + 1] = static_cast<uint8_t>(value >> 8);
    buffer[offset + 2] = static_cast<uint8_t>(value >> 16);
    buffer[offset + 3] = static_cast<uint8_t>(value >> 24);
}

// Build a HIPC response with the same aligned CMIF layout used by libnx.
// Output objects on a domain are IDs; on a regular session they are move
// handles. Event/shared-memory handles are copied handles in the special
// header, before the aligned CMIF data area.
bool write_ipc_response(MemorySpace& mem, uint64_t addr, const IpcResponse& response) {
    const size_t num_handles = response.copy_handles.size() + response.move_handles.size();
    const bool has_special_header = num_handles != 0;

    size_t cursor = 8;  // HipcHeader
    if (has_special_header) cursor += 4;  // HipcSpecialHeader
    cursor += num_handles * sizeof(uint32_t);
    const size_t cmif_offset = (cursor + 15) & ~size_t(15);

    const size_t payload_bytes = response.domain
        ? (response.data.size() + response.objects.size()) * sizeof(uint32_t)
        : response.data.size() * sizeof(uint32_t);
    size_t total = cmif_offset + (response.domain ? 32 : 16) + payload_bytes;
    const size_t min_total = response.domain ? 64 : (has_special_header ? 40 : 48);
    total = (std::max(total, min_total) + 3) & ~size_t(3);

    std::vector<uint8_t> buffer(total, 0);
    store_u32(buffer, 0, 0);  // no response statics/buffers
    const uint32_t data_words = response.domain ? 12u : 8u;
    store_u32(buffer, 4, data_words | (has_special_header ? 0x80000000u : 0u));

    if (has_special_header) {
        const uint32_t special =
            (static_cast<uint32_t>(response.copy_handles.size()) << 1) |
            (static_cast<uint32_t>(response.move_handles.size()) << 5);
        store_u32(buffer, 8, special);
        size_t handle_offset = 12;
        for (const uint32_t handle : response.copy_handles) {
            store_u32(buffer, handle_offset, handle);
            handle_offset += 4;
        }
        for (const uint32_t handle : response.move_handles) {
            store_u32(buffer, handle_offset, handle);
            handle_offset += 4;
        }
    }

    if (response.domain) {
        store_u32(buffer, cmif_offset, static_cast<uint32_t>(response.objects.size()));
        store_u32(buffer, cmif_offset + 16, 0x4F434653u);  // SFCO
        store_u32(buffer, cmif_offset + 20, 0);
        store_u32(buffer, cmif_offset + 24, response.result);
        store_u32(buffer, cmif_offset + 28, 0);
        const size_t data_offset = cmif_offset + 32;
        for (size_t i = 0; i < response.data.size(); ++i) {
            store_u32(buffer, data_offset + i * 4, response.data[i]);
        }
        const size_t objects_offset = data_offset + response.data.size() * 4;
        for (size_t i = 0; i < response.objects.size(); ++i) {
            store_u32(buffer, objects_offset + i * 4, response.objects[i]);
        }
    } else {
        store_u32(buffer, cmif_offset, 0x4F434653u);  // SFCO
        store_u32(buffer, cmif_offset + 4, 0);
        store_u32(buffer, cmif_offset + 8, response.result);
        store_u32(buffer, cmif_offset + 12, 0);
        for (size_t i = 0; i < response.data.size(); ++i) {
            store_u32(buffer, cmif_offset + 16 + i * 4, response.data[i]);
        }
    }

    return mem.write(addr, buffer.data(), buffer.size());
}

}  // namespace

SvcDispatcher::SvcDispatcher(MemorySpace& mem, Console& console)
    : mem_(mem), console_(console) {}

void SvcDispatcher::ensure_main_thread() {
    if (!threads_.empty()) return;
    GuestThread main_thread;
    main_thread.handle = 0x00010001;
    main_thread.main = true;
    main_thread.started = true;
    threads_.push_back(main_thread);
    current_thread_ = 0;
}

SvcDispatcher::GuestThread* SvcDispatcher::find_thread(uint32_t handle) {
    for (auto& thread : threads_) {
        if (thread.handle == handle) return &thread;
    }
    return nullptr;
}

const SvcDispatcher::GuestThread* SvcDispatcher::find_thread(uint32_t handle) const {
    for (const auto& thread : threads_) {
        if (thread.handle == handle) return &thread;
    }
    return nullptr;
}

bool SvcDispatcher::handle_signaled(uint32_t handle) const {
    if (signaled_handles_.count(handle) != 0) return true;
    const GuestThread* thread = find_thread(handle);
    return thread != nullptr && thread->exited;
}

void SvcDispatcher::wake_waiter(GuestThread& thread, bool timed_out) {
    if (!thread.waiting) return;
    if (thread.wait_svc == 0x18) {
        thread.state.x[0] = timed_out ? 0xEA01 : kResultSuccess;
        thread.state.x[1] = timed_out ? 0xFFFFFFFFu : thread.wait_index;
    } else if (thread.wait_svc == 0x1c) {
        thread.state.x[0] = timed_out ? 0xEA01 : kResultSuccess;
    }
    thread.waiting = false;
    thread.wait_svc = 0;
    thread.wait_handle = 0;
    thread.wait_handles.clear();
    thread.wait_index = 0;
    thread.wake_tick = 0;
    thread.wait_timeout = false;
    thread.state.context_switched = false;
}

void SvcDispatcher::signal_handle(uint32_t handle) {
    signaled_handles_.insert(handle);
    for (auto& thread : threads_) {
        if (!thread.waiting) continue;
        auto it = std::find(thread.wait_handles.begin(), thread.wait_handles.end(), handle);
        if (it != thread.wait_handles.end()) {
            thread.wait_index = static_cast<uint32_t>(it - thread.wait_handles.begin());
            wake_waiter(thread);
        } else if (thread.wait_handles.empty() && thread.wait_handle == handle) {
            thread.wait_index = 0;
            wake_waiter(thread);
        }
    }
}

bool SvcDispatcher::switch_to(size_t index, CpuState& state) {
    ensure_main_thread();
    if (index >= threads_.size() || index == current_thread_) return false;
    threads_[current_thread_].state = state;
    threads_[current_thread_].state.context_switched = false;
    current_thread_ = index;
    state = threads_[current_thread_].state;
    state.context_switched = true;
    threads_[current_thread_].state = state;
    if (trace_) {
        console_.info("context switch -> thread " + hex64(threads_[current_thread_].handle) +
                      " pc=" + hex64(state.pc));
    }
    return true;
}

bool SvcDispatcher::yield_to_ready(CpuState& state) {
    ensure_main_thread();
    if (threads_.size() < 2) return false;
    ++schedule_tick_;
    for (auto& thread : threads_) {
        if (thread.waiting && thread.wake_tick != 0 && thread.wake_tick <= schedule_tick_) {
            wake_waiter(thread, thread.wait_timeout);
        }
    }
    for (size_t offset = 1; offset < threads_.size(); ++offset) {
        const size_t index = (current_thread_ + offset) % threads_.size();
        const GuestThread& candidate = threads_[index];
        if (candidate.started && !candidate.exited && !candidate.waiting) {
            return switch_to(index, state);
        }
    }
    return false;
}

bool SvcDispatcher::block_and_schedule(CpuState& state, uint32_t svc_id, uint32_t handle,
                                       uint64_t wake_tick, bool timeout_result,
                                       std::vector<uint32_t> handles) {
    ensure_main_thread();
    GuestThread& current = threads_[current_thread_];
    current.waiting = true;
    current.wait_svc = svc_id;
    current.wait_handle = handle;
    current.wait_handles = std::move(handles);
    if (current.wait_handles.empty() && handle != 0) {
        current.wait_handles.push_back(handle);
    }
    current.wait_index = 0;
    current.wake_tick = wake_tick;
    current.wait_timeout = timeout_result;
    current.state = state;
    current.state.context_switched = false;
    ++schedule_tick_;

    // Wake sleepers/timeouts and handle waiters whose object was signaled
    // while this thread was running.
    for (auto& thread : threads_) {
        if (!thread.waiting) continue;
        bool handle_ready = false;
        if (thread.wait_svc == 0x18) {
            for (size_t i = 0; i < thread.wait_handles.size(); ++i) {
                if (handle_signaled(thread.wait_handles[i])) {
                    thread.wait_index = static_cast<uint32_t>(i);
                    handle_ready = true;
                    break;
                }
            }
        }
        const bool time_ready = thread.wake_tick != 0 && thread.wake_tick <= schedule_tick_;
        if (handle_ready || time_ready) {
            wake_waiter(thread, time_ready && thread.wait_timeout);
        }
    }

    for (size_t offset = 1; offset < threads_.size(); ++offset) {
        const size_t index = (current_thread_ + offset) % threads_.size();
        const GuestThread& candidate = threads_[index];
        if (candidate.started && !candidate.exited && !candidate.waiting) {
            return switch_to(index, state);
        }
    }

    // With no runnable peer there is nobody that can signal this wait.  Keep
    // bring-up progressing instead of executing the same blocking SVC forever.
    if (current.waiting) {
        wake_waiter(current, current.wait_timeout && current.wake_tick != 0);
    }
    state = current.state;
    state.context_switched = false;
    return false;
}

bool SvcDispatcher::dispatch(uint32_t svc_id, CpuState& state) {
    ensure_main_thread();
    state.context_switched = false;
    ++schedule_tick_;
    if (trace_) {
        if (svc_id != kSvcSleepThread) {
            console_.info("SVC " + hex64(svc_id) + " (" + svc_name(svc_id) +
                          ") pc=" + hex64(state.pc - 4));
        }
    }

    switch (svc_id) {
        case kSvcSetHeapSize: {
            uint64_t addr = 0;
            const uint32_t rc = mem_.set_heap_size(state.x[1], addr);
            if (trace_) {
                console_.info("SetHeapSize(" + hex64(state.x[1]) + ") -> " + hex64(addr) +
                              " rc=" + hex64(rc));
            }
            state.x[0] = rc;
            state.x[1] = addr;
            return true;
        }
        case kSvcSetMemoryPermission: {
            state.x[0] = mem_.set_memory_permission(state.x[0], state.x[1],
                                                    static_cast<uint32_t>(state.x[2]));
            return true;
        }
        case kSvcSetMemoryAttribute: {
            state.x[0] = mem_.set_memory_attribute(state.x[0], state.x[1],
                                                   static_cast<uint32_t>(state.x[2]),
                                                   static_cast<uint32_t>(state.x[3]));
            return true;
        }
        case kSvcMapMemory: {
            if (trace_) {
                console_.info("MapMemory(dst=" + hex64(state.x[0]) +
                              " src=" + hex64(state.x[1]) +
                              " size=" + hex64(state.x[2]) + ")");
            }
            const uint32_t rc = mem_.map_memory(state.x[0], state.x[1], state.x[2]);
            if (trace_) console_.info("MapMemory result=" + hex64(rc));
            state.x[0] = rc;
            return true;
        }
        case kSvcUnmapMemory: {
            state.x[0] = mem_.unmap_memory(state.x[0], state.x[1], state.x[2]);
            return true;
        }
        case kSvcMapSharedMemory: {
            const uint32_t shared_handle = static_cast<uint32_t>(state.x[0]);
            const uint64_t addr = state.x[1];
            const uint64_t size = state.x[2];
            std::string error;
            if ((addr & (kPageSize - 1)) != 0) {
                state.x[0] = kResultInvalidAddress;
            } else if (size == 0 || (size & (kPageSize - 1)) != 0) {
                state.x[0] = kResultInvalidSize;
            } else if (!mem_.map_region(addr, size, MemoryState::Shared,
                                        static_cast<uint32_t>(state.x[3]) & PermRWX, error)) {
                state.x[0] = error.find("overlap") != std::string::npos
                    ? kResultInvalidCurrentMemory : kResultOutOfMemory;
                if (trace_) console_.warn("MapSharedMemory failed: " + error);
            } else {
                state.x[0] = kResultSuccess;
                if (trace_) {
                    console_.info("MapSharedMemory(handle=" + hex64(shared_handle) +
                                  " addr=" + hex64(addr) + " size=" + hex64(size) + ")");
                }
            }
            return true;
        }
        case kSvcUnmapSharedMemory: {
            std::string error;
            state.x[0] = mem_.unmap_region(state.x[1], state.x[2], error)
                ? kResultSuccess : kResultInvalidCurrentMemory;
            return true;
        }
        case kSvcQueryMemory: {
            const uint64_t out_ptr = state.x[0];
            const uint64_t query_addr = state.x[2];
            const MemoryInfo info = mem_.query_memory(query_addr);
            if (trace_) {
                console_.info("QueryMemory(" + hex64(query_addr) + ") -> base=" + hex64(info.addr) +
                              " size=" + hex64(info.size) + " type=" + hex64(info.type));
            }
            mem_.write(out_ptr, &info, sizeof(info));
            state.x[0] = kResultSuccess;
            state.x[1] = 0;  // page_info
            return true;
        }
        case kSvcExitProcess: {
            console_.info("guest called svcExitProcess");
            return false;
        }
        case kSvcCreateThread: {
            // Horizon: x0=out handle, x1=entry, x2=argument, x3=stack top,
            // x4=priority, x5=processor id.  Keep the argument block alive in
            // guest memory; libnx places the child TLS pointer at args+0x20.
            if (next_thread_tls_ >= MemorySpace::kThreadTlsSize / 0x200) {
                state.x[0] = kResultOutOfMemory;
                return true;
            }
            const uint64_t tlr = MemorySpace::kThreadTlsBase +
                                 next_thread_tls_ * 0x200;
            std::array<uint8_t, 0x200> zero_tlr{};
            if (!mem_.write(tlr, zero_tlr.data(), zero_tlr.size())) {
                state.x[0] = kResultOutOfMemory;
                return true;
            }

            GuestThread child;
            child.handle = next_handle_++;
            child.state.pc = state.x[1];
            child.state.sp = state.x[3];
            child.state.x[0] = state.x[2];
            uint64_t tls = state.x[3] + 0x30;
            mem_.read(state.x[2] + 0x20, &tls, sizeof(tls));
            child.state.tpidrro_el0 = tlr;
            child.state.tpidr_el0 = tls;
            // The kernel publishes the current thread handle in its TLR for
            // SDKs that use TLR+0x110 for critical-section ownership.
            mem_.write(tlr + 0x110, &child.handle, sizeof(child.handle));
            ++next_thread_tls_;
            if (trace_) {
                console_.info("CreateThread(handle=" + hex64(child.handle) +
                              " entry=" + hex64(child.state.pc) +
                              " arg=" + hex64(child.state.x[0]) +
                              " stack=" + hex64(child.state.sp) +
                              " tlr=" + hex64(child.state.tpidrro_el0) +
                              " tls=" + hex64(child.state.tpidr_el0) + ")");
            }
            const uint32_t handle = child.handle;
            threads_.push_back(child);
            state.x[0] = kResultSuccess;
            state.x[1] = handle;
            return true;
        }
        case kSvcStartThread: {
            const uint32_t handle = static_cast<uint32_t>(state.x[0]);
            GuestThread* child = find_thread(handle);
            if (child == nullptr || child->exited) {
                state.x[0] = 0xE201;  // KernelError_InvalidHandle
                return true;
            }
            state.x[0] = kResultSuccess;
            child->started = true;
            const size_t index = static_cast<size_t>(child - threads_.data());
            switch_to(index, state);
            return true;
        }
        case kSvcExitThread: {
            GuestThread& current = threads_[current_thread_];
            current.exited = true;
            current.waiting = false;
            if (trace_) {
                console_.info("ExitThread(handle=" + hex64(current.handle) + ")");
            }
            const uint32_t exiting_handle = current.handle;
            signal_handle(exiting_handle);
            // signal_handle() has already released waiters for this thread.
            // Prefer a ready peer, then terminate if this was the last one.
            for (size_t offset = 1; offset < threads_.size(); ++offset) {
                const size_t index = (current_thread_ + offset) % threads_.size();
                GuestThread& candidate = threads_[index];
                if (!candidate.exited && !candidate.waiting && candidate.started) {
                    switch_to(index, state);
                    return true;
                }
            }
            return false;
        }
        case kSvcSleepThread: {
            const int64_t ns = static_cast<int64_t>(state.x[0]);
            if (ns > 0 && ns < 1000000000LL) {
                std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
            }
            const uint64_t wake_tick = schedule_tick_ +
                (ns > 0 ? static_cast<uint64_t>((ns + 999) / 1000) : 1);
            block_and_schedule(state, kSvcSleepThread, 0, wake_tick);
            return true;
        }
        case kSvcSignalEvent: {
            const uint32_t handle = static_cast<uint32_t>(state.x[0]);
            signal_handle(handle);
            state.x[0] = kResultSuccess;
            yield_to_ready(state);
            return true;
        }
        case kSvcClearEvent:
        case kSvcResetSignal: {
            signaled_handles_.erase(static_cast<uint32_t>(state.x[0]));
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcGetThreadPriority: {
            state.x[0] = kResultSuccess;
            state.x[1] = thread_priority_;
            return true;
        }
        case kSvcSetThreadPriority: {
            thread_priority_ = static_cast<uint32_t>(state.x[1]);
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcCreateTransferMemory: {
            // Raw ABI: x0=out handle pointer, x1=source address, x2=size,
            // x3=permission.  The source is an already mapped guest range;
            // creating the object does not map it at a second address.
            const uint64_t out_ptr = state.x[0];
            const uint64_t source = state.x[1];
            const uint64_t size = state.x[2];
            const uint32_t permission = static_cast<uint32_t>(state.x[3]);
            if (out_ptr == 0 || source == 0 || (source & kPageSize - 1) != 0) {
                state.x[0] = kResultInvalidAddress;
                return true;
            }
            if (size == 0 || (size & kPageSize - 1) != 0 || size > UINT64_MAX - source) {
                state.x[0] = kResultInvalidSize;
                return true;
            }
            const MemoryInfo first = mem_.query_memory(source);
            const MemoryInfo last = mem_.query_memory(source + size - 1);
            if (first.type == static_cast<uint32_t>(MemoryState::Free) ||
                last.type == static_cast<uint32_t>(MemoryState::Free) ||
                first.addr != last.addr || source + size > first.addr + first.size) {
                state.x[0] = kResultInvalidCurrentMemory;
                return true;
            }
            const uint32_t handle = next_handle_++;
            transfer_memories_[handle] = TransferMemory{source, size, permission};
            state.x[0] = kResultSuccess;
            state.x[1] = handle;
            if (trace_) {
                console_.info("CreateTransferMemory(handle=" + hex64(handle) +
                              " source=" + hex64(source) + " size=" + hex64(size) +
                              " perm=" + hex64(permission) + ")");
            }
            return true;
        }
        case kSvcCloseHandle: {
            const uint32_t handle = static_cast<uint32_t>(state.x[0]);
            domain_handles_.erase(handle);
            transfer_memories_.erase(handle);
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcWaitSynchronization: {
            // Raw ABI: x0=index_out, x1=handle array, x2=count, x3=timeout.
            const uint32_t count = static_cast<uint32_t>(state.x[2]);
            if (count == 0 || count > 64) {
                state.x[0] = 0xEE01;  // KernelError_OutOfRange
                return true;
            }
            std::vector<uint32_t> handles(count);
            if (!mem_.read(state.x[1], handles.data(), handles.size() * sizeof(uint32_t))) {
                state.x[0] = kResultInvalidAddress;
                return true;
            }
            for (size_t i = 0; i < handles.size(); ++i) {
                if (handle_signaled(handles[i])) {
                    state.x[0] = kResultSuccess;
                    state.x[1] = static_cast<uint32_t>(i);
                    return true;
                }
            }
            const uint64_t timeout = state.x[3];
            const bool infinite = timeout == UINT64_MAX;
            const uint64_t wake_tick = infinite ? 0 : schedule_tick_ +
                (timeout / 1000 + (timeout % 1000 != 0 ? 1 : 0));
            const uint32_t first_handle = handles[0];
            block_and_schedule(state, kSvcWaitSynchronization, first_handle, wake_tick,
                               !infinite, std::move(handles));
            return true;
        }
        case kSvcCancelSynchronization:
            state.x[0] = kResultSuccess;
            return true;
        case kSvcArbitrateLock: {
            // svcArbitrateLock(wait_tag, tag_location, self_tag). Keep the
            // pointer as 64 bits: guest addresses above 4 GiB are common.
            const uint64_t tag_location = state.x[1];
            const uint32_t wait_tag = static_cast<uint32_t>(state.x[0]);
            const uint32_t self_tag = static_cast<uint32_t>(state.x[2]);
            if (tag_location == 0) {
                state.x[0] = kResultInvalidAddress;
                return true;
            }
            uint32_t old_tag = 0;
            const bool have_old_tag = mem_.read(tag_location, &old_tag, sizeof(old_tag));
            constexpr uint32_t handle_wait_mask = 0x40000000u;
            if (trace_) {
                console_.info("ArbitrateLock(wait_tag=" + hex64(wait_tag) +
                              " tag_location=" + hex64(tag_location) +
                              " old_tag=" + hex64(have_old_tag ? old_tag : 0) +
                              " self_tag=" + hex64(self_tag) + ")");
            }
            // A different owner may have won the race before this SVC. Let
            // libnx reload and retry instead of overwriting that new owner.
            // MemorySpace::write demand-pages output addresses, so an
            // unreadable location can still be initialized by the checked
            // write below; a failed write is reported as InvalidAddress.
            if (have_old_tag && (old_tag & ~handle_wait_mask) != wait_tag) {
                state.x[0] = kResultSuccess;
                return true;
            }
            // Cauldron currently runs one guest thread. There is no other
            // owner that can make progress, so complete this waiter's
            // handoff; the next exclusive load observes the new owner.
            if (!mem_.write(tag_location, &self_tag, sizeof(self_tag))) {
                state.x[0] = kResultInvalidAddress;
                return true;
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcArbitrateUnlock: {
            const uint64_t tag_location = state.x[0];
            uint32_t tag = 0;
            if (tag_location == 0 || !mem_.read(tag_location, &tag, sizeof(tag))) {
                state.x[0] = kResultInvalidAddress;
                return true;
            }
            constexpr uint32_t handle_wait_mask = 0x40000000u;
            if ((tag & handle_wait_mask) != 0) {
                tag &= ~handle_wait_mask;
                if (!mem_.write(tag_location, &tag, sizeof(tag))) {
                    state.x[0] = kResultInvalidAddress;
                    return true;
                }
            }
            if (trace_) console_.info("ArbitrateUnlock(tag_location=" + hex64(tag_location) + ")");
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcWaitProcessWideKeyAtomic: {
            const uint64_t timeout = state.x[3];
            const uint64_t wake_tick = timeout > 0
                ? schedule_tick_ + static_cast<uint64_t>((timeout + 999) / 1000)
                : 0;
            block_and_schedule(state, kSvcWaitProcessWideKeyAtomic, 0, wake_tick,
                               timeout > 0);
            return true;
        }
        case kSvcSignalProcessWideKey: {
            // The key is a guest pointer, not a handle.  Wake cooperative
            // condvar waiters and let one of them run before returning.
            for (auto& thread : threads_) {
                if (thread.waiting && thread.wait_svc == kSvcWaitProcessWideKeyAtomic) {
                    wake_waiter(thread);
                }
            }
            state.x[0] = kResultSuccess;
            yield_to_ready(state);
            return true;
        }
        case kSvcGetSystemTick: {
            ticks_ += 1000;
            state.x[0] = ticks_;
            return true;
        }
        case kSvcConnectToNamedPort: {
            std::string port_name;
            mem_.read_cstr(state.x[1], 32, port_name);
            const uint32_t handle = next_handle_++;
            if (trace_) {
                console_.info("ConnectToNamedPort(\"" + port_name + "\") -> handle " + hex64(handle));
            }
            state.x[0] = kResultSuccess;
            state.x[1] = handle;
            return true;
        }
        case kSvcSendSyncRequest: {
            state.x[0] = handle_ipc(state, state.tpidrro_el0) ? kResultSuccess : kResultNotImplemented;
            yield_to_ready(state);
            return true;
        }
        case kSvcSendSyncRequestWithUserBuffer: {
            state.x[0] = handle_ipc(state, state.x[0]) ? kResultSuccess : kResultNotImplemented;
            yield_to_ready(state);
            return true;
        }
        case kSvcGetThreadId: {
            state.x[0] = kResultSuccess;
            state.x[1] = 1;
            return true;
        }
        case kSvcBreak: {
            std::string extra;
            if (state.x[2] == 4) {
                uint32_t rc = 0;
                if (mem_.read(state.x[1], &rc, sizeof(rc))) {
                    extra = " result=" + hex64(rc);
                }
            }
            console_.error("guest called svcBreak reason=" + hex64(state.x[0]) +
                           " info1=" + hex64(state.x[1]) + " info2=" + hex64(state.x[2]) + extra);
            return false;
        }
        case kSvcOutputDebugString: {
            const uint64_t str_ptr = state.x[0];
            const uint64_t len = state.x[1];
            std::string text;
            if (len > 0 && len < 65536) {
                text.resize(static_cast<size_t>(len));
                if (mem_.read(str_ptr, text.data(), static_cast<size_t>(len))) {
                    console_.debug_string(text);
                }
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcGetInfo: {
            const uint32_t info_type = static_cast<uint32_t>(state.x[1]);
            const uint32_t sub_id = static_cast<uint32_t>(state.x[3]);
            uint64_t value = 0;
            switch (info_type) {
                case 2: value = MemorySpace::kAliasBase; break;        // AliasRegionAddress
                case 3: value = MemorySpace::kAliasSize; break;        // AliasRegionSize
                case 4: value = MemorySpace::kHeapBase; break;         // HeapRegionAddress
                case 5: value = MemorySpace::kHeapMaxSize; break;      // HeapRegionSize
                case 6: value = MemorySpace::kHeapMaxSize; break;      // TotalMemorySize
                case 7: value = mem_.heap_size(); break;               // UsedMemorySize
                case 11: {                                             // RandomEntropy
                    static const uint64_t entropy[4] = {
                        0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL,
                        0x0F1E2D3C4B5A6978ULL, 0x8877665544332211ULL,
                    };
                    value = entropy[sub_id & 3u];
                    break;
                }
                case 12: value = MemorySpace::kCodeBase; break;        // AslrRegionAddress
                case 13: value = 0x7FF8000000ULL; break;               // AslrRegionSize
                case 14: value = MemorySpace::kStackBase; break;       // StackRegionAddress
                case 15: value = MemorySpace::kStackRegionSize; break; // StackRegionSize
                default: break;
            }
            if (trace_) {
                console_.info("GetInfo(type=" + hex64(info_type) + " sub=" + hex64(sub_id) +
                              ") -> " + hex64(value));
            }
            state.x[0] = kResultSuccess;
            state.x[1] = value;
            return true;
        }
        case kSvcMapProcessCodeMemory: {
            // x0 = handle, x1 = dst, x2 = src, x3 = size
            state.x[0] = mem_.map_memory(state.x[1], state.x[2], state.x[3]);
            return true;
        }
        case kSvcUnmapProcessCodeMemory: {
            state.x[0] = mem_.unmap_memory(state.x[1], state.x[2], state.x[3]);
            return true;
        }
        case kSvcGetProcessId:
        case kSvcGetProcessId2:
            state.x[0] = kResultSuccess;
            state.x[1] = 1;  // process ID
            return true;
        case kSvcDuplicateHandle: {
            // x0 = source handle, x1 = out handle pointer
            const uint32_t src = static_cast<uint32_t>(state.x[0]);
            const uint64_t out_ptr = state.x[1];
            const uint32_t new_handle = next_handle_++;
            if (out_ptr != 0) {
                mem_.write(out_ptr, &new_handle, sizeof(new_handle));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcSendSyncRequestLarge: {
            state.x[0] = handle_ipc(state, state.tpidrro_el0) ? kResultSuccess : kResultNotImplemented;
            yield_to_ready(state);
            return true;
        }
        case kSvcGetThreadId2: {
            state.x[0] = kResultSuccess;
            state.x[1] = 1;
            return true;
        }
        case kSvcGetSystemInfo: {
            // x1 = info type: 0=SystemInfo, 1=FirmwareInfo
            const uint32_t info_type = static_cast<uint32_t>(state.x[1]);
            if (info_type == 0) {
                // SystemInfo: write a minimal struct (8 words)
                const uint64_t system_info[8] = {
                    0x1,          // architecture
                    0x1,          // hardware model
                    0x1,          // hardware revision
                    0x1,          // firmware version major
                    0x0,          // firmware version minor
                    0x0,          // firmware version micro
                    0x0,          // reserved
                    0x0,          // reserved
                };
                mem_.write(state.x[0], system_info, sizeof(system_info));
                state.x[0] = kResultSuccess;
            } else {
                state.x[0] = kResultNotImplemented;
            }
            return true;
        }
        case kSvcOpenSession: {
            // x1 = out session handle pointer
            const uint64_t out_ptr = state.x[1];
            const uint32_t handle = next_handle_++;
            if (out_ptr != 0) {
                mem_.write(out_ptr, &handle, sizeof(handle));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcLaunchProcess: {
            // x0 = process id, x1 = program id, x2 = launch flags
            state.x[0] = kResultNotImplemented;
            return true;
        }
        case kSvcGetNextTimeout: {
            state.x[0] = kResultSuccess;
            state.x[1] = 0;  // no next timeout
            return true;
        }
        case kSvcGetSystemTime: {
            // x0 = out tick pointer
            const uint64_t out_ptr = state.x[0];
            ticks_ += 1000;
            if (out_ptr != 0) {
                mem_.write(out_ptr, &ticks_, sizeof(ticks_));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcGetSystemTimeWide: {
            // x0 = out tick pointer
            const uint64_t out_ptr = state.x[0];
            ticks_ += 1000;
            if (out_ptr != 0) {
                mem_.write(out_ptr, &ticks_, sizeof(ticks_));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcInitializeResourceLimit: {
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcAllocateResource: {
            // x0 = out resource pointer, x1 = type, x2 = size
            const uint64_t out_ptr = state.x[0];
            const uint64_t size = state.x[2];
            if (out_ptr == 0 || size == 0) {
                state.x[0] = kResultInvalidSize;
                return true;
            }
            std::string error;
            if (!mem_.map_region(MemorySpace::kHeapBase + mem_.heap_size(), size,
                                  MemoryState::Normal, PermRW, error)) {
                state.x[0] = kResultOutOfMemory;
                return true;
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcReleaseResource: {
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcGetProcessResourceLimit: {
            state.x[0] = kResultSuccess;
            state.x[1] = 0;  // resource type
            state.x[2] = 0;  // current value
            state.x[3] = 0;  // max value
            return true;
        }
        case kSvcSetProcessResourceLimit: {
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcCreateSession: {
            // x0 = out session handle, x1 = flags
            const uint32_t handle = next_handle_++;
            state.x[0] = kResultSuccess;
            state.x[1] = handle;
            return true;
        }
        case kSvcCreateSessionEndpoint: {
            state.x[0] = kResultNotImplemented;
            return true;
        }
        case kSvcGetObjectInfo:
        case kSvcGetObjectInfo2: {
            // x0 = out info pointer, x1 = handle, x2 = type
            const uint64_t out_ptr = state.x[0];
            if (out_ptr != 0) {
                const uint32_t info[4] = {0, 0, 0, 0};
                mem_.write(out_ptr, info, sizeof(info));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        case kSvcGetKernelInfo:
        case kSvcGetKernelInfo2:
        case kSvcGetKernelInfo3:
        case kSvcGetKernelInfo4:
        case kSvcGetKernelInfo5:
        case kSvcGetKernelInfo6:
        case kSvcGetKernelInfo7:
        case kSvcGetKernelInfo8:
        case kSvcGetKernelInfo9:
        case kSvcGetKernelInfoA:
        case kSvcGetKernelInfoB:
        case kSvcGetKernelInfoC:
        case kSvcGetKernelInfoD:
        case kSvcGetKernelInfoE:
        case kSvcGetKernelInfoF:
        case kSvcGetKernelInfo10:
        case kSvcGetKernelInfo11:
        case kSvcGetKernelInfo12: {
            // x1 = info type, x2 = out pointer
            const uint64_t out_ptr = state.x[2];
            if (out_ptr != 0) {
                const uint64_t value = 0;
                mem_.write(out_ptr, &value, sizeof(value));
            }
            state.x[0] = kResultSuccess;
            return true;
        }
        default: {
            console_.warn("unimplemented SVC " + hex64(svc_id) + " (" + svc_name(svc_id) + ")");
            state.x[0] = kResultNotImplemented;
            return true;
        }
    }
}

bool SvcDispatcher::handle_ipc(CpuState& state, uint64_t buf_addr) {
    // Non-recursive HIPC stub response: avoids Eden v0.2.1's Service.NVDRV recursion.
    const uint32_t handle = static_cast<uint32_t>(state.x[0]);
    bool is_domain = domain_handles_.count(handle) > 0;

    uint32_t hdr[2] = {0, 0};
    if (!mem_.read(buf_addr, hdr, sizeof(hdr))) {
        return true;
    }
    const uint32_t req_type = hdr[0] & 0xFFFFu;
    const uint32_t num_send_statics = (hdr[0] >> 16) & 0xFu;
    const uint32_t num_send_buffers = (hdr[0] >> 20) & 0xFu;
    const uint32_t num_recv_buffers = (hdr[0] >> 24) & 0xFu;
    const uint32_t num_exch_buffers = (hdr[0] >> 28) & 0xFu;

    // Locate all HIPC request sections using the layout in sf/hipc.h.  In
    // particular, send_pid and input handles move the CMIF area away from
    // +0x10, and output buffers can be described either as buffer descriptors
    // or as fixed receive-list entries.
    uint64_t cursor = 8;  // HipcHeader
    uint32_t special = 0;
    if (hdr[1] & 0x80000000u) {
        if (!mem_.read(buf_addr + 8, &special, sizeof(special))) return true;
        cursor = 12;  // HipcHeader + HipcSpecialHeader
        if (special & 1u) cursor += 8;  // send_pid
        cursor += 4ull * ((((special >> 1) & 0xFu)) + (((special >> 5) & 0xFu)));
    }
    cursor += 8ull * num_send_statics;
    cursor += 12ull * num_send_buffers;
    const uint64_t recv_buffers_offset = cursor;
    cursor += 12ull * num_recv_buffers;
    const uint64_t exch_buffers_offset = cursor;
    cursor += 12ull * num_exch_buffers;
    const uint64_t data_words_offset = cursor;
    const uint32_t num_data_words = hdr[1] & 0x3FFu;
    cursor += 4ull * num_data_words;
    const uint32_t recv_static_mode = (hdr[1] >> 10) & 0xFu;
    const uint32_t num_recv_statics = recv_static_mode == 2 ? 255 :
                                      (recv_static_mode > 2 ? recv_static_mode - 2 : 0);
    const uint64_t recv_list_offset = num_recv_statics ? cursor : 0;
    const uint64_t cmif_offset = (data_words_offset + 15) & ~uint64_t(15);

    uint32_t magic = 0;
    uint32_t cmd_id = 0;
    uint32_t dom_obj_id = 0;
    uint32_t domain_type = 0;
    uint64_t data_offset = cmif_offset + 16;

    if (req_type == 4) {
        // A domain request starts with CmifDomainInHeader; a regular request
        // starts directly with CmifInHeader ("SFCI").
        uint32_t first[4] = {};
        if (mem_.read(buf_addr + cmif_offset, first, sizeof(first))) {
            const uint32_t first_type = first[0] & 0xFFu;
            if (first_type == 1 || first_type == 2) {
                is_domain = true;
                domain_handles_.insert(handle);
                domain_type = first_type;
                dom_obj_id = first[1];
                if (domain_type == 1) {
                    uint32_t cmif_hdr[4] = {};
                    if (mem_.read(buf_addr + cmif_offset + 16, cmif_hdr, sizeof(cmif_hdr))) {
                        magic = cmif_hdr[0];
                        cmd_id = cmif_hdr[2];
                        data_offset = cmif_offset + 32;
                    }
                }
            } else {
                magic = first[0];
                cmd_id = first[2];
            }
        }
    } else if (req_type == 5 || req_type == 6 || req_type == 7) {
        uint32_t cmif_hdr[4] = {};
        if (mem_.read(buf_addr + cmif_offset, cmif_hdr, sizeof(cmif_hdr))) {
            magic = cmif_hdr[0];
            cmd_id = cmif_hdr[2];
        }
    }

    if (trace_) {
        console_.info("IPC SendSyncRequest handle=" + hex64(handle) +
                      " type=" + hex64(req_type) +
                      " magic=" + hex64(magic) +
                      " cmd=" + hex64(cmd_id) +
                      " cmif_off=" + hex64(cmif_offset));
    }

    IpcResponse response;
    response.domain = is_domain && req_type == 4;

    auto write_recv_buffer = [&](size_t index, const std::vector<uint8_t>& data) -> bool {
        if (index >= num_recv_buffers) return false;
        uint32_t desc[3] = {};
        if (!mem_.read(buf_addr + recv_buffers_offset + index * 12, desc, sizeof(desc))) return false;
        const uint64_t address = uint64_t(desc[1]) |
                                 (uint64_t((desc[2] >> 28) & 0xFu) << 32) |
                                 (uint64_t((desc[2] >> 2) & 0x3FFFFFu) << 36);
        const uint64_t size = uint64_t(desc[0]) | (uint64_t((desc[2] >> 24) & 0xFu) << 32);
        return address != 0 && size >= data.size() && mem_.write(address, data.data(), data.size());
    };
    auto write_exch_buffer = [&](size_t index, const std::vector<uint8_t>& data) -> bool {
        if (index >= num_exch_buffers) return false;
        uint32_t desc[3] = {};
        if (!mem_.read(buf_addr + exch_buffers_offset + index * 12, desc, sizeof(desc))) return false;
        const uint64_t address = uint64_t(desc[1]) |
                                 (uint64_t((desc[2] >> 28) & 0xFu) << 32) |
                                 (uint64_t((desc[2] >> 2) & 0x3FFFFFu) << 36);
        const uint64_t size = uint64_t(desc[0]) | (uint64_t((desc[2] >> 24) & 0xFu) << 32);
        return address != 0 && size >= data.size() && mem_.write(address, data.data(), data.size());
    };
    auto write_recv_list = [&](size_t index, const std::vector<uint8_t>& data) -> bool {
        if (index >= num_recv_statics) return false;
        uint32_t entry[2] = {};
        if (!mem_.read(buf_addr + recv_list_offset + index * 8, entry, sizeof(entry))) return false;
        const uint64_t address = uint64_t(entry[0]) | (uint64_t(entry[1] & 0xFFFFu) << 32);
        const uint64_t size = entry[1] >> 16;
        return address != 0 && size >= data.size() && mem_.write(address, data.data(), data.size());
    };
    auto write_output_buffer = [&](const std::vector<uint8_t>& data) -> bool {
        for (size_t i = 0; i < num_recv_buffers; ++i) {
            if (write_recv_buffer(i, data)) return true;
        }
        for (size_t i = 0; i < num_exch_buffers; ++i) {
            if (write_exch_buffer(i, data)) return true;
        }
        for (size_t i = 0; i < num_recv_statics; ++i) {
            if (write_recv_list(i, data)) return true;
        }
        return false;
    };
    auto write_parcel = [&](const std::vector<uint32_t>& words) {
        // ParcelHeader followed by the little-endian payload words.  The
        // output buffer supplied by parcelTransact is PARCEL_MAX_PAYLOAD.
        std::vector<uint8_t> parcel(0x400, 0);
        const uint32_t payload_size = static_cast<uint32_t>(words.size() * sizeof(uint32_t));
        store_u32(parcel, 0, payload_size);
        store_u32(parcel, 4, 16);
        store_u32(parcel, 8, 0);
        store_u32(parcel, 12, 16 + payload_size);
        for (size_t i = 0; i < words.size(); ++i) {
            store_u32(parcel, 16 + i * sizeof(uint32_t), words[i]);
        }
        if (!write_output_buffer(parcel)) response.result = kResultInvalidAddress;
    };

    // sm: cmd 1 = GetService -> return a moved service handle.
    const bool is_sm_get_service = (req_type == 4 && handle == 0x100 && cmd_id == 1);
    if (is_sm_get_service) {
        const uint32_t svc_handle = next_handle_++;
        std::string svc_name;
        svc_name.resize(8);
        mem_.read(buf_addr + data_offset, svc_name.data(), 8);
        while (!svc_name.empty() && svc_name.back() == '\0') svc_name.pop_back();
        service_names_[svc_handle] = svc_name;
        session_roles_[svc_handle] = "service_root";
        if (trace_) {
            console_.info("sm:GetService(\"" + svc_name + "\") -> handle " + hex64(svc_handle));
        }
        response.move_handles.push_back(svc_handle);
        write_ipc_response(mem_, buf_addr, response);
        return true;
    }

    // hid is a regular (non-domain) service in libnx. CreateAppletResource
    // returns a moved session handle; GetSharedMemoryHandle returns a copied
    // shared-memory handle. Without these lists libnx receives handle zero.
    const auto service_it = service_names_.find(handle);
    const auto role_it = session_roles_.find(handle);
    const std::string service_name = service_it != service_names_.end() ? service_it->second : "";
    const std::string session_role = role_it != session_roles_.end() ? role_it->second : "";
    const bool is_service_root = session_role == "service_root";
    const bool is_hid_root = is_service_root && service_name == "hid";
    const bool is_hid_resource = session_role == "hid_applet_resource";
    if (req_type == 4 && !is_domain && cmd_id == 0 && is_hid_root) {
        const uint32_t child = next_handle_++;
        session_roles_[child] = "hid_applet_resource";
        if (trace_) console_.info("hid:CreateAppletResource -> handle " + hex64(child));
        response.move_handles.push_back(child);
        write_ipc_response(mem_, buf_addr, response);
        return true;
    }
    if (req_type == 4 && !is_domain && cmd_id == 0 && is_hid_resource) {
        const uint32_t shared_handle = next_handle_++;
        shared_memory_handles_.insert(shared_handle);
        session_roles_[shared_handle] = "shared-memory";
        if (trace_) console_.info("hid:GetSharedMemoryHandle -> handle " + hex64(shared_handle));
        response.copy_handles.push_back(shared_handle);
        write_ipc_response(mem_, buf_addr, response);
        return true;
    }

    // Regular (non-domain) services marshal output sessions as moved handles,
    // unlike domain services which marshal output object IDs. libnx does not
    // validate a missing session handle, so returning no handle here would
    // silently leave a zero session and fail later with a confusing error.
    auto return_moved_session = [&](const char* role) {
        const uint32_t child = next_handle_++;
        session_roles_[child] = role;
        service_names_[child] = service_name;
        response.move_handles.push_back(child);
        if (trace_) {
            console_.info("session getter handle=" + hex64(handle) +
                          " cmd=" + hex64(cmd_id) + " -> handle " + hex64(child) +
                          " role=" + role);
        }
        write_ipc_response(mem_, buf_addr, response);
        return true;
    };

    if (req_type == 4 && !is_domain && is_service_root) {
        if ((service_name == "pl:u" || service_name == "pl:s") && cmd_id == 4) {
            // IPlService::GetSharedMemoryNativeHandle returns a copied
            // handle, not a moved session.  Without it shmemMap uses handle
            // zero and subsequent font requests cannot make progress.
            const uint32_t shared_handle = next_handle_++;
            shared_memory_handles_.insert(shared_handle);
            session_roles_[shared_handle] = "shared-memory";
            response.copy_handles.push_back(shared_handle);
            if (trace_) {
                console_.info("pl:GetSharedMemoryNativeHandle -> handle " + hex64(shared_handle));
            }
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
        if ((service_name == "pl:u" || service_name == "pl:s") && cmd_id == 1) {
            // There is no font backing store in this skeleton.  Fail the
            // request explicitly instead of returning LoadState == 0 forever
            // in _plRequestLoadWait.
            response.result = kResultNotImplemented;
            response.data = {0};
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
        const bool is_time = service_name == "time:u" || service_name == "time:a" ||
                             service_name == "time:s" || service_name == "time:r" ||
                             service_name == "time:su";
        if (is_time && cmd_id <= 4) {
            static const char* roles[] = {
                "time_user_clock", "time_network_clock", "time_steady_clock",
                "time_zone", "time_local_clock",
            };
            return return_moved_session(roles[cmd_id]);
        }
        if (is_time && cmd_id == 20) {  // GetSharedMemoryNativeHandle
            const uint32_t shared_handle = next_handle_++;
            shared_memory_handles_.insert(shared_handle);
            session_roles_[shared_handle] = "shared-memory";
            response.copy_handles.push_back(shared_handle);
            if (trace_) console_.info("time:GetSharedMemoryNativeHandle -> handle " + hex64(shared_handle));
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
        if (service_name == "apm" && cmd_id == 0) {  // OpenSession
            return return_moved_session("apm_session");
        }
        const bool is_vi_root = service_name == "vi:u" || service_name == "vi:s" ||
                                service_name == "vi:m";
        if (is_vi_root && cmd_id <= 2) {  // GetApplicationDisplayService
            return return_moved_session("vi_application_display");
        }
    }

    if (req_type == 4 && !is_domain && session_role == "vi_application_display" &&
        cmd_id >= 100 && cmd_id <= 103) {
        static const char* roles[] = {
            "vi_binder_relay", "vi_system_display", "vi_manager_display",
            "vi_binder_indirect",
        };
        return return_moved_session(roles[cmd_id - 100]);
    }

    // The firmware version is returned through a fixed receive-list pointer,
    // not through the CMIF data area.  Use a consistent modern-ish version so
    // libnx selects the current binder and VI command layouts.
    if (req_type == 4 && !is_domain && is_service_root && service_name == "set:sys" &&
        (cmd_id == 3 || cmd_id == 4)) {
        std::vector<uint8_t> firmware(0x100, 0);
        firmware[0] = 7;   // major
        firmware[1] = 0;   // minor
        firmware[2] = 0;   // micro
        if (!write_output_buffer(firmware)) response.result = kResultInvalidAddress;
        write_ipc_response(mem_, buf_addr, response);
        return true;
    }

    // IGraphicBufferProducer.getNativeHandle is used by nwindowCreate() to
    // obtain an event handle.  Keep the handle attached to the relay session
    // so later CloseHandle calls do not accidentally close an unrelated one.
    if (req_type == 4 && !is_domain && session_role == "vi_binder_relay" && cmd_id == 2) {
        const uint32_t event_handle = next_handle_++;
        session_roles_[event_handle] = "vi_event";
        response.copy_handles.push_back(event_handle);
        if (trace_) {
            console_.info("vi:bufferProducerGetNativeHandle handle=" + hex64(handle) +
                          " -> event=" + hex64(event_handle));
        }
        write_ipc_response(mem_, buf_addr, response);
        return true;
    }

    // VI display/layer calls have real output structures.  Empty successful
    // responses made libnx mark a display initialized with ID zero and then
    // reject the empty native-window parcel as BadInput.
    const bool is_vi_display = session_role == "vi_application_display" ||
                               session_role == "vi_system_display" ||
                               session_role == "vi_manager_display";
    if (req_type == 4 && !is_domain && is_vi_display) {
        if (session_role == "vi_application_display" && cmd_id == 1010) {
            response.data = {1, 0};  // display_id = 1 (u64)
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
        if (session_role == "vi_manager_display" && cmd_id == 2010) {
            response.data = {1, 0};  // layer_id = 1 (u64)
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
        if (cmd_id == 2012 || cmd_id == 2030 || cmd_id == 2312 || cmd_id == 2020) {
            // A minimal Android parcel containing the IGraphicBufferProducer
            // binder object id expected by viCreateLayer().
            std::vector<uint8_t> parcel(0x100, 0);
            store_u32(parcel, 0, 12);   // payload_size
            store_u32(parcel, 4, 16);   // payload_off
            store_u32(parcel, 8, 0);    // objects_size
            store_u32(parcel, 12, 28);  // objects_off
            store_u32(parcel, 16, 0);
            store_u32(parcel, 20, 0);
            store_u32(parcel, 24, 1);   // igbp_binder_obj_id
            if (cmd_id == 2020) {
                response.data = {0x100, 0};  // native_window_size (u64)
            } else {
                response.data = {1, 0, 0x100, 0};  // layer_id, native_window_size
            }
            if (!write_output_buffer(parcel)) response.result = kResultInvalidAddress;
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
    }

    // IGraphicBufferProducer binder transactions use relay command 3 when
    // automatic HIPC buffers are available (command 0 on older Horizon).
    // The transaction's Android parcel code is the second input word.
    if (req_type == 4 && !is_domain && session_role == "vi_binder_relay" &&
        (cmd_id == 0 || cmd_id == 3)) {
        uint32_t binder_in[3] = {};
        if (mem_.read(buf_addr + data_offset, binder_in, sizeof(binder_in))) {
            const uint32_t transaction = binder_in[1];
            if (trace_) {
                console_.info("vi:bufferProducerTransaction handle=" + hex64(handle) +
                              " code=" + hex64(transaction) +
                              " recv_buffers=" + hex64(num_recv_buffers) +
                              " recv_statics=" + hex64(num_recv_statics));
            }
            if (transaction == 0x0a) {  // CONNECT -> BqBufferOutput + status
                write_parcel({1280, 720, 0, 1, 0, 0});
            } else if (transaction == 0x0b) {  // DISCONNECT -> status
                write_parcel({0});
            } else if (transaction == 0x03) {  // DEQUEUE_BUFFER -> slot, no fence, status
                write_parcel({0, 0, 0});
            } else if (transaction == 0x01) {  // REQUEST_BUFFER -> null object, status
                write_parcel({0, 0});
            } else if (transaction == 0x07) {  // QUEUE_BUFFER -> BqBufferOutput + status
                write_parcel({1280, 720, 0, 0, 0});
            }
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }
    }

    // Control messages (type 5):
    //   cmd 0 = ConvertCurrentObjectToDomain -> object_id = 1
    //   cmd 2/4 = CloneCurrentObject[Ex]     -> moved handle
    //   cmd 3 = QueryPointerBufferSize       -> size = 0x4000
    if (req_type == 5 && cmd_id == 0) {
        domain_handles_.insert(handle);
        response.data = {1};
    } else if (req_type == 5 && cmd_id == 3) {
        response.data = {0x4000};
    } else if (req_type == 5 && (cmd_id == 2 || cmd_id == 4)) {
        const uint32_t cloned_handle = next_handle_++;
        const auto parent_role = session_roles_.find(handle);
        const auto parent_service = service_names_.find(handle);
        if (parent_role != session_roles_.end()) session_roles_[cloned_handle] = parent_role->second;
        if (parent_service != service_names_.end()) service_names_[cloned_handle] = parent_service->second;
        response.move_handles.push_back(cloned_handle);
        if (trace_) console_.info("Control clone handle=" + hex64(handle) + " -> " + hex64(cloned_handle));
    }

    if (response.domain) {
        // Domain close requests contain only CmifDomainInHeader.
        if (domain_type == 2) {
            write_ipc_response(mem_, buf_addr, response);
            return true;
        }

        // A domain object ID and a session handle are different namespaces.
        // In particular, do not use the old numeric object IDs as roles: the
        // IDs change whenever libnx creates another session.
        const auto parent_role_it = domain_object_roles_.find(dom_obj_id);
        const std::string parent_role = parent_role_it != domain_object_roles_.end()
            ? parent_role_it->second : "";
        std::string parent_service;
        const auto handle_service_it = service_names_.find(handle);
        if (handle_service_it != service_names_.end()) {
            parent_service = handle_service_it->second;
        } else {
            const auto object_service_it = domain_object_services_.find(dom_obj_id);
            if (object_service_it != domain_object_services_.end()) {
                parent_service = object_service_it->second;
            }
        }

        std::string object_role;
        if (parent_service == "fsp-srv") {
            if (parent_role.empty() || parent_role == "fs_proxy") {
                // IFileSystemProxy commands which return an object.  Most
                // commands in this interface return only a Result.
                switch (cmd_id) {
                    case 0: case 2: case 7: case 8: case 9: case 10:
                    case 11: case 17: case 18:
                        object_role = "fs_file_system";
                        break;
                    case 12: case 200: case 203: case 210:
                        object_role = "fs_storage";
                        break;
                    case 60: object_role = "fs_save_data_info_reader"; break;
                    case 400: object_role = "fs_device_operator"; break;
                    case 500: object_role = "fs_event_notifier"; break;
                    default: break;
                }
            } else if (parent_role == "fs_file_system") {
                if (cmd_id == 8) {
                    // This skeleton has no SD-card backing store yet.  A
                    // successful open followed by an empty read makes
                    // fsdev_read_safe spin forever; report a missing path
                    // until a real backing store is connected.
                    response.result = 0x202;  // FsError_PathNotFound
                } else if (cmd_id == 9) {
                    object_role = "fs_directory";
                } else if (cmd_id == 7) {
                    response.result = 0x202;  // FsError_PathNotFound
                }
            } else if (parent_role == "fs_file") {
                if (cmd_id == 0) {
                    // IFile::Read returns a u64 byte count in the CMIF data
                    // area.  Never put an object ID in that area.
                    response.result = 0x202;
                    response.data = {0, 0};
                } else if (cmd_id == 4) {
                    response.data = {0, 0};  // IFile::GetSize (u64)
                }
            }
        } else if (parent_service == "appletOE" || parent_service == "appletAE") {
            if (parent_role.empty() || parent_role == "applet_root") {
                if (cmd_id == 0 || cmd_id == 100 || cmd_id == 200 ||
                    cmd_id == 300 || cmd_id == 350) {
                    object_role = "applet_proxy";
                }
            } else if (parent_role == "applet_proxy") {
                switch (cmd_id) {
                    case 20: object_role = "applet_functions"; break;
                    case 11: object_role = "applet_library_creator"; break;
                    case 0: object_role = "applet_common"; break;
                    case 1: object_role = "applet_self"; break;
                    case 2: object_role = "applet_window"; break;
                    case 3: object_role = "applet_audio"; break;
                    case 4: object_role = "applet_display"; break;
                    case 1000: object_role = "applet_debug"; break;
                    default: break;
                }
            } else if (parent_role == "applet_common" && cmd_id == 110) {
                object_role = "applet_gpu_error_handler";
            } else if (parent_role == "applet_functions" && cmd_id == 1000) {
                object_role = "applet_movie_maker";
            }
        }

        if (!object_role.empty()) {
            const uint32_t out_obj_id = next_object_id_++;
            response.objects.push_back(out_obj_id);
            domain_object_roles_[out_obj_id] = object_role;
            domain_object_services_[out_obj_id] = parent_service;
            if (trace_) {
                console_.info("domain IPC handle=" + hex64(handle) +
                              " obj=" + hex64(dom_obj_id) +
                              " cmd=" + hex64(cmd_id) +
                              " -> out_obj=" + hex64(out_obj_id) +
                              " role=" + object_role);
            }
        } else if (trace_) {
            console_.info("domain IPC handle=" + hex64(handle) +
                          " obj=" + hex64(dom_obj_id) +
                          " cmd=" + hex64(cmd_id) + " -> no object");
        }

        if (parent_role == "applet_common") {
            // ICommonStateGetter
            switch (cmd_id) {
                case 0x0:  // GetEventHandle
                case 0xd:  // GetAcquiredSleepLockEvent
                    response.copy_handles.push_back(next_handle_++);
                    break;
                case 0x1:  // ReceiveMessage
                    response.result = 0x680u;  // AM NoMessages
                    response.data.clear();
                    break;
                case 0x5:  // GetOperationMode
                    response.data = {0};  // Handheld
                    break;
                case 0x6:  // GetPerformanceMode
                    response.data = {0};
                    break;
                case 0x9:  // GetCurrentFocusState
                    response.data = {1};  // InFocus
                    break;
                default:
                    break;
            }
        } else if (parent_role == "applet_functions") {
            if (cmd_id == 0x28) {  // NotifyRunning -> bool
                response.data = {0};
            }
        } else if (parent_role == "applet_self") {
            if (cmd_id == 0x5b) {  // GetAccumulatedSuspendedTickChangedEvent
                response.copy_handles.push_back(next_handle_++);
            }
        } else if (parent_role == "applet_window") {
            if (cmd_id == 0x1) {  // GetAppletResourceUserId (u64)
                response.data = {0, 0};
            }
        }

        write_ipc_response(mem_, buf_addr, response);
        return true;
    }

    // Default CMIF response with Result = 0 and no handles.
    write_ipc_response(mem_, buf_addr, response);
    return true;
}

}  // namespace cauldron

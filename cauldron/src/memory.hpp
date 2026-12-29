#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cauldron {

inline constexpr uint64_t kPageSize = 0x1000;
inline constexpr uint64_t kPageMask = kPageSize - 1;

enum class MemoryState : uint32_t {
    Free = 0x00,
    Io = 0x01,
    Static = 0x02,
    Code = 0x03,
    CodeData = 0x04,
    Normal = 0x05,
    Shared = 0x06,
    Alias = 0x07,
    AliasCode = 0x08,
    AliasCodeData = 0x09,
    Ipc = 0x0A,
    Stack = 0x0B,
    ThreadLocal = 0x0C,
    Transfered = 0x0D,
    SharedTransfered = 0x0E,
    SharedCode = 0x0F,
    Inaccessible = 0x10,
    NonSecureIpc = 0x11,
    NonDeviceIpc = 0x12,
    Kernel = 0x13,
    GeneratedCode = 0x14,
    CodeOut = 0x15,
};

enum MemoryPermission : uint32_t {
    PermNone = 0,
    PermR = 1 << 0,
    PermW = 1 << 1,
    PermX = 1 << 2,
    PermRW = PermR | PermW,
    PermRX = PermR | PermX,
    PermRWX = PermR | PermW | PermX,
};

struct MemoryInfo {
    uint64_t addr = 0;
    uint64_t size = 0;
    uint32_t type = static_cast<uint32_t>(MemoryState::Free);
    uint32_t attr = 0;
    uint32_t perm = PermNone;
    uint32_t ipc_refcount = 0;
    uint32_t device_refcount = 0;
    uint32_t padding = 0;
};

struct MemoryRegion {
    uint64_t base = 0;
    uint64_t size = 0;
    MemoryState state = MemoryState::Free;
    uint32_t attr = 0;
    uint32_t perm = PermNone;
    std::vector<uint8_t> backing;
};

// Horizon-like virtual address space for running Witchbrew NROs.
// Default layout matches 39-bit Switch user ASLR space.
class MemorySpace {
public:
    static constexpr uint64_t kCodeBase = 0x08000000ULL;
    static constexpr uint64_t kHeapBase = 0x20000000ULL;
    static constexpr uint64_t kHeapMaxSize = 0x80000000ULL;  // 2 GiB cap
    static constexpr uint64_t kAliasBase = 0x100000000ULL;
    static constexpr uint64_t kAliasSize = 0x100000000ULL;  // 4 GiB alias window
    static constexpr uint64_t kStackBase = 0x200000000ULL;
    static constexpr uint64_t kStackSize = 0x00200000ULL;   // 2 MiB main stack
    // GetInfo describes the allocatable stack region, not just the initial
    // main-thread mapping.  libnx needs room for thread stacks and TLS mirrors.
    static constexpr uint64_t kStackRegionSize = 0x40000000ULL;  // 1 GiB
    static constexpr uint64_t kTlsBase = 0x210000000ULL;
    static constexpr uint64_t kTlsSize = 0x00010000ULL;     // 64 KiB TLS page block
    // Horizon allocates each thread's 0x200-byte ThreadLocalRegion separately
    // from its libnx TLS segment and stack.  Keep a dedicated pool for children.
    static constexpr uint64_t kThreadTlsBase = kTlsBase + kTlsSize;
    static constexpr uint64_t kThreadTlsSize = 0x00010000ULL;  // 128 TLR slots

    MemorySpace() = default;

    // Maps a fresh backed region. Returns false on overlap or invalid alignment.
    bool map_region(uint64_t addr, uint64_t size, MemoryState state, uint32_t perm,
                    std::string& error);

    // Unmaps an exact region (or removes backing covering [addr, addr+size)).
    bool unmap_region(uint64_t addr, uint64_t size, std::string& error);

    // Horizon SVC helpers.
    uint32_t set_heap_size(uint64_t size, uint64_t& out_addr);
    uint32_t set_memory_permission(uint64_t addr, uint64_t size, uint32_t perm);
    uint32_t set_memory_attribute(uint64_t addr, uint64_t size, uint32_t mask, uint32_t value);
    uint32_t map_memory(uint64_t dst, uint64_t src, uint64_t size);
    uint32_t unmap_memory(uint64_t dst, uint64_t src, uint64_t size);
    MemoryInfo query_memory(uint64_t addr) const;

    // Direct guest memory access.
    bool read(uint64_t addr, void* out, size_t size) const;
    bool write(uint64_t addr, const void* data, size_t size);
    bool read_cstr(uint64_t addr, size_t max_len, std::string& out) const;

    const std::vector<MemoryRegion>& regions() const { return regions_; }
    uint64_t heap_size() const { return heap_size_; }

    static uint64_t align_up(uint64_t value, uint64_t align = kPageSize) {
        return (value + align - 1) & ~(align - 1);
    }

private:
    MemoryRegion* find_region(uint64_t addr);
    const MemoryRegion* find_region(uint64_t addr) const;
    bool overlaps(uint64_t addr, uint64_t size) const;
    void sort_regions();

    std::vector<MemoryRegion> regions_;
    uint64_t heap_size_ = 0;
};

}  // namespace cauldron

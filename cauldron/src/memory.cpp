#include "memory.hpp"

#include <algorithm>
#include <cstring>

namespace cauldron {

namespace {

constexpr uint32_t kResultSuccess = 0x0;
constexpr uint32_t kResultInvalidAddress = 0xCC01;
constexpr uint32_t kResultInvalidSize = 0xCA01;
constexpr uint32_t kResultInvalidCurrentMemory = 0xD401;
constexpr uint32_t kResultInvalidNewMemoryPermission = 0xD801;
constexpr uint32_t kResultOutOfMemory = 0xCE01;

}  // namespace

bool MemorySpace::overlaps(uint64_t addr, uint64_t size) const {
    const uint64_t end = addr + size;
    for (const auto& r : regions_) {
        const uint64_t r_end = r.base + r.size;
        if (addr < r_end && end > r.base) {
            return true;
        }
    }
    return false;
}

void MemorySpace::sort_regions() {
    std::sort(regions_.begin(), regions_.end(),
              [](const MemoryRegion& a, const MemoryRegion& b) { return a.base < b.base; });
}

MemoryRegion* MemorySpace::find_region(uint64_t addr) {
    for (auto& r : regions_) {
        if (addr >= r.base && addr < r.base + r.size) {
            return &r;
        }
    }
    return nullptr;
}

const MemoryRegion* MemorySpace::find_region(uint64_t addr) const {
    for (const auto& r : regions_) {
        if (addr >= r.base && addr < r.base + r.size) {
            return &r;
        }
    }
    return nullptr;
}

bool MemorySpace::map_region(uint64_t addr, uint64_t size, MemoryState state, uint32_t perm,
                             std::string& error) {
    if ((addr & kPageMask) != 0) {
        error = "region base is not 4 KiB aligned";
        return false;
    }
    if (size == 0 || (size & kPageMask) != 0) {
        error = "region size must be non-zero and 4 KiB aligned";
        return false;
    }
    if (overlaps(addr, size)) {
        error = "region overlaps an existing mapping";
        return false;
    }

    MemoryRegion r;
    r.base = addr;
    r.size = size;
    r.state = state;
    r.perm = perm;
    r.backing.assign(static_cast<size_t>(size), 0);
    regions_.push_back(std::move(r));
    sort_regions();
    return true;
}

bool MemorySpace::unmap_region(uint64_t addr, uint64_t size, std::string& error) {
    if ((addr & kPageMask) != 0 || size == 0 || (size & kPageMask) != 0) {
        error = "invalid alignment for unmap_region";
        return false;
    }
    const auto it = std::find_if(regions_.begin(), regions_.end(), [&](const MemoryRegion& r) {
        return r.base == addr && r.size == size;
    });
    if (it == regions_.end()) {
        error = "exact region not found for unmap_region";
        return false;
    }
    regions_.erase(it);
    return true;
}

uint32_t MemorySpace::set_heap_size(uint64_t size, uint64_t& out_addr) {
    out_addr = kHeapBase;
    if ((size & kPageMask) != 0 || size > kHeapMaxSize) {
        return kResultInvalidSize;
    }
    if (size == 0) {
        auto it = std::find_if(regions_.begin(), regions_.end(),
                               [](const MemoryRegion& r) { return r.base == kHeapBase; });
        if (it != regions_.end()) {
            regions_.erase(it);
        }
        heap_size_ = 0;
        return kResultSuccess;
    }

    MemoryRegion* heap = find_region(kHeapBase);
    if (!heap) {
        std::string err;
        if (!map_region(kHeapBase, size, MemoryState::Normal, PermRW, err)) {
            return kResultOutOfMemory;
        }
    } else {
        heap->size = size;
        heap->backing.resize(static_cast<size_t>(size), 0);
    }
    heap_size_ = size;
    return kResultSuccess;
}

uint32_t MemorySpace::set_memory_permission(uint64_t addr, uint64_t size, uint32_t perm) {
    if ((addr & kPageMask) != 0) {
        return kResultInvalidAddress;
    }
    if (size == 0 || (size & kPageMask) != 0) {
        return kResultInvalidSize;
    }
    if ((perm & ~PermRWX) != 0) {
        return kResultInvalidNewMemoryPermission;
    }
    MemoryRegion* r = find_region(addr);
    if (!r || addr + size > r->base + r->size) {
        return kResultInvalidCurrentMemory;
    }
    r->perm = perm;
    return kResultSuccess;
}

uint32_t MemorySpace::set_memory_attribute(uint64_t addr, uint64_t size, uint32_t mask,
                                           uint32_t value) {
    if ((addr & kPageMask) != 0) {
        return kResultInvalidAddress;
    }
    if (size == 0 || (size & kPageMask) != 0) {
        return kResultInvalidSize;
    }
    MemoryRegion* r = find_region(addr);
    if (!r || addr + size > r->base + r->size) {
        return kResultInvalidCurrentMemory;
    }
    r->attr = (r->attr & ~mask) | (value & mask);
    return kResultSuccess;
}

uint32_t MemorySpace::map_memory(uint64_t dst, uint64_t src, uint64_t size) {
    if (dst == 0 || (dst & kPageMask) != 0 || (src & kPageMask) != 0) {
        return kResultInvalidAddress;
    }
    if (size == 0 || (size & kPageMask) != 0) {
        return kResultInvalidSize;
    }
    const MemoryRegion* src_r = find_region(src);
    if (!src_r || src + size > src_r->base + src_r->size) {
        return kResultInvalidCurrentMemory;
    }
    if (overlaps(dst, size)) {
        return kResultInvalidCurrentMemory;
    }
    // map_region() can reallocate regions_.  Keep the source address and
    // backing allocation, not a pointer to the MemoryRegion object itself.
    const uint64_t src_base = src_r->base;
    const uint8_t* const src_backing = src_r->backing.data();
    const size_t src_off = static_cast<size_t>(src - src_base);
    std::string err;
    if (!map_region(dst, size, MemoryState::Alias, PermRW, err)) {
        return kResultOutOfMemory;
    }
    MemoryRegion* dst_r = find_region(dst);
    std::memcpy(dst_r->backing.data(), src_backing + src_off, static_cast<size_t>(size));
    return kResultSuccess;
}

uint32_t MemorySpace::unmap_memory(uint64_t dst, uint64_t /*src*/, uint64_t size) {
    std::string err;
    if (!unmap_region(dst, size, err)) {
        return kResultInvalidCurrentMemory;
    }
    return kResultSuccess;
}

MemoryInfo MemorySpace::query_memory(uint64_t addr) const {
    MemoryInfo info{};
    const MemoryRegion* r = find_region(addr);
    if (r) {
        info.addr = r->base;
        info.size = r->size;
        info.type = static_cast<uint32_t>(r->state);
        info.attr = r->attr;
        info.perm = r->perm;
        return info;
    }

    // Report the contiguous Free gap containing addr.
    uint64_t gap_start = 0;
    uint64_t gap_end = 0x8000000000ULL;  // 39-bit user space limit
    for (const auto& reg : regions_) {
        if (reg.base + reg.size <= addr) {
            gap_start = std::max(gap_start, reg.base + reg.size);
        } else if (reg.base > addr) {
            gap_end = std::min(gap_end, reg.base);
            break;
        }
    }
    info.addr = gap_start;
    info.size = (gap_end > gap_start) ? (gap_end - gap_start) : 0;
    info.type = static_cast<uint32_t>(MemoryState::Free);
    info.perm = PermNone;
    return info;
}

bool MemorySpace::read(uint64_t addr, void* out, size_t size) const {
    if (size == 0) return true;
    uint8_t* dst = static_cast<uint8_t*>(out);
    size_t remaining = size;
    uint64_t cur = addr;
    while (remaining > 0) {
        const MemoryRegion* r = find_region(cur);
        if (!r) return false;
        const size_t off = static_cast<size_t>(cur - r->base);
        const size_t avail = static_cast<size_t>(r->size) - off;
        const size_t chunk = (remaining < avail) ? remaining : avail;
        std::memcpy(dst, r->backing.data() + off, chunk);
        dst += chunk;
        cur += chunk;
        remaining -= chunk;
    }
    return true;
}

bool MemorySpace::write(uint64_t addr, const void* data, size_t size) {
    if (size == 0) return true;
    const uint8_t* src = static_cast<const uint8_t*>(data);
    size_t remaining = size;
    uint64_t cur = addr;
    while (remaining > 0) {
        MemoryRegion* r = find_region(cur);
        if (!r) {
            if (cur >= 0x10000ULL && cur + remaining <= 0x8000000000ULL) {
                const uint64_t page_base = cur & ~kPageMask;
                const uint64_t page_end = page_base + kPageSize;
                std::string err;
                if (!map_region(page_base, page_end - page_base, MemoryState::Normal, PermRW, err)) {
                    return false;
                }
                r = find_region(cur);
            }
            if (!r) return false;
        }
        const size_t off = static_cast<size_t>(cur - r->base);
        const size_t avail = static_cast<size_t>(r->size) - off;
        const size_t chunk = (remaining < avail) ? remaining : avail;
        std::memcpy(r->backing.data() + off, src, chunk);
        src += chunk;
        cur += chunk;
        remaining -= chunk;
    }
    return true;
}

bool MemorySpace::read_cstr(uint64_t addr, size_t max_len, std::string& out) const {
    out.clear();
    for (size_t i = 0; i < max_len; ++i) {
        char ch = 0;
        if (!read(addr + i, &ch, 1)) {
            return false;
        }
        if (ch == '\0') {
            return true;
        }
        out.push_back(ch);
    }
    return true;
}

}  // namespace cauldron

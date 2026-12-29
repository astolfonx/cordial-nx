#include "cpu.hpp"

#include "memory.hpp"

#include <cstdint>

#if defined(CAULDRON_HAS_UNICORN)
#include <unicorn/unicorn.h>
#endif

namespace cauldron {

namespace {

inline uint64_t sext(uint64_t value, int bits) {
    const uint64_t sign_bit = 1ULL << (bits - 1);
    return (value ^ sign_bit) - sign_bit;
}

inline uint64_t get_reg_zr(const CpuState& st, unsigned r, bool is64) {
    if (r == 31) return 0;
    return is64 ? st.x[r] : (st.x[r] & 0xFFFFFFFFULL);
}

inline uint64_t get_reg_sp(const CpuState& st, unsigned r, bool is64) {
    const uint64_t v = (r == 31) ? st.sp : st.x[r];
    return is64 ? v : (v & 0xFFFFFFFFULL);
}

inline void set_reg_zr(CpuState& st, unsigned r, uint64_t v, bool is64) {
    if (r == 31) return;
    st.x[r] = is64 ? v : (v & 0xFFFFFFFFULL);
}

inline void set_reg_sp(CpuState& st, unsigned r, uint64_t v, bool is64) {
    const uint64_t val = is64 ? v : (v & 0xFFFFFFFFULL);
    if (r == 31) {
        st.sp = val;
    } else {
        st.x[r] = val;
    }
}

inline void set_nzcv(CpuState& st, bool n, bool z, bool c, bool v) {
    st.pstate = (st.pstate & ~(0xFULL << 28)) |
                (uint64_t(n) << 31) |
                (uint64_t(z) << 30) |
                (uint64_t(c) << 29) |
                (uint64_t(v) << 28);
}

inline bool eval_cond(const CpuState& st, unsigned cond) {
    const bool n = (st.pstate >> 31) & 1;
    const bool z = (st.pstate >> 30) & 1;
    const bool c = (st.pstate >> 29) & 1;
    const bool v = (st.pstate >> 28) & 1;
    bool res = false;
    switch (cond >> 1) {
        case 0: res = z; break;                   // EQ / NE
        case 1: res = c; break;                   // CS / CC
        case 2: res = n; break;                   // MI / PL
        case 3: res = v; break;                   // VS / VC
        case 4: res = c && !z; break;             // HI / LS
        case 5: res = (n == v); break;            // GE / LT
        case 6: res = (n == v) && !z; break;      // GT / LE
        case 7: res = true; break;                // AL / NV
    }
    return ((cond & 1) && (cond != 0xF)) ? !res : res;
}

inline uint64_t add_with_flags(CpuState& st, uint64_t a, uint64_t b, bool is64, bool set_flags) {
    if (is64) {
        const uint64_t res = a + b;
        if (set_flags) {
            const bool n = (res >> 63) & 1;
            const bool z = (res == 0);
            const bool c = (res < a);
            const bool v = (~(a ^ b) & (a ^ res)) >> 63;
            set_nzcv(st, n, z, c, v);
        }
        return res;
    }
    const uint32_t a32 = static_cast<uint32_t>(a);
    const uint32_t b32 = static_cast<uint32_t>(b);
    const uint64_t sum = uint64_t(a32) + uint64_t(b32);
    const uint32_t res = static_cast<uint32_t>(sum);
    if (set_flags) {
        const bool n = (res >> 31) & 1;
        const bool z = (res == 0);
        const bool c = (sum >> 32) & 1;
        const bool v = (~(a32 ^ b32) & (a32 ^ res)) >> 31;
        set_nzcv(st, n, z, c, v);
    }
    return res;
}

inline uint64_t sub_with_flags(CpuState& st, uint64_t a, uint64_t b, bool is64, bool set_flags) {
    if (is64) {
        const uint64_t res = a - b;
        if (set_flags) {
            const bool n = (res >> 63) & 1;
            const bool z = (res == 0);
            const bool c = (a >= b);
            const bool v = ((a ^ b) & (a ^ res)) >> 63;
            set_nzcv(st, n, z, c, v);
        }
        return res;
    }
    const uint32_t a32 = static_cast<uint32_t>(a);
    const uint32_t b32 = static_cast<uint32_t>(b);
    const uint32_t res = a32 - b32;
    if (set_flags) {
        const bool n = (res >> 31) & 1;
        const bool z = (res == 0);
        const bool c = (a32 >= b32);
        const bool v = ((a32 ^ b32) & (a32 ^ res)) >> 31;
        set_nzcv(st, n, z, c, v);
    }
    return res;
}

inline uint64_t ror_bits(uint64_t val, unsigned rot, unsigned width) {
    if (width == 0) return val;
    rot %= width;
    if (rot == 0) return val;
    const uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
    val &= mask;
    return ((val >> rot) | (val << (width - rot))) & mask;
}

inline uint64_t decode_bitmask_imm(bool is64, unsigned nbit, unsigned immr, unsigned imms) {
    const unsigned bits = is64 ? 64u : 32u;
    const uint64_t combined = (uint64_t(nbit) << 6) | (~imms & 0x3Fu);
    int len = -1;
    for (int i = 6; i >= 0; --i) {
        if ((combined >> i) & 1) {
            len = i;
            break;
        }
    }
    if (len < 1) return 0;
    const unsigned esize = 1u << len;
    const unsigned levels = esize - 1u;
    const unsigned s = imms & levels;
    const unsigned r = immr & levels;
    uint64_t welem = (s + 1 >= 64) ? ~0ULL : ((1ULL << (s + 1)) - 1);
    welem = ror_bits(welem, r, esize);
    uint64_t result = 0;
    for (unsigned shift = 0; shift < bits; shift += esize) {
        result |= welem << shift;
    }
    return is64 ? result : (result & 0xFFFFFFFFULL);
}

inline uint64_t shift_val(uint64_t val, unsigned shift_type, unsigned amount, bool is64) {
    const unsigned bits = is64 ? 64u : 32u;
    if (!is64) val &= 0xFFFFFFFFULL;
    if (amount >= bits) {
        if (shift_type == 2) return ((val >> (bits - 1)) & 1) ? (is64 ? ~0ULL : 0xFFFFFFFFULL) : 0;
        return 0;
    }
    switch (shift_type) {
        case 0: return is64 ? (val << amount) : ((val << amount) & 0xFFFFFFFFULL);  // LSL
        case 1: return val >> amount;                                                // LSR
        case 2:                                                                      // ASR
            if (is64) return static_cast<uint64_t>(static_cast<int64_t>(val) >> amount);
            return static_cast<uint32_t>(static_cast<int32_t>(val) >> amount);
        default:                                                                     // ROR
            if (amount == 0) return val;
            if (is64) return (val >> amount) | (val << (64 - amount));
            return ((val >> amount) | (val << (32 - amount))) & 0xFFFFFFFFULL;
    }
}

bool read_sized(MemorySpace& mem, uint64_t addr, unsigned size, uint64_t& out) {
    out = 0;
    return mem.read(addr, &out, size);
}

bool write_sized(MemorySpace& mem, uint64_t addr, unsigned size, uint64_t val) {
    return mem.write(addr, &val, size);
}

}  // namespace

CpuBackend::CpuBackend(MemorySpace& mem) : mem_(mem) {}

const char* CpuBackend::name() const {
#if defined(CAULDRON_HAS_UNICORN)
    return "unicorn-aarch64";
#else
    return "aarch64-interp";
#endif
}

CpuRunResult CpuBackend::run(uint64_t max_steps) {
    CpuRunResult res;

#if defined(CAULDRON_HAS_UNICORN)
    uc_engine* uc = nullptr;
    uc_err uerr = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc);
    if (uerr != UC_ERR_OK) {
        res.reason = CpuStopReason::BackendUnavailable;
        res.message = std::string("uc_open failed: ") + uc_strerror(uerr);
        return res;
    }

    auto to_uc_prot = [](uint32_t perm) -> uint32_t {
        uint32_t p = 0;
        if (perm & PermR) p |= UC_PROT_READ;
        if (perm & PermW) p |= UC_PROT_WRITE;
        if (perm & PermX) p |= UC_PROT_EXEC;
        return p ? p : UC_PROT_READ;
    };

    for (auto& r : const_cast<std::vector<MemoryRegion>&>(mem_.regions())) {
        uerr = uc_mem_map_ptr(uc, r.base, static_cast<size_t>(r.size),
                              to_uc_prot(r.perm), r.backing.data());
        if (uerr != UC_ERR_OK) {
            uc_close(uc);
            res.reason = CpuStopReason::MemoryFault;
            res.fault_addr = r.base;
            res.message = std::string("uc_mem_map_ptr failed: ") + uc_strerror(uerr);
            return res;
        }
    }

    auto sync_to_uc = [&](const CpuState& st) {
        for (int i = 0; i < 29; ++i) {
            uc_reg_write(uc, UC_ARM64_REG_X0 + i, &st.x[i]);
        }
        uc_reg_write(uc, UC_ARM64_REG_X29, &st.x[29]);
        uc_reg_write(uc, UC_ARM64_REG_X30, &st.x[30]);
        uc_reg_write(uc, UC_ARM64_REG_SP, &st.sp);
        uc_reg_write(uc, UC_ARM64_REG_PC, &st.pc);
        uint64_t nzcv = st.pstate;
        uc_reg_write(uc, UC_ARM64_REG_NZCV, &nzcv);
        for (int i = 0; i < 32; ++i) {
            uc_reg_write(uc, UC_ARM64_REG_V0 + i, &st.v[i]);
        }
        uc_reg_write(uc, UC_ARM64_REG_TPIDRRO_EL0, &st.tpidrro_el0);
        uc_reg_write(uc, UC_ARM64_REG_TPIDR_EL0, &st.tpidr_el0);
    };

    auto sync_from_uc = [&](CpuState& st) {
        for (int i = 0; i < 29; ++i) {
            uc_reg_read(uc, UC_ARM64_REG_X0 + i, &st.x[i]);
        }
        uc_reg_read(uc, UC_ARM64_REG_X29, &st.x[29]);
        uc_reg_read(uc, UC_ARM64_REG_X30, &st.x[30]);
        uc_reg_read(uc, UC_ARM64_REG_SP, &st.sp);
        uc_reg_read(uc, UC_ARM64_REG_PC, &st.pc);
        uint64_t nzcv = 0;
        uc_reg_read(uc, UC_ARM64_REG_NZCV, &nzcv);
        st.pstate = nzcv;
        for (int i = 0; i < 32; ++i) {
            uc_reg_read(uc, UC_ARM64_REG_V0 + i, &st.v[i]);
        }
        uc_reg_read(uc, UC_ARM64_REG_TPIDRRO_EL0, &st.tpidrro_el0);
        uc_reg_read(uc, UC_ARM64_REG_TPIDR_EL0, &st.tpidr_el0);
    };

    struct HookCtx {
        CpuBackend* self;
        MemorySpace* mem;
        bool exited;
        std::function<void(CpuState&)> sync_from;
        std::function<void(const CpuState&)> sync_to;
        bool context_switched = false;
        uint64_t steps = 0;
    } ctx{this, &mem_, false, sync_from_uc, sync_to_uc, false, 0};

    uc_hook intr_hook = 0;
    uc_hook_add(uc, &intr_hook, UC_HOOK_INTR,
                reinterpret_cast<void*>(+[](uc_engine* engine, uint32_t intno, void* user_data) {
                    auto* c = static_cast<HookCtx*>(user_data);
                    if (intno != 2) return;  // EXCP_SWI = SVC on ARM64
                    c->sync_from(c->self->state_);
                    uint32_t insn = 0;
                    uint64_t svc_pc = c->self->state_.pc - 4;
                    c->mem->read(svc_pc, &insn, sizeof(insn));
                    const uint32_t svc_id = (insn >> 5) & 0xFFFFu;
                    const uint64_t old_heap = c->mem->heap_size();
                    // SVC results overwrite x0, so preserve the original
                    // mapping arguments before invoking the dispatcher.
                    uint64_t map_addr = 0;
                    uint64_t map_size = 0;
                    if (svc_id == 0x04 || svc_id == 0x05) {
                        map_addr = c->self->state_.x[0];
                        map_size = c->self->state_.x[2];
                    } else if (svc_id == 0x13 || svc_id == 0x14) {
                        map_addr = c->self->state_.x[1];
                        map_size = c->self->state_.x[2];
                    }
                    if (c->self->on_svc_ && !c->self->on_svc_(svc_id, c->self->state_)) {
                        c->exited = true;
                        uc_emu_stop(engine);
                        return;
                    }
                    const bool context_switched = c->self->state_.context_switched;
                    c->self->state_.context_switched = false;
                    // MapMemory/MapSharedMemory create regions after Unicorn
                    // started.  Mirror the new mapping immediately; otherwise
                    // the next guest access to an alias or shared buffer faults.
                    if (svc_id == 0x04 || svc_id == 0x13) {
                        for (auto& r : const_cast<std::vector<MemoryRegion>&>(c->mem->regions())) {
                            if (r.base == map_addr && r.size == map_size) {
                                uint32_t prot = UC_PROT_READ;
                                if (r.perm & PermW) prot |= UC_PROT_WRITE;
                                if (r.perm & PermX) prot |= UC_PROT_EXEC;
                                uc_mem_map_ptr(engine, r.base, static_cast<size_t>(r.size),
                                               prot, r.backing.data());
                                break;
                            }
                        }
                    }
                    if (svc_id == 0x05 || svc_id == 0x14) {
                        uc_mem_unmap(engine, map_addr, static_cast<size_t>(map_size));
                    }
                    // If SetHeapSize grew the heap, mirror the new mapping into Unicorn.
                    if (c->mem->heap_size() != old_heap && c->mem->heap_size() > 0) {
                        for (auto& r : const_cast<std::vector<MemoryRegion>&>(c->mem->regions())) {
                            if (r.base == MemorySpace::kHeapBase) {
                                uc_mem_unmap(engine, r.base, static_cast<size_t>(old_heap));
                                uc_mem_map_ptr(engine, r.base, static_cast<size_t>(r.size),
                                               UC_PROT_READ | UC_PROT_WRITE, r.backing.data());
                                break;
                            }
                        }
                    }
                    if (context_switched) {
                        // Do not write the target PC from inside this hook.
                        // Restart from the saved target state in the outer loop.
                        c->context_switched = true;
                        uc_emu_stop(engine);
                        return;
                    }
                    c->sync_to(c->self->state_);
                }),
                &ctx, 1, 0);

    uc_hook code_hook = 0;
    uc_hook_add(uc, &code_hook, UC_HOOK_CODE,
                reinterpret_cast<void*>(+[](uc_engine* /*engine*/, uint64_t /*address*/,
                                            uint32_t /*size*/, void* user_data) {
                    static_cast<HookCtx*>(user_data)->steps++;
                }),
                &ctx, 1, 0);

    uc_hook unmapped_hook = 0;
    uc_hook_add(uc, &unmapped_hook, UC_HOOK_MEM_WRITE_UNMAPPED,
                reinterpret_cast<void*>(+[](uc_engine* engine, uc_mem_type /*type*/,
                                            uint64_t addr, int /*size*/, int64_t /*value*/,
                                            void* user_data) -> bool {
                    auto* c = static_cast<HookCtx*>(user_data);
                    if (addr < 0x10000ULL || addr >= 0x8000000000ULL) return false;
                    const uint64_t page_base = addr & ~kPageMask;
                    std::string err;
                    if (!c->mem->map_region(page_base, kPageSize, MemoryState::Normal, PermRW, err)) {
                        return false;
                    }
                    for (auto& r : const_cast<std::vector<MemoryRegion>&>(c->mem->regions())) {
                        if (r.base == page_base) {
                            return uc_mem_map_ptr(engine, r.base, kPageSize,
                                                  UC_PROT_READ | UC_PROT_WRITE,
                                                  r.backing.data()) == UC_ERR_OK;
                        }
                    }
                    return false;
                }),
                &ctx, 1, 0);

    sync_to_uc(state_);
    uerr = UC_ERR_OK;
    while (ctx.steps < max_steps) {
        ctx.context_switched = false;
        const size_t remaining = static_cast<size_t>(max_steps - ctx.steps);
        uerr = uc_emu_start(uc, state_.pc, 0, 0, remaining);
        if (ctx.context_switched && uerr == UC_ERR_OK) {
            // state_ already contains the selected thread.  In particular, do
            // not sync_from_uc() here: that would restore the old thread.
            if (ctx.steps >= max_steps) break;
            sync_to_uc(state_);
            continue;
        }
        sync_from_uc(state_);
        break;
    }
    uc_close(uc);

    res.steps = ctx.steps;
    if (ctx.exited) {
        res.reason = CpuStopReason::Exited;
        res.message = "guest terminated via SVC";
    } else if (uerr != UC_ERR_OK) {
        res.reason = CpuStopReason::MemoryFault;
        res.fault_addr = state_.pc;
        res.message = std::string("unicorn stopped: ") + uc_strerror(uerr);
    } else {
        res.reason = CpuStopReason::StepLimit;
        res.fault_addr = state_.pc;
        res.message = "reached step limit";
    }
    return res;
#else
    for (uint64_t i = 0; i < max_steps; ++i) {
        const uint64_t pc = state_.pc;
        uint32_t insn = 0;
        if (!mem_.read(pc, &insn, sizeof(insn))) {
            res.reason = CpuStopReason::MemoryFault;
            res.fault_addr = pc;
            res.steps = i;
            res.message = "instruction fetch failed";
            return res;
        }

        const uint64_t next_pc = pc + 4;
        state_.cntpct_el0 += 1;

        // 1. HINT / NOP / barriers
        if ((insn & 0xFFFFF01Fu) == 0xD503201Fu ||   // HINT (incl. NOP, YIELD, WFE, WFI, SEV)
            (insn & 0xFFFFF0FFu) == 0xD503309Fu ||   // DSB
            (insn & 0xFFFFF0FFu) == 0xD50330BFu ||   // DMB
            (insn & 0xFFFFF0FFu) == 0xD50330DFu) {   // ISB
            state_.pc = next_pc;
            continue;
        }

        // 2. SVC / BRK / HLT
        if ((insn & 0xFFE0001Fu) == 0xD4000001u) {
            const uint32_t svc_id = (insn >> 5) & 0xFFFFu;
            state_.pc = next_pc;
            if (on_svc_ && !on_svc_(svc_id, state_)) {
                res.reason = CpuStopReason::Exited;
                res.steps = i + 1;
                res.message = "guest terminated via SVC";
                return res;
            }
            continue;
        }
        if ((insn & 0xFFE0001Fu) == 0xD4200000u || (insn & 0xFFE0001Fu) == 0xD4400000u) {
            res.reason = CpuStopReason::Exited;
            res.steps = i + 1;
            res.fault_addr = pc;
            res.opcode = insn;
            res.message = "guest executed BRK/HLT";
            return res;
        }

        // 3. Unconditional branch (B / BL)
        if ((insn & 0x7C000000u) == 0x14000000u) {
            const bool link = (insn >> 31) & 1;
            const int64_t offset = static_cast<int64_t>(sext(insn & 0x03FFFFFFu, 26)) << 2;
            if (link) state_.x[30] = next_pc;
            state_.pc = pc + offset;
            continue;
        }

        // 4. Branch register (BR / BLR / RET)
        if ((insn & 0xFEFFF800u) == 0xD61F0000u || (insn & 0xFEFFF800u) == 0xD65F0000u) {
            const unsigned op = (insn >> 21) & 0x3;
            const unsigned rn = (insn >> 5) & 0x1F;
            const uint64_t target = get_reg_zr(state_, rn, true);
            if (op == 1) state_.x[30] = next_pc;  // BLR
            if (op == 2 && target == 0) {         // RET with LR=0
                res.reason = CpuStopReason::Exited;
                res.steps = i + 1;
                res.message = "returned from entry point";
                return res;
            }
            state_.pc = target;
            continue;
        }

        // 5. Conditional branch (B.cond)
        if ((insn & 0xFF000010u) == 0x54000000u) {
            const int64_t offset = static_cast<int64_t>(sext((insn >> 5) & 0x7FFFFu, 19)) << 2;
            const unsigned cond = insn & 0xF;
            state_.pc = eval_cond(state_, cond) ? (pc + offset) : next_pc;
            continue;
        }

        // 6. CBZ / CBNZ
        if ((insn & 0x7E000000u) == 0x34000000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool nz = (insn >> 24) & 1;
            const int64_t offset = static_cast<int64_t>(sext((insn >> 5) & 0x7FFFFu, 19)) << 2;
            const unsigned rt = insn & 0x1F;
            const uint64_t val = get_reg_zr(state_, rt, is64);
            const bool taken = nz ? (val != 0) : (val == 0);
            state_.pc = taken ? (pc + offset) : next_pc;
            continue;
        }

        // 7. TBZ / TBNZ
        if ((insn & 0x7E000000u) == 0x36000000u) {
            const bool nz = (insn >> 24) & 1;
            const unsigned bit = (((insn >> 31) & 1) << 5) | ((insn >> 19) & 0x1F);
            const int64_t offset = static_cast<int64_t>(sext((insn >> 5) & 0x3FFFu, 14)) << 2;
            const unsigned rt = insn & 0x1F;
            const bool bit_set = ((get_reg_zr(state_, rt, true) >> bit) & 1) != 0;
            const bool taken = nz ? bit_set : !bit_set;
            state_.pc = taken ? (pc + offset) : next_pc;
            continue;
        }

        // 8. ADR / ADRP
        if ((insn & 0x1F000000u) == 0x10000000u) {
            const bool page = (insn >> 31) & 1;
            const uint64_t immlo = (insn >> 29) & 0x3;
            const uint64_t immhi = (insn >> 5) & 0x7FFFF;
            const int64_t imm = static_cast<int64_t>(sext((immhi << 2) | immlo, 21));
            const unsigned rd = insn & 0x1F;
            const uint64_t val = page ? ((pc & ~0xFFFULL) + (imm << 12)) : (pc + imm);
            set_reg_zr(state_, rd, val, true);
            state_.pc = next_pc;
            continue;
        }

        // 9. MOVZ / MOVN / MOVK
        if ((insn & 0x1F800000u) == 0x12800000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned opc = (insn >> 29) & 0x3;
            const unsigned hw = (insn >> 21) & 0x3;
            const uint64_t imm16 = (insn >> 5) & 0xFFFF;
            const unsigned rd = insn & 0x1F;
            const unsigned shift = hw * 16;
            uint64_t val = 0;
            if (opc == 0) {         // MOVN
                val = ~(imm16 << shift);
            } else if (opc == 2) {  // MOVZ
                val = imm16 << shift;
            } else if (opc == 3) {  // MOVK
                const uint64_t mask = 0xFFFFULL << shift;
                val = (get_reg_zr(state_, rd, is64) & ~mask) | (imm16 << shift);
            }
            set_reg_zr(state_, rd, val, is64);
            state_.pc = next_pc;
            continue;
        }

        // 10. ADD / SUB (immediate)
        if ((insn & 0x1F000000u) == 0x11000000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 30) & 1;
            const bool set_flags = (insn >> 29) & 1;
            const bool sh = (insn >> 22) & 1;
            const uint64_t imm12 = (insn >> 10) & 0xFFF;
            const uint64_t imm = sh ? (imm12 << 12) : imm12;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_sp(state_, rn, is64);
            const uint64_t out = is_sub ? sub_with_flags(state_, a, imm, is64, set_flags)
                                        : add_with_flags(state_, a, imm, is64, set_flags);
            if (set_flags) {
                set_reg_zr(state_, rd, out, is64);
            } else {
                set_reg_sp(state_, rd, out, is64);
            }
            state_.pc = next_pc;
            continue;
        }

        // 11. ADD / SUB (shifted register)
        if ((insn & 0x1F200000u) == 0x0B000000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 30) & 1;
            const bool set_flags = (insn >> 29) & 1;
            const unsigned shift_type = (insn >> 22) & 0x3;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned imm6 = (insn >> 10) & 0x3F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, rn, is64);
            const uint64_t b = shift_val(get_reg_zr(state_, rm, is64), shift_type, imm6, is64);
            const uint64_t out = is_sub ? sub_with_flags(state_, a, b, is64, set_flags)
                                        : add_with_flags(state_, a, b, is64, set_flags);
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 11b. ADD / SUB (extended register)
        if ((insn & 0x1FE00000u) == 0x0B200000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 30) & 1;
            const bool set_flags = (insn >> 29) & 1;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned option = (insn >> 13) & 0x7;
            const unsigned imm3 = (insn >> 10) & 0x7;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_sp(state_, rn, is64);
            uint64_t b = get_reg_zr(state_, rm, (option & 0x3) == 3);
            switch (option) {
                case 0: b &= 0xFFULL; break;                  // UXTB
                case 1: b &= 0xFFFFULL; break;                // UXTH
                case 2: b &= 0xFFFFFFFFULL; break;            // UXTW
                case 3: break;                                // UXTX
                case 4: b = sext(b & 0xFFULL, 8); break;      // SXTB
                case 5: b = sext(b & 0xFFFFULL, 16); break;   // SXTH
                case 6: b = sext(b & 0xFFFFFFFFULL, 32); break; // SXTW
                case 7: break;                                // SXTX
            }
            b <<= imm3;
            const uint64_t out = is_sub ? sub_with_flags(state_, a, b, is64, set_flags)
                                        : add_with_flags(state_, a, b, is64, set_flags);
            if (set_flags) {
                set_reg_zr(state_, rd, out, is64);
            } else {
                set_reg_sp(state_, rd, out, is64);
            }
            state_.pc = next_pc;
            continue;
        }

        // 11c. Bitfield: SBFM / BFM / UBFM (covers LSL/LSR/ASR imm, UXTB/UXTH, SXTB/SXTH/SXTW, BFI/BFX)
        if ((insn & 0x1F800000u) == 0x13000000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned opc = (insn >> 29) & 0x3;
            const unsigned immr = (insn >> 16) & 0x3F;
            const unsigned imms = (insn >> 10) & 0x3F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const unsigned bits = is64 ? 64u : 32u;
            const uint64_t src = get_reg_zr(state_, rn, is64);
            const uint64_t dst = (opc == 1) ? get_reg_zr(state_, rd, is64) : 0;
            const uint64_t r = immr & (bits - 1);
            const uint64_t s = imms & (bits - 1);
            uint64_t out = 0;
            if (s >= r) {
                const unsigned width = static_cast<unsigned>(s - r + 1);
                const uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
                const uint64_t extracted = (src >> r) & mask;
                if (opc == 0) {         // SBFM
                    out = sext(extracted, static_cast<int>(width));
                } else if (opc == 1) {  // BFM
                    out = (dst & ~mask) | extracted;
                } else {                // UBFM
                    out = extracted;
                }
            } else {
                const unsigned width = static_cast<unsigned>(s + 1);
                const unsigned lsb = static_cast<unsigned>(bits - r);
                const uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
                const uint64_t inserted = (src & mask) << lsb;
                if (opc == 0) {         // SBFM
                    out = sext((src & mask), static_cast<int>(width)) << lsb;
                } else if (opc == 1) {  // BFM
                    out = (dst & ~(mask << lsb)) | inserted;
                } else {                // UBFM (incl. LSL #imm)
                    out = inserted;
                }
            }
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 11d. EXTR / ROR #imm
        if ((insn & 0x1F800000u) == 0x13800000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned imms = (insn >> 10) & 0x3F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const unsigned bits = is64 ? 64u : 32u;
            const unsigned lsb = imms & (bits - 1);
            const uint64_t hi = get_reg_zr(state_, rn, is64);
            const uint64_t lo = get_reg_zr(state_, rm, is64);
            const uint64_t out = (lsb == 0) ? lo : ((lo >> lsb) | (hi << (bits - lsb)));
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 11e. Data-processing (2 source): UDIV / SDIV / LSLV / LSRV / ASRV / RORV
        if ((insn & 0x5FE00000u) == 0x1AC00000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned opcode = (insn >> 10) & 0x3F;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, rn, is64);
            const uint64_t b = get_reg_zr(state_, rm, is64);
            uint64_t out = 0;
            switch (opcode) {
                case 0x02: out = (b == 0) ? 0 : (a / b); break;  // UDIV
                case 0x03: {                                      // SDIV
                    if (b == 0) {
                        out = 0;
                    } else if (is64) {
                        const int64_t sa = static_cast<int64_t>(a);
                        const int64_t sb = static_cast<int64_t>(b);
                        out = (sa == INT64_MIN && sb == -1) ? uint64_t(INT64_MIN) : uint64_t(sa / sb);
                    } else {
                        const int32_t sa = static_cast<int32_t>(a);
                        const int32_t sb = static_cast<int32_t>(b);
                        out = (sa == INT32_MIN && sb == -1) ? uint32_t(INT32_MIN) : uint32_t(sa / sb);
                    }
                    break;
                }
                case 0x08: out = shift_val(a, 0, static_cast<unsigned>(b & (is64 ? 63 : 31)), is64); break;  // LSLV
                case 0x09: out = shift_val(a, 1, static_cast<unsigned>(b & (is64 ? 63 : 31)), is64); break;  // LSRV
                case 0x0A: out = shift_val(a, 2, static_cast<unsigned>(b & (is64 ? 63 : 31)), is64); break;  // ASRV
                case 0x0B: out = shift_val(a, 3, static_cast<unsigned>(b & (is64 ? 63 : 31)), is64); break;  // RORV
                default: break;
            }
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 12. Logical (shifted register): AND / ORR / EOR / ANDS (incl. MOV Rd, Rm)
        if ((insn & 0x1F000000u) == 0x0A000000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned opc = (insn >> 29) & 0x3;
            const unsigned shift_type = (insn >> 22) & 0x3;
            const bool nbit = (insn >> 21) & 1;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned imm6 = (insn >> 10) & 0x3F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, rn, is64);
            uint64_t b = shift_val(get_reg_zr(state_, rm, is64), shift_type, imm6, is64);
            if (nbit) b = ~b;
            if (!is64) b &= 0xFFFFFFFFULL;
            uint64_t out = 0;
            switch (opc) {
                case 0: out = a & b; break;
                case 1: out = a | b; break;
                case 2: out = a ^ b; break;
                case 3:
                    out = a & b;
                    set_nzcv(state_, ((out >> (is64 ? 63 : 31)) & 1) != 0, out == 0, false, false);
                    break;
            }
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 12a. Logical (immediate): AND / ORR / EOR / ANDS (incl. MOV Rd, #bitmask)
        if ((insn & 0x1F800000u) == 0x12000000u) {
            const bool is64 = (insn >> 31) & 1;
            const unsigned opc = (insn >> 29) & 0x3;
            const unsigned nbit = (insn >> 22) & 1;
            const unsigned immr = (insn >> 16) & 0x3F;
            const unsigned imms = (insn >> 10) & 0x3F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, rn, is64);
            const uint64_t b = decode_bitmask_imm(is64, nbit, immr, imms);
            uint64_t out = 0;
            switch (opc) {
                case 0: out = a & b; break;
                case 1: out = a | b; break;
                case 2: out = a ^ b; break;
                case 3:
                    out = a & b;
                    set_nzcv(state_, ((out >> (is64 ? 63 : 31)) & 1) != 0, out == 0, false, false);
                    break;
            }
            if (opc == 3) {
                set_reg_zr(state_, rd, out, is64);
            } else {
                set_reg_sp(state_, rd, out, is64);
            }
            state_.pc = next_pc;
            continue;
        }

        // 12b. CCMP / CCMN (register and immediate)
        if ((insn & 0x1FE00400u) == 0x1A400000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 30) & 1;  // 0=CCMN (add), 1=CCMP (sub)
            const bool is_imm = (insn >> 11) & 1;
            const unsigned rm_or_imm = (insn >> 16) & 0x1F;
            const unsigned cond = (insn >> 12) & 0xF;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned nzcv = insn & 0xF;
            if (eval_cond(state_, cond)) {
                const uint64_t a = get_reg_zr(state_, rn, is64);
                const uint64_t b = is_imm ? rm_or_imm : get_reg_zr(state_, rm_or_imm, is64);
                if (is_sub) {
                    sub_with_flags(state_, a, b, is64, true);
                } else {
                    add_with_flags(state_, a, b, is64, true);
                }
            } else {
                set_nzcv(state_, (nzcv >> 3) & 1, (nzcv >> 2) & 1,
                         (nzcv >> 1) & 1, nzcv & 1);
            }
            state_.pc = next_pc;
            continue;
        }

        // 12c. CSEL / CSINC / CSINV / CSNEG
        if ((insn & 0x1FE00000u) == 0x1A800000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 30) & 1;
            const unsigned op2 = (insn >> 10) & 0x3;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned cond = (insn >> 12) & 0xF;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            uint64_t out = 0;
            if (eval_cond(state_, cond)) {
                out = get_reg_zr(state_, rn, is64);
            } else {
                out = get_reg_zr(state_, rm, is64);
                if (is_sub) out = ~out;
                if (op2 == 1) out += 1;
            }
            set_reg_zr(state_, rd, out, is64);
            state_.pc = next_pc;
            continue;
        }

        // 12d. UMULH Xd, Xn, Xm (high 64 bits of unsigned 64x64 multiply)
        if ((insn & 0xFFE0FC00u) == 0x9BC07C00u) {
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const unsigned __int128 a = get_reg_zr(state_, rn, true);
            const unsigned __int128 b = get_reg_zr(state_, rm, true);
            set_reg_zr(state_, rd, static_cast<uint64_t>((a * b) >> 64), true);
            state_.pc = next_pc;
            continue;
        }

        // 12e. MADD / MSUB / MUL (32-bit and 64-bit)
        if ((insn & 0x7FE00000u) == 0x1B000000u) {
            const bool is64 = (insn >> 31) & 1;
            const bool is_sub = (insn >> 15) & 1;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned ra = (insn >> 10) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, ra, is64);
            const uint64_t prod = get_reg_zr(state_, rn, is64) * get_reg_zr(state_, rm, is64);
            set_reg_zr(state_, rd, is_sub ? (a - prod) : (a + prod), is64);
            state_.pc = next_pc;
            continue;
        }

        // 12f. SMADDL / SMSUBL / UMADDL / UMSUBL (32x32->64 multiply-add/sub)
        if ((insn & 0xFF600000u) == 0x9B200000u) {
            const bool is_unsigned = (insn >> 23) & 1;
            const bool is_sub = (insn >> 15) & 1;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned ra = (insn >> 10) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rd = insn & 0x1F;
            const uint64_t a = get_reg_zr(state_, ra, true);
            uint64_t prod = 0;
            if (is_unsigned) {
                prod = uint64_t(static_cast<uint32_t>(get_reg_zr(state_, rn, false))) *
                       uint64_t(static_cast<uint32_t>(get_reg_zr(state_, rm, false)));
            } else {
                prod = static_cast<uint64_t>(
                    int64_t(static_cast<int32_t>(get_reg_zr(state_, rn, false))) *
                    int64_t(static_cast<int32_t>(get_reg_zr(state_, rm, false))));
            }
            set_reg_zr(state_, rd, is_sub ? (a - prod) : (a + prod), true);
            state_.pc = next_pc;
            continue;
        }

        // 13. MRS / MSR (system registers)
        if ((insn & 0xFFF00000u) == 0xD5300000u) {  // MRS Xt, sysreg
            const unsigned rt = insn & 0x1F;
            const uint32_t sysreg = insn & 0xFFFFFFE0u;
            uint64_t val = 0;
            switch (sysreg) {
                case 0xD53BD040u: val = state_.tpidr_el0; break;    // TPIDR_EL0
                case 0xD53BD060u: val = state_.tpidrro_el0; break;  // TPIDRRO_EL0
                case 0xD53BE000u: val = state_.cntfrq_el0; break;   // CNTFRQ_EL0
                case 0xD53BE020u: val = state_.cntpct_el0; break;   // CNTPCT_EL0
                default: val = 0; break;  // Safe fallback (avoids Eden v0.2.1 MRS unreachable)
            }
            set_reg_zr(state_, rt, val, true);
            state_.pc = next_pc;
            continue;
        }
        if ((insn & 0xFFF00000u) == 0xD5100000u) {  // MSR sysreg, Xt
            const unsigned rt = insn & 0x1F;
            const uint32_t sysreg = insn & 0xFFFFFFE0u;
            if (sysreg == 0xD51BD040u) {  // TPIDR_EL0
                state_.tpidr_el0 = get_reg_zr(state_, rt, true);
            }
            state_.pc = next_pc;
            continue;
        }

        // 14. Load/Store register (unsigned immediate, integer only: V=0)
        if ((insn & 0x3B000000u) == 0x39000000u && ((insn >> 26) & 1) == 0) {  // unsigned offset
            const unsigned size_pow = (insn >> 30) & 0x3;
            const unsigned bytes = 1u << size_pow;
            const unsigned opc = (insn >> 22) & 0x3;
            const uint64_t imm12 = (insn >> 10) & 0xFFF;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t addr = get_reg_sp(state_, rn, true) + (imm12 << size_pow);
            if (opc == 0) {  // STR
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, size_pow == 3))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "store fault";
                    return res;
                }
            } else {  // LDR / LDRS*
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "load fault";
                    return res;
                }
                if (opc == 2 || opc == 3) {
                    val = sext(val, static_cast<int>(bytes * 8));
                }
                set_reg_zr(state_, rt, val, (opc == 2) || (size_pow == 3));
            }
            state_.pc = next_pc;
            continue;
        }

        // 14b. Load/Store register (immediate post-index / pre-index, e.g. STRB W1, [X8], #1)
        if ((insn & 0x3B200400u) == 0x38000400u) {
            const unsigned size_pow = (insn >> 30) & 0x3;
            const unsigned bytes = 1u << size_pow;
            const unsigned opc = (insn >> 22) & 0x3;
            const int64_t imm9 = static_cast<int64_t>(sext((insn >> 12) & 0x1FFu, 9));
            const bool is_pre = (insn >> 11) & 1;  // 0=post-index, 1=pre-index
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t base = get_reg_sp(state_, rn, true);
            const uint64_t addr = is_pre ? (base + imm9) : base;
            if (opc == 0) {  // STR*
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, size_pow == 3))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "store fault (pre/post-index)";
                    return res;
                }
            } else {  // LDR* / LDRS*
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "load fault (pre/post-index)";
                    return res;
                }
                if (opc == 2 || opc == 3) {
                    val = sext(val, static_cast<int>(bytes * 8));
                }
                set_reg_zr(state_, rt, val, (opc == 2) || (size_pow == 3));
            }
            set_reg_sp(state_, rn, base + imm9, true);
            state_.pc = next_pc;
            continue;
        }

        // 14c. Load/Store register (unscaled immediate: LDUR / STUR, e.g. LDUR X14, [X12, #-8])
        if ((insn & 0x3B200C00u) == 0x38000000u) {
            const unsigned size_pow = (insn >> 30) & 0x3;
            const unsigned bytes = 1u << size_pow;
            const unsigned opc = (insn >> 22) & 0x3;
            const int64_t imm9 = static_cast<int64_t>(sext((insn >> 12) & 0x1FFu, 9));
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t addr = get_reg_sp(state_, rn, true) + imm9;
            if (opc == 0) {  // STUR*
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, size_pow == 3))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STUR fault";
                    return res;
                }
            } else {  // LDUR* / LDURS*
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDUR fault";
                    return res;
                }
                if (opc == 2 || opc == 3) {
                    val = sext(val, static_cast<int>(bytes * 8));
                }
                set_reg_zr(state_, rt, val, (opc == 2) || (size_pow == 3));
            }
            state_.pc = next_pc;
            continue;
        }

        // 14d. Load/Store register (register offset, e.g. LDR X0, [X1, X2, LSL #3])
        if ((insn & 0x3B200C00u) == 0x38200800u) {
            const unsigned size_pow = (insn >> 30) & 0x3;
            const unsigned bytes = 1u << size_pow;
            const unsigned opc = (insn >> 22) & 0x3;
            const unsigned rm = (insn >> 16) & 0x1F;
            const unsigned option = (insn >> 13) & 0x7;
            const bool shift_s = (insn >> 12) & 1;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            uint64_t off = get_reg_zr(state_, rm, (option & 0x3) == 3);
            if (option == 2) off &= 0xFFFFFFFFULL;
            else if (option == 6) off = sext(off & 0xFFFFFFFFULL, 32);
            if (shift_s) off <<= size_pow;
            const uint64_t addr = get_reg_sp(state_, rn, true) + off;
            if (opc == 0) {
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, size_pow == 3))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "store reg-offset fault";
                    return res;
                }
            } else {
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "load reg-offset fault";
                    return res;
                }
                if (opc == 2 || opc == 3) {
                    val = sext(val, static_cast<int>(bytes * 8));
                }
                set_reg_zr(state_, rt, val, (opc == 2) || (size_pow == 3));
            }
            state_.pc = next_pc;
            continue;
        }

        // 14e. Load register (literal, PC-relative): LDR Wt/Xt/LDRSW, PRFM
        if ((insn & 0x3B000000u) == 0x18000000u) {
            const unsigned opc = (insn >> 30) & 0x3;
            const int64_t imm = static_cast<int64_t>(sext((insn >> 5) & 0x7FFFFu, 19)) << 2;
            const unsigned rt = insn & 0x1F;
            if (opc != 3) {  // 3 = PRFM (no-op)
                const unsigned bytes = (opc == 0) ? 4u : ((opc == 1) ? 8u : 4u);
                uint64_t val = 0;
                if (!read_sized(mem_, pc + imm, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = pc + imm;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDR literal fault";
                    return res;
                }
                if (opc == 2) val = sext(val, 32);
                set_reg_zr(state_, rt, val, opc != 0);
            }
            state_.pc = next_pc;
            continue;
        }

        // 14f. Load/Store exclusive & acquire/release (single-thread model)
        if ((insn & 0x3F000000u) == 0x08000000u) {
            const unsigned size_pow = (insn >> 30) & 0x3;
            const unsigned bytes = 1u << size_pow;
            const bool is_load = (insn >> 22) & 1;
            const unsigned rs = (insn >> 16) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t addr = get_reg_sp(state_, rn, true);
            if (is_load) {
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDXR/LDAR fault";
                    return res;
                }
                set_reg_zr(state_, rt, val, size_pow == 3);
            } else {
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, size_pow == 3))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STXR/STLR fault";
                    return res;
                }
                // Status = 0 (success) for STXR/STLXR
                if (((insn >> 23) & 1) == 0) {
                    set_reg_zr(state_, rs, 0, false);
                }
            }
            state_.pc = next_pc;
            continue;
        }

        // 15. Load/Store pair (LDP/STP signed offset, pre/post-index, integer only: V=0)
        if ((insn & 0x3A000000u) == 0x28000000u && ((insn >> 26) & 1) == 0) {
            const unsigned opc = (insn >> 30) & 0x3;
            const bool is_load = (insn >> 22) & 1;
            const unsigned mode = (insn >> 23) & 0x3;  // 1=post, 2=signed, 3=pre
            const bool is64 = (opc == 2);
            const unsigned bytes = is64 ? 8u : 4u;
            const int64_t imm = static_cast<int64_t>(sext((insn >> 15) & 0x7Fu, 7)) * bytes;
            const unsigned rt2 = (insn >> 10) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t base = get_reg_sp(state_, rn, true);
            const uint64_t addr = (mode == 1) ? base : (base + imm);
            if (is_load) {
                uint64_t v1 = 0, v2 = 0;
                if (!read_sized(mem_, addr, bytes, v1) || !read_sized(mem_, addr + bytes, bytes, v2)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDP fault";
                    return res;
                }
                set_reg_zr(state_, rt, v1, is64);
                set_reg_zr(state_, rt2, v2, is64);
            } else {
                if (!write_sized(mem_, addr, bytes, get_reg_zr(state_, rt, is64)) ||
                    !write_sized(mem_, addr + bytes, bytes, get_reg_zr(state_, rt2, is64))) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STP fault";
                    return res;
                }
            }
            if (mode == 1 || mode == 3) {
                set_reg_sp(state_, rn, base + imm, true);
            }
            state_.pc = next_pc;
            continue;
        }

        // 16. Minimal NEON/FP support for memset/memcpy (MOVI Vd.2D, #0, LDR/STR Qt, LDP/STP Qt)
        if (insn == 0x6F00E400u || (insn & 0xBF00FC00u) == 0x2F00E400u) {
            // MOVI Vd.2D, #0 (and general zero-init forms)
            const unsigned rd = insn & 0x1F;
            const unsigned cmode = (insn >> 12) & 0xF;
            const unsigned op = (insn >> 29) & 1;
            const uint64_t abcdefgh = (((insn >> 16) & 0x7) << 5) | ((insn >> 5) & 0x1F);
            uint64_t val = 0;
            if (cmode == 0xE && op == 1) {
                for (int b = 0; b < 8; ++b) {
                    if ((abcdefgh >> b) & 1) val |= (0xFFULL << (b * 8));
                }
            } else {
                val = abcdefgh;
            }
            state_.v[rd][0] = val;
            state_.v[rd][1] = ((insn >> 30) & 1) ? val : 0;
            state_.pc = next_pc;
            continue;
        }
        // STR/LDR Dt (64-bit FP unsigned offset) and St (32-bit FP unsigned offset)
        if ((insn & 0xFF800000u) == 0xFD000000u || (insn & 0xFF800000u) == 0xBD000000u) {
            const bool is64 = (insn >> 30) & 1;
            const unsigned bytes = is64 ? 8u : 4u;
            const bool is_load = (insn >> 22) & 1;
            const uint64_t imm12 = (insn >> 10) & 0xFFF;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t addr = get_reg_sp(state_, rn, true) + (imm12 << (is64 ? 3 : 2));
            if (is_load) {
                uint64_t val = 0;
                if (!read_sized(mem_, addr, bytes, val)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDR FP fault";
                    return res;
                }
                state_.v[rt][0] = val;
                state_.v[rt][1] = 0;
            } else {
                if (!write_sized(mem_, addr, bytes, state_.v[rt][0])) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STR FP fault";
                    return res;
                }
            }
            state_.pc = next_pc;
            continue;
        }
        // STR/LDR Qt (unsigned offset, 128-bit)
        if ((insn & 0xFFC00000u) == 0x3D800000u || (insn & 0xFFC00000u) == 0x3DC00000u) {
            const bool is_load = (insn >> 22) & 1;
            const uint64_t imm12 = (insn >> 10) & 0xFFF;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t addr = get_reg_sp(state_, rn, true) + (imm12 << 4);
            if (is_load) {
                if (!mem_.read(addr, state_.v[rt].data(), 16)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDR Q fault";
                    return res;
                }
            } else {
                if (!mem_.write(addr, state_.v[rt].data(), 16)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STR Q fault";
                    return res;
                }
            }
            state_.pc = next_pc;
            continue;
        }
        // LDP/STP Qt (128-bit signed offset / pre / post)
        if ((insn & 0xFE000000u) == 0xAC000000u || (insn & 0xFE000000u) == 0xAE000000u) {
            const bool is_load = (insn >> 22) & 1;
            const unsigned mode = (insn >> 23) & 0x3;
            const int64_t imm = static_cast<int64_t>(sext((insn >> 15) & 0x7Fu, 7)) * 16;
            const unsigned rt2 = (insn >> 10) & 0x1F;
            const unsigned rn = (insn >> 5) & 0x1F;
            const unsigned rt = insn & 0x1F;
            const uint64_t base = get_reg_sp(state_, rn, true);
            const uint64_t addr = (mode == 1) ? base : (base + imm);
            if (is_load) {
                if (!mem_.read(addr, state_.v[rt].data(), 16) ||
                    !mem_.read(addr + 16, state_.v[rt2].data(), 16)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "LDP Q fault";
                    return res;
                }
            } else {
                if (!mem_.write(addr, state_.v[rt].data(), 16) ||
                    !mem_.write(addr + 16, state_.v[rt2].data(), 16)) {
                    res.reason = CpuStopReason::MemoryFault;
                    res.fault_addr = addr;
                    res.steps = i;
                    res.opcode = insn;
                    res.message = "STP Q fault";
                    return res;
                }
            }
            if (mode == 1 || mode == 3) {
                set_reg_sp(state_, rn, base + imm, true);
            }
            state_.pc = next_pc;
            continue;
        }

        res.reason = CpuStopReason::UnimplementedInstruction;
        res.steps = i;
        res.fault_addr = pc;
        res.opcode = insn;
        res.message = "aarch64-interp: unimplemented instruction";
        return res;
    }

    res.reason = CpuStopReason::StepLimit;
    res.steps = max_steps;
    res.fault_addr = state_.pc;
    res.message = "reached step limit";
    return res;
#endif
}

}  // namespace cauldron

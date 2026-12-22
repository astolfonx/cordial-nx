// The user exception entry, replacing libnx's.
//
// libnx's records one dump for the process and breaks after its handler, so it
// cannot resume. This one can: a lazily backed page and a Linux syscall both
// have to carry on where they were.
//
// The kernel holds a process-wide lock from here to svcReturnFromException, so
// nothing is handled here. The interrupted state goes onto the thread's own
// exception stack and the thread is returned to guest_exception_trampoline,
// outside exception state, where the handler may take locks, call services and
// fault again. Getting every register back needs the kernel too: the trampoline
// ends in a brk that comes back through this entry.
//
// On entry: x0 type, x1 frame {x0-x8, lr, sp, pc, pstate, afsr0, afsr1, esr,
// far}, x9-x29 live, sp a small stack in the process region.

.equ CTX_LR,     0x0F0
.equ CTX_SP,     0x0F8
.equ CTX_PC,     0x100
.equ CTX_PSTATE, 0x108
.equ CTX_ESR,    0x10C
.equ CTX_FAR,    0x110
.equ CTX_TYPE,   0x118
.equ CTX_Q,      0x120
.equ CTX_FPCR,   0x320
.equ CTX_FPSR,   0x328
.equ CTX_SIZE,   0x330

.section .text.__libnx_exception_entry, "ax", %progbits
.global __libnx_exception_entry
.type __libnx_exception_entry, %function
.align 2
__libnx_exception_entry:
    // Our own brk, asking for a context back?
    ldr     x2, [x1, #0x58]
    adrp    x3, guest_exception_resume
    add     x3, x3, #:lo12:guest_exception_resume
    cmp     x2, x3
    b.eq    .Lresume

    // Only a thread with a guest TLS block has an exception stack.
    mrs     x2, tpidr_el0
    cbz     x2, .Lforeign
    ldr     x3, [x2, #8]
    cbz     x3, .Lforeign
    ldp     x4, x5, [x3]            // its bounds

    // A fault inside the handler nests below the frame it interrupted.
    ldr     x6, [x1, #0x50]
    mov     x7, x5
    cmp     x6, x4
    b.ls    1f
    cmp     x6, x5
    b.hi    1f
    mov     x7, x6
1:  sub     x7, x7, #CTX_SIZE
    and     x7, x7, #~0xF
    add     x4, x4, #CTX_SIZE       // no room: let it die with the kernel's report
    cmp     x7, x4
    b.lo    .Lunhandled

    ldp     x2, x3, [x1, #0x00]
    stp     x2, x3, [x7, #0x00]
    ldp     x2, x3, [x1, #0x10]
    stp     x2, x3, [x7, #0x10]
    ldp     x2, x3, [x1, #0x20]
    stp     x2, x3, [x7, #0x20]
    ldp     x2, x3, [x1, #0x30]
    stp     x2, x3, [x7, #0x30]
    ldr     x2, [x1, #0x40]
    stp     x2, x9, [x7, #0x40]
    stp     x10, x11, [x7, #0x50]
    stp     x12, x13, [x7, #0x60]
    stp     x14, x15, [x7, #0x70]
    stp     x16, x17, [x7, #0x80]
    stp     x18, x19, [x7, #0x90]
    stp     x20, x21, [x7, #0xA0]
    stp     x22, x23, [x7, #0xB0]
    stp     x24, x25, [x7, #0xC0]
    stp     x26, x27, [x7, #0xD0]
    stp     x28, x29, [x7, #0xE0]
    ldp     x2, x3, [x1, #0x48]     // lr, sp
    stp     x2, x3, [x7, #CTX_LR]
    ldr     x2, [x1, #0x58]
    str     x2, [x7, #CTX_PC]
    ldr     w2, [x1, #0x60]
    str     w2, [x7, #CTX_PSTATE]
    ldr     w2, [x1, #0x6C]
    str     w2, [x7, #CTX_ESR]
    ldr     x2, [x1, #0x70]
    str     x2, [x7, #CTX_FAR]
    str     x0, [x7, #CTX_TYPE]
    add     x2, x7, #CTX_Q
    stp     q0, q1, [x2], #32
    stp     q2, q3, [x2], #32
    stp     q4, q5, [x2], #32
    stp     q6, q7, [x2], #32
    stp     q8, q9, [x2], #32
    stp     q10, q11, [x2], #32
    stp     q12, q13, [x2], #32
    stp     q14, q15, [x2], #32
    stp     q16, q17, [x2], #32
    stp     q18, q19, [x2], #32
    stp     q20, q21, [x2], #32
    stp     q22, q23, [x2], #32
    stp     q24, q25, [x2], #32
    stp     q26, q27, [x2], #32
    stp     q28, q29, [x2], #32
    stp     q30, q31, [x2], #32
    mrs     x3, fpcr
    str     x3, [x7, #CTX_FPCR]
    mrs     x3, fpsr
    str     x3, [x7, #CTX_FPSR]

    adrp    x3, guest_exception_trampoline
    add     x3, x3, #:lo12:guest_exception_trampoline
    str     x7, [x1, #0x00]
    str     x7, [x1, #0x50]
    str     x3, [x1, #0x58]
    mov     w0, wzr
    svc     0x28                    // svcReturnFromException

.Lresume:
    ldr     x7, [x1]                // x0 at the brk: the context
    add     x2, x7, #CTX_Q
    ldp     q0, q1, [x2], #32
    ldp     q2, q3, [x2], #32
    ldp     q4, q5, [x2], #32
    ldp     q6, q7, [x2], #32
    ldp     q8, q9, [x2], #32
    ldp     q10, q11, [x2], #32
    ldp     q12, q13, [x2], #32
    ldp     q14, q15, [x2], #32
    ldp     q16, q17, [x2], #32
    ldp     q18, q19, [x2], #32
    ldp     q20, q21, [x2], #32
    ldp     q22, q23, [x2], #32
    ldp     q24, q25, [x2], #32
    ldp     q26, q27, [x2], #32
    ldp     q28, q29, [x2], #32
    ldp     q30, q31, [x2], #32
    ldr     x3, [x7, #CTX_FPCR]
    msr     fpcr, x3
    ldr     x3, [x7, #CTX_FPSR]
    msr     fpsr, x3
    ldp     x2, x3, [x7, #0x00]
    stp     x2, x3, [x1, #0x00]
    ldp     x2, x3, [x7, #0x10]
    stp     x2, x3, [x1, #0x10]
    ldp     x2, x3, [x7, #0x20]
    stp     x2, x3, [x1, #0x20]
    ldp     x2, x3, [x7, #0x30]
    stp     x2, x3, [x1, #0x30]
    ldp     x2, x9, [x7, #0x40]
    str     x2, [x1, #0x40]
    ldp     x10, x11, [x7, #0x50]
    ldp     x12, x13, [x7, #0x60]
    ldp     x14, x15, [x7, #0x70]
    ldp     x16, x17, [x7, #0x80]
    ldp     x18, x19, [x7, #0x90]
    ldp     x20, x21, [x7, #0xA0]
    ldp     x22, x23, [x7, #0xB0]
    ldp     x24, x25, [x7, #0xC0]
    ldp     x26, x27, [x7, #0xD0]
    ldp     x28, x29, [x7, #0xE0]
    ldp     x2, x3, [x7, #CTX_LR]
    stp     x2, x3, [x1, #0x48]
    ldr     x2, [x7, #CTX_PC]
    str     x2, [x1, #0x58]
    ldr     w2, [x7, #CTX_PSTATE]
    str     w2, [x1, #0x60]
    mov     w0, wzr
    svc     0x28

.Lforeign:
.Lunhandled:
    mov     w0, #0xF801             // KERNELRESULT(UnhandledUserInterrupt)
    svc     0x28

.section .text.guest_exception_trampoline, "ax", %progbits
.global guest_exception_trampoline
.type guest_exception_trampoline, %function
.align 2
guest_exception_trampoline:
    // x0 and sp are both the context.
    mov     x29, xzr
    mov     x30, xzr
    bl      guest_exception
    mov     x0, sp
.global guest_exception_resume
guest_exception_resume:
    brk     #0xC0D

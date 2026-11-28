/* XinM_Kernel - ARM64 exception vectors */
.section .text.vectors, "ax"
.align 11
.global arm64_vectors
arm64_vectors:
    .macro ventry label
    .align 7
    b \label
    .endm
    ventry el1t_sync
    ventry el1t_irq
    ventry el1t_fiq
    ventry el1t_serr
    ventry el1h_sync
    ventry el1h_irq
    ventry el1h_fiq
    ventry el1h_serr
    ventry el0_sync
    ventry el0_irq
    ventry el0_fiq
    ventry el0_serr
    ventry el0_sync
    ventry el0_irq
    ventry el0_fiq
    ventry el0_serr

/* Save x0..x30, original SP, ELR, SPSR, ESR.  Frame is 288 bytes. */
.macro save_frame
    sub sp, sp, #288
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    add x9, sp, #288
    str x9, [sp, #248]
    mrs x9, elr_el1
    str x9, [sp, #256]
    mrs x9, spsr_el1
    str x9, [sp, #264]
    mrs x9, esr_el1
    str x9, [sp, #272]
.endm

.macro restore_frame
    ldr x9, [sp, #256]
    msr elr_el1, x9
    ldr x9, [sp, #264]
    msr spsr_el1, x9
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #288
    eret
.endm

el1t_sync:
el1h_sync:
el0_sync:
    save_frame
    mov x0, sp
    ldr x1, [sp, #272]
    mov x2, #0
    bl arm64_exception_dispatch
    restore_frame

el1t_irq:
el1h_irq:
el0_irq:
    save_frame
    mov x0, sp
    ldr x1, [sp, #272]
    mov x2, #1
    bl arm64_exception_dispatch
    restore_frame

el1t_fiq:
el1h_fiq:
el0_fiq:
el1t_serr:
el1h_serr:
el0_serr:
    save_frame
    mov x0, sp
    ldr x1, [sp, #272]
    mov x2, #2
    bl arm64_exception_dispatch
    restore_frame

/* XinM_Kernel - ARM64 EL1 -> high-half kernel jump */
.text
.global arm64_enter_kernel
arm64_enter_kernel:
    /* x0 = entry, x1 = stack top, x2 = bootinfo phys, x3 = ttbr0, x4 = ttbr1 */
    msr daifset, #0xf
    mov x19, x0
    mov x20, x1
    mov x21, x2
    mov x22, x3
    mov x23, x4

    /* MAIR: index 0 normal WB, index 1 device nGnRnE. */
    ldr x9, =0x00000000000000FF
    msr mair_el1, x9

    /* TCR: 48-bit split, 4K granule, inner-shareable WB, 40-bit PA. */
    ldr x9, =0x0000000235103510
    msr tcr_el1, x9

    /* Identity (TTBR0) and kernel/direct map (TTBR1). */
    msr ttbr0_el1, x22
    msr ttbr1_el1, x23
    isb

    /* Turn the MMU off before swapping translation tables. */
    mrs x9, sctlr_el1
    bic x9, x9, #1
    msr sctlr_el1, x9
    isb
    tlbi vmalle1
    dsb sy
    isb

    /* Re-enable MMU with the new tables. */
    mrs x9, sctlr_el1
    orr x9, x9, #1
    msr sctlr_el1, x9
    isb
    ic iallu
    dsb sy
    isb

    mov sp, x20
    mov x0, x21
    mov x1, x20
    br x19
1:  wfi
    b 1b

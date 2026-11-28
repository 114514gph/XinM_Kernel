/* XinM_Kernel - IA32 -> long mode promotion and x86_64 hand-off */
.text
.code32
.globl _ia32_enter_long_mode
_ia32_enter_long_mode:
    movl 4(%esp), %eax      /* pml4 physical */
    movl 8(%esp), %ebx      /* kernel entry offset from KERNEL64 */
    movl 12(%esp), %ebp     /* stack physical */
    movl 16(%esp), %esi     /* boot_info physical */
    cli
    lgdt gdt64_desc
    movl %eax, %edi         /* keep PML4 in EDI */
    /* Disable paging before installing PAE and the 4-level PML4. */
    movl %cr0, %eax
    andl $0x7FFFFFFF, %eax
    movl %eax, %cr0
    movl %cr4, %eax
    orl $0x20, %eax         /* PAE */
    movl %eax, %cr4
    movl %edi, %cr3
    movl $0xC0000080, %ecx  /* IA32_EFER */
    rdmsr
    orl $0x100, %eax        /* LME */
    wrmsr
    movl %cr0, %eax
    orl $0x80000001, %eax   /* PG | PE */
    movl %eax, %cr0
    ljmp $0x08, $long_entry

.code64
long_entry:
    /* Reload data segments with our 64-bit data descriptor. */
    .byte 0x66, 0xB8, 0x10, 0x00          /* mov $0x10,%ax */
    .byte 0x8E, 0xD8                      /* mov %ax,%ds */
    .byte 0x8E, 0xC0                      /* mov %ax,%es */
    .byte 0x8E, 0xD0                      /* mov %ax,%ss */
    /* RSP = DIRECT64 + stack physical */
    .byte 0x48, 0xBC                      /* movabs $DIRECT64,%rsp */
    .quad 0xFFFF800000000000
    .byte 0x48, 0x01, 0xEC                /* add %rbp,%rsp */
    /* RDI = boot_info physical */
    .byte 0x89, 0xF7                      /* mov %esi,%edi */
    /* RAX = KERNEL64 + entry offset */
    .byte 0x48, 0xB8                      /* movabs $KERNEL64,%rax */
    .quad 0xFFFFFFFF80000000
    .byte 0x48, 0x01, 0xD8                /* add %rbx,%rax */
    .byte 0xFF, 0xE0                      /* jmp *%rax */

.align 8
gdt64:
    .quad 0x0000000000000000
    .quad 0x00AF9A000000FFFF   /* 64-bit kernel code, L=1 */
    .quad 0x00CF92000000FFFF   /* flat kernel data */
gdt64_desc:
    .word 3 * 8 - 1
    .long gdt64

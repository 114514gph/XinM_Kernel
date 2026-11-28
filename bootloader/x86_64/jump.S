/* XinM_Kernel - x86_64 UEFI bootloader hand-off stub (COFF, MS x64 ABI) */
.text
.globl x86_64_switch_and_jump
x86_64_switch_and_jump:
    movq %rcx, %rax          /* pml4 */
    movq %rax, %cr3
    movq %r8, %rsp           /* kernel stack (direct-map VA) */
    movq %r9, %rdi           /* boot_info physical address */
    movq %rdx, %rax          /* kernel entry (higher-half VA) */
    xorq %rbp, %rbp
    jmp *%rax
1:  hlt
    jmp 1b

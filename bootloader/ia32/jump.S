/* XinM_Kernel - IA32 hand-off to the i686 kernel (cdecl) */
.text
.globl _ia32_boot_i686
_ia32_boot_i686:
    movl 4(%esp), %eax      /* page directory physical */
    movl 8(%esp), %ebx      /* kernel entry VA */
    movl 12(%esp), %ecx     /* stack top VA */
    movl 16(%esp), %esi     /* boot_info physical */
    movl %eax, %edi

    /* Disable paging before changing PAE/PSE and CR3. */
    movl %cr0, %eax
    andl $0x7FFFFFFF, %eax
    movl %eax, %cr0
    movl %cr4, %edx
    andl $0xFFFFFFDF, %edx  /* clear PAE */
    orl $0x10, %edx         /* set PSE for 4 MiB pages */
    movl %edx, %cr4
    movl %edi, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax   /* enable paging */
    movl %eax, %cr0

    movw $0x3F8, %dx
    movb $0x4A, %al
    outb %al, %dx

    movl %ecx, %edx
    movl %ecx, %esp
    jmp *%ebx

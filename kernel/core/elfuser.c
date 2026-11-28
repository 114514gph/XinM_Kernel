/*
 * XinM_Kernel - userland ELF loader
 */
#include "types.h"
#include "mm.h"
#include "sched.h"
#include "vfs.h"
#include "string.h"
#include "kprintf.h"
#include "arch.h"

#define PF_X 1
#define PF_W 2
#define PF_R 4

typedef struct {
    u8 e_ident[16];
    u16 e_type, e_machine;
    u32 e_version;
    u64 e_entry, e_phoff, e_shoff;
    u32 e_flags;
    u16 e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    u32 p_type, p_flags;
    u64 p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Elf64_Phdr;

#define PT_LOAD 1
#define EM_X86_64 62
#define EM_AARCH64 183
#define EM_386 3

#if defined(__x86_64__)
#define USER_STACK_TOP 0x00007FFFFFF000ULL
#define USER_ELF_MACHINE EM_X86_64
#elif defined(__i386__)
#define USER_STACK_TOP 0xAFFFE000U
#define USER_ELF_MACHINE EM_386
#elif defined(__aarch64__)
#define USER_STACK_TOP 0x00007FFFFFF000ULL
#define USER_ELF_MACHINE EM_AARCH64
#endif

typedef struct {
    u8 e_ident[16];
    u16 e_type, e_machine;
    u32 e_version, e_entry, e_phoff, e_shoff, e_flags;
    u16 e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Elf32_Ehdr;

typedef struct {
    u32 p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
} Elf32_Phdr;

#if defined(__i386__)
static int elf_load_user_image32(const void *image, size_t size, struct task **out_task)
{
    if (!image || size < sizeof(Elf32_Ehdr)) return -1;
    const u8 *base = (const u8 *)image;
    const Elf32_Ehdr *eh = (const Elf32_Ehdr *)base;
    if (!(eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' &&
          eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' && eh->e_ident[4] == 1))
        return -1;
    if (eh->e_machine != EM_386) return -1;
    if (!eh->e_phnum || eh->e_phentsize < sizeof(Elf32_Phdr)) return -1;
    if ((u64)eh->e_phoff + (u64)eh->e_phnum * eh->e_phentsize > size) return -1;

    u64 pd = vmm_new_address_space();
    if (!pd) return -1;
    u32 max_end = 0;
    for (u16 i = 0; i < eh->e_phnum; i++) {
        const Elf32_Phdr *ph = (const Elf32_Phdr *)(base + eh->e_phoff + (u64)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD || !ph->p_memsz) continue;
        if ((u64)ph->p_offset + ph->p_filesz > size) return -1;
        u32 start = ph->p_vaddr & ~(PAGE_SIZE - 1);
        u32 end = (ph->p_vaddr + ph->p_memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        for (u32 va = start; va < end; va += PAGE_SIZE) {
            u64 phys = pmm_alloc_pages_zeroed(1);
            if (!phys) return -1;
            if (vmm_map_page(pd, va, phys, PTE_PRESENT | PTE_WRITE | PTE_USER) < 0) return -1;
            u32 copy_start = va < ph->p_vaddr ? ph->p_vaddr : va;
            u32 copy_end = va + PAGE_SIZE;
            u32 file_end = ph->p_vaddr + ph->p_filesz;
            if (copy_end > file_end) copy_end = file_end;
            if (copy_start < copy_end) {
                u8 *dst = (u8 *)phys_to_virt(phys) + (copy_start - va);
                memcpy(dst, base + ph->p_offset + (copy_start - ph->p_vaddr),
                       (size_t)(copy_end - copy_start));
            }
        }
        if (end > max_end) max_end = end;
    }

    u32 stack_top = USER_STACK_TOP;
    u32 stack_base = stack_top - 16 * PAGE_SIZE;
    for (u32 va = stack_base; va < stack_top; va += PAGE_SIZE) {
        u64 phys = pmm_alloc_pages_zeroed(1);
        if (!phys) return -1;
        if (vmm_map_page(pd, va, phys, PTE_PRESENT | PTE_WRITE | PTE_USER) < 0)
            return -1;
    }

    struct task *t = task_create_user("init", pd, eh->e_entry, stack_top - 16, 4);
    if (!t) return -1;
    t->brk_start = max_end;
    t->brk_end = max_end;
    t->heap_top = max_end;
    if (out_task) *out_task = t;
    return 0;
}
#endif

#if defined(__i386__)
int elf_load_user_image(const void *image, size_t size, struct task **out_task)
{
    return elf_load_user_image32(image, size, out_task);
}
#else
int elf_load_user_image(const void *image, size_t size, struct task **out_task)
{
    if (!image || size < sizeof(Elf64_Ehdr)) return -1;
    const u8 *base = (const u8 *)image;
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)base;
    if (!(eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' &&
          eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' && eh->e_ident[4] == 2))
        return -1;
    if (eh->e_machine != USER_ELF_MACHINE) return -1;
    if (!eh->e_phnum || eh->e_phentsize < sizeof(Elf64_Phdr)) return -1;
    if (eh->e_phoff + (u64)eh->e_phnum * eh->e_phentsize > size) return -1;

    u64 cr3 = vmm_new_address_space();
    if (!cr3) return -1;

    u64 max_end = 0;
    for (u16 i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(base + eh->e_phoff + (u64)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD || !ph->p_memsz) continue;
        if (ph->p_offset + ph->p_filesz > size) return -1;
        u64 start = ALIGN_DOWN(ph->p_vaddr, PAGE_SIZE);
        u64 end = ALIGN_UP(ph->p_vaddr + ph->p_memsz, PAGE_SIZE);
        u64 flags = PTE_PRESENT | PTE_WRITE | PTE_USER;
        if (!(ph->p_flags & PF_X)) flags |= PTE_NX;

        for (u64 va = start; va < end; va += PAGE_SIZE) {
            u64 phys = pmm_alloc_pages_zeroed(1);
            if (!phys) return -1;
            if (vmm_map_page(cr3, va, phys, flags) < 0) return -1;

            u64 copy_start = va;
            u64 copy_end = va + PAGE_SIZE;
            if (copy_start < ph->p_vaddr) copy_start = ph->p_vaddr;
            u64 file_end = ph->p_vaddr + ph->p_filesz;
            if (copy_end > file_end) copy_end = file_end;
            if (copy_start < copy_end) {
                u8 *dst = (u8 *)phys_to_virt(phys) + (copy_start - va);
                u64 src_off = ph->p_offset + (copy_start - ph->p_vaddr);
                memcpy(dst, base + src_off, (size_t)(copy_end - copy_start));
            }
        }
        if (end > max_end) max_end = end;
    }

    /* User stack: 16 pages below a canonical top address. */
    u64 stack_top = USER_STACK_TOP;
    u64 stack_base = stack_top - 16 * PAGE_SIZE;
    for (u64 va = stack_base; va < stack_top; va += PAGE_SIZE) {
        u64 phys = pmm_alloc_pages_zeroed(1);
        if (!phys) return -1;
        if (vmm_map_page(cr3, va, phys,
                         PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX) < 0)
            return -1;
    }

    struct task *t = task_create_user("init", cr3, eh->e_entry, stack_top - 16, 4);
    if (!t) return -1;
    t->brk_start = max_end;
    t->brk_end = max_end;
    t->heap_top = max_end;
    if (out_task) *out_task = t;
    return 0;
}
#endif

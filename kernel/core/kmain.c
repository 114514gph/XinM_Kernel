/*
 * XinM_Kernel - early kernel entry
 */
#include "boot.h"
#include "syscall.h"
#include "console.h"
#include "bootlog.h"
#include "kprintf.h"
#include "mm.h"
#include "irq.h"
#include "arch.h"
#include "x86_setup.h"
#include "sched.h"
#include "timer.h"
#include "vfs.h"
#include "elfuser.h"
#include "block.h"
#include "pci.h"
#if defined(__x86_64__)
#include "net.h"
#endif
#include "fat32.h"
#include "exfat.h"
#include "fat12.h"
#if defined(__x86_64__) && defined(XINM_DESKTOP)
#include "desktop.h"
#endif

boot_info_t *g_boot_info;

static inline u64 splash_tsc(void)
{
    u32 lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

static void splash_hold(void)
{
    /* Keep the firmware splash on screen for roughly two seconds without
       relying on timer interrupts, which are not live yet at this point. */
    u64 start = splash_tsc();
    u64 cycles = 6000000000ULL; /* ~2 s at 3 GHz */
    while (splash_tsc() - start < cycles)
        __asm__ volatile ("pause");
}

static void worker_main(void *arg)
{
    const char *name = (const char *)arg;
    for (int i = 0; i < 8; i++)
        task_sleep_ms(300);
    kprintf("[sched] worker-%s completed after 8 ticks\n", name);
    task_exit(0);
}

void kmain_early(u64 bootinfo_phys)
{
    g_boot_info = (boot_info_t *)(uintptr_t)boot_phys_to_virt(bootinfo_phys);

    console_early_init(g_boot_info);

    console_write("\n");
    console_write("  __  ___             _  __                    \n");
    console_write("  \\ \\/ (_)_ __  _ __ | |/ /__ _ _ __ ___   ___ \n");
    console_write("   \\  /| | '_ \\| '_ \\| ' </ _` | '__/ _ \\ / __|\n");
    console_write("   /  \\| | | | | | | | . \\ (_| | | |  __/ \\__ \\\n");
    console_write("  /_/\\_\\_|_| |_|_| |_|_|\\_\\__,_|_|  \\___| |___/\n");
    console_write("\n");

    kprintf("XinM_Kernel %s (%s) - %s\n", VERSION_STRING, CODENAME_STRING, XINM_ARCH_STR);
    kprintf("Copyright (c) 2026 MengYou Studio. All rights reserved.\n\n");

    boot_stage("UEFI handoff and bootinfo validation");
    if (g_boot_info->magic != XINM_BOOT_MAGIC) {
        kpanic("bad boot magic %llx", (unsigned long long)g_boot_info->magic);
    }
    kprintf("[boot] magic ok, version %u, boot_info @ phys %llx\n",
            g_boot_info->version, (unsigned long long)bootinfo_phys);
    kprintf("[boot] kernel phys %llx virt %llx size %llu KiB\n",
            (unsigned long long)g_boot_info->kernel_phys,
            (unsigned long long)g_boot_info->kernel_virt,
            (unsigned long long)(g_boot_info->kernel_size / 1024));
    kprintf("[boot] memory map entries: %u\n", g_boot_info->memmap_count);
    kprintf("[boot] framebuffer: %ux%u pitch %u format %u\n",
            g_boot_info->fb_width, g_boot_info->fb_height,
            g_boot_info->fb_pitch, g_boot_info->fb_format);
    kprintf("[boot] ACPI RSDP: %llx\n", (unsigned long long)g_boot_info->rsdp_phys);
    kprintf("[boot] init ELF: phys %llx size %llu\n",
            (unsigned long long)g_boot_info->initrd_phys,
            (unsigned long long)g_boot_info->initrd_size);

    boot_stage("physical memory manager (PMM)");
    kprintf("\n[mm] initializing physical memory...\n");
    pmm_init(g_boot_info);
    pmm_init_finalize();
    boot_stage("virtual memory manager (VMM)");
    vmm_init();
    boot_stage("kernel slab heap");
    heap_init();

    void *ha = kmalloc(128);
    void *hb = kmalloc(8192);
    kprintf("[heap] test alloc 128=%p 8192=%p\n", ha, hb);
    kfree(ha); kfree(hb);

    u64 used = 0, freeb = 0;
    heap_stats(&used, &freeb);
    kprintf("[heap] used=%llu KiB total-free=%llu KiB\n",
            (unsigned long long)(used / 1024), (unsigned long long)(freeb / 1024));

    boot_stage("architecture setup: GDT/IDT/PIC/timer");
    kprintf("[init] arch...\n");
    arch_early_init(g_boot_info);
    syscall_init();
    boot_stage("scheduler core");
    kprintf("[init] sched...\n");
    sched_init();
    boot_stage("block layer");
    kprintf("[init] block/pci...\n");
    blk_init();
    boot_stage("PCI configuration enumeration");
    pci_init();
    boot_stage("virtio block device driver");
#if defined(__aarch64__)
    virtio_mmio_init();
#else
    virtio_blk_init();
#endif
    boot_stage("virtual filesystem (VFS)");
    kprintf("[init] vfs...\n");
    vfs_init();
    vfs_mkdir_path("/mnt");
    vfs_mkdir_path("/mnt/esp");
    vfs_mkdir_path("/mnt/data");
    boot_stage("mounting filesystems");
    if (blk_get("virtio1")) {
        if (exfat_mount(blk_get("virtio1"), "/mnt/data") != 0) {
            if (fat32_mount(blk_get("virtio1"), "/mnt/data") != 0)
                fat12_mount(blk_get("virtio1"), "/mnt/data");
        }
    }
    if (blk_get("virtio0"))
        fat32_mount(blk_get("virtio0"), "/mnt/esp");

    boot_stage("loading userland init ELF");
#if !defined(XINM_DESKTOP)
    /* Headless builds have no compositor to take over the scanout.  Keep
       the UEFI splash visible briefly, then hand it back to the text
       console so the shell is not left running behind an invisible screen. */
    if (g_boot_info->reserved & XINM_BOOT_FLAG_SPLASH) {
        splash_hold();
        console_set_graphics(0);
        console_clear();
        kprintf("[boot] splash handed off to text console\n");
    }
#endif
    struct task *init_task = NULL;
#if defined(__x86_64__) && defined(XINM_DESKTOP)
    if (desktop_start() == 0) {
        kprintf("[desktop] graphical desktop owns the framebuffer; userland shell skipped\n");
    } else
#endif
    if (g_boot_info->initrd_phys && g_boot_info->initrd_size) {
        int r = elf_load_user_image(phys_to_virt(g_boot_info->initrd_phys),
                                   (size_t)g_boot_info->initrd_size, &init_task);
        kprintf("[user] init ELF load %s, pid %llu\n",
                r == 0 ? "ok" : "FAILED",
                (unsigned long long)(init_task ? init_task->pid : 0));
    }


    boot_stage("creating kernel worker tasks");
#if defined(__x86_64__)
    struct task *netd = task_create_kernel("netd", net_task, NULL, 4);
    kprintf("[net] service task pid %llu\n", (unsigned long long)(netd ? netd->pid : 0));
#endif
    struct task *a = task_create_kernel("worker-a", worker_main, "A", 5);
    struct task *b = task_create_kernel("worker-b", worker_main, "B", 6);
    kprintf("[sched] created workers pid %llu/%llu, tasks=%llu\n",
            (unsigned long long)(a ? a->pid : 0),
            (unsigned long long)(b ? b->pid : 0),
            (unsigned long long)task_count());
    boot_stage("starting preemptive scheduler");
    boot_stage_summary();
    kprintf("[sched] starting preemptive scheduler...\n\n");

    sched_start();
}

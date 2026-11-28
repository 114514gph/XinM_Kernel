/*
 * XinM_Kernel - IA32 UEFI bootloader
 *
 * On a CPU with long mode it promotes the 32-bit firmware environment to
 * long mode and boots the x86_64 kernel.  Otherwise it boots the i686 kernel.
 */
#include "../include/loader.h"

#define KERNEL64_PATH L"\\EFI\\XinM\\xinm_x86_64.elf"
#define INIT64_PATH   L"\\EFI\\XinM\\init_x86_64.elf"
#define KERNEL32_PATH L"\\EFI\\XinM\\xinm_i686.elf"
#define INIT32_PATH   L"\\EFI\\XinM\\init_i686.elf"

#define DIRECT64 0xFFFF800000000000ULL
#define KERNEL64 0xFFFFFFFF80000000ULL
#define DIRECT32 0xE0000000U

static EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;

EFI_STATUS ia32_setup_x64_pages(elf_image_t *kernel, UINT64 fb_base,
                                UINT64 *fb_virt, UINT64 *pml4_out);
EFI_STATUS ia32_setup_i686_pages(elf_image_t *kernel, UINT64 fb_base,
                                 UINT64 fb_size, UINT64 *fb_virt, UINT64 *pd_out);
void ia32_enter_long_mode(UINT32 pml4, UINT32 entry_off, UINT32 stack_phys, UINT32 bi_phys);
void ia32_boot_i686(UINT32 pd, UINT32 entry, UINT32 stack_top, UINT32 bi_phys);

static EFI_STATUS get_framebuffer(EFI_SYSTEM_TABLE *st, boot_info_t *bi)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = 0;
    EFI_STATUS s = st->BootServices->LocateProtocol(&gop_guid, 0, (void **)&gop);
    if (EFI_ERROR(s) || !gop || !gop->Mode || !gop->Mode->Info)
        return EFI_NOT_FOUND;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
    if (info->PixelFormat == PixelBltOnly) return EFI_UNSUPPORTED;
    bi->fb_phys = gop->Mode->FrameBufferBase;
    bi->fb_width = info->HorizontalResolution;
    bi->fb_height = info->VerticalResolution;
    bi->fb_pitch = info->PixelsPerScanLine * 4;
    bi->fb_bpp = 32;
    switch (info->PixelFormat) {
    case PixelRedGreenBlueReserved8BitPerColor: bi->fb_format = XINM_FB_RGBX8; break;
    case PixelBlueGreenRedReserved8BitPerColor: bi->fb_format = XINM_FB_BGRX8; break;
    case PixelBitMask: bi->fb_format = XINM_FB_BITMASK; break;
    default: bi->fb_format = XINM_FB_RGBX8; break;
    }
    return EFI_SUCCESS;
}

static int cpu_has_long_mode(void)
{
    UINT32 eax, ebx, ecx, edx;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000));
    if (eax < 0x80000001) return 0;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001));
    return (edx >> 29) & 1;
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st)
{
    EFI_STATUS s;
    EFI_FILE_PROTOCOL *root = 0;
    elf_image_t kernel;
    void *init_buf = 0;
    UINTN init_size = 0;
    EFI_PHYSICAL_ADDRESS init_phys = 0;
    EFI_PHYSICAL_ADDRESS stack_phys = 0;
    boot_info_t *bi = 0;
    void *raw_map = 0;
    xinm_mem_desc_t *desc = 0;
    UINT32 desc_count = 0;
    UINTN map_key = 0;
    UINT64 fb_virt = 0, pml4 = 0, pd = 0;
    int is64;

    loader_init(st);
    st->ConOut->SetAttribute(st->ConOut, 0x0F);
    loader_stage("UEFI loader initialized");
    loader_print("\r\nXinM Bootloader v1.0 (IA32 UEFI, self-developed)\r\n");
    loader_print("Copyright (c) 2026 MengYou Studio\r\n");

    is64 = cpu_has_long_mode();
    loader_print(is64 ? "CPU has long mode: promoting to x86_64 kernel\r\n"
                      : "CPU is 32-bit only: booting i686 kernel\r\n");

    loader_stage("opening boot volume");
    s = loader_open_root(st, image, &root);
    if (EFI_ERROR(s)) loader_panic("cannot open boot volume");

    loader_memzero(&kernel, sizeof(kernel));
    loader_stage("loading kernel ELF");
    s = elf_load(root, is64 ? KERNEL64_PATH : KERNEL32_PATH, is64, &kernel);
    if (EFI_ERROR(s)) loader_panic("cannot load XinM kernel ELF");
    loader_print("Kernel phys ");
    loader_print_hex(kernel.pbase);
    loader_print(", virt ");
    loader_print_hex(kernel.vbase);
    loader_print(", entry ");
    loader_print_hex(kernel.entry);
    loader_print("\r\n");

    loader_stage("loading userland init ELF");
    s = loader_read_file(root, is64 ? INIT64_PATH : INIT32_PATH,
                         &init_buf, &init_size, &init_phys);
    if (EFI_ERROR(s)) {
        loader_print("init ELF not found, booting without userland\r\n");
        init_buf = 0; init_size = 0; init_phys = 0;
    }

    loader_stage("allocating kernel stack");
    s = loader_alloc_pages(16, &stack_phys);
    if (EFI_ERROR(s)) loader_panic("cannot allocate kernel stack");

    loader_stage("preparing bootinfo");
    s = loader_alloc_pool(sizeof(boot_info_t), (void **)&bi);
    if (EFI_ERROR(s)) loader_panic("cannot allocate boot info");
    loader_memzero(bi, sizeof(boot_info_t));

    bi->magic = XINM_BOOT_MAGIC;
    bi->version = XINM_BOOT_VERSION;
    bi->size = sizeof(boot_info_t);
    bi->arch = is64 ? XINM_ARCH_X86_64 : XINM_ARCH_I686;
    bi->kernel_phys = kernel.pbase;
    bi->kernel_virt = kernel.vbase;
    bi->kernel_size = kernel.image_size;
    bi->kernel_entry = kernel.entry;
    bi->initrd_phys = init_phys;
    bi->initrd_size = init_size;
    bi->rsdp_phys = loader_get_rsdp(st);
    bi->uart_phys = 0x3F8;
    bi->uart_type = 1;
    bi->uart_irq = 4;
    bi->load_base = kernel.pbase;

    s = get_framebuffer(st, bi);
    if (EFI_ERROR(s)) {
        bi->fb_phys = 0; bi->fb_width = 0; bi->fb_height = 0;
        loader_print("No linear framebuffer; serial console only\r\n");
    }

    if (is64) {
        loader_stage("building x86_64 page tables");
        s = ia32_setup_x64_pages(&kernel, bi->fb_phys, &fb_virt, &pml4);
        if (EFI_ERROR(s)) loader_panic("cannot build 64-bit page tables");
        bi->fb_virt = fb_virt;
        bi->stack_top = DIRECT64 + stack_phys + 16 * 4096;
    } else {
        loader_stage("building i686 page tables");
        UINT64 fb_size = (UINT64)bi->fb_pitch * bi->fb_height;
        s = ia32_setup_i686_pages(&kernel, bi->fb_phys, fb_size, &fb_virt, &pd);
        if (EFI_ERROR(s)) loader_panic("cannot build 32-bit page tables");
        bi->fb_virt = fb_virt;
        bi->stack_top = DIRECT32 + stack_phys + 16 * 4096;
    }

    s = loader_alloc_pool(256 * 1024, &raw_map);
    if (EFI_ERROR(s)) loader_panic("cannot allocate raw memory map");
    s = loader_alloc_pool(256 * 1024, (void **)&desc);
    if (EFI_ERROR(s)) loader_panic("cannot allocate converted memory map");

    loader_stage("capturing final UEFI memory map");
    loader_print("Handing control to XinM_Kernel...\r\n");
    s = loader_make_memmap_ex(st, raw_map, 256 * 1024, desc, &desc_count, &map_key);
    if (EFI_ERROR(s)) loader_panic("GetMemoryMap failed");
    bi->memmap_phys = (UINT64)(UINTN)desc;
    bi->memmap_count = desc_count;
    bi->memmap_desc_size = sizeof(xinm_mem_desc_t);

    for (int attempt = 0; attempt < 8; attempt++) {
        s = st->BootServices->ExitBootServices(image, map_key);
        if (!EFI_ERROR(s)) break;
        s = loader_make_memmap_ex(st, raw_map, 256 * 1024, desc, &desc_count, &map_key);
        if (EFI_ERROR(s)) loader_panic("GetMemoryMap retry failed");
        bi->memmap_count = desc_count;
    }
    if (EFI_ERROR(s)) loader_panic("ExitBootServices failed");

    loader_stage("entering kernel");
    if (is64)
        ia32_enter_long_mode((UINT32)pml4, (UINT32)(kernel.entry - KERNEL64),
                             (UINT32)(stack_phys + 16 * 4096), (UINT32)(UINTN)bi);
    else
        ia32_boot_i686((UINT32)pd, (UINT32)kernel.entry,
                       (UINT32)bi->stack_top, (UINT32)(UINTN)bi);

    return EFI_SUCCESS;
}

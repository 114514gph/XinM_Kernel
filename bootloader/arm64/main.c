/*
 * XinM_Kernel - ARM64 UEFI bootloader (self-developed)
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "../include/loader.h"

#define KERNEL_PATH L"\\EFI\\XinM\\xinm_arm64.elf"
#define INIT_PATH   L"\\EFI\\XinM\\init_arm64.elf"

#define DIRECT64 0xFFFF800000000000ULL
#define KERNEL64 0xFFFF000000000000ULL

static EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;

EFI_STATUS arm64_setup_pages(elf_image_t *kernel, UINT64 fb_base,
                             UINT64 *fb_virt, UINT64 *ttbr0_out,
                             UINT64 *ttbr1_out);
void arm64_enter_kernel(UINT64 entry, UINT64 stack_top, UINT64 bootinfo_phys,
                        UINT64 ttbr0, UINT64 ttbr1);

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
    UINT64 fb_virt = 0, ttbr0 = 0, ttbr1 = 0;

    loader_init(st);
    st->ConOut->SetAttribute(st->ConOut, 0x0F);
    loader_stage("UEFI loader initialized");
    loader_print("\r\nXinM Bootloader v1.0 (ARM64 UEFI, self-developed)\r\n");
    loader_print("Copyright (c) 2026 MengYou Studio\r\n");

    loader_stage("opening boot volume");
    s = loader_open_root(st, image, &root);
    if (EFI_ERROR(s)) loader_panic("cannot open boot volume");

    loader_memzero(&kernel, sizeof(kernel));
    loader_stage("loading kernel ELF");
    s = elf_load(root, KERNEL_PATH, 1, &kernel);
    if (EFI_ERROR(s)) loader_panic("cannot load XinM ARM64 kernel ELF");
    loader_print("Kernel phys ");
    loader_print_hex(kernel.pbase);
    loader_print(", virt ");
    loader_print_hex(kernel.vbase);
    loader_print(", entry ");
    loader_print_hex(kernel.entry);
    loader_print("\r\n");

    loader_stage("loading userland init ELF");
    s = loader_read_file(root, INIT_PATH, &init_buf, &init_size, &init_phys);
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
    bi->arch = XINM_ARCH_ARM64;
    bi->cpu_count_hint = 1;
    bi->kernel_phys = kernel.pbase;
    bi->kernel_virt = kernel.vbase;
    bi->kernel_size = kernel.image_size;
    bi->kernel_entry = kernel.entry;
    bi->initrd_phys = init_phys;
    bi->initrd_size = init_size;
    bi->rsdp_phys = loader_get_rsdp(st);
    bi->uart_phys = 0x09000000;
    bi->uart_type = 2;
    bi->uart_irq = 33;
    bi->load_base = kernel.pbase;

    s = get_framebuffer(st, bi);
    if (EFI_ERROR(s)) {
        bi->fb_phys = 0; bi->fb_width = 0; bi->fb_height = 0;
        loader_print("No linear framebuffer; serial console only\r\n");
    }

    loader_stage("building ARM64 page tables");
    s = arm64_setup_pages(&kernel, bi->fb_phys, &fb_virt, &ttbr0, &ttbr1);
    if (EFI_ERROR(s)) loader_panic("cannot build ARM64 page tables");
    bi->fb_virt = fb_virt;
    bi->stack_top = DIRECT64 + stack_phys + 16 * 4096;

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
    arm64_enter_kernel(kernel.entry, bi->stack_top, (UINT64)(UINTN)bi,
                       ttbr0, ttbr1);
    return EFI_SUCCESS;
}

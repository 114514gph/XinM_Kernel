/*
 * XinM_Kernel - bootloader common utilities
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "../include/loader.h"

static EFI_SYSTEM_TABLE *g_st;
static EFI_FILE_PROTOCOL  *g_root;
static int g_conout_enabled = 1;
static void (*g_serial_hook)(const char *s);

void loader_memzero(void *p, UINTN n)
{
    UINT8 *d = (UINT8 *)p;
    while (n--) *d++ = 0;
}

void loader_memcpy(void *dst, const void *src, UINTN n)
{
    UINT8 *d = (UINT8 *)dst;
    const UINT8 *s = (const UINT8 *)src;
    while (n--) *d++ = *s++;
}

int loader_memcmp(const void *a, const void *b, UINTN n)
{
    const UINT8 *x = (const UINT8 *)a;
    const UINT8 *y = (const UINT8 *)b;
    while (n--) {
        if (*x != *y) return (int)*x - (int)*y;
        x++; y++;
    }
    return 0;
}

/* Compiler runtime helpers (freestanding COFF builds may emit these). */
void *memset(void *p, int c, unsigned long n)
{
    unsigned char *d = (unsigned char *)p;
    while (n--) *d++ = (unsigned char)c;
    return p;
}

void *memcpy(void *dst, const void *src, unsigned long n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}

int memcmp(const void *a, const void *b, unsigned long n)
{
    return loader_memcmp(a, b, n);
}

void loader_init(EFI_SYSTEM_TABLE *st)
{
    g_st = st;
}

EFI_SYSTEM_TABLE *loader_st(void)
{
    return g_st;
}

static void out_w(const CHAR16 *s)
{
    if (g_conout_enabled && g_st && g_st->ConOut && s)
        g_st->ConOut->OutputString(g_st->ConOut, (CHAR16 *)s);
}

void loader_console_enable(int on)
{
    g_conout_enabled = on != 0;
}

void loader_set_serial_hook(void (*fn)(const char *s))
{
    g_serial_hook = fn;
}

void loader_print_w(const CHAR16 *s)
{
    out_w(s);
}

void loader_print(const char *s)
{
    const char *msg = s;
    CHAR16 buf[256];
    int i = 0;
    while (*s) {
        buf[i++] = (CHAR16)*s++;
        if (i == 255) { buf[i] = 0; out_w(buf); i = 0; }
    }
    buf[i] = 0;
    out_w(buf);
    if (g_serial_hook) g_serial_hook(msg);
}

void loader_print_hex(UINT64 v)
{
    char buf[19];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int nib = (int)((v >> (60 - i * 4)) & 0xF);
        buf[2 + i] = (char)(nib < 10 ? '0' + nib : 'a' + nib - 10);
    }
    buf[18] = 0;
    loader_print(buf);
}

void loader_print_dec(UINT64 v)
{
    char buf[16];
    int i = 15;
    buf[i] = 0;
    UINT32 n = (UINT32)v;
    if (n == 0) { loader_print("0"); return; }
    while (n && i > 0) {
        buf[--i] = (char)('0' + (n % 10));
        n /= 10;
    }
    loader_print(&buf[i]);
}

static unsigned g_loader_stage;

__attribute__((weak)) void boot_splash_progress(unsigned stage, unsigned total)
{
    (void)stage; (void)total;
}

void loader_stage(const char *name)
{
    char buf[16];
    unsigned n = ++g_loader_stage;
    boot_splash_progress(n, 8); /* eight loader stages, bar reaches 100% at handoff */
    buf[0] = '['; buf[1] = 'b'; buf[2] = 'o'; buf[3] = 'o'; buf[4] = 't'; buf[5] = ' ';
    int i = 6;
    if (n >= 10) buf[i++] = (char)('0' + (n / 10) % 10);
    buf[i++] = (char)('0' + n % 10);
    buf[i++] = ']';
    buf[i++] = ' ';
    buf[i] = 0;
    loader_print(buf);
    loader_print(name);
    loader_print("\r\n");
}

void loader_panic(const char *msg)
{
    loader_print("\r\n[XinM Bootloader] PANIC: ");
    loader_print(msg);
    loader_print("\r\nSystem halted.\r\n");
    for (;;) {
        if (g_st && g_st->BootServices)
            g_st->BootServices->Stall(1000000);
    }
}

UINTN loader_page_align(UINTN v)
{
    return (v + EFI_PAGE_MASK) & ~((UINTN)EFI_PAGE_MASK);
}

EFI_STATUS loader_alloc_pages(UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    EFI_STATUS s = g_st->BootServices->AllocatePages(AllocateAnyPages, 2 /* EfiLoaderData */, pages, addr);
    return s;
}

EFI_STATUS loader_alloc_pool(UINTN size, void **buf)
{
    return g_st->BootServices->AllocatePool(2 /* EfiLoaderData */, size, buf);
}

void loader_free_pool(void *buf)
{
    if (buf) g_st->BootServices->FreePool(buf);
}

EFI_STATUS loader_open_root(EFI_SYSTEM_TABLE *st, EFI_HANDLE image, EFI_FILE_PROTOCOL **root)
{
    static EFI_GUID li_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    static EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL *li = 0;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0;
    EFI_STATUS s;

    s = st->BootServices->HandleProtocol(image, &li_guid, (void **)&li);
    if (EFI_ERROR(s) || !li) return EFI_NOT_FOUND;

    s = st->BootServices->HandleProtocol(li->DeviceHandle, &fs_guid, (void **)&fs);
    if (EFI_ERROR(s) || !fs) {
        /* Fall back to the firmware's own device handle for the image. */
        s = st->BootServices->HandleProtocol(li->DeviceHandle, &fs_guid, (void **)&fs);
        if (EFI_ERROR(s) || !fs) return EFI_NOT_FOUND;
    }
    s = fs->OpenVolume(fs, root);
    if (EFI_ERROR(s)) return s;
    g_root = *root;
    return EFI_SUCCESS;
}

EFI_STATUS loader_read_file(EFI_FILE_PROTOCOL *root, const CHAR16 *path,
                            void **buffer, UINTN *size, EFI_PHYSICAL_ADDRESS *phys)
{
    static EFI_GUID info_guid = EFI_FILE_INFO_GUID;
    EFI_FILE_PROTOCOL *f = 0;
    EFI_STATUS s;
    UINTN info_sz = 512;
    UINT8 info_buf[512];
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)info_buf;
    UINTN read_sz;

    s = root->Open(root, &f, (CHAR16 *)path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(s) || !f) return s;

    loader_memzero(info_buf, sizeof(info_buf));
    s = f->GetInfo(f, &info_guid, &info_sz, info_buf);
    if (EFI_ERROR(s)) {
        f->Close(f);
        return s;
    }

    UINTN n = (UINTN)info->FileSize;
    void *buf = 0;
    s = loader_alloc_pool(n ? n : 1, &buf);
    if (EFI_ERROR(s)) {
        f->Close(f);
        return s;
    }
    read_sz = n;
    s = f->Read(f, &read_sz, buf);
    f->Close(f);
    if (EFI_ERROR(s) || read_sz != n) {
        loader_free_pool(buf);
        return EFI_ERROR(s) ? s : EFI_LOAD_ERROR;
    }
    *buffer = buf;
    *size = n;
    if (phys) *phys = (EFI_PHYSICAL_ADDRESS)(UINTN)buf; /* identity mapped by UEFI */
    return EFI_SUCCESS;
}

EFI_STATUS loader_make_memmap_ex(EFI_SYSTEM_TABLE *st, void *raw_buf,
                                 UINTN raw_size, xinm_mem_desc_t *desc_buf,
                                 UINT32 *count, UINTN *map_key)
{
    UINTN size = raw_size;
    UINTN key = 0, dsz = 0;
    UINT32 ver = 0;
    EFI_STATUS s = st->BootServices->GetMemoryMap(&size, (EFI_MEMORY_DESCRIPTOR *)raw_buf,
                                                  &key, &dsz, &ver);
    if (s == EFI_BUFFER_TOO_SMALL) return EFI_BUFFER_TOO_SMALL;
    if (EFI_ERROR(s)) return s;
    if (dsz < sizeof(EFI_MEMORY_DESCRIPTOR)) return EFI_LOAD_ERROR;

    UINT32 n = (UINT32)(size / dsz);
    UINT8 *p = (UINT8 *)raw_buf;
    for (UINT32 i = 0; i < n; i++) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)(p + i * dsz);
        desc_buf[i].base = d->PhysicalStart;
        desc_buf[i].length = d->NumberOfPages * EFI_PAGE_SIZE;
        desc_buf[i].type = d->Type;
        desc_buf[i].attribute = (UINT32)d->Attribute;
    }
    *count = n;
    *map_key = key;
    return EFI_SUCCESS;
}

UINT64 loader_get_rsdp(EFI_SYSTEM_TABLE *st)
{
    static EFI_GUID acpi20 = ACPI_20_TABLE_GUID;
    static EFI_GUID acpi10 = ACPI_10_TABLE_GUID;
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        if (!loader_memcmp(&st->ConfigurationTable[i].VendorGuid, &acpi20, sizeof(EFI_GUID)))
            return (UINT64)(UINTN)st->ConfigurationTable[i].VendorTable;
    }
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        if (!loader_memcmp(&st->ConfigurationTable[i].VendorGuid, &acpi10, sizeof(EFI_GUID)))
            return (UINT64)(UINTN)st->ConfigurationTable[i].VendorTable;
    }
    return 0;
}

/* ---- ELF loader (both ELF32 and ELF64) ---- */
typedef struct {
    UINT8  e_ident[16];
    UINT16 e_type;
    UINT16 e_machine;
    UINT32 e_version;
    UINT64 e_entry;
    UINT64 e_phoff;
    UINT64 e_shoff;
    UINT32 e_flags;
    UINT16 e_ehsize;
    UINT16 e_phentsize;
    UINT16 e_phnum;
    UINT16 e_shentsize;
    UINT16 e_shnum;
    UINT16 e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    UINT32 p_type;
    UINT32 p_flags;
    UINT64 p_offset;
    UINT64 p_vaddr;
    UINT64 p_paddr;
    UINT64 p_filesz;
    UINT64 p_memsz;
    UINT64 p_align;
} Elf64_Phdr;

typedef struct {
    UINT8  e_ident[16];
    UINT16 e_type;
    UINT16 e_machine;
    UINT32 e_version;
    UINT32 e_entry;
    UINT32 e_phoff;
    UINT32 e_shoff;
    UINT32 e_flags;
    UINT16 e_ehsize;
    UINT16 e_phentsize;
    UINT16 e_phnum;
    UINT16 e_shentsize;
    UINT16 e_shnum;
    UINT16 e_shstrndx;
} Elf32_Ehdr;

typedef struct {
    UINT32 p_type;
    UINT32 p_offset;
    UINT32 p_vaddr;
    UINT32 p_paddr;
    UINT32 p_filesz;
    UINT32 p_memsz;
    UINT32 p_flags;
    UINT32 p_align;
} Elf32_Phdr;

#define PT_LOAD 1

EFI_STATUS elf_load(EFI_FILE_PROTOCOL *root, const CHAR16 *path, int is_64,
                    elf_image_t *out)
{
    void *file = 0;
    UINTN file_size = 0;
    EFI_STATUS s = loader_read_file(root, path, &file, &file_size, 0);
    if (EFI_ERROR(s)) return s;

    UINT8 *fb = (UINT8 *)file;
    int elf64 = 0;
    if (file_size >= 4 && fb[0] == 0x7F && fb[1] == 'E' && fb[2] == 'L' && fb[3] == 'F') {
        elf64 = (fb[4] == 2);
    } else {
        loader_free_pool(file);
        return EFI_LOAD_ERROR;
    }
    if ((is_64 && !elf64) || (!is_64 && elf64)) {
        loader_free_pool(file);
        return EFI_LOAD_ERROR;
    }

    UINT64 entry = 0, phoff = 0, vbase = ~0ULL, vend = 0;
    UINT16 phnum = 0, phentsize = 0;

    if (elf64) {
        Elf64_Ehdr *eh = (Elf64_Ehdr *)fb;
        entry = eh->e_entry; phoff = eh->e_phoff;
        phnum = eh->e_phnum; phentsize = eh->e_phentsize;
    } else {
        Elf32_Ehdr *eh = (Elf32_Ehdr *)fb;
        entry = eh->e_entry; phoff = eh->e_phoff;
        phnum = eh->e_phnum; phentsize = eh->e_phentsize;
    }
    if (!phnum || !phentsize || phoff + (UINT64)phnum * phentsize > file_size) {
        loader_free_pool(file);
        return EFI_LOAD_ERROR;
    }

    for (UINT16 i = 0; i < phnum; i++) {
        UINT32 type; UINT64 vaddr, memsz;
        if (elf64) {
            Elf64_Phdr *ph = (Elf64_Phdr *)(fb + phoff + (UINT64)i * phentsize);
            type = ph->p_type; vaddr = ph->p_vaddr; memsz = ph->p_memsz;
        } else {
            Elf32_Phdr *ph = (Elf32_Phdr *)(fb + phoff + (UINT64)i * phentsize);
            type = ph->p_type; vaddr = ph->p_vaddr; memsz = ph->p_memsz;
        }
        if (type != PT_LOAD) continue;
        if (vaddr < vbase) vbase = vaddr;
        if (vaddr + memsz > vend) vend = vaddr + memsz;
    }
    if (vbase == ~0ULL || vend <= vbase) {
        loader_free_pool(file);
        return EFI_LOAD_ERROR;
    }

    UINT64 image_size = vend - vbase;
    UINTN pages = (UINTN)((image_size + EFI_PAGE_MASK) / EFI_PAGE_SIZE);
    UINTN alloc_pages = pages + 1024; /* enough slack to align to 4 MiB */
    EFI_PHYSICAL_ADDRESS raw = 0;
    s = loader_alloc_pages(alloc_pages, &raw);
    if (EFI_ERROR(s)) { loader_free_pool(file); return s; }

    EFI_PHYSICAL_ADDRESS pbase = (raw + 0x3FFFFFULL) & ~0x3FFFFFULL;
    loader_memzero((void *)(UINTN)pbase, (UINTN)image_size);

    for (UINT16 i = 0; i < phnum; i++) {
        UINT32 type; UINT64 off, vaddr, filesz, memsz;
        if (elf64) {
            Elf64_Phdr *ph = (Elf64_Phdr *)(fb + phoff + (UINT64)i * phentsize);
            type = ph->p_type; off = ph->p_offset; vaddr = ph->p_vaddr;
            filesz = ph->p_filesz; memsz = ph->p_memsz;
        } else {
            Elf32_Phdr *ph = (Elf32_Phdr *)(fb + phoff + (UINT64)i * phentsize);
            type = ph->p_type; off = ph->p_offset; vaddr = ph->p_vaddr;
            filesz = ph->p_filesz; memsz = ph->p_memsz;
        }
        if (type != PT_LOAD) continue;
        if (off + filesz > file_size || filesz > memsz) {
            loader_free_pool(file);
            return EFI_LOAD_ERROR;
        }
        UINT8 *dst = (UINT8 *)(UINTN)(pbase + (vaddr - vbase));
        if (filesz) loader_memcpy(dst, fb + off, (UINTN)filesz);
        if (memsz > filesz) loader_memzero(dst + filesz, (UINTN)(memsz - filesz));
    }

    out->entry = entry;
    out->vbase = vbase;
    out->pbase = pbase;
    out->image_size = image_size;
    out->phdr_off = phoff;
    out->phnum = phnum;
    out->phentsize = phentsize;

    loader_free_pool(file);
    return EFI_SUCCESS;
}

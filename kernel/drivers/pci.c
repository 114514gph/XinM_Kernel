/*
 * XinM_Kernel - PCI enumeration (legacy 0xCF8/0xCFC configuration space)
 */
#include "pci.h"
#include "io.h"
#include "kprintf.h"
#include "string.h"
#include "mm.h"

#define PCI_MAX_DEVICES 64
static struct pci_device devices[PCI_MAX_DEVICES];
static u32 device_count;

u32 pci_read32(u8 bus, u8 slot, u8 func, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

u16 pci_read16(u8 bus, u8 slot, u8 func, u8 off)
{
    u32 v = pci_read32(bus, slot, func, off & 0xFC);
    return (u16)((v >> ((off & 2) * 8)) & 0xFFFF);
}

u8 pci_read8(u8 bus, u8 slot, u8 func, u8 off)
{
    u32 v = pci_read32(bus, slot, func, off & 0xFC);
    return (u8)((v >> ((off & 3) * 8)) & 0xFF);
}

void pci_write32(u8 bus, u8 slot, u8 func, u8 off, u32 v)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFC);
    outl(0xCF8, addr);
    outl(0xCFC, v);
}

static u32 bar_size(struct pci_device *d, int bar)
{
    u32 orig = pci_read32(d->bus, d->slot, d->func, (u8)(0x10 + bar * 4));
    if (orig == 0) return 0;
    pci_write32(d->bus, d->slot, d->func, (u8)(0x10 + bar * 4), 0xFFFFFFFF);
    u32 mask = pci_read32(d->bus, d->slot, d->func, (u8)(0x10 + bar * 4));
    pci_write32(d->bus, d->slot, d->func, (u8)(0x10 + bar * 4), orig);
    if (!mask) return 0;
    if (orig & 1) mask &= ~3u;
    else mask &= ~0xFu;
    return ~mask + 1;
}

u32 pci_bar_size(struct pci_device *d, int bar) { return bar_size(d, bar); }

static void scan_bus(u8 bus);

static void add_device(u8 bus, u8 slot, u8 func)
{
    if (device_count >= PCI_MAX_DEVICES) return;
    struct pci_device *d = &devices[device_count];
    memset(d, 0, sizeof(*d));
    d->bus = bus; d->slot = slot; d->func = func;
    d->vendor = pci_read16(bus, slot, func, 0x00);
    d->device = pci_read16(bus, slot, func, 0x02);
    d->revision = pci_read8(bus, slot, func, 0x08);
    d->prog_if = pci_read8(bus, slot, func, 0x09);
    d->subclass = pci_read8(bus, slot, func, 0x0A);
    d->class_code = pci_read8(bus, slot, func, 0x0B);
    d->header_type = pci_read8(bus, slot, func, 0x0E);
    d->irq = pci_read8(bus, slot, func, 0x3C);
    for (int i = 0; i < 6; i++) {
        u32 v = pci_read32(bus, slot, func, (u8)(0x10 + i * 4));
        d->bar[i] = v;
        d->bar_is_io[i] = (u8)(v & 1);
        d->bar_size[i] = bar_size(d, i);
    }
    device_count++;
}

static void scan_function(u8 bus, u8 slot, u8 func)
{
    u16 vendor = pci_read16(bus, slot, func, 0x00);
    if (vendor == 0xFFFF || vendor == 0) return;
    add_device(bus, slot, func);
    u8 ht = pci_read8(bus, slot, func, 0x0E) & 0x7F;
    if (ht == 0x01) { /* PCI-to-PCI bridge */
        u8 secondary = pci_read8(bus, slot, func, 0x19);
        if (secondary && secondary != bus) scan_bus(secondary);
    }
}

static void scan_bus(u8 bus)
{
    for (u8 slot = 0; slot < 32; slot++) {
        u16 vendor = pci_read16(bus, slot, 0, 0x00);
        if (vendor == 0xFFFF) continue;
        u8 ht = pci_read8(bus, slot, 0, 0x0E);
        if (ht & 0x80) {
            for (u8 f = 0; f < 8; f++) scan_function(bus, slot, f);
        } else {
            scan_function(bus, slot, 0);
        }
    }
}

void pci_init(void)
{
    device_count = 0;
    scan_bus(0);
    kprintf("[pci] enumerated %u functions\n", device_count);
}

struct pci_device *pci_find(u16 vendor, u16 device)
{
    for (u32 i = 0; i < device_count; i++)
        if (devices[i].vendor == vendor && devices[i].device == device)
            return &devices[i];
    return NULL;
}

u32 pci_device_count(void) { return device_count; }

struct pci_device *pci_device_at(u32 index)
{
    return index < device_count ? &devices[index] : NULL;
}

struct pci_device *pci_find_class(u8 class_code, u8 subclass)
{
    for (u32 i = 0; i < device_count; i++)
        if (devices[i].class_code == class_code && devices[i].subclass == subclass)
            return &devices[i];
    return NULL;
}

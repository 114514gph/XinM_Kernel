/* XinM_Kernel - PCI configuration space */
#ifndef XINM_PCI_H
#define XINM_PCI_H

#include "types.h"

struct pci_device {
    u8 bus, slot, func;
    u16 vendor, device;
    u8 class_code, subclass, prog_if, revision;
    u8 header_type;
    u32 bar[6];
    u32 bar_size[6];
    u8 bar_is_io[6];
    u8 irq;
};

void pci_init(void);
u32  pci_read32(u8 bus, u8 slot, u8 func, u8 off);
u16  pci_read16(u8 bus, u8 slot, u8 func, u8 off);
u8   pci_read8(u8 bus, u8 slot, u8 func, u8 off);
void pci_write32(u8 bus, u8 slot, u8 func, u8 off, u32 v);
struct pci_device *pci_find(u16 vendor, u16 device);
struct pci_device *pci_find_class(u8 class_code, u8 subclass);
u32 pci_device_count(void);
struct pci_device *pci_device_at(u32 index);
u32  pci_bar_size(struct pci_device *d, int bar);

#endif

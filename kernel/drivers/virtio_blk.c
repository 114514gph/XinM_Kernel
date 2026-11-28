/*
 * XinM_Kernel - virtio-blk legacy PCI driver
 *
 * QEMU exposes a transitional virtio-blk PCI function.  We drive it through
 * the legacy I/O BAR interface: a single virtqueue made of a descriptor
 * table, an available ring and a used ring, plus 512-byte sector requests.
 */
#include "block.h"
#include "pci.h"
#include "io.h"
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"

#define VIRTIO_PCI_HOST_FEATURES  0x00
#define VIRTIO_PCI_GUEST_FEATURES 0x04
#define VIRTIO_PCI_QUEUE_PFN      0x08
#define VIRTIO_PCI_QUEUE_SIZE     0x0C
#define VIRTIO_PCI_QUEUE_SELECT   0x0E
#define VIRTIO_PCI_QUEUE_NOTIFY   0x10
#define VIRTIO_PCI_STATUS         0x12
#define VIRTIO_PCI_ISR            0x13

#define VIRTIO_STATUS_ACK       1
#define VIRTIO_STATUS_DRIVER    2
#define VIRTIO_STATUS_DRIVER_OK 4
#define VIRTIO_STATUS_FAILED    128

#define VRING_DESC_F_NEXT  1
#define VRING_DESC_F_WRITE 2

struct vring_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
} __attribute__((packed));

struct virtio_blk_req {
    u32 type;      /* 0 = read, 1 = write */
    u32 reserved;
    u64 sector;
} __attribute__((packed));

struct virtio_blk_dev {
    struct block_device bdev;
    u16 io_base;
    u16 queue_size;
    u64 desc_phys;
    u64 avail_phys;
    u64 used_phys;
    struct vring_desc *desc;
    u16 *avail;
    u16 *used;
    u64 req_phys;
    struct virtio_blk_req *req;
    u8 *status;
    u8 *bounce;
    u16 last_avail;
    spinlock_t lock;
    int present;
};

#define VIRTIO_MAX_DEVS 4
static struct virtio_blk_dev g_vblk[VIRTIO_MAX_DEVS];
static int g_vblk_count;

static u16 vread16(struct virtio_blk_dev *d, u16 off) { return inw(d->io_base + off); }
static void vwrite32(struct virtio_blk_dev *d, u16 off, u32 v) { outl(d->io_base + off, v); }
static void vwrite16(struct virtio_blk_dev *d, u16 off, u16 v) { outw(d->io_base + off, v); }
static void vwrite8(struct virtio_blk_dev *d, u16 off, u8 v) { outb(d->io_base + off, v); }

static int vblk_wait(struct virtio_blk_dev *d, u16 want)
{
    for (u32 spin = 0; spin < 200000000u; spin++) {
        u16 idx = d->used[1];
        if (idx != want) {
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            return 0;
        }
        __asm__ __volatile__("pause");
    }
    return -1;
}

static int vblk_request(struct virtio_blk_dev *d, u64 lba, void *buf, int write)
{
    spin_lock(&d->lock);

    d->req->type = write ? 1 : 0;
    d->req->reserved = 0;
    d->req->sector = lba;
    *d->status = 0xFF;
    if (write)
        memcpy(d->bounce, buf, 512);

    d->desc[0].addr = d->req_phys;
    d->desc[0].len = sizeof(struct virtio_blk_req);
    d->desc[0].flags = VRING_DESC_F_NEXT;
    d->desc[0].next = 1;

    d->desc[1].addr = d->req_phys + 512;
    d->desc[1].len = 512;
    d->desc[1].flags = VRING_DESC_F_NEXT | (write ? 0 : VRING_DESC_F_WRITE);
    d->desc[1].next = 2;

    d->desc[2].addr = d->req_phys + 16;
    d->desc[2].len = 1;
    d->desc[2].flags = VRING_DESC_F_WRITE;
    d->desc[2].next = 0;

    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    u16 avail = d->avail[1];
    d->avail[2 + (avail % d->queue_size)] = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    d->avail[1] = (u16)(avail + 1);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    vwrite16(d, VIRTIO_PCI_QUEUE_NOTIFY, 0);

    int r = vblk_wait(d, avail);
    if (r == 0 && *d->status != 0) r = -1;
    if (r == 0 && !write)
        memcpy(buf, d->bounce, 512);

    spin_unlock(&d->lock);
    return r;
}

static int vblk_read_op(struct block_device *dev, u64 lba, u32 count, void *buf)
{
    struct virtio_blk_dev *d = (struct virtio_blk_dev *)dev->priv;
    if (!d || !d->present) return -1;
    for (u32 i = 0; i < count; i++) {
        if (vblk_request(d, lba + i, (u8 *)buf + (u64)i * 512, 0) != 0)
            return -1;
    }
    return 0;
}

static int vblk_write_op(struct block_device *dev, u64 lba, u32 count, const void *buf)
{
    struct virtio_blk_dev *d = (struct virtio_blk_dev *)dev->priv;
    if (!d || !d->present) return -1;
    for (u32 i = 0; i < count; i++) {
        if (vblk_request(d, lba + i, (u8 *)buf + (u64)i * 512, 1) != 0)
            return -1;
    }
    return 0;
}

static int vblk_init_device(struct pci_device *pci, struct virtio_blk_dev *d)
{
    memset(d, 0, sizeof(*d));
    d->lock.lock = 0;

    /* BAR0 is the legacy I/O BAR for transitional devices. */
    if (!pci->bar_is_io[0] || !(pci->bar[0] & ~3u)) {
        kprintf("[virtio-blk] BAR0 is not an I/O BAR\n");
        return -1;
    }
    d->io_base = (u16)(pci->bar[0] & ~3u);

    vwrite8(d, VIRTIO_PCI_STATUS, 0);
    vwrite8(d, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACK);
    vwrite8(d, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);
    vwrite32(d, VIRTIO_PCI_GUEST_FEATURES, 0);

    vwrite16(d, VIRTIO_PCI_QUEUE_SELECT, 0);
    d->queue_size = vread16(d, VIRTIO_PCI_QUEUE_SIZE);
    if (d->queue_size == 0 || d->queue_size > 1024) {
        kprintf("[virtio-blk] invalid queue size %u\n", d->queue_size);
        return -1;
    }

    u32 desc_bytes = 16u * d->queue_size;
    u32 avail_bytes = 6u + 2u * d->queue_size;
    u32 used_off = (desc_bytes + avail_bytes + 4095u) & ~4095u;
    u32 used_bytes = 6u + 8u * d->queue_size;
    u32 ring_pages = (used_off + used_bytes + 4095u) / 4096u;
    u64 ring_phys = pmm_alloc_pages_zeroed(ring_pages);
    if (!ring_phys) return -1;

    d->desc_phys = ring_phys;
    d->avail_phys = ring_phys + desc_bytes;
    d->used_phys = ring_phys + used_off;
    d->desc = (struct vring_desc *)phys_to_virt(d->desc_phys);
    d->avail = (u16 *)phys_to_virt(d->avail_phys);
    d->used = (u16 *)phys_to_virt(d->used_phys);
    memset(d->desc, 0, desc_bytes);
    memset(d->avail, 0, avail_bytes);
    memset(d->used, 0, used_bytes);

    u64 req_phys = pmm_alloc_page();
    if (!req_phys) return -1;
    d->req_phys = req_phys;
    d->req = (struct virtio_blk_req *)phys_to_virt(req_phys);
    d->status = (u8 *)phys_to_virt(req_phys + 16);
    d->bounce = (u8 *)phys_to_virt(req_phys + 512);
    memset(d->req, 0, 4096);

    vwrite32(d, VIRTIO_PCI_QUEUE_PFN, (u32)(ring_phys >> 12));
    vwrite8(d, VIRTIO_PCI_STATUS,
            VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_DRIVER_OK);

    d->present = 1;
    d->bdev.block_size = 512;
    d->bdev.block_count = 0;
    strcpy(d->bdev.name, "virtio0");
    d->bdev.read = vblk_read_op;
    d->bdev.write = vblk_write_op;
    d->bdev.priv = d;

    /* Read the capacity: config space starts at BAR0 + 20 for legacy. */
    u64 capacity = (u64)inl(d->io_base + 20) |
                   ((u64)inl(d->io_base + 24) << 32);
    d->bdev.block_count = capacity;
    return 0;
}

void virtio_blk_init(void)
{
    kprintf("[virtio] probing...\n");
    g_vblk_count = 0;
    u32 n = pci_device_count();
    for (u32 i = 0; i < n && g_vblk_count < VIRTIO_MAX_DEVS; i++) {
        struct pci_device *pci = pci_device_at(i);
        if (!pci || pci->vendor != 0x1AF4) continue;
        if (!((pci->device >= 0x1000 && pci->device <= 0x103F) ||
              (pci->device >= 0x1040 && pci->device <= 0x107F)))
            continue;
        /* Block devices: legacy id 0x1001, modern id 0x1042. */
        if (!(pci->device == 0x1001 || pci->device == 0x1042))
            continue;
        kprintf("[virtio-blk] found %04x:%04x at %02x:%02x.%u bar0=%08x\n",
                pci->vendor, pci->device, pci->bus, pci->slot, pci->func,
                pci->bar[0]);
        struct virtio_blk_dev *d = &g_vblk[g_vblk_count];
        if (vblk_init_device(pci, d) != 0) {
            kprintf("[virtio-blk] device init failed (legacy I/O BAR required)\n");
            continue;
        }
        d->bdev.name[6] = (char)('0' + g_vblk_count);
        d->bdev.name[7] = 0;
        if (blk_register(&d->bdev) != 0) continue;
        kprintf("[virtio-blk] %s capacity %llu MiB\n", d->bdev.name,
                (unsigned long long)(d->bdev.block_count * 512 / (1024 * 1024)));
        g_vblk_count++;
    }
    if (!g_vblk_count) kprintf("[virtio-blk] no usable device\n");
}

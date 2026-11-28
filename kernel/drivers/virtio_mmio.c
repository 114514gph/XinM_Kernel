/*
 * XinM_Kernel - virtio-mmio block driver (QEMU virt, modern MMIO)
 */
#include "block.h"
#include "io.h"
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "arch.h"

#define VIRTIO_MMIO_BASE   0x0A000000ULL
#define VIRTIO_MMIO_STRIDE 0x200ULL
#define VIRTIO_MMIO_SLOTS  32

#define MAGIC_VALUE          0x74726976
#define VIRTIO_VERSION_MODERN 2
#define VIRTIO_ID_BLOCK      2

#define REG_MAGIC       0x000
#define REG_VERSION     0x004
#define REG_DEVICE_ID   0x008
#define REG_VENDOR      0x00C
#define REG_DEV_FEAT    0x010
#define REG_DEV_FEAT_SEL 0x014
#define REG_DRV_FEAT    0x020
#define REG_DRV_FEAT_SEL 0x024
#define REG_QUEUE_SEL   0x030
#define REG_QUEUE_NUMMAX 0x034
#define REG_QUEUE_NUM   0x038
#define REG_QUEUE_READY 0x044
#define REG_QUEUE_NOTIFY 0x050
#define REG_INT_STATUS  0x060
#define REG_INT_ACK     0x064
#define REG_STATUS      0x070
#define REG_QDESC_LOW   0x080
#define REG_QDESC_HIGH  0x084
#define REG_QDRIVER_LOW 0x090
#define REG_QDRIVER_HIGH 0x094
#define REG_QDEVICE_LOW 0x0A0
#define REG_QDEVICE_HIGH 0x0A4
#define REG_HOST_FEATURES 0x010
#define REG_GUEST_FEATURES 0x020
#define REG_GUEST_PAGE_SIZE 0x028
#define REG_QUEUE_ALIGN 0x03C
#define REG_QUEUE_PFN   0x040
#define REG_CONFIG      0x100

#define STATUS_ACK        1
#define STATUS_DRIVER     2
#define STATUS_DRIVER_OK  4
#define STATUS_FEATURES_OK 8
#define STATUS_FAILED     128

#define VRING_DESC_F_NEXT  1
#define VRING_DESC_F_WRITE 2
#define VIRTIO_F_VERSION_1 32

struct vring_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
} __attribute__((packed));

struct virtio_blk_req {
    u32 type;
    u32 reserved;
    u64 sector;
} __attribute__((packed));

struct vmmio_blk {
    struct block_device bdev;
    u64 base;
    u16 qsize;
    u64 desc_phys, avail_phys, used_phys, req_phys;
    struct vring_desc *desc;
    u16 *avail;
    u16 *used;
    struct virtio_blk_req *req;
    u8 *status;
    u8 *bounce;
    u16 last_avail;
    int present;
};

#define VMMIO_MAX_DEVS 4
static struct vmmio_blk g_mmio[VMMIO_MAX_DEVS];
static int g_mmio_count;

static inline u32 mr(u64 base, u32 off)
{
    return *(volatile u32 *)(uintptr_t)((u64)phys_to_virt(base) + off);
}
static inline void mw(u64 base, u32 off, u32 v)
{
    *(volatile u32 *)(uintptr_t)((u64)phys_to_virt(base) + off) = v;
}

static void mmio_barrier(void)
{
    __asm__ volatile ("dsb sy" ::: "memory");
}

static int mmio_wait(struct vmmio_blk *d, u16 want)
{
    for (u32 spin = 0; spin < 200000000u; spin++) {
        mmio_barrier();
        if (d->used[1] != want) return 0;
        __asm__ volatile ("yield");
    }
    return -1;
}

static int mmio_request(struct vmmio_blk *d, u64 lba, void *buf, int write)
{
    d->req->type = write ? 1 : 0;
    d->req->reserved = 0;
    d->req->sector = lba;
    *d->status = 0xFF;
    if (write) memcpy(d->bounce, buf, 512);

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

    mmio_barrier();
    u16 avail = d->avail[1];
    d->avail[2 + (avail % d->qsize)] = 0;
    mmio_barrier();
    d->avail[1] = (u16)(avail + 1);
    mmio_barrier();
    mw(d->base, REG_QUEUE_NOTIFY, 0);

    int r = mmio_wait(d, avail);
    if (r == 0 && *d->status != 0) r = -1;
    if (r == 0 && !write) memcpy(buf, d->bounce, 512);
    return r;
}

static int mmio_read_op(struct block_device *dev, u64 lba, u32 count, void *buf)
{
    struct vmmio_blk *d = (struct vmmio_blk *)dev->priv;
    if (!d || !d->present) return -1;
    for (u32 i = 0; i < count; i++)
        if (mmio_request(d, lba + i, (u8 *)buf + (u64)i * 512, 0) != 0)
            return -1;
    return 0;
}

static int mmio_write_op(struct block_device *dev, u64 lba, u32 count, const void *buf)
{
    struct vmmio_blk *d = (struct vmmio_blk *)dev->priv;
    if (!d || !d->present) return -1;
    for (u32 i = 0; i < count; i++)
        if (mmio_request(d, lba + i, (u8 *)buf + (u64)i * 512, 1) != 0)
            return -1;
    return 0;
}

static int mmio_init_legacy(struct vmmio_blk *d, u64 base)
{
    memset(d, 0, sizeof(*d));
    d->base = base;

    mw(base, REG_STATUS, 0);
    mw(base, REG_STATUS, STATUS_ACK);
    mw(base, REG_STATUS, STATUS_ACK | STATUS_DRIVER);
    /* Legacy feature word: accept no optional features. */
    (void)mr(base, REG_HOST_FEATURES);
    mw(base, REG_GUEST_FEATURES, 0);
    mw(base, REG_GUEST_PAGE_SIZE, 4096);

    mw(base, REG_QUEUE_SEL, 0);
    u32 qmax = mr(base, REG_QUEUE_NUMMAX);
    if (!qmax || qmax > 1024) return -1;
    d->qsize = (u16)(qmax > 128 ? 128 : qmax);
    mw(base, REG_QUEUE_NUM, d->qsize);

    u32 desc_bytes = 16u * d->qsize;
    u32 avail_bytes = 6u + 2u * d->qsize;
    u32 used_off = (desc_bytes + avail_bytes + 4095u) & ~4095u;
    u32 used_bytes = 6u + 8u * d->qsize;
    u32 ring_pages = (used_off + used_bytes + 4095u) / 4096u;
    u64 ring = pmm_alloc_pages_zeroed(ring_pages);
    if (!ring) return -1;
    d->desc_phys = ring;
    d->avail_phys = ring + desc_bytes;
    d->used_phys = ring + used_off;
    d->desc = (struct vring_desc *)phys_to_virt(d->desc_phys);
    d->avail = (u16 *)phys_to_virt(d->avail_phys);
    d->used = (u16 *)phys_to_virt(d->used_phys);

    mw(base, REG_QUEUE_ALIGN, 4096);
    mw(base, REG_QUEUE_PFN, (u32)(ring >> 12));

    u64 req_phys = pmm_alloc_pages_zeroed(1);
    if (!req_phys) return -1;
    d->req_phys = req_phys;
    d->req = (struct virtio_blk_req *)phys_to_virt(req_phys);
    d->status = (u8 *)phys_to_virt(req_phys + 16);
    d->bounce = (u8 *)phys_to_virt(req_phys + 512);

    mw(base, REG_STATUS, STATUS_ACK | STATUS_DRIVER | STATUS_DRIVER_OK);
    u64 capacity = (u64)mr(base, REG_CONFIG) |
                   ((u64)mr(base, REG_CONFIG + 4) << 32);
    d->bdev.block_size = 512;
    d->bdev.block_count = capacity;
    d->bdev.read = mmio_read_op;
    d->bdev.write = mmio_write_op;
    d->bdev.priv = d;
    d->present = 1;
    return 0;
}

static int mmio_init(struct vmmio_blk *d, u64 base)
{
    memset(d, 0, sizeof(*d));
    d->base = base;

    mw(base, REG_STATUS, 0);
    mw(base, REG_STATUS, STATUS_ACK);
    mw(base, REG_STATUS, STATUS_ACK | STATUS_DRIVER);

    mw(base, REG_DEV_FEAT_SEL, 0);
    u32 f0 = mr(base, REG_DEV_FEAT);
    mw(base, REG_DEV_FEAT_SEL, 1);
    u32 f1 = mr(base, REG_DEV_FEAT);
    u64 features = (u64)f0 | ((u64)f1 << 32);
    features &= (1ULL << VIRTIO_F_VERSION_1); /* accept only modern ABI */
    mw(base, REG_DRV_FEAT_SEL, 0);
    mw(base, REG_DRV_FEAT, (u32)features);
    mw(base, REG_DRV_FEAT_SEL, 1);
    mw(base, REG_DRV_FEAT, (u32)(features >> 32));

    mw(base, REG_STATUS, STATUS_ACK | STATUS_DRIVER | STATUS_FEATURES_OK);
    if (!(mr(base, REG_STATUS) & STATUS_FEATURES_OK)) {
        kprintf("[virtio-mmio] device rejected features\n");
        return -1;
    }

    mw(base, REG_QUEUE_SEL, 0);
    u32 qmax = mr(base, REG_QUEUE_NUMMAX);
    if (!qmax || qmax > 1024) return -1;
    d->qsize = (u16)(qmax > 128 ? 128 : qmax);
    mw(base, REG_QUEUE_NUM, d->qsize);

    u32 desc_bytes = 16u * d->qsize;
    u32 avail_bytes = 6u + 2u * d->qsize;
    u32 used_off = (desc_bytes + avail_bytes + 4095u) & ~4095u;
    u32 used_bytes = 6u + 8u * d->qsize;
    u32 ring_pages = (used_off + used_bytes + 4095u) / 4096u;
    u64 ring = pmm_alloc_pages_zeroed(ring_pages);
    if (!ring) return -1;
    d->desc_phys = ring;
    d->avail_phys = ring + desc_bytes;
    d->used_phys = ring + used_off;
    d->desc = (struct vring_desc *)phys_to_virt(d->desc_phys);
    d->avail = (u16 *)phys_to_virt(d->avail_phys);
    d->used = (u16 *)phys_to_virt(d->used_phys);

    mw(base, REG_QDESC_LOW, (u32)d->desc_phys);
    mw(base, REG_QDESC_HIGH, (u32)(d->desc_phys >> 32));
    mw(base, REG_QDRIVER_LOW, (u32)d->avail_phys);
    mw(base, REG_QDRIVER_HIGH, (u32)(d->avail_phys >> 32));
    mw(base, REG_QDEVICE_LOW, (u32)d->used_phys);
    mw(base, REG_QDEVICE_HIGH, (u32)(d->used_phys >> 32));
    mw(base, REG_QUEUE_READY, 1);

    u64 req_phys = pmm_alloc_pages_zeroed(1);
    if (!req_phys) return -1;
    d->req_phys = req_phys;
    d->req = (struct virtio_blk_req *)phys_to_virt(req_phys);
    d->status = (u8 *)phys_to_virt(req_phys + 16);
    d->bounce = (u8 *)phys_to_virt(req_phys + 512);

    mw(base, REG_STATUS, STATUS_ACK | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);

    u64 capacity = (u64)mr(base, REG_CONFIG) |
                   ((u64)mr(base, REG_CONFIG + 4) << 32);
    d->bdev.block_size = 512;
    d->bdev.block_count = capacity;
    d->bdev.read = mmio_read_op;
    d->bdev.write = mmio_write_op;
    d->bdev.priv = d;
    d->present = 1;
    return 0;
}

void virtio_mmio_init(void)
{
    kprintf("[virtio-mmio] probing QEMU virt slots...\n");
    g_mmio_count = 0;
    for (u32 i = 0; i < VIRTIO_MMIO_SLOTS && g_mmio_count < VMMIO_MAX_DEVS; i++) {
        u64 base = VIRTIO_MMIO_BASE + (u64)i * VIRTIO_MMIO_STRIDE;
        if (mr(base, REG_MAGIC) != MAGIC_VALUE) continue;
        u32 version = mr(base, REG_VERSION);
        if (mr(base, REG_DEVICE_ID) != VIRTIO_ID_BLOCK) continue;
        struct vmmio_blk *d = &g_mmio[g_mmio_count];
        int init_rc = (version == VIRTIO_VERSION_MODERN)
                    ? mmio_init(d, base) : mmio_init_legacy(d, base);
        if (init_rc != 0) {
            kprintf("[virtio-mmio] init failed at %llx\n", (unsigned long long)base);
            continue;
        }
        strcpy(d->bdev.name, "virtio0");
        d->bdev.name[6] = (char)('0' + g_mmio_count);
        d->bdev.name[7] = 0;
        if (blk_register(&d->bdev) != 0) continue;
        kprintf("[virtio-mmio] %s at %llx capacity %llu MiB\n",
                d->bdev.name, (unsigned long long)base,
                (unsigned long long)(d->bdev.block_count * 512 / (1024 * 1024)));
        g_mmio_count++;
    }
    if (!g_mmio_count) kprintf("[virtio-mmio] no usable device\n");
}

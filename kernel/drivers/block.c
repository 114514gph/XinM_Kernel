/*
 * XinM_Kernel - block layer
 */
#include "block.h"
#include "kprintf.h"
#include "string.h"

static struct block_device *g_block_devices;

void blk_init(void) { g_block_devices = NULL; }

int blk_register(struct block_device *dev)
{
    if (!dev) return -1;
    dev->next = g_block_devices;
    g_block_devices = dev;
    kprintf("[blk] registered %s: %llu sectors of %u bytes\n",
            dev->name, (unsigned long long)dev->block_count, dev->block_size);
    return 0;
}

struct block_device *blk_get(const char *name)
{
    for (struct block_device *d = g_block_devices; d; d = d->next)
        if (!strcmp(d->name, name)) return d;
    return NULL;
}

struct block_device *blk_first(void) { return g_block_devices; }

int blk_read(struct block_device *dev, u64 lba, u32 count, void *buf)
{
    if (!dev || !dev->read) return -1;
    return dev->read(dev, lba, count, buf);
}

int blk_write(struct block_device *dev, u64 lba, u32 count, const void *buf)
{
    if (!dev || !dev->write) return -1;
    return dev->write(dev, lba, count, buf);
}

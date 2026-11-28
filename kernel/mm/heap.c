/*
 * XinM_Kernel - slab-ish kernel heap
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "mm.h"
#undef PAGE_SIZE
#define PAGE_SIZE 4096ULL
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"
#include "irq.h"

#define HDR_MAGIC 0x58494E4D   /* "XINM" */
#define HDR_FREE  0x46524545   /* "FREE" */
#define CLASS_LARGE 0xFFFF

struct block_hdr {
    u32 magic;
    u16 cls;
    u16 flags;
    u32 size;
    u32 pages;
    u32 reserved;
    u64 pad;
} ALIGNED(16);

struct kmem_cache {
    u32 obj_size;
    u32 block_size;
    void *free_list;
    u64 total_blocks;
    u64 used_blocks;
    spinlock_t lock;
};

/* A 4096-byte object does not fit in one 4 KiB page together with the
 * block header, so 4096-byte allocations take the multi-page path. */
static const u32 class_sizes[] = {
    16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072
};
#define NUM_CLASSES (sizeof(class_sizes) / sizeof(class_sizes[0]))
static struct kmem_cache caches[NUM_CLASSES];
static spinlock_t heap_lock = SPINLOCK_INIT;
static u64 heap_used, heap_total;

void heap_init(void)
{
    for (u32 i = 0; i < NUM_CLASSES; i++) {
        caches[i].obj_size = class_sizes[i];
        caches[i].block_size = (u32)(ALIGN_UP(class_sizes[i] + sizeof(struct block_hdr), 16));
        caches[i].free_list = 0;
        caches[i].lock.lock = 0;
    }
}

static void *cache_grow(struct kmem_cache *c)
{
    u64 page = pmm_alloc_pages_zeroed(1);
    if (!page) return 0;
    u8 *base = (u8 *)phys_to_virt(page);
    u32 count = (u32)(PAGE_SIZE / c->block_size);
    for (u32 i = 0; i < count; i++) {
        struct block_hdr *h = (struct block_hdr *)(base + (u64)i * c->block_size);
        h->magic = HDR_FREE;
        h->cls = (u16)(c - caches);
        h->size = c->obj_size;
        h->pages = 0;
        h->flags = 0;
        *(void **)(h + 1) = c->free_list;
        c->free_list = h;
    }
    c->total_blocks += count;
    heap_total += PAGE_SIZE;
    return c->free_list;
}

void *kmalloc(size_t size)
{
    if (!size) size = 1;
    irq_flags_t f = irq_save();
    spin_lock(&heap_lock);

    u32 idx = NUM_CLASSES;
    for (u32 i = 0; i < NUM_CLASSES; i++) {
        if (size <= class_sizes[i]) { idx = i; break; }
    }

    void *ret = 0;
    if (idx < NUM_CLASSES) {
        struct kmem_cache *c = &caches[idx];
        if (!c->free_list) cache_grow(c);
        if (c->free_list) {
            struct block_hdr *h = (struct block_hdr *)c->free_list;
            c->free_list = *(void **)(h + 1);
            h->magic = HDR_MAGIC;
            h->cls = (u16)idx;
            h->flags = 0;
            h->size = (u32)size;
            h->pages = 0;
            c->used_blocks++;
            heap_used += c->obj_size;
            ret = (void *)(h + 1);
        }
    } else {
        u32 pages = (u32)(ALIGN_UP(size + sizeof(struct block_hdr), PAGE_SIZE) / PAGE_SIZE);
        u64 phys = pmm_alloc_pages_zeroed(pages);
        if (phys) {
            struct block_hdr *h = (struct block_hdr *)phys_to_virt(phys);
            h->magic = HDR_MAGIC;
            h->cls = CLASS_LARGE;
            h->flags = 0;
            h->size = (u32)size;
            h->pages = pages;
            heap_used += (u64)pages * PAGE_SIZE;
            heap_total += (u64)pages * PAGE_SIZE;
            ret = (void *)(h + 1);
        }
    }
    spin_unlock(&heap_lock);
    irq_restore(f);
    return ret;
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void *p)
{
    if (!p) return;
    struct block_hdr *h = ((struct block_hdr *)p) - 1;
    if (h->magic != HDR_MAGIC) return;

    irq_flags_t f = irq_save();
    spin_lock(&heap_lock);
    u32 cls = h->cls;
    if (cls == CLASS_LARGE) {
        u32 pages = h->pages;
        h->magic = HDR_FREE;
        heap_used -= (u64)pages * PAGE_SIZE;
        pmm_free_pages(virt_to_phys(h), pages);
    } else if (cls < NUM_CLASSES) {
        struct kmem_cache *c = &caches[cls];
        h->magic = HDR_FREE;
        *(void **)(h + 1) = c->free_list;
        c->free_list = h;
        c->used_blocks--;
        heap_used -= c->obj_size;
    }
    spin_unlock(&heap_lock);
    irq_restore(f);
}

void *krealloc(void *p, size_t new_size)
{
    if (!p) return kmalloc(new_size);
    struct block_hdr *h = ((struct block_hdr *)p) - 1;
    if (h->magic != HDR_MAGIC) return NULL;
    u32 old = h->size;
    if (new_size <= old) return p;
    void *np = kmalloc(new_size);
    if (!np) return NULL;
    memcpy(np, p, old);
    kfree(p);
    return np;
}

void heap_stats(u64 *used, u64 *free_bytes)
{
    if (used) *used = heap_used;
    if (free_bytes) *free_bytes = heap_total - heap_used;
}

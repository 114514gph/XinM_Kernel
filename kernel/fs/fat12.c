/*
 * XinM_Kernel - FAT12/FAT16 read-only filesystem
 *
 * The FAT12/16 on-disk layout differs from FAT32 mainly in the fixed root
 * directory and the 12/16-bit FAT entries.  This driver intentionally stays
 * read-only: it is enough to inspect removable/legacy FAT volumes without
 * pretending that in-place allocation is safe on a shared disk.
 */
#include "fat12.h"
#include "vfs.h"
#include "block.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"

#define FAT_DIR  0x10
#define FAT_VOL  0x08
#define FAT_LFN  0x0F

struct f12_fs {
    struct block_device *blk;
    u16 bps;
    u8  spc;
    u16 reserved;
    u8  nfats;
    u16 root_entries;
    u32 root_lba;
    u32 root_sectors;
    u32 fat_lba;
    u32 fat_size;
    u32 data_lba;
    u32 total_clusters;
    u8  fat_type;
    u8 *fat;
    u32 fat_bytes;
};

struct f12_file {
    struct f12_fs *fs;
    u32 first_cluster;
    u32 size;
    u8 attr;
};

static struct vfs_ops f12_dir_ops;
static struct vfs_ops f12_file_ops;
static struct f12_fs g_f12[4];
static int g_f12_count;

static u16 r16(const u8 *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 r32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

static int name_eq(const char *a, const char *b)
{
    while (*a && *b) { if (upper(*a) != upper(*b)) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

static u32 next_cluster(struct f12_fs *fs, u32 c)
{
    if (c < 2 || c >= fs->total_clusters + 2) return 0x0FFFFFFFu;
    if (fs->fat_type == 12) {
        u32 off = c + (c >> 1);
        if (off + 1 >= fs->fat_bytes) return 0x0FFFFFFFu;
        u32 v = fs->fat[off] | ((u32)fs->fat[off + 1] << 8);
        return (c & 1) ? (v >> 4) : (v & 0xFFFu);
    }
    u32 off = c * 2;
    if (off + 1 >= fs->fat_bytes) return 0x0FFFFFFFu;
    return (u32)fs->fat[off] | ((u32)fs->fat[off + 1] << 8);
}

static u32 cluster_lba(struct f12_fs *fs, u32 c)
{
    return fs->data_lba + (c - 2) * fs->spc;
}

static void make_name(const u8 *e, char *out)
{
    int n = 0;
    for (int i = 0; i < 8; i++) {
        u8 c = e[i];
        if (c == ' ') break;
        if (i == 0 && c == 0x05) c = 0xE5;
        out[n++] = (char)c;
    }
    int ext = 0;
    for (int i = 8; i < 11; i++) if (e[i] != ' ') ext = 1;
    if (ext) {
        out[n++] = '.';
        for (int i = 8; i < 11; i++) {
            if (e[i] == ' ') break;
            out[n++] = (char)e[i];
        }
    }
    out[n] = 0;
}

static struct vfs_node *make_node(struct f12_fs *fs, const char *name, u8 attr,
                                  u32 cluster, u32 size)
{
    struct f12_file *ff = (struct f12_file *)kzalloc(sizeof(*ff));
    struct vfs_node *n = (struct vfs_node *)kzalloc(sizeof(*n));
    if (!ff || !n) { if (ff) kfree(ff); if (n) kfree(n); return NULL; }
    ff->fs = fs; ff->first_cluster = cluster; ff->size = size; ff->attr = attr;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = (attr & FAT_DIR) ? VFS_DIR : VFS_FILE;
    n->size = size;
    n->refs = 1;
    n->priv = ff;
    n->ops = (n->type == VFS_DIR) ? &f12_dir_ops : &f12_file_ops;
    return n;
}

typedef int (*walk_cb)(void *, const char *, u8, u32, u32);

static int walk(struct f12_fs *fs, u32 cluster, walk_cb cb, void *ctx)
{
    u8 *sec = (u8 *)kmalloc(fs->bps);
    if (!sec) return -1;
    u32 lba = 0, count = 0;
    if (cluster == 0) {
        lba = fs->root_lba;
        count = fs->root_sectors;
    } else {
        lba = cluster_lba(fs, cluster);
        count = fs->spc;
    }
    for (u32 s = 0; s < count; s++) {
        if (blk_read(fs->blk, lba + s, 1, sec) != 0) { kfree(sec); return -1; }
        for (u32 off = 0; off + 32 <= fs->bps; off += 32) {
            u8 *e = sec + off;
            if (e[0] == 0) { kfree(sec); return 0; }
            if (e[0] == 0xE5 || e[11] == FAT_LFN || e[11] == FAT_VOL) continue;
            char name[16];
            make_name(e, name);
            if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) continue;
            u32 cl = r16(e + 0x1A);
            u32 size = r32(e + 0x1C);
            if (cb(ctx, name, e[11], cl, size)) { kfree(sec); return 0; }
        }
    }
    kfree(sec);
    return 0;
}

static ssize_t f12_read(struct vfs_node *node, void *buf, size_t len, u64 off)
{
    struct f12_file *ff = node ? (struct f12_file *)node->priv : NULL;
    if (!ff || (ff->attr & FAT_DIR)) return -1;
    if (off >= ff->size) return 0;
    if (len > ff->size - off) len = (size_t)(ff->size - off);
    struct f12_fs *fs = ff->fs;
    u32 cb = (u32)fs->bps * fs->spc;
    u8 *tmp = (u8 *)kmalloc(cb);
    if (!tmp) return -1;
    u32 c = ff->first_cluster;
    for (u64 skip = off / cb; skip && c >= 2 && c < 0x0FFFFFFFu; skip--) c = next_cluster(fs, c);
    if (c < 2 || c >= 0x0FFFFFFFu) { kfree(tmp); return -1; }
    u64 copied = 0, in = off % cb;
    while (copied < len && c >= 2 && c < 0x0FFFFFFFu) {
        if (blk_read(fs->blk, cluster_lba(fs, c), fs->spc, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = cb - in;
        if (take > len - copied) take = len - copied;
        memcpy((u8 *)buf + copied, tmp + in, take);
        copied += take; in = 0;
        if (copied < len) c = next_cluster(fs, c);
    }
    kfree(tmp);
    return (ssize_t)copied;
}

static ssize_t f12_write(struct vfs_node *n, const void *b, size_t l, u64 o)
{ (void)n; (void)b; (void)l; (void)o; return -1; }

struct rd_ctx { u32 want; u32 idx; char *name; u64 *size; u8 *type; int found; };
static int rd_cb(void *p, const char *name, u8 attr, u32 cl, u32 size)
{
    (void)cl;
    struct rd_ctx *c = (struct rd_ctx *)p;
    if (c->idx++ != c->want) return 0;
    strncpy(c->name, name, VFS_MAX_NAME - 1);
    c->name[VFS_MAX_NAME - 1] = 0;
    *c->size = size;
    *c->type = (attr & FAT_DIR) ? VFS_DIR : VFS_FILE;
    c->found = 1;
    return 1;
}

static int f12_readdir(struct vfs_node *n, u32 index, char *name, u64 *size, u8 *type)
{
    struct f12_file *ff = n ? (struct f12_file *)n->priv : NULL;
    if (!ff || !(ff->attr & FAT_DIR)) return -1;
    struct rd_ctx c = { index, 0, name, size, type, 0 };
    walk(ff->fs, ff->first_cluster, rd_cb, &c);
    return c.found ? 0 : -1;
}

struct lk_ctx { const char *name; struct f12_fs *fs; struct vfs_node *out; };
static int lk_cb(void *p, const char *name, u8 attr, u32 cl, u32 size)
{
    struct lk_ctx *c = (struct lk_ctx *)p;
    if (!name_eq(name, c->name)) return 0;
    c->out = make_node(c->fs, name, attr, cl, size);
    return 1;
}

static struct vfs_node *f12_lookup(struct vfs_node *dir, const char *name)
{
    struct f12_file *ff = dir ? (struct f12_file *)dir->priv : NULL;
    if (!ff || !(ff->attr & FAT_DIR)) return NULL;
    struct lk_ctx c = { name, ff->fs, NULL };
    walk(ff->fs, ff->first_cluster, lk_cb, &c);
    if (c.out) c.out->parent = dir;
    return c.out;
}

static int dir_open(struct vfs_node *n, int f) { (void)n; (void)f; return 0; }
static int dir_close(struct vfs_node *n) { (void)n; return 0; }

static struct vfs_ops f12_dir_ops = {
    .open = dir_open, .close = dir_close,
    .readdir = f12_readdir, .lookup = f12_lookup,
};
static struct vfs_ops f12_file_ops = { .read = f12_read, .write = f12_write };

static int mount_one(struct block_device *blk, const char *path, int idx)
{
    if (!blk || idx >= 4) return -1;
    u8 sec[512];
    if (blk_read(blk, 0, 1, sec) != 0) return -1;
    if (sec[510] != 0x55 || sec[511] != 0xAA) return -1;
    u16 bps = r16(sec + 0x0B);
    u8 spc = sec[0x0D];
    u16 reserved = r16(sec + 0x0E);
    u8 nfats = sec[0x10];
    u16 root_entries = r16(sec + 0x11);
    u16 total16 = r16(sec + 0x13);
    u16 fatsz16 = r16(sec + 0x16);
    u32 total = total16 ? total16 : r32(sec + 0x20);
    u32 fatsz = fatsz16 ? fatsz16 : r32(sec + 0x24);
    if (bps != 512 || spc == 0 || (spc & (spc - 1)) || root_entries == 0 || fatsz == 0) {
        kprintf("[fat12] %s: not FAT12/16 (root_entries=%u fatsz=%u)\n", blk->name, root_entries, fatsz);
        return -1;
    }
    u32 root_secs = ((u32)root_entries * 32 + bps - 1) / bps;
    u32 data_lba = reserved + (u32)nfats * fatsz + root_secs;
    if (total <= data_lba) return -1;
    u32 clusters = (total - data_lba) / spc;
    if (clusters >= 65525) return -1;
    struct f12_fs *fs = &g_f12[idx];
    memset(fs, 0, sizeof(*fs));
    fs->blk = blk; fs->bps = bps; fs->spc = spc; fs->reserved = reserved;
    fs->nfats = nfats; fs->root_entries = root_entries;
    fs->root_lba = reserved + (u32)nfats * fatsz;
    fs->root_sectors = root_secs;
    fs->fat_lba = reserved; fs->fat_size = fatsz; fs->data_lba = data_lba;
    fs->total_clusters = clusters;
    fs->fat_type = clusters < 4085 ? 12 : 16;
    fs->fat_bytes = fatsz * bps;
    fs->fat = (u8 *)kmalloc(fs->fat_bytes);
    if (!fs->fat) return -1;
    if (blk_read(blk, fs->fat_lba, fs->fat_size, fs->fat) != 0) {
        kprintf("[fat12] %s: cannot read FAT\n", blk->name);
        kfree(fs->fat); return -1;
    }
    struct vfs_node *root = make_node(fs, "/", FAT_DIR, 0, 0);
    if (!root || vfs_mount(path, root) != 0) return -1;
    kprintf("[fat%d] %s mounted at %s read-only, %u clusters of %u bytes\n",
            fs->fat_type, blk->name, path, clusters, (u32)bps * spc);
    g_f12_count++;
    return 0;
}

int fat12_mount(struct block_device *blk, const char *path)
{
    return mount_one(blk, path, g_f12_count);
}

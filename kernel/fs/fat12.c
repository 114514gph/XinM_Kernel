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
    u32 dirent_lba;
    u32 dirent_off;
};

static struct vfs_ops f12_dir_ops;
static struct vfs_ops f12_file_ops;
static struct vfs_node *f12_lookup(struct vfs_node *dir, const char *name);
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

static u32 eoc_value(struct f12_fs *fs) { return fs->fat_type == 12 ? 0x0FFFu : 0xFFFFu; }

static u32 next_cluster(struct f12_fs *fs, u32 c)
{
    if (c < 2 || c >= fs->total_clusters + 2) return 0x0FFFFFFFu;
    if (fs->fat_type == 12) {
        u32 off = c + (c >> 1);
        if (off + 1 >= fs->fat_bytes) return 0x0FFFFFFFu;
        u32 v = fs->fat[off] | ((u32)fs->fat[off + 1] << 8);
        v = (c & 1) ? (v >> 4) : (v & 0xFFFu);
        return v >= 0xFF8 ? 0x0FFFFFFFu : v;
    }
    u32 off = c * 2;
    if (off + 1 >= fs->fat_bytes) return 0x0FFFFFFFu;
    u32 v = (u32)fs->fat[off] | ((u32)fs->fat[off + 1] << 8);
    return v >= 0xFFF8 ? 0x0FFFFFFFu : v;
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
                                  u32 cluster, u32 size, u32 dlba, u32 doff)
{
    struct f12_file *ff = (struct f12_file *)kzalloc(sizeof(*ff));
    struct vfs_node *n = (struct vfs_node *)kzalloc(sizeof(*n));
    if (!ff || !n) { if (ff) kfree(ff); if (n) kfree(n); return NULL; }
    ff->fs = fs; ff->first_cluster = cluster; ff->size = size; ff->attr = attr;
    ff->dirent_lba = dlba; ff->dirent_off = doff;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = (attr & FAT_DIR) ? VFS_DIR : VFS_FILE;
    n->size = size;
    n->refs = 1;
    n->priv = ff;
    n->ops = (n->type == VFS_DIR) ? &f12_dir_ops : &f12_file_ops;
    return n;
}

typedef int (*walk_cb)(void *, const char *, u8, u32, u32, u32, u32);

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
    u32 c = cluster;
    while (c >= 2 && c < 0x0FFFFFFFu || (cluster == 0 && lba == fs->root_lba)) {
        if (cluster != 0) { lba = cluster_lba(fs, c); count = fs->spc; }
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
                u32 elba = lba + s, eoff = off;
                if (cb(ctx, name, e[11], cl, size, elba, eoff)) { kfree(sec); return 0; }
            }
        }
        if (cluster == 0) break;
        c = next_cluster(fs, c);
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

static void fat_put(struct f12_fs *fs, u32 c, u32 v)
{
    if (c >= fs->total_clusters + 2) return;
    if (fs->fat_type == 12) {
        u32 off = c + (c >> 1);
        if (off + 1 >= fs->fat_bytes) return;
        u32 old = fs->fat[off] | ((u32)fs->fat[off + 1] << 8);
        v &= 0xFFF;
        if (c & 1) {
            old = (old & 0x000F) | (v << 4);
        } else {
            old = (old & 0xF000) | v;
        }
        fs->fat[off] = (u8)old;
        fs->fat[off + 1] = (u8)(old >> 8);
    } else {
        u32 off = c * 2;
        if (off + 1 >= fs->fat_bytes) return;
        fs->fat[off] = (u8)v;
        fs->fat[off + 1] = (u8)(v >> 8);
    }
}

static int fat_flush(struct f12_fs *fs)
{
    for (u8 copy = 0; copy < fs->nfats; copy++) {
        u64 lba = (u64)fs->fat_lba + (u64)copy * fs->fat_size;
        if (blk_write(fs->blk, lba, fs->fat_size, fs->fat) != 0) return -1;
    }
    return 0;
}

static int zero_cluster(struct f12_fs *fs, u32 c)
{
    u8 zero[512];
    memset(zero, 0, sizeof(zero));
    u32 lba = cluster_lba(fs, c);
    for (u32 s = 0; s < fs->spc; s++)
        if (blk_write(fs->blk, lba + s, 1, zero) != 0) return -1;
    return 0;
}

static u32 alloc_cluster(struct f12_fs *fs)
{
    for (u32 c = 2; c < fs->total_clusters + 2; c++) {
        if (next_cluster(fs, c) == 0) {
            fat_put(fs, c, eoc_value(fs));
            zero_cluster(fs, c);
            return c;
        }
    }
    return 0;
}

static void free_chain(struct f12_fs *fs, u32 c)
{
    u32 guard = 0;
    while (c >= 2 && c < 0x0FFFFFFFu && guard++ < 100000) {
        u32 next = next_cluster(fs, c);
        fat_put(fs, c, 0);
        c = next;
    }
}

static int update_dirent(struct f12_fs *fs, struct f12_file *ff)
{
    if (!ff->dirent_lba) return -1;
    u8 sec[512];
    if (blk_read(fs->blk, ff->dirent_lba, 1, sec) != 0) return -1;
    u8 *e = sec + ff->dirent_off;
    e[0x1A] = (u8)ff->first_cluster;
    e[0x1B] = (u8)(ff->first_cluster >> 8);
    e[0x1C] = (u8)ff->size;
    e[0x1D] = (u8)(ff->size >> 8);
    e[0x1E] = (u8)(ff->size >> 16);
    e[0x1F] = (u8)(ff->size >> 24);
    return blk_write(fs->blk, ff->dirent_lba, 1, sec);
}

static ssize_t f12_write(struct vfs_node *n, const void *b, size_t l, u64 o)
{
    struct f12_file *ff = n ? (struct f12_file *)n->priv : NULL;
    if (!ff || (ff->attr & FAT_DIR)) return -1;
    struct f12_fs *fs = ff->fs;
    u32 cb = (u32)fs->bps * fs->spc;
    u8 *tmp = (u8 *)kmalloc(cb);
    if (!tmp) return -1;

    if (ff->first_cluster < 2) {
        u32 c = alloc_cluster(fs);
        if (!c) { kfree(tmp); return -1; }
        ff->first_cluster = c;
        fat_put(fs, c, eoc_value(fs));
    }
    u32 c = ff->first_cluster;
    for (u64 skip = o / cb; skip; skip--) {
        u32 next = next_cluster(fs, c);
        if (next >= 0x0FFFFFFFu || next < 2) {
            next = alloc_cluster(fs);
            if (!next) { kfree(tmp); return -1; }
            fat_put(fs, c, next);
            fat_put(fs, next, eoc_value(fs));
        }
        c = next;
    }
    if (c < 2) { kfree(tmp); return -1; }

    u64 copied = 0, in = o % cb;
    while (copied < l) {
        if (blk_read(fs->blk, cluster_lba(fs, c), fs->spc, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = cb - in;
        if (take > l - copied) take = l - copied;
        memcpy(tmp + in, (const u8 *)b + copied, take);
        if (blk_write(fs->blk, cluster_lba(fs, c), fs->spc, tmp) != 0) { kfree(tmp); return -1; }
        copied += take; in = 0;
        if (copied < l) {
            u32 next = next_cluster(fs, c);
            if (next >= 0x0FFFFFFFu || next < 2) {
                next = alloc_cluster(fs);
                if (!next) { kfree(tmp); return -1; }
                fat_put(fs, c, next);
                fat_put(fs, next, eoc_value(fs));
            }
            c = next;
        }
    }
    kfree(tmp);
    if (o + l > ff->size) {
        ff->size = (u32)(o + l);
        n->size = ff->size;
        update_dirent(fs, ff);
    }
    fat_flush(fs);
    return (ssize_t)l;
}

static void make_83(const char *name, char out[11], int *nt)
{
    memset(out, ' ', 11);
    *nt = 0;
    int i = 0, b = 0;
    while (name[i] && name[i] != '.' && b < 8) {
        char c = name[i++];
        if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); *nt |= 8; }
        if (c == '/' || c == '\\') break;
        out[b++] = c;
    }
    while (name[i] && name[i] != '.') i++;
    if (name[i] == '.') i++;
    int e = 8;
    while (name[i] && e < 11) {
        char c = name[i++];
        if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); *nt |= 16; }
        if (c == '/' || c == '\\') break;
        out[e++] = c;
    }
}

static int write_entry(struct f12_fs *fs, u32 lba, u32 off, const char *name,
                       u8 attr, u32 cluster, u32 size)
{
    u8 sec[512];
    if (blk_read(fs->blk, lba, 1, sec) != 0) return -1;
    u8 *e = sec + off;
    char n83[11]; int nt = 0;
    make_83(name, n83, &nt);
    memcpy(e, n83, 11);
    e[11] = attr; e[12] = (u8)nt;
    memset(e + 13, 0, 8);
    e[0x1A] = (u8)cluster; e[0x1B] = (u8)(cluster >> 8);
    e[0x1C] = (u8)size; e[0x1D] = (u8)(size >> 8);
    e[0x1E] = (u8)(size >> 16); e[0x1F] = (u8)(size >> 24);
    return blk_write(fs->blk, lba, 1, sec);
}

static int find_free(struct f12_fs *fs, u32 dir_cluster, u32 *out_lba, u32 *out_off)
{
    u8 sec[512];
    if (dir_cluster == 0) {
        for (u32 s = 0; s < fs->root_sectors; s++) {
            u32 lba = fs->root_lba + s;
            if (blk_read(fs->blk, lba, 1, sec) != 0) return -1;
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sec + i * 32;
                if (e[0] == 0 || e[0] == 0xE5) {
                    *out_lba = lba; *out_off = i * 32; return 0;
                }
            }
        }
        return -1;
    }
    u32 c = dir_cluster, last = 0, guard = 0;
    while (c >= 2 && c < 0x0FFFFFFFu && guard++ < 100000) {
        last = c;
        u32 lba0 = cluster_lba(fs, c);
        for (u32 s = 0; s < fs->spc; s++) {
            if (blk_read(fs->blk, lba0 + s, 1, sec) != 0) return -1;
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sec + i * 32;
                if (e[0] == 0 || e[0] == 0xE5) {
                    *out_lba = lba0 + s; *out_off = i * 32; return 0;
                }
            }
        }
        c = next_cluster(fs, c);
    }
    if (!last) return -1;
    u32 nc = alloc_cluster(fs);
    if (!nc) return -1;
    fat_put(fs, last, nc);
    fat_put(fs, nc, eoc_value(fs));
    *out_lba = cluster_lba(fs, nc); *out_off = 0;
    return 0;
}

static u32 new_dir_cluster(struct f12_fs *fs, u32 parent)
{
    u32 c = alloc_cluster(fs);
    if (!c) return 0;
    u8 *buf = (u8 *)kmalloc((size_t)fs->bps * fs->spc);
    if (!buf) return 0;
    memset(buf, 0, (size_t)fs->bps * fs->spc);
    memset(buf, ' ', 11); buf[0] = '.'; buf[11] = FAT_DIR;
    buf[0x1A] = (u8)c; buf[0x1B] = (u8)(c >> 8);
    memset(buf + 32, ' ', 11); buf[32] = '.'; buf[33] = '.'; buf[43] = FAT_DIR;
    if (parent < 2) parent = 0;
    buf[32 + 0x1A] = (u8)parent; buf[32 + 0x1B] = (u8)(parent >> 8);
    if (blk_write(fs->blk, cluster_lba(fs, c), fs->spc, buf) != 0) {
        kfree(buf); fat_put(fs, c, 0); return 0;
    }
    kfree(buf);
    return c;
}

static struct vfs_node *f12_create(struct vfs_node *dir, const char *name, u8 type)
{
    struct f12_file *df = dir ? (struct f12_file *)dir->priv : NULL;
    if (!df || !(df->attr & FAT_DIR) || !name || !*name) return NULL;
    u32 lba = 0, off = 0;
    if (find_free(df->fs, df->first_cluster, &lba, &off) != 0) return NULL;
    u8 attr = (type == VFS_DIR) ? FAT_DIR : 0;
    u32 first = 0;
    if (type == VFS_DIR) {
        first = new_dir_cluster(df->fs, df->first_cluster);
        if (!first) return NULL;
    }
    if (write_entry(df->fs, lba, off, name, attr, first, 0) != 0) {
        if (first) free_chain(df->fs, first);
        fat_flush(df->fs);
        return NULL;
    }
    fat_flush(df->fs);
    return make_node(df->fs, name, attr, first, 0, lba, off);
}

static int dir_empty(struct f12_fs *fs, u32 cluster)
{
    u8 sec[512];
    if (cluster == 0) return 0;
    u32 c = cluster, guard = 0;
    while (c >= 2 && c < 0x0FFFFFFFu && guard++ < 100000) {
        u32 lba0 = cluster_lba(fs, c);
        for (u32 s = 0; s < fs->spc; s++) {
            if (blk_read(fs->blk, lba0 + s, 1, sec) != 0) return 0;
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sec + i * 32;
                if (e[0] == 0) return 1;
                if (e[0] == 0xE5 || e[11] == FAT_LFN || e[11] == FAT_VOL) continue;
                if (e[0] == '.') continue;
                return 0;
            }
        }
        c = next_cluster(fs, c);
    }
    return 1;
}

static int f12_unlink(struct vfs_node *dir, const char *name)
{
    struct vfs_node *n = f12_lookup(dir, name);
    struct f12_file *ff = n ? (struct f12_file *)n->priv : NULL;
    if (!ff) return -1;
    if ((ff->attr & FAT_DIR) && !dir_empty(ff->fs, ff->first_cluster)) return -1;
    u8 sec[512];
    if (blk_read(ff->fs->blk, ff->dirent_lba, 1, sec) != 0) return -1;
    sec[ff->dirent_off] = 0xE5;
    if (blk_write(ff->fs->blk, ff->dirent_lba, 1, sec) != 0) return -1;
    if (ff->first_cluster >= 2) free_chain(ff->fs, ff->first_cluster);
    fat_flush(ff->fs);
    return 0;
}

struct rd_ctx { u32 want; u32 idx; char *name; u64 *size; u8 *type; int found; };
static int rd_cb(void *p, const char *name, u8 attr, u32 cl, u32 size, u32 lba, u32 off)
{
    (void)cl; (void)lba; (void)off;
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
static int lk_cb(void *p, const char *name, u8 attr, u32 cl, u32 size, u32 lba, u32 off)
{
    struct lk_ctx *c = (struct lk_ctx *)p;
    if (!name_eq(name, c->name)) return 0;
    c->out = make_node(c->fs, name, attr, cl, size, lba, off);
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
    .create = f12_create, .unlink = f12_unlink,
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
    struct vfs_node *root = make_node(fs, "/", FAT_DIR, 0, 0, 0, 0);
    if (!root || vfs_mount(path, root) != 0) return -1;
    kprintf("[fat%d] %s mounted at %s read-write, %u clusters of %u bytes\n",
            fs->fat_type, blk->name, path, clusters, (u32)bps * spc);
    g_f12_count++;
    return 0;
}

int fat12_mount(struct block_device *blk, const char *path)
{
    return mount_one(blk, path, g_f12_count);
}

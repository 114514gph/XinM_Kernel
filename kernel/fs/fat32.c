/*
 * XinM_Kernel - FAT32 read/write filesystem
 *
 * Supports 8.3 short names (LFN entries are skipped), nested directories,
 * cluster-chain reads and extending writes.  It is intentionally small but
 * complete enough to mount the ESP and a virtio data volume.
 */
#include "fat32.h"
#include "vfs.h"
#include "block.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "spinlock.h"

#define FAT_ATTR_DIR  0x10
#define FAT_ATTR_VOL  0x08
#define FAT_ATTR_LFN  0x0F
#define FAT_EOC       0x0FFFFFF8u

struct fat_fs {
    struct block_device *blk;
    u32 part_lba;
    u16 bytes_per_sector;
    u8  sec_per_cluster;
    u16 reserved;
    u8  num_fats;
    u32 fat_size;
    u32 fat_lba;
    u32 data_lba;
    u32 root_cluster;
    u32 cluster_bytes;
    u32 total_clusters;
    u32 *fat;
    u32 fat_entries;
};

struct fat_file {
    struct fat_fs *fs;
    u32 first_cluster;
    u32 size;
    u8  attr;
    u32 dirent_lba;
    u32 dirent_off;
};

static struct vfs_ops fat_dir_ops;
static struct vfs_ops fat_file_ops;
static struct vfs_node *fat_lookup(struct vfs_node *dir, const char *name);
static struct fat_fs g_fat_fs[4];
static int g_fat_count;

static u16 rd16(const u8 *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static char up(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static int fat_name_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (up(*a) != up(*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static u32 fat_next(struct fat_fs *fs, u32 cluster)
{
    if (cluster >= fs->fat_entries) return FAT_EOC;
    return fs->fat[cluster] & 0x0FFFFFFFu;
}

static int fat_read_cluster(struct fat_fs *fs, u32 cluster, void *buf)
{
    if (cluster < 2) return -1;
    u64 lba = (u64)fs->data_lba + (u64)(cluster - 2) * fs->sec_per_cluster;
    return blk_read(fs->blk, lba, fs->sec_per_cluster, buf);
}

static int fat_write_cluster(struct fat_fs *fs, u32 cluster, const void *buf)
{
    if (cluster < 2) return -1;
    u64 lba = (u64)fs->data_lba + (u64)(cluster - 2) * fs->sec_per_cluster;
    return blk_write(fs->blk, lba, fs->sec_per_cluster, buf);
}

static int fat_set(struct fat_fs *fs, u32 cluster, u32 value)
{
    if (cluster >= fs->fat_entries) return -1;
    fs->fat[cluster] = (fs->fat[cluster] & 0xF0000000u) | (value & 0x0FFFFFFFu);
    u32 fat_sector = fs->fat_lba + (cluster / 128);
    u32 off = (cluster % 128) * 4;
    u8 sector[512];
    for (u8 copy = 0; copy < fs->num_fats; copy++) {
        u64 lba = (u64)fat_sector + (u64)copy * fs->fat_size;
        if (blk_read(fs->blk, lba, 1, sector) != 0) return -1;
        u32 v = fs->fat[cluster];
        sector[off] = (u8)v;
        sector[off + 1] = (u8)(v >> 8);
        sector[off + 2] = (u8)(v >> 16);
        sector[off + 3] = (u8)(v >> 24);
        if (blk_write(fs->blk, lba, 1, sector) != 0) return -1;
    }
    return 0;
}

static int fat_zero_cluster(struct fat_fs *fs, u32 cluster)
{
    u8 zero[512];
    memset(zero, 0, sizeof(zero));
    u64 lba = (u64)fs->data_lba + (u64)(cluster - 2) * fs->sec_per_cluster;
    for (u32 s = 0; s < fs->sec_per_cluster; s++)
        if (blk_write(fs->blk, lba + s, 1, zero) != 0) return -1;
    return 0;
}

static u32 fat_alloc_cluster(struct fat_fs *fs)
{
    for (u32 c = 2; c < fs->total_clusters + 2; c++) {
        if ((fs->fat[c] & 0x0FFFFFFFu) == 0) {
            if (fat_set(fs, c, 0x0FFFFFFFu) == 0) {
                fat_zero_cluster(fs, c);
                return c;
            }
            return 0;
        }
    }
    return 0;
}

static void fat_free_chain(struct fat_fs *fs, u32 first)
{
    u32 guard = 0;
    while (first >= 2 && first < FAT_EOC && guard++ < 100000) {
        u32 next = fat_next(fs, first);
            fat_set(fs, first, 0);
        first = next;
    }
}

static u32 fat_new_dir_cluster(struct fat_fs *fs, u32 parent_cluster)
{
    u32 c = fat_alloc_cluster(fs);
    if (!c) return 0;
    u8 *buf = (u8 *)kmalloc(fs->cluster_bytes);
    if (!buf) { fat_set(fs, c, 0); return 0; }
    memset(buf, 0, fs->cluster_bytes);
    /* "." */
    memset(buf, ' ', 11); buf[0] = '.'; buf[11] = FAT_ATTR_DIR;
    buf[0x14] = (u8)(c >> 16); buf[0x15] = (u8)(c >> 24);
    buf[0x1A] = (u8)c; buf[0x1B] = (u8)(c >> 8);
    /* ".." */
    memset(buf + 32, ' ', 11); buf[32] = '.'; buf[33] = '.'; buf[43] = FAT_ATTR_DIR;
    if (parent_cluster < 2) parent_cluster = 0;
    buf[32 + 0x14] = (u8)(parent_cluster >> 16);
    buf[32 + 0x15] = (u8)(parent_cluster >> 24);
    buf[32 + 0x1A] = (u8)parent_cluster;
    buf[32 + 0x1B] = (u8)(parent_cluster >> 8);
    int r = fat_write_cluster(fs, c, buf);
    kfree(buf);
    if (r != 0) { fat_set(fs, c, 0); return 0; }
    return c;
}

typedef int (*fat_dir_cb)(void *ctx, const char *name, u8 attr,
                          u32 cluster, u32 size, u32 lba, u32 off);

static void fat_entry_name(const u8 *e, char *out)
{
    int n = 0;
    for (int i = 0; i < 8; i++) {
        if (e[i] == ' ') continue;
        out[n++] = (char)(e[i] == 0x05 ? 0xE5 : e[i]);
    }
    int ext = 0;
    for (int i = 8; i < 11; i++) if (e[i] != ' ') ext = 1;
    if (ext) {
        out[n++] = '.';
        for (int i = 8; i < 11; i++) {
            if (e[i] == ' ') continue;
            out[n++] = (char)e[i];
        }
    }
    out[n] = 0;
}

static int fat_walk_dir(struct fat_fs *fs, u32 start, fat_dir_cb cb, void *ctx)
{
    if (start < 2) return -1;
    u8 *sector = (u8 *)kmalloc(512);
    if (!sector) return -1;
    u32 cluster = start;
    u32 guard = 0;
    while (cluster >= 2 && cluster < FAT_EOC && guard++ < 100000) {
        u64 lba0 = (u64)fs->data_lba + (u64)(cluster - 2) * fs->sec_per_cluster;
        for (u32 s = 0; s < fs->sec_per_cluster; s++) {
            if (blk_read(fs->blk, lba0 + s, 1, sector) != 0) { kfree(sector); return -1; }
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sector + i * 32;
                if (e[0] == 0x00) { kfree(sector); return 0; }
                if (e[0] == 0xE5) continue;
                u8 attr = e[0x0B];
                if ((attr & FAT_ATTR_LFN) == FAT_ATTR_LFN) continue;
                if (attr & FAT_ATTR_VOL) continue;
                char name[16];
                fat_entry_name(e, name);
                if (!name[0]) continue;
                if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
                u32 cl = ((u32)rd16(e + 0x14) << 16) | rd16(e + 0x1A);
                u32 sz = rd32(e + 0x1C);
                u32 lba = (u32)(lba0 + s);
                int r = cb(ctx, name, attr, cl, sz, lba, i * 32);
                if (r) { kfree(sector); return r; }
            }
        }
        cluster = fat_next(fs, cluster);
    }
    kfree(sector);
    return 0;
}

static struct vfs_node *fat_make_node(struct fat_fs *fs, const char *name,
                                      u8 attr, u32 cluster, u32 size,
                                      u32 dirent_lba, u32 dirent_off)
{
    struct fat_file *ff = (struct fat_file *)kzalloc(sizeof(*ff));
    if (!ff) return NULL;
    ff->fs = fs;
    ff->first_cluster = cluster;
    ff->size = size;
    ff->attr = attr;
    ff->dirent_lba = dirent_lba;
    ff->dirent_off = dirent_off;
    u8 type = (attr & FAT_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    struct vfs_node *n = (struct vfs_node *)kzalloc(sizeof(*n));
    if (!n) { kfree(ff); return NULL; }
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = type;
    n->size = size;
    n->refs = 1;
    n->priv = ff;
    n->ops = (type == VFS_DIR) ? &fat_dir_ops : &fat_file_ops;
    return n;
}

static ssize_t fat_read(struct vfs_node *node, void *buf, size_t len, u64 off)
{
    struct fat_file *ff = (struct fat_file *)node->priv;
    if (!ff || (ff->attr & FAT_ATTR_DIR)) return -1;
    if (off >= ff->size) return 0;
    if (len > ff->size - off) len = (size_t)(ff->size - off);
    struct fat_fs *fs = ff->fs;
    u32 cluster_bytes = fs->cluster_bytes;
    u8 *tmp = (u8 *)kmalloc(cluster_bytes);
    if (!tmp) return -1;

    u32 cluster = ff->first_cluster;
    u64 skip = off / cluster_bytes;
    for (u64 i = 0; i < skip && cluster >= 2 && cluster < FAT_EOC; i++)
        cluster = fat_next(fs, cluster);
    if (cluster < 2 || cluster >= FAT_EOC) { kfree(tmp); return -1; }

    u64 copied = 0;
    u64 in_cluster = off % cluster_bytes;
    while (copied < len && cluster >= 2 && cluster < FAT_EOC) {
        if (fat_read_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = cluster_bytes - in_cluster;
        if (take > len - copied) take = len - copied;
        memcpy((u8 *)buf + copied, tmp + in_cluster, take);
        copied += take;
        in_cluster = 0;
        if (copied < len) cluster = fat_next(fs, cluster);
    }
    kfree(tmp);
    return (ssize_t)copied;
}

static ssize_t fat_write(struct vfs_node *node, const void *buf, size_t len, u64 off)
{
    struct fat_file *ff = (struct fat_file *)node->priv;
    if (!ff || (ff->attr & FAT_ATTR_DIR)) return -1;
    struct fat_fs *fs = ff->fs;
    u32 cluster_bytes = fs->cluster_bytes;
    u8 *tmp = (u8 *)kmalloc(cluster_bytes);
    if (!tmp) return -1;

    if (ff->first_cluster < 2) {
        u32 c = fat_alloc_cluster(fs);
        if (!c) { kfree(tmp); return -1; }
        ff->first_cluster = c;
        fat_set(fs, c, 0x0FFFFFFFu);
        /* update directory entry first cluster */
        u8 sec[512];
        if (blk_read(fs->blk, ff->dirent_lba, 1, sec) == 0) {
            u32 v = c;
            sec[ff->dirent_off + 0x14] = (u8)(v >> 16);
            sec[ff->dirent_off + 0x15] = (u8)(v >> 24);
            sec[ff->dirent_off + 0x1A] = (u8)(v);
            sec[ff->dirent_off + 0x1B] = (u8)(v >> 8);
            blk_write(fs->blk, ff->dirent_lba, 1, sec);
        }
    }

    u32 cluster = ff->first_cluster;
    u64 skip = off / cluster_bytes;
    for (u64 i = 0; i < skip; i++) {
        u32 next = fat_next(fs, cluster);
        if (next >= FAT_EOC) {
            next = fat_alloc_cluster(fs);
            if (!next) { kfree(tmp); return -1; }
            fat_set(fs, cluster, next);
            fat_set(fs, next, 0x0FFFFFFFu);
        }
        cluster = next;
    }
    if (cluster < 2) { kfree(tmp); return -1; }

    u64 copied = 0;
    u64 in_cluster = off % cluster_bytes;
    while (copied < len) {
        if (fat_read_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = cluster_bytes - in_cluster;
        if (take > len - copied) take = len - copied;
        memcpy(tmp + in_cluster, (const u8 *)buf + copied, take);
        if (fat_write_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        copied += take;
        in_cluster = 0;
        if (copied < len) {
            u32 next = fat_next(fs, cluster);
            if (next >= FAT_EOC) {
                next = fat_alloc_cluster(fs);
                if (!next) { kfree(tmp); return -1; }
                fat_set(fs, cluster, next);
                fat_set(fs, next, 0x0FFFFFFFu);
            }
            cluster = next;
        }
    }
    kfree(tmp);

    if (off + len > ff->size) {
        ff->size = (u32)(off + len);
        node->size = ff->size;
        u8 sec[512];
        if (blk_read(fs->blk, ff->dirent_lba, 1, sec) == 0) {
            u32 v = ff->size;
            sec[ff->dirent_off + 0x1C] = (u8)v;
            sec[ff->dirent_off + 0x1D] = (u8)(v >> 8);
            sec[ff->dirent_off + 0x1E] = (u8)(v >> 16);
            sec[ff->dirent_off + 0x1F] = (u8)(v >> 24);
            blk_write(fs->blk, ff->dirent_lba, 1, sec);
        }
    }
    return (ssize_t)len;
}

static void fat_make_83(const char *name, char out[11], u8 *ntres)
{
    memset(out, ' ', 11);
    *ntres = 0;
    int i = 0, b = 0;
    while (name[i] && name[i] != '.' && b < 8) {
        char c = name[i++];
        if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); *ntres |= 0x08; }
        if (c == ' ' || c == '/' || c == '\\') break;
        out[b++] = c;
    }
    while (name[i] && name[i] != '.') i++;
    if (name[i] == '.') i++;
    int e = 8;
    while (name[i] && e < 11) {
        char c = name[i++];
        if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); *ntres |= 0x10; }
        if (c == ' ' || c == '/' || c == '\\') break;
        out[e++] = c;
    }
}

static int fat_write_entry(struct fat_fs *fs, u32 lba, u32 off,
                           const char *name, u8 attr, u32 cluster, u32 size)
{
    u8 sec[512];
    if (blk_read(fs->blk, lba, 1, sec) != 0) return -1;
    u8 *e = sec + off;
    char n83[11]; u8 nt = 0;
    fat_make_83(name, n83, &nt);
    memcpy(e, n83, 11);
    e[11] = attr;
    e[12] = nt;
    memset(e + 13, 0, 8);
    e[0x14] = (u8)(cluster >> 16);
    e[0x15] = (u8)(cluster >> 24);
    e[0x1A] = (u8)cluster;
    e[0x1B] = (u8)(cluster >> 8);
    e[0x1C] = (u8)size; e[0x1D] = (u8)(size >> 8);
    e[0x1E] = (u8)(size >> 16); e[0x1F] = (u8)(size >> 24);
    return blk_write(fs->blk, lba, 1, sec);
}

static int fat_find_free_entry(struct fat_fs *fs, u32 dir_cluster,
                               u32 *out_lba, u32 *out_off)
{
    u8 sec[512];
    u32 cluster = dir_cluster, last = 0, guard = 0;
    while (cluster >= 2 && cluster < FAT_EOC && guard++ < 100000) {
        last = cluster;
        u64 lba0 = (u64)fs->data_lba + (u64)(cluster - 2) * fs->sec_per_cluster;
        for (u32 s = 0; s < fs->sec_per_cluster; s++) {
            if (blk_read(fs->blk, lba0 + s, 1, sec) != 0) return -1;
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sec + i * 32;
                if (e[0] == 0x00 || e[0] == 0xE5) {
                    *out_lba = (u32)(lba0 + s); *out_off = i * 32;
                    return 0;
                }
            }
        }
        cluster = fat_next(fs, cluster);
    }
    if (!last) return -1;
    u32 c = fat_alloc_cluster(fs);
    if (!c) return -1;
    fat_set(fs, last, c);
    fat_set(fs, c, 0x0FFFFFFF);
    *out_lba = (u32)((u64)fs->data_lba + (u64)(c - 2) * fs->sec_per_cluster);
    *out_off = 0;
    return 0;
}

static struct vfs_node *fat_create(struct vfs_node *dir, const char *name, u8 type)
{
    struct fat_file *df = dir ? (struct fat_file *)dir->priv : NULL;
    if (!df || !(df->attr & FAT_ATTR_DIR) || !name || !*name) return NULL;
    struct fat_fs *fs = df->fs;
    u32 lba = 0, off = 0;
    if (fat_find_free_entry(fs, df->first_cluster, &lba, &off) != 0) return NULL;

    u8 attr = (type == VFS_DIR) ? FAT_ATTR_DIR : 0;
    u32 first = 0;
    if (type == VFS_DIR) {
        first = fat_new_dir_cluster(fs, df->first_cluster);
        if (!first) return NULL;
    }
    if (fat_write_entry(fs, lba, off, name, attr, first, 0) != 0) {
        if (first) fat_free_chain(fs, first);
        return NULL;
    }
    return fat_make_node(fs, name, attr, first, 0, lba, off);
}

static int fat_dir_empty(struct fat_fs *fs, u32 cluster)
{
    u8 sec[512];
    u32 c = cluster, guard = 0;
    while (c >= 2 && c < FAT_EOC && guard++ < 100000) {
        u64 lba0 = (u64)fs->data_lba + (u64)(c - 2) * fs->sec_per_cluster;
        for (u32 s = 0; s < fs->sec_per_cluster; s++) {
            if (blk_read(fs->blk, lba0 + s, 1, sec) != 0) return 0;
            for (u32 i = 0; i < 16; i++) {
                u8 *e = sec + i * 32;
                if (e[0] == 0x00) return 1;
                if (e[0] == 0xE5 || e[11] == FAT_ATTR_LFN || e[11] == FAT_ATTR_VOL) continue;
                if (e[0] == '.' ) continue;
                return 0;
            }
        }
        c = fat_next(fs, c);
    }
    return 1;
}

static int fat_unlink(struct vfs_node *dir, const char *name)
{
    struct vfs_node *n = fat_lookup(dir, name);
    struct fat_file *ff = n ? (struct fat_file *)n->priv : NULL;
    if (!ff) return -1;
    if ((ff->attr & FAT_ATTR_DIR) && !fat_dir_empty(ff->fs, ff->first_cluster)) return -1;
    u8 sec[512];
    if (blk_read(ff->fs->blk, ff->dirent_lba, 1, sec) != 0) return -1;
    sec[ff->dirent_off] = 0xE5;
    if (blk_write(ff->fs->blk, ff->dirent_lba, 1, sec) != 0) return -1;
    if (ff->first_cluster >= 2) fat_free_chain(ff->fs, ff->first_cluster);
    return 0;
}

struct readdir_ctx { u32 want; u32 idx; char *name; u64 *size; u8 *type; int found; };

static int readdir_cb(void *ctxp, const char *name, u8 attr, u32 cluster,
                      u32 size, u32 lba, u32 off)
{
    (void)lba; (void)off;
    struct readdir_ctx *c = (struct readdir_ctx *)ctxp;
    if (c->idx++ != c->want) return 0;
    strncpy(c->name, name, VFS_MAX_NAME - 1);
    c->name[VFS_MAX_NAME - 1] = 0;
    *c->size = size;
    *c->type = (attr & FAT_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    c->found = 1;
    return 1;
}

static int fat_readdir(struct vfs_node *node, u32 index, char *name, u64 *size, u8 *type)
{
    struct fat_file *ff = (struct fat_file *)node->priv;
    if (!ff || !(ff->attr & FAT_ATTR_DIR)) return -1;
    struct readdir_ctx c = { index, 0, name, size, type, 0 };
    fat_walk_dir(ff->fs, ff->first_cluster, readdir_cb, &c);
    return c.found ? 0 : -1;
}

struct lookup_ctx { const char *name; struct fat_fs *fs; struct vfs_node *result; };

static int lookup_cb(void *ctxp, const char *name, u8 attr, u32 cluster,
                     u32 size, u32 lba, u32 off)
{
    struct lookup_ctx *c = (struct lookup_ctx *)ctxp;
    if (!fat_name_eq(name, c->name)) return 0;
    struct vfs_node *n = fat_make_node(c->fs, name, attr, cluster, size, lba, off);
    if (n) c->result = n;
    return 1;
}

static struct vfs_node *fat_lookup(struct vfs_node *dir, const char *name)
{
    struct fat_file *ff = (struct fat_file *)dir->priv;
    if (!ff || !(ff->attr & FAT_ATTR_DIR)) return NULL;
    struct lookup_ctx c = { name, ff->fs, NULL };
    fat_walk_dir(ff->fs, ff->first_cluster, lookup_cb, &c);
    if (c.result) c.result->parent = dir;
    return c.result;
}

static int fat_dir_open(struct vfs_node *n, int flags) { (void)n; (void)flags; return 0; }
static int fat_dir_close(struct vfs_node *n) { (void)n; return 0; }

static struct vfs_ops fat_dir_ops = {
    .open = fat_dir_open,
    .close = fat_dir_close,
    .readdir = fat_readdir,
    .lookup = fat_lookup,
    .create = fat_create,
    .unlink = fat_unlink,
};

static struct vfs_ops fat_file_ops = {
    .read = fat_read,
    .write = fat_write,
};

static int fat_mount_device(struct block_device *blk, const char *path, int index)
{
    if (!blk || index >= 4) return -1;
    u8 *sector = (u8 *)kmalloc(512);
    if (!sector) return -1;
    if (blk_read(blk, 0, 1, sector) != 0) { kfree(sector); return -1; }
    if (sector[510] != 0x55 || sector[511] != 0xAA) {
        kprintf("[fat32] %s: no BPB signature\n", blk->name);
        kfree(sector);
        return -1;
    }
    u16 bps = rd16(sector + 0x0B);
    u8 spc = sector[0x0D];
    u16 reserved = rd16(sector + 0x0E);
    u8 nfats = sector[0x10];
    u32 fat_size = rd32(sector + 0x24);
    u32 total = rd32(sector + 0x20);
    u32 root = rd32(sector + 0x2C);
    if (bps != 512 || spc == 0 || (spc & (spc - 1)) || fat_size == 0 || root < 2) {
        kprintf("[fat32] %s: unsupported BPB (bps=%u spc=%u fatsz=%u root=%u)\n",
                blk->name, bps, spc, fat_size, root);
        kfree(sector);
        return -1;
    }
    struct fat_fs *fs = &g_fat_fs[index];
    memset(fs, 0, sizeof(*fs));
    fs->blk = blk;
    fs->bytes_per_sector = bps;
    fs->sec_per_cluster = spc;
    fs->reserved = reserved;
    fs->num_fats = nfats;
    fs->fat_size = fat_size;
    fs->fat_lba = reserved;
    fs->data_lba = reserved + (u32)nfats * fat_size;
    fs->root_cluster = root;
    fs->cluster_bytes = 512u * spc;
    fs->fat_entries = fat_size * 128u;
    fs->total_clusters = total / spc;
    if (fs->total_clusters > fs->fat_entries) fs->total_clusters = fs->fat_entries;

    fs->fat = (u32 *)kmalloc((size_t)fs->fat_entries * 4);
    if (!fs->fat) { kfree(sector); return -1; }
    if (blk_read(blk, fs->fat_lba, fat_size, fs->fat) != 0) {
        kprintf("[fat32] %s: cannot read FAT\n", blk->name);
        kfree(fs->fat); kfree(sector);
        return -1;
    }
    kfree(sector);

    struct vfs_node *root_node = fat_make_node(fs, "/", FAT_ATTR_DIR, root, 0, 0, 0);
    if (!root_node) return -1;
    if (vfs_mount(path, root_node) != 0) return -1;
    kprintf("[fat32] %s mounted at %s, %u clusters of %u bytes\n",
            blk->name, path, fs->total_clusters, fs->cluster_bytes);
    g_fat_count++;
    return 0;
}

int fat32_mount(struct block_device *blk, const char *path)
{
    return fat_mount_device(blk, path, g_fat_count);
}

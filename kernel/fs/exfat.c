/*
 * XinM_Kernel - exFAT read/write filesystem
 *
 * Implemented from the exFAT specification for the subset needed by XinM:
 * boot region validation, allocation bitmap, root directory, file sets,
 * contiguous-or-FAT-chained file data, create, extend and delete.  It does
 * not implement TexFAT/transactional dual FAT, compression or encryption.
 */
#include "exfat.h"
#include "vfs.h"
#include "block.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"

#define EXFAT_EOC 0xFFFFFFFFu
#define EXFAT_BAD 0xFFFFFFF7u
#define EXFAT_ATTR_DIR 0x10
#define EXFAT_ATTR_VOL 0x08

struct exfat_fs {
    struct block_device *blk;
    u32 bytes_per_sector;
    u32 sectors_per_cluster;
    u32 cluster_bytes;
    u32 fat_lba;
    u32 fat_sectors;
    u32 data_lba;
    u32 cluster_count;
    u32 root_cluster;
    u32 *fat;
    u32 fat_entries;
    u8 *bitmap;
    u64 bitmap_len;
    u32 bitmap_cluster;
};

struct exfat_file {
    struct exfat_fs *fs;
    u32 dir_cluster;
    u32 dir_off;
    u32 first_cluster;
    u64 size;
    u8 attr;
    u8 nofat;
    u8 name_len;
};

static struct vfs_ops exfat_dir_ops;
static struct vfs_ops exfat_file_ops;
static struct exfat_fs g_exfat[4];
static int g_exfat_count;

static u16 rd16(const u8 *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 rd64(const u8 *p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
static void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static void wr64(u8 *p, u64 v) { wr32(p, (u32)v); wr32(p + 4, (u32)(v >> 32)); }

static char upper_c(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }

static int name_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (upper_c(*a) != upper_c(*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static u64 cluster_lba(struct exfat_fs *fs, u32 cluster)
{
    return (u64)fs->data_lba + (u64)(cluster - 2) * fs->sectors_per_cluster;
}

static int read_cluster(struct exfat_fs *fs, u32 cluster, void *buf)
{
    if (cluster < 2) return -1;
    return blk_read(fs->blk, cluster_lba(fs, cluster), fs->sectors_per_cluster, buf);
}

static int write_cluster(struct exfat_fs *fs, u32 cluster, const void *buf)
{
    if (cluster < 2) return -1;
    return blk_write(fs->blk, cluster_lba(fs, cluster), fs->sectors_per_cluster, buf);
}

static u32 fat_next(struct exfat_fs *fs, u32 cluster)
{
    if (cluster >= fs->fat_entries) return EXFAT_EOC;
    return fs->fat[cluster] & 0xFFFFFFFFu;
}

static int fat_set(struct exfat_fs *fs, u32 cluster, u32 value)
{
    if (cluster >= fs->fat_entries) return -1;
    fs->fat[cluster] = value;
    u32 sector = fs->fat_lba + (cluster / (fs->bytes_per_sector / 4));
    u32 off = (cluster % (fs->bytes_per_sector / 4)) * 4;
    u8 buf[512];
    u32 bps = fs->bytes_per_sector;
    if (bps > sizeof(buf)) return -1;
    if (blk_read(fs->blk, sector, 1, buf) != 0) return -1;
    buf[off] = (u8)value; buf[off + 1] = (u8)(value >> 8);
    buf[off + 2] = (u8)(value >> 16); buf[off + 3] = (u8)(value >> 24);
    return blk_write(fs->blk, sector, 1, buf);
}

static int bitmap_test(struct exfat_fs *fs, u32 cluster)
{
    u32 bit = cluster - 2;
    if ((bit >> 3) >= fs->bitmap_len) return 0;
    return (fs->bitmap[bit >> 3] >> (bit & 7)) & 1;
}

static void bitmap_write_disk(struct exfat_fs *fs)
{
    write_cluster(fs, fs->bitmap_cluster, fs->bitmap);
}

static int bitmap_alloc(struct exfat_fs *fs, u32 *out)
{
    for (u32 c = 2; c < fs->cluster_count + 2; c++) {
        if (!bitmap_test(fs, c)) {
            u32 bit = c - 2;
            fs->bitmap[bit >> 3] |= (u8)(1u << (bit & 7));
            bitmap_write_disk(fs);
            if (fat_set(fs, c, EXFAT_EOC) != 0) return -1;
            *out = c;
            return 0;
        }
    }
    return -1;
}

static void bitmap_free(struct exfat_fs *fs, u32 cluster)
{
    if (cluster < 2 || cluster >= fs->cluster_count + 2) return;
    u32 bit = cluster - 2;
    fs->bitmap[bit >> 3] &= (u8)~(1u << (bit & 7));
}

static void free_chain(struct exfat_fs *fs, u32 first)
{
    u32 c = first, guard = 0;
    while (c >= 2 && c < fs->cluster_count + 2 && guard++ < fs->cluster_count) {
        u32 next = fat_next(fs, c);
        bitmap_free(fs, c);
        fat_set(fs, c, 0);
        if (next < 2 || next >= 0xFFFFFFF8u) break;
        c = next;
    }
    bitmap_write_disk(fs);
}

static u16 entry_set_checksum(const u8 *base, u32 entries)
{
    u16 sum = 0;
    for (u32 i = 0; i < entries * 32; i++) {
        if (i == 2 || i == 3) continue;
        sum = (u16)(((sum << 15) | (sum >> 1)) + base[i]);
    }
    return sum;
}

static int utf16_name(const u8 *set, u32 set_entries, char *out, u32 outsz, u32 *name_len)
{
    const u8 *stream = set + 32;
    u32 len = stream[3];
    if (len > 255 || set_entries < 2) return -1;
    u32 n = 0;
    for (u32 i = 0; i < len; i++) {
        u32 idx = i;
        u32 name_entry = idx / 15;
        u32 in_entry = idx % 15;
        if (2 + name_entry >= set_entries) return -1;
        const u8 *e = set + (2 + name_entry) * 32;
        u16 ch = rd16(e + 2 + in_entry * 2);
        if (n + 1 < outsz) out[n++] = (ch < 128) ? (char)ch : '?';
    }
    out[n] = 0;
    if (name_len) *name_len = (u8)len;
    return 0;
}

typedef int (*dir_cb)(void *ctx, const char *name, u8 attr, u32 first,
                      u64 size, u8 nofat, u32 dir_cluster, u32 dir_off, u8 set_entries);

static int walk_dir(struct exfat_fs *fs, u32 start, dir_cb cb, void *ctx)
{
    if (start < 2) return -1;
    u8 *buf = kmalloc(fs->cluster_bytes);
    if (!buf) return -1;
    u32 cluster = start, guard = 0;
    while (cluster >= 2 && cluster < fs->cluster_count + 2 && guard++ < fs->cluster_count) {
        if (read_cluster(fs, cluster, buf) != 0) { kfree(buf); return -1; }
        for (u32 off = 0; off + 32 <= fs->cluster_bytes; off += 32) {
            u8 *e = buf + off;
            if (e[0] == 0x00) { kfree(buf); return 0; }
            if (e[0] == 0xE5) continue;
            if (e[0] != 0x85) continue;
            u32 secondary = e[1];
            if (secondary < 2 || secondary > 18) continue;
            if (off + (secondary + 1) * 32 > fs->cluster_bytes) continue;
            char name[VFS_MAX_NAME];
            u32 nlen = 0;
            if (utf16_name(e, secondary + 1, name, sizeof(name), &nlen) != 0) continue;
            const u8 *stream = e + 32;
            u32 first = rd32(stream + 20);
            u64 size = rd64(stream + 24);
            u8 nofat = stream[1] & 0x02;
            u8 attr = (u8)e[4];
            if (attr & EXFAT_ATTR_VOL) continue;
            if (!name[0]) continue;
            int r = cb(ctx, name, attr, first, size, nofat, cluster, off, (u8)(secondary + 1));
            if (r) { kfree(buf); return r; }
        }
        u32 next = fat_next(fs, cluster);
        if (next >= 0xFFFFFFF8u) break;
        cluster = next;
    }
    kfree(buf);
    return 0;
}

struct lookup_ctx { const char *name; struct exfat_fs *fs; struct vfs_node *result; };

static int lookup_cb(void *ctxp, const char *name, u8 attr, u32 first, u64 size,
                     u8 nofat, u32 dir_cluster, u32 dir_off, u8 set_entries)
{
    struct lookup_ctx *c = ctxp;
    if (!name_eq(name, c->name)) return 0;
    struct exfat_file *ff = kzalloc(sizeof(*ff));
    struct vfs_node *n = kzalloc(sizeof(*n));
    if (!ff || !n) { kfree(ff); kfree(n); return 1; }
    ff->fs = c->fs;
    ff->dir_cluster = dir_cluster;
    ff->dir_off = dir_off;
    ff->first_cluster = first;
    ff->size = size;
    ff->attr = attr;
    ff->nofat = nofat;
    ff->name_len = 0;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = (attr & EXFAT_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    n->size = size;
    n->priv = ff;
    n->refs = 1;
    n->ops = (n->type == VFS_DIR) ? &exfat_dir_ops : &exfat_file_ops;
    c->result = n;
    return 1;
}

static struct vfs_node *exfat_lookup(struct vfs_node *dir, const char *name)
{
    struct exfat_file *ff = dir->priv;
    if (!ff || !(ff->attr & EXFAT_ATTR_DIR)) return NULL;
    struct lookup_ctx c = { name, ff->fs, NULL };
    walk_dir(ff->fs, ff->first_cluster, lookup_cb, &c);
    if (c.result) c.result->parent = dir;
    return c.result;
}

struct readdir_ctx { u32 want, index; char *name; u64 *size; u8 *type; int found; };

static int readdir_cb(void *ctxp, const char *name, u8 attr, u32 first, u64 size,
                      u8 nofat, u32 dir_cluster, u32 dir_off, u8 set_entries)
{
    (void)first; (void)nofat; (void)dir_cluster; (void)dir_off; (void)set_entries;
    struct readdir_ctx *c = ctxp;
    if (c->index++ != c->want) return 0;
    strncpy(c->name, name, VFS_MAX_NAME - 1);
    c->name[VFS_MAX_NAME - 1] = 0;
    *c->size = size;
    *c->type = (attr & EXFAT_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    c->found = 1;
    return 1;
}

static int exfat_readdir(struct vfs_node *node, u32 index, char *name, u64 *size, u8 *type)
{
    struct exfat_file *ff = node->priv;
    if (!ff || !(ff->attr & EXFAT_ATTR_DIR)) return -1;
    struct readdir_ctx c = { index, 0, name, size, type, 0 };
    walk_dir(ff->fs, ff->first_cluster, readdir_cb, &c);
    return c.found ? 0 : -1;
}

static ssize_t exfat_read(struct vfs_node *node, void *buf, size_t len, u64 off)
{
    struct exfat_file *ff = node->priv;
    if (!ff || (ff->attr & EXFAT_ATTR_DIR)) return -1;
    if (off >= ff->size) return 0;
    if (len > ff->size - off) len = (size_t)(ff->size - off);
    struct exfat_fs *fs = ff->fs;
    u8 *tmp = kmalloc(fs->cluster_bytes);
    if (!tmp) return -1;
    u32 cluster = ff->first_cluster;
    u64 skip = off / fs->cluster_bytes;
    for (u64 i = 0; i < skip && cluster >= 2 && cluster < fs->cluster_count + 2; i++) {
        if (ff->nofat) cluster++;
        else {
            cluster = fat_next(fs, cluster);
            if (cluster >= 0xFFFFFFF8u) break;
        }
    }
    if (cluster < 2 || cluster >= fs->cluster_count + 2) { kfree(tmp); return -1; }
    u64 copied = 0, in_cluster = off % fs->cluster_bytes;
    while (copied < len) {
        if (read_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = fs->cluster_bytes - in_cluster;
        if (take > len - copied) take = len - copied;
        memcpy((u8 *)buf + copied, tmp + in_cluster, take);
        copied += take;
        in_cluster = 0;
        if (copied >= len) break;
        if (ff->nofat) cluster++;
        else {
            u32 next = fat_next(fs, cluster);
            if (next >= 0xFFFFFFF8u) break;
            cluster = next;
        }
    }
    kfree(tmp);
    return (ssize_t)copied;
}

static int update_meta(struct exfat_file *ff, u32 first, u64 size, u8 nofat)
{
    struct exfat_fs *fs = ff->fs;
    u8 *buf = kmalloc(fs->cluster_bytes);
    if (!buf) return -1;
    if (read_cluster(fs, ff->dir_cluster, buf) != 0) { kfree(buf); return -1; }
    u8 *e = buf + ff->dir_off;
    u32 entries = (u32)e[1] + 1;
    if (ff->dir_off + entries * 32 > fs->cluster_bytes) { kfree(buf); return -1; }
    u8 *stream = e + 32;
    stream[1] = (u8)((stream[1] & ~0x02u) | (nofat ? 0x02 : 0));
    wr32(stream + 20, first);
    wr64(stream + 8, size);
    wr64(stream + 24, size);
    wr16(e + 2, entry_set_checksum(e, entries));
    int r = write_cluster(fs, ff->dir_cluster, buf);
    kfree(buf);
    return r;
}

static int ensure_clusters(struct exfat_file *ff, u32 need)
{
    struct exfat_fs *fs = ff->fs;
    u32 count = 0, last = 0, c = ff->first_cluster;
    while (c >= 2 && c < fs->cluster_count + 2) {
        count++;
        last = c;
        u32 next = fat_next(fs, c);
        if (next >= 0xFFFFFFF8u) break;
        c = next;
        if (count > fs->cluster_count) break;
    }
    if (count >= need) return 0;
    u32 first_new = 0;
    for (u32 i = count; i < need; i++) {
        u32 nc = 0;
        if (bitmap_alloc(fs, &nc) != 0) return -1;
        if (!first_new) first_new = nc;
        if (!ff->first_cluster) ff->first_cluster = nc;
        else fat_set(fs, last, nc);
        fat_set(fs, nc, EXFAT_EOC);
        last = nc;
    }
    (void)first_new;
    ff->nofat = 0;
    return 0;
}

static ssize_t exfat_write(struct vfs_node *node, const void *buf, size_t len, u64 off)
{
    struct exfat_file *ff = node->priv;
    if (!ff || (ff->attr & EXFAT_ATTR_DIR)) return -1;
    struct exfat_fs *fs = ff->fs;
    u64 end = off + len;
    u32 need = (u32)((end + fs->cluster_bytes - 1) / fs->cluster_bytes);
    if (need == 0) need = 1;
    if ((u32)((ff->size + fs->cluster_bytes - 1) / fs->cluster_bytes) < need) {
        if (ensure_clusters(ff, need) != 0) return -1;
    }
    u32 cluster = ff->first_cluster;
    u64 skip = off / fs->cluster_bytes;
    for (u64 i = 0; i < skip; i++) {
        if (!cluster) return -1;
        if (ff->nofat) cluster++;
        else {
            u32 next = fat_next(fs, cluster);
            if (next >= 0xFFFFFFF8u) return -1;
            cluster = next;
        }
    }
    u8 *tmp = kmalloc(fs->cluster_bytes);
    if (!tmp) return -1;
    u64 copied = 0, in_cluster = off % fs->cluster_bytes;
    while (copied < len) {
        if (read_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        u64 take = fs->cluster_bytes - in_cluster;
        if (take > len - copied) take = len - copied;
        memcpy(tmp + in_cluster, (const u8 *)buf + copied, take);
        if (write_cluster(fs, cluster, tmp) != 0) { kfree(tmp); return -1; }
        copied += take;
        in_cluster = 0;
        if (copied >= len) break;
        if (ff->nofat) cluster++;
        else {
            u32 next = fat_next(fs, cluster);
            if (next >= 0xFFFFFFF8u) { kfree(tmp); return -1; }
            cluster = next;
        }
    }
    kfree(tmp);
    if (end > ff->size) {
        ff->size = end;
        node->size = end;
        if (update_meta(ff, ff->first_cluster, end, ff->nofat) != 0) return -1;
    }
    return (ssize_t)len;
}

static int make_file_set(u8 *out, const char *name, u32 first, u64 size, u8 attr, u8 nofat)
{
    u32 nlen = (u32)strlen(name);
    u32 name_entries = (nlen + 14) / 15;
    u32 entries = 2 + name_entries;
    u16 hash = 0;
    for (u32 i = 0; i < nlen; i++) {
        u8 c = (u8)name[i];
        hash = (u16)(((hash << 15) | (hash >> 1)) + upper_c((char)c));
        hash = (u16)(((hash << 15) | (hash >> 1)) + 0);
    }
    memset(out, 0, entries * 32);
    u8 *e = out;
    e[0] = 0x85; e[1] = (u8)(1 + name_entries);
    e[4] = attr;
    u8 *stream = e + 32;
    stream[0] = 0xC0;
    stream[1] = nofat ? 0x02 : 0;
    stream[3] = (u8)nlen;
    wr16(stream + 4, hash);
    wr64(stream + 8, size);
    wr32(stream + 20, first);
    wr64(stream + 24, size);
    for (u32 i = 0; i < nlen; i++) {
        u32 ni = i / 15;
        u32 no = i % 15;
        u8 *ne = e + (2 + ni) * 32;
        ne[0] = 0xC1;
        wr16(ne + 2 + no * 2, (u16)(u8)name[i]);
    }
    wr16(e + 2, entry_set_checksum(e, entries));
    return (int)entries;
}

static struct vfs_node *exfat_make_node(struct exfat_fs *fs, const char *name, u8 attr,
                                        u32 first, u64 size, u32 dir_cluster,
                                        u32 dir_off, u8 nofat)
{
    struct exfat_file *ff = kzalloc(sizeof(*ff));
    struct vfs_node *n = kzalloc(sizeof(*n));
    if (!ff || !n) { kfree(ff); kfree(n); return NULL; }
    ff->fs = fs; ff->dir_cluster = dir_cluster; ff->dir_off = dir_off;
    ff->first_cluster = first; ff->size = size; ff->attr = attr; ff->nofat = nofat;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = (attr & EXFAT_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    n->size = size; n->priv = ff; n->refs = 1;
    n->ops = (n->type == VFS_DIR) ? &exfat_dir_ops : &exfat_file_ops;
    return n;
}

static struct vfs_node *exfat_create(struct vfs_node *dir, const char *name, u8 type)
{
    struct exfat_file *df = dir->priv;
    if (!df || !(df->attr & EXFAT_ATTR_DIR) || !name || !*name) return NULL;
    struct exfat_fs *fs = df->fs;
    u8 *buf = kmalloc(fs->cluster_bytes);
    if (!buf) return NULL;
    if (read_cluster(fs, df->first_cluster, buf) != 0) { kfree(buf); return NULL; }
    u32 name_entries = ((u32)strlen(name) + 14) / 15;
    u32 need_entries = 2 + name_entries;
    u32 off = 0;
    int found = 0;
    for (; off + need_entries * 32 <= fs->cluster_bytes; off += 32) {
        u32 usable = 0;
        for (u32 k = 0; k < need_entries; k++) {
            u8 t = buf[off + k * 32];
            if (t == 0x00 || t == 0xE5) usable++;
            else break;
        }
        if (usable == need_entries && off + need_entries * 32 <= fs->cluster_bytes) {
            found = 1;
            break;
        }
    }
    if (!found) { kfree(buf); return NULL; }
    u32 first = 0;
    u64 size = 0;
    if (type == VFS_DIR) {
        if (bitmap_alloc(fs, &first) != 0) { kfree(buf); return NULL; }
        u8 *zero = kzalloc(fs->cluster_bytes);
        if (!zero) { kfree(buf); return NULL; }
        write_cluster(fs, first, zero);
        kfree(zero);
    }
    u8 attr = (type == VFS_DIR) ? EXFAT_ATTR_DIR : 0x20;
    make_file_set(buf + off, name, first, size, attr, 1);
    if (write_cluster(fs, df->first_cluster, buf) != 0) { kfree(buf); return NULL; }
    kfree(buf);
    return exfat_make_node(fs, name, attr, first, size, df->first_cluster, off, 1);
}

static int exfat_unlink(struct vfs_node *dir, const char *name);

static int exfat_remove_contents(struct exfat_file *df)
{
    struct vfs_node tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.priv = df;
    tmp.type = VFS_DIR;
    tmp.ops = &exfat_dir_ops;
    for (u32 guard = 0; guard < 10000; guard++) {
        char name[VFS_MAX_NAME];
        u64 size = 0;
        u8 type = 0;
        struct readdir_ctx c = { 0, 0, name, &size, &type, 0 };
        walk_dir(df->fs, df->first_cluster, readdir_cb, &c);
        if (!c.found) return 0;
        if (exfat_unlink(&tmp, name) != 0) return -1;
    }
    return -1;
}

static int exfat_unlink(struct vfs_node *dir, const char *name)
{
    struct exfat_file *df = dir->priv;
    if (!df || !(df->attr & EXFAT_ATTR_DIR)) return -1;
    struct lookup_ctx lc = { name, df->fs, NULL };
    walk_dir(df->fs, df->first_cluster, lookup_cb, &lc);
    if (!lc.result) return -1;
    struct exfat_file *ff = lc.result->priv;
    if ((ff->attr & EXFAT_ATTR_DIR) && ff->first_cluster) {
        if (exfat_remove_contents(ff) != 0) return -1;
    }
    u8 *buf = kmalloc(ff->fs->cluster_bytes);
    if (!buf) return -1;
    if (read_cluster(ff->fs, ff->dir_cluster, buf) != 0) { kfree(buf); return -1; }
    u32 entries = (u32)buf[ff->dir_off + 1] + 1;
    for (u32 i = 0; i < entries; i++)
        buf[ff->dir_off + i * 32] = 0xE5;
    int r = write_cluster(ff->fs, ff->dir_cluster, buf);
    kfree(buf);
    if (ff->first_cluster) free_chain(ff->fs, ff->first_cluster);
    return r;
}

static int exfat_dir_open(struct vfs_node *n, int flags) { (void)n; (void)flags; return 0; }
static int exfat_dir_close(struct vfs_node *n) { (void)n; return 0; }

static int exfat_mount_device(struct block_device *blk, const char *path, int index)
{
    if (!blk || index >= 4) return -1;
    u8 *sector = kmalloc(512);
    if (!sector) return -1;
    if (blk_read(blk, 0, 1, sector) != 0) { kfree(sector); kprintf("[exfat] boot read failed\n"); return -1; }
    if (memcmp(sector + 3, "EXFAT   ", 8) != 0) { kfree(sector); kprintf("[exfat] not exfat: %.8s\n", sector + 3); return -1; }
    u32 bps_shift = sector[108], spc_shift = sector[109];
    u32 fat_off = rd32(sector + 80), fat_len = rd32(sector + 84);
    u32 heap_off = rd32(sector + 88), clusters = rd32(sector + 92);
    u32 root = rd32(sector + 96);
    if (bps_shift != 9 || spc_shift > 7 || fat_off == 0 || fat_len == 0 ||
        heap_off <= fat_off || root < 2 || clusters < 8) {
        kfree(sector); kprintf("[exfat] bad geometry bps=%u spc=%u fat=%u/%u heap=%u root=%u cl=%u\n",
                               bps_shift, spc_shift, fat_off, fat_len, heap_off, root, clusters); return -1;
    }
    struct exfat_fs *fs = &g_exfat[index];
    memset(fs, 0, sizeof(*fs));
    fs->blk = blk;
    fs->bytes_per_sector = 512;
    fs->sectors_per_cluster = 1u << spc_shift;
    fs->cluster_bytes = 512u << spc_shift;
    fs->fat_lba = fat_off; fs->fat_sectors = fat_len;
    fs->data_lba = heap_off; fs->cluster_count = clusters; fs->root_cluster = root;
    fs->fat_entries = fat_len * (512 / 4);
    fs->fat = kmalloc((size_t)fs->fat_entries * 4);
    if (!fs->fat) { kfree(sector); kprintf("[exfat] fat alloc failed\n"); return -1; }
    if (blk_read(blk, fs->fat_lba, fs->fat_sectors, fs->fat) != 0) {
        kfree(fs->fat); kfree(sector); kprintf("[exfat] fat read failed\n"); return -1;
    }
    kfree(sector);
    u8 *rootbuf = kmalloc(fs->cluster_bytes);
    if (!rootbuf) { kprintf("[exfat] rootbuf alloc failed\n"); return -1; }
    if (read_cluster(fs, root, rootbuf) != 0) { kfree(rootbuf); kprintf("[exfat] root read failed\n"); return -1; }
    fs->bitmap_cluster = 0; fs->bitmap_len = 0;
    for (u32 off = 0; off + 32 <= fs->cluster_bytes; off += 32) {
        u8 *e = rootbuf + off;
        if (e[0] == 0x00) break;
        if (e[0] == 0x81) {
            fs->bitmap_cluster = rd32(e + 20);
            fs->bitmap_len = rd64(e + 24);
            break;
        }
    }
    kfree(rootbuf);
    if (!fs->bitmap_cluster || fs->bitmap_len == 0) { kprintf("[exfat] bitmap entry missing\n"); return -1; }
    fs->bitmap = kzalloc(fs->cluster_bytes);
    if (!fs->bitmap) { kprintf("[exfat] bitmap alloc failed\n"); return -1; }
    if (read_cluster(fs, fs->bitmap_cluster, fs->bitmap) != 0) { kfree(fs->bitmap); kprintf("[exfat] bitmap read failed\n"); return -1; }

    struct vfs_node *root_node = exfat_make_node(fs, "/", EXFAT_ATTR_DIR, root, 0, root, 0, 0);
    if (!root_node) { kprintf("[exfat] node alloc failed\n"); return -1; }
    if (vfs_mount(path, root_node) != 0) { kprintf("[exfat] vfs mount failed\n"); return -1; }
    kprintf("[exfat] %s mounted at %s, %u clusters of %u bytes\n",
            blk->name, path, fs->cluster_count, fs->cluster_bytes);
    g_exfat_count++;
    return 0;
}

int exfat_mount(struct block_device *blk, const char *path)
{
    return exfat_mount_device(blk, path, g_exfat_count);
}

static struct vfs_ops exfat_dir_ops = {
    .open = exfat_dir_open,
    .close = exfat_dir_close,
    .readdir = exfat_readdir,
    .lookup = exfat_lookup,
    .create = exfat_create,
    .unlink = exfat_unlink,
};

static struct vfs_ops exfat_file_ops = {
    .read = exfat_read,
    .write = exfat_write,
};

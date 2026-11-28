#!/usr/bin/env python3
"""Build a small, self-contained exFAT data image for XinM_Kernel tests.

This is not a general-purpose formatter.  It creates one valid geometry
(cluster heap at sector 280, 4 KiB clusters), a root directory, an allocation
bitmap, a full 16-bit upcase table and a few files.  It is deliberately
written from the exFAT specification rather than shelling out to mkfs.
"""
import struct, sys, math

SECTOR = 512
TOTAL_SECTORS = 262144          # 128 MiB
SPC_SHIFT = 3                   # 8 sectors = 4 KiB clusters
CLUSTER = SECTOR << SPC_SHIFT
FAT_OFFSET = 24
FAT_LENGTH = 256
HEAP_OFFSET = FAT_OFFSET + FAT_LENGTH
ROOT_CLUSTER = 2
BITMAP_CLUSTER = 3
UPCASE_CLUSTER = 4
UPCASE_ENTRIES = 65536
UPCASE_CLUSTERS = (UPCASE_ENTRIES * 2 + CLUSTER - 1) // CLUSTER
FILE_BASE = UPCASE_CLUSTER + UPCASE_CLUSTERS
CLUSTER_COUNT = (TOTAL_SECTORS - HEAP_OFFSET) // (1 << SPC_SHIFT)


def le16(v): return struct.pack('<H', v)
def le32(v): return struct.pack('<I', v)
def le64(v): return struct.pack('<Q', v)


def name_hash(name):
    h = 0
    for ch in name:
        up = ch.upper() if ch.isascii() else ch
        code = ord(up)
        h = ((h << 15) | (h >> 1)) & 0xFFFF
        h = (h + (code & 0xFF)) & 0xFFFF
        h = ((h << 15) | (h >> 1)) & 0xFFFF
        h = (h + ((code >> 8) & 0xFF)) & 0xFFFF
    return h


def set_checksum(entries):
    # entries: list of 32-byte bytearrays; first entry checksum field excluded
    total = 0
    for idx, e in enumerate(entries):
        for i, b in enumerate(e):
            if idx == 0 and i in (2, 3):
                continue
            total = ((total << 15) | (total >> 1)) & 0xFFFF
            total = (total + b) & 0xFFFF
    return total


def make_name_entries(name):
    out = []
    chars = list(name)
    for i in range(0, len(chars), 15):
        e = bytearray(32)
        e[0] = 0xC1
        chunk = chars[i:i + 15]
        for j, ch in enumerate(chunk):
            code = ord(ch)
            e[2 + j * 2] = code & 0xFF
            e[3 + j * 2] = code >> 8
        out.append(e)
    return out


def make_file_set(name, first_cluster, size, attr=0x20):
    name_entries = make_name_entries(name)
    secondary = 1 + len(name_entries)
    file_e = bytearray(32)
    file_e[0] = 0x85
    file_e[1] = secondary
    file_e[4] = attr & 0xFF
    file_e[5] = attr >> 8
    # timestamps all zero; offsets zero
    stream = bytearray(32)
    stream[0] = 0xC0
    stream[1] = 0x02                 # NoFatChain
    stream[3] = len(name)
    stream[4:6] = le16(name_hash(name))
    stream[8:16] = le64(size)
    stream[20:24] = le32(first_cluster)
    stream[24:32] = le64(size)
    entries = [file_e, stream] + name_entries
    csum = set_checksum(entries)
    file_e[2:4] = le16(csum)
    return b''.join(entries)


def boot_sector(volume_serial):
    b = bytearray(SECTOR)
    b[0:3] = bytes([0xEB, 0x76, 0x90])
    b[3:11] = b'EXFAT   '
    b[64:72] = le64(0)                       # partition offset
    b[72:80] = le64(TOTAL_SECTORS)
    b[80:84] = le32(FAT_OFFSET)
    b[84:88] = le32(FAT_LENGTH)
    b[88:92] = le32(HEAP_OFFSET)
    b[92:96] = le32(CLUSTER_COUNT)
    b[96:100] = le32(ROOT_CLUSTER)
    b[100:104] = le32(volume_serial)
    b[104:106] = le16(0x0100)
    b[106:108] = le16(0)
    b[108] = 9                               # 512-byte sectors
    b[109] = SPC_SHIFT
    b[110] = 1                               # one FAT
    b[111] = 0x80
    b[112] = 0                               # percent in use
    b[510:512] = b'\x55\xAA'
    return b


def boot_checksum(region):
    total = 0
    for i, b in enumerate(region):
        if i in (106, 107, 112):
            continue
        total = ((total << 31) | (total >> 1)) & 0xFFFFFFFF
        total = (total + b) & 0xFFFFFFFF
    return total


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else 'build/data.img'
    with open(path, 'wb') as f:
        f.truncate(TOTAL_SECTORS * SECTOR)
        # Boot region: sectors 0..11
        bs = boot_sector(0x58494E4D)
        f.seek(0); f.write(bs)
        # Boot code area is zero; checksum sector 11 computed over 0..10
        region = bytearray(11 * SECTOR)
        region[0:SECTOR] = bs
        csum = boot_checksum(region)
        f.seek(11 * SECTOR)
        f.write(struct.pack('<I', csum) * (SECTOR // 4))
        # Backup region starts at sector 12
        f.seek(12 * SECTOR); f.write(region)
        f.seek(23 * SECTOR); f.write(struct.pack('<I', csum) * (SECTOR // 4))

        # FAT: entries 0 and 1 reserved; chain for each used cluster
        fat = bytearray(FAT_LENGTH * SECTOR)
        def setfat(c, v):
            fat[c * 4:c * 4 + 4] = le32(v)
        setfat(0, 0xFFFFFFF8)
        setfat(1, 0xFFFFFFFF)
        used = [ROOT_CLUSTER, BITMAP_CLUSTER]
        setfat(ROOT_CLUSTER, 0xFFFFFFFF)
        setfat(BITMAP_CLUSTER, 0xFFFFFFFF)
        for i in range(UPCASE_CLUSTERS):
            c = UPCASE_CLUSTER + i
            used.append(c)
            setfat(c, 0xFFFFFFFF if i == UPCASE_CLUSTERS - 1 else c + 1)

        # File payloads, each contiguous and NoFatChain.  README and HELLO.
        readme = b'XinM_OS native data volume.\r\nThis disk is mounted through virtio-blk + exFAT.\r\n'
        hello = b'Hello from the XinM_OS exFAT data volume.\r\n'
        notes = (b'Welcome to XinM_Desktop.\r\n'
                 b'This note is stored on the exFAT data volume.\r\n'
                 b'Edit it with the Text Editor and press Save.\r\n')
        files = [('README.TXT', readme), ('HELLO.TXT', hello), ('NOTES.TXT', notes)]
        next_cluster = FILE_BASE
        file_info = []
        for name, data in files:
            nclusters = max(1, (len(data) + CLUSTER - 1) // CLUSTER)
            first = next_cluster
            next_cluster += nclusters
            for i in range(nclusters):
                c = first + i
                used.append(c)
                setfat(c, 0xFFFFFFFF if i == nclusters - 1 else c + 1)
            file_info.append((name, first, data, nclusters))
        # Mark all used clusters in allocation bitmap (bit 0 = cluster 2)
        bitmap = bytearray(math.ceil(CLUSTER_COUNT / 8))
        for c in used:
            idx = c - 2
            bitmap[idx // 8] |= 1 << (idx % 8)

        # Upcase table: ASCII uppercase, identity elsewhere.
        upcase = bytearray(UPCASE_ENTRIES * 2)
        for i in range(UPCASE_ENTRIES):
            ch = chr(i)
            code = ord(ch.upper()) if ch.isascii() and len(ch.upper()) == 1 else i
            upcase[i * 2:i * 2 + 2] = le16(code)
        upcase_csum = 0
        for b in upcase:
            upcase_csum = ((upcase_csum << 15) | (upcase_csum >> 1)) & 0xFFFF
            upcase_csum = (upcase_csum + b) & 0xFFFF

        # Root directory entries
        entries = bytearray(CLUSTER)
        off = 0
        # volume label
        label = 'XINMDATA'
        e = bytearray(32); e[0] = 0x83; e[1] = len(label)
        for i, ch in enumerate(label):
            e[2 + i * 2:4 + i * 2] = le16(ord(ch))
        entries[off:off+32] = e; off += 32
        # allocation bitmap
        e = bytearray(32); e[0] = 0x81; e[1] = 0
        e[20:24] = le32(BITMAP_CLUSTER); e[24:32] = le64(len(bitmap))
        entries[off:off+32] = e; off += 32
        # upcase table
        e = bytearray(32); e[0] = 0x82
        e[4:8] = le32(upcase_csum)
        e[20:24] = le32(UPCASE_CLUSTER); e[24:32] = le64(len(upcase))
        entries[off:off+32] = e; off += 32
        for name, first, data, nclusters in file_info:
            blob = make_file_set(name, first, len(data))
            for i in range(0, len(blob), 32):
                entries[off:off+32] = blob[i:i+32]; off += 32
        # end marker remains 0x00

        # Write FAT and heap
        f.seek(FAT_OFFSET * SECTOR); f.write(fat)
        f.seek(HEAP_OFFSET * SECTOR)
        f.write(entries)  # root cluster
        f.seek((HEAP_OFFSET + (BITMAP_CLUSTER - 2) * (1 << SPC_SHIFT)) * SECTOR)
        f.write(bitmap)
        f.seek((HEAP_OFFSET + (UPCASE_CLUSTER - 2) * (1 << SPC_SHIFT)) * SECTOR)
        f.write(upcase)
        for name, first, data, nclusters in file_info:
            f.seek((HEAP_OFFSET + (first - 2) * (1 << SPC_SHIFT)) * SECTOR)
            f.write(data)
        f.flush()
    print('exFAT image:', path, 'clusters', CLUSTER_COUNT, 'upcase clusters', UPCASE_CLUSTERS)

if __name__ == '__main__':
    main()

#include "../include/fat32.h"
#include "../include/disk_endian.h"
#include "../include/fat_names.h"
#include "../include/memory.h"
#include "../include/status.h"
#include "../include/string.h"

#define FAT_MASK 0x0FFFFFFFU
#define FAT_EOC 0x0FFFFFF8U
#define FAT_BAD 0x0FFFFFF7U
#define FAT_DIR 0x10
#define FAT_LFN 0x0F
#define FAT_VOLUME 8
#define FAT_READONLY 1

typedef struct
{
    const block_device_t *disk;
    uint32_t sector_size, total, reserved, fat_sectors,
        first_data, clusters, root;
    uint16_t fsinfo, backup;
    uint8_t sectors_per_cluster, fats, active, mirrored;
    int writable, unsafe, dirty;
    uint32_t hint, free_clusters;
    uint64_t fat_lba, cached_lba, read_generation;
    uint8_t fat[BLOCK_MAX_SECTOR], sector[BLOCK_MAX_SECTOR];
} fat_t;

typedef struct
{
    uint8_t raw[32];
    fs_info_t info;
    uint64_t first_slot, slot;
    uint32_t cluster;
} record_t;

static int geometry (
    const block_device_t *disk, const uint8_t *b, fat_t *fs
)
{
    if (b[510] != 0x55 || b[511] != 0xAA ||
        (b[0] != 0xEB && b[0] != 0xE9) || le16(b + 17) ||
        le16(b + 22) || le16(b + 19) || !le32(b + 36))
        return K_UNSUPPORTED;
    uint32_t sector = le16(b + 11), reserved = le16(b + 14);
    unsigned spc = b[13], fats = b[16];
    uint32_t total = le32(b + 32), fat = le32(b + 36),
             root = le32(b + 44);
    unsigned flags = le16(b + 40),
             active = (flags & 128) ? flags & 15 : 0;
    uint64_t data = reserved + (uint64_t)fat * fats;
    if (sector != disk->sector_size || !spc ||
        (spc & (spc - 1)) || spc > 128 || !reserved ||
        (fats != 1 && fats != 2) || active >= fats ||
        le16(b + 42) || total > disk->sectors ||
        data >= total)
        return K_CORRUPT;
    uint32_t clusters = (total - data) / spc;
    if (clusters < 65525)
        return K_UNSUPPORTED;
    if (clusters >= FAT_BAD - 2 || root < 2 ||
        root >= clusters + 2 ||
        (uint64_t)(clusters + 2) * 4 >
            (uint64_t)fat * sector)
        return K_CORRUPT;
    uint16_t fsinfo = le16(b + 48), backup = le16(b + 50);
    if (fs)
    {
        fs->disk = disk;
        fs->sector_size = sector;
        fs->total = total;
        fs->reserved = reserved;
        fs->fat_sectors = fat;
        fs->first_data = data;
        fs->clusters = clusters;
        fs->root = root;
        fs->sectors_per_cluster = spc;
        fs->fats = fats;
        fs->active = active;
        fs->mirrored = !(flags & 128);
        fs->fsinfo = fsinfo < reserved ? fsinfo : 0;
        fs->backup = backup < reserved ? backup : 0;
        fs->fat_lba = fs->cached_lba = UINT64_MAX;
        fs->hint = 2;
    }
    return 0;
}

int fat32_probe (
    const block_device_t *partition
)
{
    uint8_t sector[BLOCK_MAX_SECTOR];
    int status = block_read(partition, 0, 1, sector);
    return status < 0 ? status
                      : geometry(partition, sector, 0);
}

static int valid_cluster (
    const fat_t *fs, uint32_t cluster
)
{
    return cluster >= 2 && cluster < fs->clusters + 2;
}

static uint32_t cluster_bytes (
    const fat_t *fs
)
{
    return fs->sector_size * fs->sectors_per_cluster;
}

static uint64_t cluster_lba (
    const fat_t *fs, uint32_t cluster
)
{
    return fs->first_data + (uint64_t)(cluster - 2) *
                                fs->sectors_per_cluster;
}

static int cached (
    fat_t *fs, uint64_t lba
)
{
    if (lba >= fs->total)
        return K_CORRUPT;
    if (lba == fs->cached_lba)
        return 0;
    fs->cached_lba = UINT64_MAX;
    int status = block_read(fs->disk, lba, 1, fs->sector);
    if (!status)
        fs->cached_lba = lba;
    else if (fs->dirty)
        fs->unsafe = 1;
    return status;
}

static int table_get (
    fat_t *fs, uint32_t cluster, uint32_t *value
)
{
    uint64_t byte = (uint64_t)cluster * 4;
    uint64_t lba = fs->reserved +
                   (uint64_t)fs->active * fs->fat_sectors +
                   byte / fs->sector_size;
    if (lba != fs->fat_lba)
    {
        fs->fat_lba = UINT64_MAX;
        int status = block_read(fs->disk, lba, 1, fs->fat);
        if (status < 0)
        {
            if (fs->dirty)
                fs->unsafe = 1;
            return status;
        }
        fs->fat_lba = lba;
    }
    *value =
        le32(fs->fat + byte % fs->sector_size) & FAT_MASK;
    return 0;
}

static int next_cluster (
    fat_t *fs, uint32_t cluster, uint32_t *next
)
{
    if (!valid_cluster(fs, cluster))
        return K_CORRUPT;
    int status = table_get(fs, cluster, next);
    if (status < 0)
        return status;
    if (*next >= FAT_EOC)
        *next = 0;
    else if (!valid_cluster(fs, *next))
        return K_CORRUPT;
    return 0;
}

static int chain_nth (
    fat_t *fs,
    uint32_t first,
    uint64_t index,
    uint32_t *cluster
)
{
    if (index >= fs->clusters)
        return K_CORRUPT;
    if (!first)
        return 0;
    for (uint64_t i = 0; i < index; i++)
    {
        int status = next_cluster(fs, first, &first);
        if (status < 0 || !first)
            return status;
    }
    if (!valid_cluster(fs, first))
        return K_CORRUPT;
    *cluster = first;
    return 1;
}

static int chain_length (
    fat_t *fs,
    uint32_t first,
    uint32_t *length,
    uint32_t *tail
)
{
    *length = *tail = 0;
    uint32_t anchor = first, step = 0, span = 1;
    while (first)
    {
        if (++*length > fs->clusters)
            return K_CORRUPT;
        *tail = first;
        int status = next_cluster(fs, first, &first);
        if (status < 0)
            return status;
        if (first && first == anchor)
            return K_CORRUPT;
        if (++step == span)
        {
            anchor = first;
            span *= 2;
            step = 0;
        }
    }
    return 0;
}

static uint32_t entry_cluster (
    const uint8_t raw[32]
)
{
    return ((uint32_t)le16(raw + 20) << 16 |
            le16(raw + 26)) &
           FAT_MASK;
}

static int location (
    fat_t *fs,
    uint32_t dir,
    uint64_t slot,
    uint64_t *lba,
    unsigned *off
)
{
    uint32_t cluster;
    uint32_t slots = cluster_bytes(fs) / 32;
    int status = chain_nth(fs, dir, slot / slots, &cluster);
    if (status <= 0)
        return status;
    uint32_t byte = (slot % slots) * 32;
    *lba =
        cluster_lba(fs, cluster) + byte / fs->sector_size;
    *off = byte % fs->sector_size;
    return 1;
}

static int slot_read (
    fat_t *fs, uint32_t dir, uint64_t slot, uint8_t raw[32]
)
{
    uint64_t lba;
    unsigned offset;
    int status = location(fs, dir, slot, &lba, &offset);
    if (status <= 0)
        return status;
    status = cached(fs, lba);
    if (status < 0)
        return status;
    memcpy(raw, fs->sector + offset, 32);
    return 1;
}

static int dot_entry (
    const uint8_t raw[32]
)
{
    return raw[0] == '.' &&
           (raw[1] == ' ' ||
            (raw[1] == '.' && raw[2] == ' '));
}

static int record_next (
    fat_t *fs,
    uint32_t dir,
    uint64_t *position,
    record_t *record
)
{
    vfat_name_t name = {0};
    for (;;)
    {
        uint64_t slot = (*position)++;
        uint8_t *raw = record->raw;
        int status = slot_read(fs, dir, slot, raw);
        if (status <= 0 || !raw[0])
            return status < 0 ? status : 0;
        if (raw[0] == 0xE5)
        {
            name.total = 0;
            continue;
        }
        if (raw[11] == FAT_LFN)
        {
            vfat_collect(&name, raw);
            continue;
        }
        if ((raw[11] & FAT_VOLUME) || dot_entry(raw))
        {
            name.total = 0;
            continue;
        }
        record->first_slot = record->slot = slot;
        if (vfat_display(&name, raw, record->info.name) &&
            name.total <= slot)
            record->first_slot -= name.total;
        else
            vfat_short_name(raw, record->info.name);
        record->info.type =
            raw[11] & FAT_DIR ? FS_DIRECTORY : FS_FILE;
        record->info.readonly =
            (raw[11] & FAT_READONLY) != 0;
        record->info.size = le32(raw + 28);
        record->cluster = entry_cluster(raw);
        if ((!record->cluster &&
             (record->info.size ||
              record->info.type == FS_DIRECTORY)) ||
            (record->cluster &&
             !valid_cluster(fs, record->cluster)))
            return K_CORRUPT;
        return 1;
    }
}

static int find (
    fat_t *fs,
    uint32_t dir,
    const char *name,
    record_t *record
)
{
    uint64_t position = 0;
    int status;
    while ((status =
                record_next(fs, dir, &position, record)) >
           0)
    {
        if (vfat_equal(name, record->info.name))
            return 0;
        char alias[13];
        vfat_short_name(record->raw, alias);
        if (vfat_equal(name, alias))
            return 0;
    }
    return status < 0 ? status : K_NOENT;
}

static int lookup (
    fat_t *fs, const char *path, record_t *record
)
{
    *record = (record_t){.cluster = fs->root,
                         .info.type = FS_DIRECTORY};
    while (*++path)
    {
        if (record->info.type != FS_DIRECTORY)
            return K_NOTDIR;
        char name[FS_MAX_NAME];
        unsigned n = 0;
        while (*path && *path != '/')
            name[n++] = *path++;
        name[n] = 0;
        int status =
            find(fs, record->cluster, name, record);
        if (status < 0 || !*path)
            return status;
    }
    return 0;
}

static int fat_stat (
    void *context, const char *path, fs_info_t *info
)
{
    fat_t *fs = context;
    record_t entry;
    int status = lookup(fs, path, &entry);
    if (!status)
    {
        *info = entry.info;
        info->readonly |= fs->unsafe;
    }
    return status;
}

static int fat_readdir (
    void *context,
    const char *path,
    uint64_t *position,
    fs_info_t *info
)
{
    fat_t *fs = context;
    record_t entry;
    int status = lookup(fs, path, &entry);
    if (status < 0)
        return status;
    if (entry.info.type != FS_DIRECTORY)
        return K_NOTDIR;
    uint32_t cluster = entry.cluster;
    status = record_next(fs, cluster, position, &entry);
    if (status > 0)
        *info = entry.info;
    return status;
}

static int advance_read (
    fat_t *fs, fs_read_cursor_t *read
)
{
    uint32_t next;
    int status = next_cluster(fs, read->block, &next);
    if (status < 0 || !next)
        return status < 0 ? status : K_CORRUPT;
    read->block = next;
    read->index++;
    return 0;
}

static int64_t fat_read (
    void *context,
    const char *path,
    uint64_t offset,
    void *buf,
    size_t size,
    fs_read_cursor_t *cursor
)
{
    if (!size)
        return 0;
    fat_t *fs = context;
    uint32_t cluster_size = cluster_bytes(fs),
             sector = fs->sector_size;
    fs_read_cursor_t read = *cursor;
    if (!read.block ||
        read.generation != fs->read_generation ||
        read.index > offset / cluster_size)
    {
        record_t entry;
        int status = lookup(fs, path, &entry);
        if (status < 0)
            return status;
        if (offset >= entry.info.size)
            return 0;
        uint32_t length, tail;
        status =
            chain_length(fs, entry.cluster, &length, &tail);
        if (status < 0 || (uint64_t)length * cluster_size <
                              entry.info.size)
            return status < 0 ? status : K_CORRUPT;
        read = (fs_read_cursor_t){.generation =
                                      fs->read_generation,
                                  .length = entry.info.size,
                                  .block = entry.cluster};
    }
    if (offset >= read.length)
        return 0;
    if (size > read.length - offset)
        size = read.length - offset;

    uint8_t *out = buf;
    for (size_t left = size; left;)
    {
        while (read.index < offset / cluster_size)
        {
            int status = advance_read(fs, &read);
            if (status < 0)
                return status;
        }

        uint32_t within = offset % cluster_size,
                 index = within % sector;
        uint64_t lba =
            cluster_lba(fs, read.block) + within / sector;
        size_t bytes;
        int status;
        if (!index && left >= sector)
        {
            size_t whole = left - left % sector;
            bytes = cluster_size - within;
            // Read neighbouring clusters together while
            // their LBAs are sequential.
            while (bytes < whole)
            {
                fs_read_cursor_t next = read;
                status = advance_read(fs, &next);
                if (status < 0)
                    return status;
                if (next.block != read.block + 1)
                    break;
                read = next;
                bytes += cluster_size;
            }
            if (bytes > whole)
                bytes = whole;
            status = block_read(
                fs->disk, lba, bytes / sector, out
            );
            if (status < 0 && fs->dirty)
                fs->unsafe = 1;
        }
        else
        {
            bytes = sector - index;
            if (bytes > left)
                bytes = left;
            status = cached(fs, lba);
            if (!status)
                memcpy(out, fs->sector + index, bytes);
        }
        if (status < 0)
            return status;
        left -= bytes;
        out += bytes;
        offset += bytes;
    }
    *cursor = read;
    return size;
}

#define FAT_CLEAN (1U << 27)
#define FAT_NO_ERROR (1U << 26)

static int write_sector (
    fat_t *fs, uint64_t lba, const uint8_t *data
)
{
    if (!fs->writable || fs->unsafe)
        return K_READONLY;
    if (lba >= fs->total)
        return K_CORRUPT;
    int status = block_write(fs->disk, lba, 1, data);
    if (fs->fat_lba == lba)
        fs->fat_lba = UINT64_MAX;
    if (status < 0 || data != fs->sector)
        fs->cached_lba = UINT64_MAX;
    if (status < 0)
        fs->unsafe = 1;
    return status;
}

static int table_set (
    fat_t *fs, uint32_t cluster, uint32_t value
)
{
    uint64_t byte = (uint64_t)cluster * 4;
    unsigned first = fs->mirrored ? 0 : fs->active;
    unsigned limit = fs->mirrored ? fs->fats : first + 1;
    for (unsigned copy = first; copy < limit; copy++)
    {
        uint64_t lba = fs->reserved +
                       (uint64_t)copy * fs->fat_sectors +
                       byte / fs->sector_size;
        int status = cached(fs, lba);
        if (status < 0)
        {
            fs->unsafe = 1;
            return status;
        }
        uint8_t *p = fs->sector + byte % fs->sector_size;
        store32(p, (le32(p) & ~FAT_MASK) | value);
        status = write_sector(fs, lba, fs->sector);
        if (status < 0)
            return status;
    }
    return 0;
}

static int flush_device (
    fat_t *fs
)
{
    int status = block_flush(fs->disk);
    if (status < 0)
        fs->unsafe = 1;
    return status;
}

static int begin_change (
    fat_t *fs
)
{
    if (!fs->writable || fs->unsafe)
        return K_READONLY;
    if (fs->dirty)
        return 0;
    uint32_t flags;
    int status = table_get(fs, 1, &flags);
    if (status < 0)
        return status;
    status = table_set(fs, 1, flags & ~FAT_CLEAN);
    if (status < 0)
        return status;
    fs->dirty = 1;
    return flush_device(fs);
}

static int allocate_cluster (
    fat_t *fs, uint32_t *cluster
)
{
    if (!fs->free_clusters)
        return K_NOSPACE;
    for (uint32_t i = 0, c = fs->hint; i < fs->clusters;
         i++)
    {
        uint32_t value;
        int status = table_get(fs, c, &value);
        if (status < 0)
            return status;
        if (value == 0)
        {
            status = table_set(fs, c, FAT_MASK);
            if (status < 0)
                return status;
            fs->free_clusters--;
            fs->hint = c + 1 < fs->clusters + 2 ? c + 1 : 2;
            fs->cached_lba = UINT64_MAX;
            memset(fs->sector, 0, fs->sector_size);
            for (unsigned s = 0;
                 s < fs->sectors_per_cluster;
                 s++)
            {
                status = write_sector(
                    fs, cluster_lba(fs, c) + s, fs->sector
                );
                if (status < 0)
                    return status;
            }
            *cluster = c;
            return 0;
        }
        c = c + 1 < fs->clusters + 2 ? c + 1 : 2;
    }
    fs->unsafe = 1;
    return K_CORRUPT;
}

static int free_chain (
    fat_t *fs, uint32_t cluster
)
{
    while (cluster)
    {
        uint32_t next;
        int status = next_cluster(fs, cluster, &next);
        if (status < 0)
        {
            fs->unsafe = 1;
            return status;
        }
        status = table_set(fs, cluster, 0);
        if (status < 0)
            return status;
        fs->free_clusters++;
        if (cluster < fs->hint)
            fs->hint = cluster;
        cluster = next;
    }
    return 0;
}

static int build_chain (
    fat_t *fs, uint32_t count, uint32_t *out
)
{
    uint32_t first = 0, tail = 0;
    while (count--)
    {
        uint32_t next;
        int status = allocate_cluster(fs, &next);
        if (status < 0)
        {
            if (!fs->unsafe && free_chain(fs, first) < 0)
                return K_IO;
            return status;
        }
        if (tail)
        {
            status = table_set(fs, tail, next);
            if (status < 0)
                return status;
        }
        else
            first = next;
        tail = next;
    }
    *out = first;
    return 0;
}

static int slot_write (
    fat_t *fs,
    uint32_t dir,
    uint64_t slot,
    const uint8_t raw[32]
)
{
    uint64_t lba;
    unsigned offset;
    int status = location(fs, dir, slot, &lba, &offset);
    if (status <= 0)
    {
        fs->unsafe = 1;
        return status ? status : K_CORRUPT;
    }
    status = cached(fs, lba);
    if (status < 0)
        return status;
    memcpy(fs->sector + offset, raw, 32);
    return write_sector(fs, lba, fs->sector);
}

static int reserve_slots (
    fat_t *fs, uint32_t dir, unsigned count, uint64_t *start
)
{
    uint32_t length, tail;
    int status = chain_length(fs, dir, &length, &tail);
    if (status < 0)
        return status;

    uint32_t slots_per_cluster = cluster_bytes(fs) / 32;
    uint64_t capacity =
        (uint64_t)length * slots_per_cluster;
    unsigned run = 0;
    int at_end = 0;
    for (uint64_t i = 0;; i++)
    {
        if (i == capacity)
        {
            uint32_t growth =
                ((count - run) + slots_per_cluster - 1) /
                slots_per_cluster;
            if (growth > fs->free_clusters)
                return K_NOSPACE;
            uint32_t extension;
            status = build_chain(fs, growth, &extension);
            if (status < 0)
                return status;
            status = table_set(fs, tail, extension);
            if (status < 0)
                return status;
            capacity +=
                (uint64_t)growth * slots_per_cluster;
            at_end = 1;
        }
        uint8_t raw[32];
        if (!at_end)
        {
            status = slot_read(fs, dir, i, raw);
            if (status <= 0)
                return status ? status : K_CORRUPT;
            at_end = !raw[0];
        }
        if (at_end || raw[0] == 0xE5)
            run++;
        else
            run = 0;
        if (run == count)
        {
            *start = i + 1 - count;
            if (at_end && i + 1 < capacity)
            {
                memset(raw, 0, sizeof(raw));
                return slot_write(fs, dir, i + 1, raw);
            }
            return 0;
        }
    }
}

static int remove_slots (
    fat_t *fs, uint32_t dir, const record_t *entry
)
{
    // Remove the owner before its long-name slots or its
    // data clusters.
    uint64_t index = entry->slot;
    for (;;)
    {
        uint8_t raw[32];
        int status = slot_read(fs, dir, index, raw);
        if (status <= 0)
            return status ? status : K_CORRUPT;
        raw[0] = 0xE5;
        status = slot_write(fs, dir, index, raw);
        if (status < 0 || index == entry->first_slot)
            return status;
        index--;
    }
}

static int insert (
    fat_t *fs,
    uint32_t dir,
    const char *text,
    uint8_t raw[32]
)
{
    uint16_t units[VFAT_MAX_UNITS];
    int length = vfat_encode(text, units);
    if (length < 0)
        return length;

    unsigned alias;
    for (alias = 1; alias < 1000000; alias++)
    {
        char short_name[13];
        record_t existing;
        vfat_alias(text, alias, raw);
        raw[12] = 0;
        vfat_short_name(raw, short_name);
        int status = find(fs, dir, short_name, &existing);
        if (status == K_NOENT)
            break;
        if (status < 0)
            return status;
    }
    if (alias == 1000000)
        return K_NOSPACE;
    unsigned count =
        (length + VFAT_SLOT_UNITS - 1) / VFAT_SLOT_UNITS;
    uint64_t start;
    int status = reserve_slots(fs, dir, count + 1, &start);
    if (status < 0)
        return status;
    for (unsigned i = 0; i < count; i++)
    {
        uint8_t name_slot[32];
        vfat_slot(units, length, count - i, raw, name_slot);
        status = slot_write(fs, dir, start + i, name_slot);
        if (status < 0)
            return status;
    }
    return slot_write(fs, dir, start + count, raw);
}

static int writable_parent (
    fat_t *fs,
    const char *path,
    uint32_t *dir,
    const char **name
)
{
    if (!fs->writable || fs->unsafe)
        return K_READONLY;
    char parent[FS_MAX_PATH];
    fs_parent(path, parent, name);
    record_t entry;
    int status = lookup(fs, parent, &entry);
    if (status < 0)
        return status;
    if (entry.info.type != FS_DIRECTORY)
        return K_NOTDIR;
    if (entry.info.readonly)
        return K_READONLY;
    *dir = entry.cluster;
    return 0;
}

static void entry_set_cluster (
    uint8_t raw[32], uint32_t cluster
)
{
    store16(raw + 20, cluster >> 16);
    store16(raw + 26, cluster);
}

static void new_entry (
    uint8_t raw[32], unsigned attr, uint32_t cluster
)
{
    memset(raw, 0, 32);
    raw[11] = attr;
    // FAT's earliest representable date without a kernel
    // wall-clock service.
    store16(raw + 16, 0x21);
    store16(raw + 18, 0x21);
    store16(raw + 24, 0x21);
    entry_set_cluster(raw, cluster);
}

static int make_dot (
    fat_t *fs, uint32_t dir, uint32_t parent
)
{
    uint8_t raw[32];
    new_entry(raw, FAT_DIR, dir);
    memset(raw, ' ', 11);
    raw[0] = '.';
    int status = slot_write(fs, dir, 0, raw);
    if (status < 0)
        return status;
    raw[1] = '.';
    entry_set_cluster(raw, parent == fs->root ? 0 : parent);
    return slot_write(fs, dir, 1, raw);
}

static int fat_create (
    void *context, const char *path, fs_type_t type
)
{
    fat_t *fs = context;
    uint32_t dir;
    const char *name;
    int status = writable_parent(fs, path, &dir, &name);
    if (status < 0)
        return status;
    record_t existing;
    status = find(fs, dir, name, &existing);
    if (status != K_NOENT)
        return status < 0 ? status : K_EXISTS;
    uint16_t units[VFAT_MAX_UNITS];
    status = vfat_encode(name, units);
    if (status < 0)
        return status;
    status = begin_change(fs);
    if (status < 0)
        return status;
    uint32_t cluster = 0;
    if (type == FS_DIRECTORY)
    {
        status = allocate_cluster(fs, &cluster);
        if (!status)
            status = make_dot(fs, cluster, dir);
        if (status < 0)
        {
            if (!fs->unsafe && free_chain(fs, cluster) < 0)
                return K_IO;
            return status;
        }
    }
    uint8_t raw[32];
    new_entry(raw,
              type == FS_DIRECTORY ? FAT_DIR : 0x20,
              cluster);
    status = insert(fs, dir, name, raw);
    if (status < 0 && !fs->unsafe &&
        free_chain(fs, cluster) < 0)
        return K_IO;
    return status;
}

static int fat_remove (
    void *context, const char *path, fs_type_t type
)
{
    fat_t *fs = context;
    uint32_t dir;
    const char *name;
    int status = writable_parent(fs, path, &dir, &name);
    if (status < 0)
        return status;
    record_t entry;
    status = find(fs, dir, name, &entry);
    if (status < 0)
        return status;
    if (entry.info.readonly)
        return K_READONLY;
    if (entry.info.type != type)
        return type == FS_DIRECTORY ? K_NOTDIR : K_ISDIR;
    if (type == FS_DIRECTORY)
    {
        uint64_t pos = 0;
        record_t child;
        status =
            record_next(fs, entry.cluster, &pos, &child);
        if (status)
            return status < 0 ? status : K_NOTEMPTY;
    }
    status = begin_change(fs);
    if (status < 0)
        return status;
    status = remove_slots(fs, dir, &entry);
    if (status < 0)
    {
        fs->unsafe = 1;
        return status;
    }
    return free_chain(fs, entry.cluster);
}

static int parent_slot (
    fat_t *fs, uint32_t dir, uint8_t raw[32]
)
{
    int status = slot_read(fs, dir, 1, raw);
    if (status <= 0)
        return status ? status : K_CORRUPT;
    return raw[0] == '.' && raw[1] == '.' &&
                   raw[2] == ' ' && (raw[11] & FAT_DIR)
               ? 0
               : K_CORRUPT;
}

static int fat_rename (
    void *context, const char *from, const char *to
)
{
    fat_t *fs = context;
    uint32_t source, target;
    const char *old, *name;
    int status = writable_parent(fs, from, &source, &old);
    if (!status)
        status = writable_parent(fs, to, &target, &name);
    if (status < 0)
        return status;

    record_t entry, exists;
    status = find(fs, source, old, &entry);
    if (status < 0)
        return status;
    if (entry.info.readonly)
        return K_READONLY;
    status = find(fs, target, name, &exists);
    if (!status)
    {
        if (source != target || entry.slot != exists.slot)
            return K_EXISTS;
        if (strcmp(entry.info.name, name))
            return 0;
    }
    else if (status != K_NOENT)
        return status;

    uint8_t parent[32];
    int moved_dir =
        entry.info.type == FS_DIRECTORY && target != source;
    if (moved_dir)
    {
        uint32_t current = target;
        for (unsigned depth = 0;
             current && current != fs->root;
             depth++)
        {
            if (current == entry.cluster ||
                depth == FS_MAX_PATH / 2)
                return K_INVALID;
            status = parent_slot(fs, current, parent);
            if (status < 0)
                return status;
            current = entry_cluster(parent);
        }
        status = parent_slot(fs, entry.cluster, parent);
        if (status < 0)
            return status;
    }

    status = begin_change(fs);
    if (status < 0)
        return status;
    uint8_t raw[32];
    memcpy(raw, entry.raw, sizeof(raw));
    status = insert(fs, target, name, raw);
    if (status < 0)
        return status;
    if (moved_dir)
    {
        entry_set_cluster(parent,
                          target == fs->root ? 0 : target);
        status = slot_write(fs, entry.cluster, 1, parent);
    }
    if (!status)
        status = remove_slots(fs, source, &entry);
    if (status < 0)
        fs->unsafe = 1;
    return status;
}

static int fat_truncate (
    void *context, const char *path
)
{
    fat_t *fs = context;
    fs->read_generation++;
    uint32_t dir;
    const char *name;
    int status = writable_parent(fs, path, &dir, &name);
    if (status < 0)
        return status;
    record_t entry;
    status = find(fs, dir, name, &entry);
    if (status < 0)
        return status;
    if (entry.info.readonly)
        return K_READONLY;
    status = begin_change(fs);
    if (status < 0)
        return status;
    entry_set_cluster(entry.raw, 0);
    store32(entry.raw + 28, 0);
    status = slot_write(fs, dir, entry.slot, entry.raw);
    return status < 0 ? status
                      : free_chain(fs, entry.cluster);
}

static int write_data (
    fat_t *fs,
    uint32_t first,
    uint64_t offset,
    const uint8_t *in,
    size_t left
)
{
    uint32_t cluster;
    int status = chain_nth(
        fs, first, offset / cluster_bytes(fs), &cluster
    );
    if (status <= 0)
        return status < 0 ? status : K_CORRUPT;
    while (left)
    {
        uint32_t within = offset % cluster_bytes(fs);
        uint64_t lba = cluster_lba(fs, cluster) +
                       within / fs->sector_size;
        size_t index = within % fs->sector_size;
        size_t bytes = fs->sector_size - index;
        if (bytes > left)
            bytes = left;
        if (!index && bytes == fs->sector_size)
            status = write_sector(fs, lba, in);
        else
        {
            status = cached(fs, lba);
            if (!status)
            {
                memcpy(fs->sector + index, in, bytes);
                status = write_sector(fs, lba, fs->sector);
            }
        }
        if (status < 0)
            return status;
        left -= bytes;
        in += bytes;
        offset += bytes;
        if (left && offset % cluster_bytes(fs) == 0)
        {
            status = next_cluster(fs, cluster, &cluster);
            if (status < 0 || !cluster)
                return status < 0 ? status : K_CORRUPT;
        }
    }
    return 0;
}

static int64_t fat_write (
    void *context,
    const char *path,
    uint64_t offset,
    const void *buffer,
    size_t size
)
{
    fat_t *fs = context;
    fs->read_generation++;
    uint32_t dir;
    const char *name;
    int status = writable_parent(fs, path, &dir, &name);
    if (status < 0)
        return status;
    record_t entry;
    status = find(fs, dir, name, &entry);
    if (status < 0)
        return status;
    if (entry.info.readonly)
        return K_READONLY;
    if (offset > entry.info.size ||
        size > UINT32_MAX - offset)
        return K_RANGE;
    if (!size)
        return 0;
    uint64_t end = offset + size;
    uint32_t needed =
        (end + cluster_bytes(fs) - 1) / cluster_bytes(fs);
    uint32_t length, tail;
    status =
        chain_length(fs, entry.cluster, &length, &tail);
    if (status < 0)
        return status;
    if (needed > length &&
        needed - length > fs->free_clusters)
        return K_NOSPACE;
    status = begin_change(fs);
    if (status < 0)
        return status;
    if (needed > length)
    {
        uint32_t extra;
        status = build_chain(fs, needed - length, &extra);
        if (status < 0)
            return status;
        if (tail)
        {
            status = table_set(fs, tail, extra);
            if (status < 0)
                return status;
        }
        else
            entry.cluster = extra;
    }
    status =
        write_data(fs, entry.cluster, offset, buffer, size);
    if (!status && end > entry.info.size)
    {
        entry_set_cluster(entry.raw, entry.cluster);
        store32(entry.raw + 28, end);
        status = slot_write(fs, dir, entry.slot, entry.raw);
    }
    if (status < 0)
        fs->unsafe = 1;
    return status < 0 ? status : (int64_t)size;
}

static int mark_chain (
    fat_t *fs,
    uint8_t *seen,
    uint32_t cluster,
    uint64_t size
)
{
    uint32_t count = 0;
    while (cluster)
    {
        if (!valid_cluster(fs, cluster))
            return K_CORRUPT;
        uint32_t index = cluster - 2;
        uint8_t mask = 1U << (index & 7);
        if (seen[index >> 3] & mask)
            return K_CORRUPT;
        seen[index >> 3] |= mask;
        count++;
        int status = next_cluster(fs, cluster, &cluster);
        if (status < 0)
            return status;
    }
    return size <= (uint64_t)count * cluster_bytes(fs)
               ? 0
               : K_CORRUPT;
}

static int check_dot (
    fat_t *fs, uint32_t dir, uint32_t parent
)
{
    uint8_t raw[32];
    int status = slot_read(fs, dir, 0, raw);
    if (status <= 0 || raw[0] != '.' || raw[1] != ' ' ||
        !(raw[11] & FAT_DIR) || entry_cluster(raw) != dir)
        return status < 0 ? status : K_CORRUPT;
    status = parent_slot(fs, dir, raw);
    if (status < 0)
        return status;
    uint32_t actual = entry_cluster(raw);
    if (!actual)
        actual = fs->root;
    return actual == parent ? 0 : K_CORRUPT;
}

static int walk_owners (
    fat_t *fs, uint8_t *seen
)
{
    struct directory_cursor
    {
        uint32_t cluster;
        uint64_t position;
    };
    unsigned capacity = FS_MAX_PATH / 2;
    struct directory_cursor *stack =
        kmalloc(capacity * sizeof(*stack));
    if (!stack)
        return K_NOMEM;
    unsigned depth = 1;
    stack[0] = (struct directory_cursor){fs->root, 0};
    int status = mark_chain(fs, seen, fs->root, 0);
    while (depth && !status)
    {
        struct directory_cursor *current =
            &stack[depth - 1];
        record_t entry;
        status = record_next(
            fs, current->cluster, &current->position, &entry
        );
        if (status < 0)
            break;
        if (!status)
        {
            depth--;
            continue;
        }
        status = mark_chain(
            fs, seen, entry.cluster, entry.info.size
        );
        if (!status && entry.info.type == FS_DIRECTORY)
        {
            status = check_dot(fs,
                               entry.cluster,
                               current->cluster);
            if (!status && depth == capacity)
                status = K_UNSUPPORTED;
            if (!status)
                stack[depth++] = (struct directory_cursor){
                    entry.cluster, 0};
        }
    }
    kfree(stack);
    return status;
}

static int validate_allocation (
    fat_t *fs, const uint8_t *seen
)
{
    uint32_t entries = fs->sector_size / 4;
    for (uint32_t first = 0; first < fs->clusters + 2;
         first += entries)
    {
        uint32_t unused;
        int status = table_get(fs, first, &unused);
        if (status < 0)
            return status;
        if (fs->mirrored && fs->fats == 2)
        {
            status = cached(fs,
                            fs->reserved + fs->fat_sectors +
                                first / entries);
            if (status < 0)
                return status;
        }
        for (uint32_t i = first;
             i < first + entries && i < fs->clusters + 2;
             i++)
        {
            uint32_t offset = (i - first) * 4;
            uint32_t value =
                le32(fs->fat + offset) & FAT_MASK;
            if (fs->mirrored && fs->fats == 2 &&
                value !=
                    (le32(fs->sector + offset) & FAT_MASK))
                return K_CORRUPT;
            if (i < 2)
                continue;
            uint32_t index = i - 2;
            int owned =
                (seen[index >> 3] >> (index & 7)) & 1;
            if ((!owned && value && value != FAT_BAD) ||
                (owned && !value))
                return K_CORRUPT;
            if (!value)
                fs->free_clusters++;
        }
    }
    return 0;
}

static int audit_writable (
    fat_t *fs
)
{
    uint32_t flags;
    int status = table_get(fs, 1, &flags);
    if (status < 0)
        return status;
    if ((flags & (FAT_CLEAN | FAT_NO_ERROR)) !=
        (FAT_CLEAN | FAT_NO_ERROR))
        return K_CORRUPT;
    size_t bytes = (fs->clusters + 7) / 8;
    uint8_t *seen = kmalloc(bytes);
    if (!seen)
        return K_NOMEM;
    memset(seen, 0, bytes);
    status = walk_owners(fs, seen);
    if (!status)
        status = validate_allocation(fs, seen);
    kfree(seen);
    return status;
}

static int update_fsinfo (
    fat_t *fs, uint32_t lba
)
{
    if (!lba || lba >= fs->reserved)
        return 0;
    int status = cached(fs, lba);
    if (status < 0)
        return status;
    if (le32(fs->sector) != 0x41615252 ||
        le32(fs->sector + 484) != 0x61417272 ||
        le32(fs->sector + 508) != 0xAA550000)
        return 0;
    store32(fs->sector + 488, fs->free_clusters);
    store32(fs->sector + 492,
            fs->free_clusters ? fs->hint : UINT32_MAX);
    return write_sector(fs, lba, fs->sector);
}

static int fat_sync (
    void *context
)
{
    fat_t *fs = context;
    if (!fs->writable)
        return 0;
    if (fs->unsafe)
    {
        flush_device(fs);
        return K_IO;
    }
    if (!fs->dirty)
        return flush_device(fs);
    int status = update_fsinfo(fs, fs->fsinfo);
    if (!status && fs->fsinfo && fs->backup)
        status = update_fsinfo(fs, fs->backup + fs->fsinfo);
    if (!status)
        status = flush_device(fs);
    uint32_t flags;
    if (!status)
        status = table_get(fs, 1, &flags);
    if (!status)
        status = table_set(fs, 1, flags | FAT_CLEAN);
    if (!status)
        status = flush_device(fs);
    if (status < 0)
        fs->unsafe = 1;
    else
        fs->dirty = 0;
    return status;
}

static void fat_release (
    void *context
)
{
    kfree(context);
}

int fat32_mount (
    const block_device_t *device,
    int writable,
    const fs_ops_t **ops,
    void **context
)
{
    static const fs_ops_t operations = {
        .stat = fat_stat,
        .readdir = fat_readdir,
        .read = fat_read,
        .write = fat_write,
        .create = fat_create,
        .remove = fat_remove,
        .rename = fat_rename,
        .truncate = fat_truncate,
        .sync = fat_sync,
        .release = fat_release};
    if (writable && !device->writable)
        return K_READONLY;
    fat_t *fs = kmalloc(sizeof(*fs));
    if (!fs)
        return K_NOMEM;
    *fs = (fat_t){0};
    int status = block_read(device, 0, 1, fs->sector);
    if (!status)
        status = geometry(device, fs->sector, fs);
    uint32_t reserved0, reserved1, count, tail;
    uint8_t media = status == 0 ? fs->sector[21] : 0;
    if (!status)
        status = table_get(fs, 0, &reserved0);
    if (!status)
        status = table_get(fs, 1, &reserved1);
    if (!status &&
        (reserved0 != (0x0FFFFF00U | media) ||
         (reserved1 & 0x03FFFFFFU) != 0x03FFFFFFU))
        status = K_CORRUPT;
    if (!status)
        status = chain_length(fs, fs->root, &count, &tail);
    if (!status && writable)
        status = audit_writable(fs);
    if (status < 0)
    {
        kfree(fs);
        return status;
    }
    fs->writable = writable;
    *ops = &operations;
    *context = fs;
    return 0;
}

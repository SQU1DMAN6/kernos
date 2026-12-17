#include "../include/block.h"
#include "../include/clock.h"
#include "../include/disk_endian.h"
#include "../include/fat32.h"
#include "../include/memory.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/storage.h"
#include "../include/string.h"

#define PARTITION_LIMIT 128
#define MAX_TABLE_BYTES (256 * 1024)

typedef struct
{
    uint64_t first, last, table;
    uint32_t count, size, checksum;
    uint8_t guid[16];
} gpt_t;

static storage_info_t disks[BLOCK_DEVICE_LIMIT];
static storage_info_t partitions[PARTITION_LIMIT];
static size_t partition_count;
static int inventory_truncated;
static int disconnected[BLOCK_DEVICE_LIMIT];
static block_device_t partition_devices[PARTITION_LIMIT];

static int slice_read (
    void *context, uint64_t lba, uint32_t count, void *data
)
{
    const storage_info_t *info = context;
    return block_read(block_device(info->disk),
                      info->start_lba + lba,
                      count,
                      data);
}

static int slice_write (
    void *context,
    uint64_t lba,
    uint32_t count,
    const void *data
)
{
    const storage_info_t *info = context;
    return block_write(block_device(info->disk),
                       info->start_lba + lba,
                       count,
                       data);
}

static int slice_flush (
    void *context
)
{
    const storage_info_t *info = context;
    return block_flush(block_device(info->disk));
}

static void identify_partition (
    size_t index
)
{
    static const block_ops_t ops = {
        slice_read, slice_write, slice_flush};
    storage_info_t *info = &partitions[index];
    block_device_t *part = &partition_devices[index];
    *part =
        (block_device_t){.ops = &ops,
                         .context = info,
                         .sectors = info->sectors,
                         .sector_size = info->sector_size,
                         .writable = info->writable};
    info->table_status = fat32_probe(part);
    if (!info->table_status)
        info->filesystem = STORAGE_FAT32;
}

static int zero_guid (
    const uint8_t *guid
)
{
    for (unsigned i = 0; i < 16; i++)
        if (guid[i])
            return 0;
    return 1;
}

static int same_bytes (
    const uint8_t *a, const uint8_t *b, size_t size
)
{
    for (size_t i = 0; i < size; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static uint32_t crc32 (
    const uint8_t *data, size_t size
)
{
    uint32_t crc = UINT32_MAX;
    while (size--)
    {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320U & -(crc & 1));
    }
    return ~crc;
}

static int protective_mbr (
    const block_device_t *disk, uint8_t *sector
)
{
    int status = block_read(disk, 0, 1, sector);
    if (status < 0)
        return status;
    if (sector[510] != 0x55 || sector[511] != 0xAA)
        return K_UNSUPPORTED;
    unsigned found = 0;
    uint64_t size = disk->sectors - 1;
    for (unsigned i = 0; i < 4; i++)
    {
        const uint8_t *p = sector + 446 + i * 16;
        if (!p[4])
            continue;
        if (p[4] != 0xEE)
            return K_UNSUPPORTED; // Includes hybrid MBRs.
        if (++found != 1 || p[0] || le32(p + 8) != 1 ||
            le32(p + 12) !=
                (size > UINT32_MAX ? UINT32_MAX : size))
            return K_CORRUPT;
    }
    return found ? 0 : K_UNSUPPORTED;
}

static int header (
    const block_device_t *disk,
    uint64_t lba,
    gpt_t *out,
    uint8_t *sector
)
{
    int status = block_read(disk, lba, 1, sector);
    if (status < 0)
        return status;
    uint64_t last = disk->sectors - 1;
    uint32_t size = le32(sector + 12),
             checksum = le32(sector + 16);
    if (!strncmp((const char *)sector, "EFI PART", 8) ||
        le32(sector + 8) != 0x10000 || size < 92 ||
        size > disk->sector_size || le32(sector + 20) ||
        le64(sector + 24) != lba ||
        le64(sector + 32) != (lba == 1 ? last : 1) ||
        zero_guid(sector + 56))
        return K_CORRUPT;
    store32(sector + 16, 0);
    if (crc32(sector, size) != checksum)
        return K_CORRUPT;

    *out = (gpt_t){.first = le64(sector + 40),
                   .last = le64(sector + 48),
                   .table = le64(sector + 72),
                   .count = le32(sector + 80),
                   .size = le32(sector + 84),
                   .checksum = le32(sector + 88)};
    memcpy(out->guid, sector + 56, 16);
    if (out->first < 2 || out->first > out->last ||
        out->last >= last || out->size < 128 ||
        (out->size & (out->size - 1)) || !out->count ||
        out->count > MAX_TABLE_BYTES / out->size)
        return K_CORRUPT;
    uint32_t bytes = out->count * out->size;
    uint64_t reserved = bytes < 16384 ? 16384 : bytes;
    uint64_t sectors = (reserved + disk->sector_size - 1) /
                       disk->sector_size;
    if (lba == 1)
    {
        if (out->table < 2 || out->table >= out->first ||
            sectors > out->first - out->table)
            return K_CORRUPT;
    }
    else if (out->table <= out->last ||
             out->table >= last ||
             sectors > last - out->table)
        return K_CORRUPT;
    return 0;
}

static int collect (
    unsigned index, const gpt_t *gpt, const uint8_t *entries
)
{
    size_t start = partition_count;
    for (uint32_t i = 0; i < gpt->count; i++)
    {
        const uint8_t *p = entries + (size_t)i * gpt->size;
        if (zero_guid(p))
            continue;
        uint64_t begin = le64(p + 32), end = le64(p + 40);
        int status = K_CORRUPT;
        if (zero_guid(p + 16) || begin < gpt->first ||
            end > gpt->last || begin > end)
            goto rejected;
        for (size_t j = start; j < partition_count; j++)
        {
            const storage_info_t *existing = &partitions[j];
            if (begin <= existing->end_lba &&
                end >= existing->start_lba)
                goto rejected;
        }
        if (partition_count == PARTITION_LIMIT)
        {
            inventory_truncated = 1;
            status = K_NOSPACE;
            goto rejected;
        }

        const block_device_t *device = block_device(index);
        storage_info_t *info = &partitions[partition_count];
        *info = (storage_info_t){
            .kind = STORAGE_PARTITION,
            .disk = index,
            .transport = device->transport,
            .namespace_id = device->namespace_id,
            .number = partition_count,
            .start_lba = begin,
            .end_lba = end,
            .sectors = end - begin + 1,
            .sector_size = device->sector_size,
            .writable = device->writable &&
                        !(le64(p + 48) & (1ULL << 60))};
        memcpy(info->type_guid, p, 16);
        memcpy(info->guid, p + 16, 16);
        partition_count++;
        continue;
    rejected:
        partition_count = start;
        return status;
    }
    return 0;
}

static int scan_disk (
    unsigned index
)
{
    const block_device_t *disk = block_device(index);
    uint8_t scratch[BLOCK_MAX_SECTOR];
    if (disk->sectors < 6)
        return K_UNSUPPORTED;
    int status = protective_mbr(disk, scratch);
    if (status < 0)
        return status;
    gpt_t a, b;
    status = header(disk, 1, &a, scratch);
    if (status < 0)
        return status;
    status = header(disk, disk->sectors - 1, &b, scratch);
    if (status < 0)
        return status;
    if (!same_bytes(a.guid, b.guid, 16) ||
        a.count != b.count || a.size != b.size ||
        a.first != b.first || a.last != b.last ||
        a.checksum != b.checksum)
        return K_CORRUPT;

    uint32_t size = a.count * a.size;
    uint32_t sectors =
        (size + disk->sector_size - 1) / disk->sector_size;
    uint8_t *entries = kmalloc(sectors * disk->sector_size);
    if (!entries)
        return K_NOMEM;
    status = block_read(disk, a.table, sectors, entries);
    if (!status && crc32(entries, size) != a.checksum)
        status = K_CORRUPT;
    for (uint32_t i = 0; !status && i < sectors; i++)
    {
        status = block_read(disk, b.table + i, 1, scratch);
        uint32_t offset = i * disk->sector_size;
        uint32_t remain = size - offset;
        if (!status &&
            !same_bytes(entries + offset,
                        scratch,
                        remain < disk->sector_size
                            ? remain
                            : disk->sector_size))
            status = K_CORRUPT;
    }
    if (!status)
        status = collect(index, &a, entries);
    kfree(entries);
    if (!status)
        memcpy(disks[index].guid, a.guid, 16);
    return status;
}

void storage_init (
    void
)
{
    for (size_t i = 0; i < block_count(); i++)
    {
        const block_device_t *disk = block_device(i);
        disks[i] = (storage_info_t){
            .kind = STORAGE_DISK,
            .disk = i,
            .transport = disk->transport,
            .namespace_id = disk->namespace_id,
            .sectors = disk->sectors,
            .end_lba = disk->sectors - 1,
            .sector_size = disk->sector_size,
            .writable = disk->writable};
        strcpy(disks[i].model, disk->model);
        disks[i].table_status = scan_disk(i);
    }
    for (size_t i = 0; i < partition_count; i++)
        identify_partition(i);
    serial_write_string("[ STORAGE ] Partitions accepted ");
    serial_write_hex32(partition_count);
    serial_write_char('\n');
}

int storage_list (
    size_t index, storage_info_t *info
)
{
    if (!info)
        return K_INVALID;
    size_t count = block_count();
    if (index < count)
        *info = disks[index];
    else if (index - count < partition_count)
        *info = partitions[index - count];
    else
        return 0;
    return 1;
}

void storage_poll (
    void
)
{
    static uint64_t next_poll;
    uint64_t now = clock_ms();
    if (now < next_poll)
    {
        return;
    }
    next_poll = now + 250;
    for (size_t i = 0; i < block_count(); i++)
    {
        const block_device_t *disk = block_device(i);
        if (disconnected[i] || !disk->present ||
            disk->present(disk->context))
        {
            continue;
        }
        disconnected[i] = 1;
        disks[i].writable = 0;
        disks[i].table_status = K_IO;
        serial_write_string("[ STORAGE ] Device removed ");
        serial_write_hex32(i);
        serial_write_char('\n');
        for (size_t j = 0; j < partition_count; j++)
        {
            storage_info_t *part = &partitions[j];
            if (part->disk == i)
            {
                part->table_status = K_IO;
                part->mode = STORAGE_UNMOUNTED;
                part->writable = 0;
                vfs_disconnect(j);
            }
        }
    }
}

int storage_mount (
    unsigned index, int writable
)
{
    if (index >= partition_count)
        return K_PARTITION;
    storage_info_t *info = &partitions[index];
    if (info->mode != STORAGE_UNMOUNTED)
        return K_BUSY;
    if (info->table_status < 0)
        return info->table_status;
    if (writable && !info->writable)
        return K_READONLY;
    const fs_ops_t *ops;
    void *context;
    int status = fat32_mount(
        &partition_devices[index], writable, &ops, &context
    );
    if (status < 0)
        return status;
    status = vfs_mount(index, ops, context, !writable);
    if (status < 0)
    {
        ops->release(context);
        return status;
    }
    info->mode = writable ? STORAGE_RW : STORAGE_RO;
    return 0;
}

int storage_unmount (
    unsigned index
)
{
    if (index >= partition_count)
        return K_PARTITION;
    int status = vfs_unmount(index);
    if (!status)
        partitions[index].mode = STORAGE_UNMOUNTED;
    return status;
}

static int hex_digit (
    char digit
)
{
    if (digit >= '0' && digit <= '9')
    {
        return digit - '0';
    }
    if (digit >= 'A' && digit <= 'F')
    {
        return digit - 'A' + 10;
    }
    return digit >= 'a' && digit <= 'f' ? digit - 'a' + 10
                                        : -1;
}

static int parse_uuid (
    const char *text, uint8_t guid[16]
)
{
    if (strlen(text) != 36)
    {
        return 0;
    }
    // GPT stores the first three fields least significant
    // byte first. The remaining eight bytes retain their
    // order.
    static const uint8_t order[] = {3,
                                    2,
                                    1,
                                    0,
                                    5,
                                    4,
                                    7,
                                    6,
                                    8,
                                    9,
                                    10,
                                    11,
                                    12,
                                    13,
                                    14,
                                    15};
    for (unsigned i = 0; i < sizeof(order); i++)
    {
        if ((i == 4 || i == 6 || i == 8 || i == 10) &&
            *text++ != '-')
        {
            return 0;
        }
        int high = hex_digit(*text++),
            low = hex_digit(*text++);
        if (high < 0 || low < 0)
        {
            return 0;
        }
        guid[order[i]] = (high << 4) | low;
    }
    return !zero_guid(guid);
}

int storage_find_uuid (
    const char *uuid, unsigned *partition
)
{
    uint8_t guid[16];
    if (!parse_uuid(uuid, guid))
    {
        return K_INVALID;
    }
    if (inventory_truncated)
    {
        return K_NOSPACE;
    }
    size_t match = partition_count;
    for (size_t i = 0; i < partition_count; i++)
    {
        if (same_bytes(guid,
                       partitions[i].guid,
                       sizeof(guid)))
        {
            if (match != partition_count)
            {
                return K_AMBIGUOUS;
            }
            match = i;
        }
    }
    if (match == partition_count)
    {
        return K_NOENT;
    }
    *partition = match;
    return 0;
}

int storage_mount_uuid (
    const char *uuid, int writable
)
{
    unsigned partition;
    int status = storage_find_uuid(uuid, &partition);
    if (status < 0)
    {
        return status;
    }
    storage_mode_t mode = partitions[partition].mode;
    if (mode != STORAGE_UNMOUNTED)
    {
        return mode == STORAGE_RO && writable ? K_READONLY
                                              : 0;
    }
    return storage_mount(partition, writable);
}

int storage_alias_root (
    unsigned partition
)
{
    if (partition >= partition_count)
    {
        return K_PARTITION;
    }

    int mounted =
        partitions[partition].mode == STORAGE_UNMOUNTED;
    int status = mounted ? storage_mount(partition, 0) : 0;
    if (status < 0)
    {
        return status;
    }
    status = vfs_bind_root(partition);
    if (status < 0 && mounted)
    {
        storage_unmount(partition);
    }
    return status;
}

int storage_boot_root (
    const boot_info_t *boot
)
{
    char root[sizeof(
        "PARTUUID=00000000-0000-0000-0000-000000000000"
    )];
    char mode[3];
    int selected =
        boot_option_value(boot, "root", root, sizeof(root));
    if (!selected)
    {
        return 0;
    }
    int access = boot_option_value(
        boot, "rootmode", mode, sizeof(mode)
    );
    int writable = access == 1 && strcmp(mode, "rw");
    if (selected < 0 || !strncmp(root, "PARTUUID=", 9) ||
        access < 0 ||
        (access && !writable && !strcmp(mode, "ro")))
    {
        return K_INVALID;
    }
    unsigned partition;
    int status = storage_find_uuid(root + 9, &partition);
    if (!status)
    {
        status = storage_mount(partition, writable);
    }
    if (!status)
    {
        status = vfs_bind_root(partition);
        if (status < 0)
        {
            storage_unmount(partition);
        }
    }
    return status < 0 ? status : 1;
}

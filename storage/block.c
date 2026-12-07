#include "../include/block.h"
#include "../include/status.h"

static block_device_t devices[BLOCK_DEVICE_LIMIT];
static size_t count;

int block_register (
    const block_device_t *device
)
{
    if (!device || !device->ops || !device->ops->read ||
        !device->sectors ||
        (device->sector_size != 512 &&
         device->sector_size != 4096) ||
        device->sectors >
            UINT64_MAX / device->sector_size ||
        (device->writable &&
         (!device->ops->write || !device->ops->flush)))
        return K_INVALID;
    if (count == BLOCK_DEVICE_LIMIT)
        return K_NOSPACE;
    devices[count++] = *device;
    return 0;
}

size_t block_count (
    void
)
{
    return count;
}

const block_device_t *block_device (
    size_t index
)
{
    return index < count ? &devices[index] : 0;
}

static int check (
    const block_device_t *device,
    uint64_t lba,
    uint32_t count,
    const void *data
)
{
    if (!device || !device->ops || (!data && count))
        return K_INVALID;
    if (lba > device->sectors ||
        count > device->sectors - lba)
        return K_RANGE;
    return 0;
}

int block_read (
    const block_device_t *device,
    uint64_t lba,
    uint32_t count,
    void *data
)
{
    int status = check(device, lba, count, data);
    return status < 0 || !count
               ? status
               : device->ops->read(
                     device->context, lba, count, data
                 );
}

int block_write (
    const block_device_t *device,
    uint64_t lba,
    uint32_t count,
    const void *data
)
{
    int status = check(device, lba, count, data);
    if (status < 0 || !count)
        return status;
    if (!device->writable)
        return K_READONLY;
    return device->ops->write(
        device->context, lba, count, data
    );
}

int block_flush (
    const block_device_t *device
)
{
    if (!device || !device->ops)
        return K_INVALID;
    return device->writable
               ? device->ops->flush(device->context)
               : 0;
}

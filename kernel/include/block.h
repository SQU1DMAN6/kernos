#ifndef KERNOS_BLOCK_H
#define KERNOS_BLOCK_H

#include <stddef.h>
#include <stdint.h>

#define BLOCK_MAX_SECTOR 4096
#define BLOCK_DEVICE_LIMIT 16

typedef enum
{
    BLOCK_SATA,
    BLOCK_NVME
} block_transport_t;
typedef struct block_device block_device_t;

typedef struct
{
    int (*read)(void *, uint64_t, uint32_t, void *);
    int (*write)(void *, uint64_t, uint32_t, const void *);
    int (*flush)(void *);
} block_ops_t;

struct block_device
{
    const block_ops_t *ops;
    void *context;
    uint64_t sectors;
    uint32_t sector_size;
    int writable;
    block_transport_t transport;
    uint32_t namespace_id;
    char model[41];
    int (*present)(void *);
};

int block_register (const block_device_t *device);
size_t block_count (void);
const block_device_t *block_device (size_t index);
int block_read (const block_device_t *device,
                uint64_t lba,
                uint32_t count,
                void *data);
int block_write (const block_device_t *device,
                 uint64_t lba,
                 uint32_t count,
                 const void *data);
int block_flush (const block_device_t *device);
void ahci_init (void);
void nvme_init (void);

#endif

#ifndef KERNOS_I2C_DESIGNWARE_H
#define KERNOS_I2C_DESIGNWARE_H

#include <stddef.h>
#include <stdint.h>

typedef struct
{
    void *context;
    uint32_t (*read)(void *context, unsigned offset);
    void (*write)(void *context,
                  unsigned offset,
                  uint32_t value);
    unsigned receive_depth;
    uint32_t abort_source;
    int enabled;
} dw_i2c_t;

int dw_i2c_open (dw_i2c_t *bus, uint8_t address);
void dw_i2c_close (dw_i2c_t *bus);
int dw_i2c_transfer (dw_i2c_t *bus,
                     const uint8_t *output,
                     size_t written,
                     uint8_t *input,
                     size_t requested,
                     unsigned timeout_ms);

#endif

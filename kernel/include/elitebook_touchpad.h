#ifndef KERNOS_ELITEBOOK_TOUCHPAD_H
#define KERNOS_ELITEBOOK_TOUCHPAD_H

#include "acpi.h"
#include "hid_i2c.h"

typedef struct
{
    uint64_t base;
    uint32_t size, offset;
} elitebook_nvs_field_t;

typedef struct
{
    elitebook_nvs_field_t gpdi, wiring, sideband, chipset,
        mmio32, mmio32_length;
} elitebook_nvs_t;

int elitebook_touchpad_nvs (const acpi_table_t *dsdt,
                            elitebook_nvs_t *resources);
uint64_t elitebook_touchpad_pad (uint64_t sideband,
                                 uint32_t gpio);
void elitebook_touchpad_capture (void);
const char *
elitebook_touchpad_bind (const boot_info_t *boot,
                         hid_i2c_pointer_t *device);

#endif

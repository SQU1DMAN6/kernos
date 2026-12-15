#ifndef ACPI_H
#define ACPI_H

#include "boot.h"
#include <stdint.h>

typedef struct
{
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator;
    uint32_t creator_revision;
} __attribute__((packed)) acpi_table_t;

void acpi_init (const boot_info_t *boot);
const acpi_table_t *acpi_find (const char signature[4]);
const acpi_table_t *acpi_dsdt (const acpi_table_t *fadt);
int acpi_has_legacy_keyboard (void);
// Issues S5 and returns only if firmware leaves the CPU
// running.
int acpi_s5_values (const acpi_table_t *table,
                    unsigned values[2]);
const char *acpi_request_s5 (void);

#endif

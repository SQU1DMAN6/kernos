#include "../kernel/include/elitebook_touchpad.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main (
    int argc, char **argv
)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    static uint8_t bytes[262144];
    size_t length = fread(bytes, 1, sizeof(bytes), file);
    assert(!ferror(file) && !fclose(file));
    acpi_table_t *dsdt = (acpi_table_t *)bytes;
    assert(length >= sizeof(*dsdt) &&
           dsdt->length == length);
    elitebook_nvs_t nvs;
    assert(elitebook_touchpad_nvs(dsdt, &nvs));
    printf("Captured DSDT GNVS %#llx + %#x and PNVA %#llx "
           "+ %#x\n",
           (unsigned long long)nvs.gpdi.base,
           nvs.gpdi.offset,
           (unsigned long long)nvs.sideband.base,
           nvs.sideband.offset);
    assert(nvs.gpdi.offset == 0x471);
    assert(nvs.sideband.offset + 8 <= nvs.sideband.size);
    assert(elitebook_touchpad_pad(
               0xFD000000, (4 << 10) | (1 << 7) | 7
           ) == 0xFD750800);
    assert(!elitebook_touchpad_pad(
        0xFD000000, (4 << 10) | (1 << 7) | 24
    ));
    assert(!elitebook_touchpad_pad(UINT64_MAX,
                                   (4 << 10) | 7));
    assert(!elitebook_touchpad_pad(0xFD000000, UINT32_MAX));
    dsdt->oem_table_id[0] = 'X';
    assert(!elitebook_touchpad_nvs(dsdt, &nvs));
    puts("EliteBook firmware scope and GPIO bounds passed");
}

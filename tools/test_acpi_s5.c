#include "../kernel/include/acpi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// The kernel's string predicates return true on equality.
int kernos_strncmp (
    const char *a, const char *b, size_t size
)
{
    return strncmp(a, b, size) == 0;
}

static int decode (
    const uint8_t *aml, size_t bytes, unsigned values[2]
)
{
    uint8_t table[256] = {0};
    acpi_table_t *header = (void *)table;
    assert(bytes <= sizeof(table) - sizeof(*header));
    header->length = sizeof(*header) + bytes;
    memcpy(table + sizeof(*header), aml, bytes);
    return acpi_s5_values(header, values);
}

int main (
    int argc, char **argv
)
{
    assert(argc == 2);
    static uint8_t captured[1024 * 1024];
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t length =
        fread(captured, 1, sizeof(captured), file);
    fclose(file);
    const acpi_table_t *table = (const void *)captured;
    assert(length >= sizeof(*table) &&
           table->length == length);
    unsigned values[2];
    assert(acpi_s5_values(table, values) &&
           values[0] == 7 && values[1] == 0);
    puts("Captured EliteBook DSDT resolves root S5 to 7/0");

    const uint8_t simple[] = {
        8, '_', 'S', '5', '_', 0x12, 5, 3, 1, 0, 0};
    assert(decode(simple, sizeof(simple), values) &&
           values[0] == 1 && values[1] == 0);
    assert(!decode(simple, sizeof(simple) - 1, values));
    const uint8_t invalid[] = {
        8, '_', 'S', '5', '_', 0x12, 6, 3, 0x0A, 8, 0, 0};
    assert(!decode(invalid, sizeof(invalid), values));
    const uint8_t hidden[] = {
        8,   'B', 'U', 'F', '_',  0x11, 14, 0x0A, 11, 8,
        '_', 'S', '5', '_', 0x12, 5,    3,  1,    0,  0};
    assert(!decode(hidden, sizeof(hidden), values));
    puts("Static S5, truncation, invalid value and "
         "embedded decoy checks passed");
}

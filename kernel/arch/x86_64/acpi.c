#include "../../include/acpi.h"
#include "../../include/disk_endian.h"
#include "../../include/paging.h"
#include "../../include/string.h"

#include <stdint.h>

#define TABLE_SIZE_LIMIT (1024 * 1024)

struct rsdp
{
    char signature[8];
    uint8_t checksum;
    char oem[6];
    uint8_t revision;
    uint32_t rsdt;
    uint32_t length;
    uint64_t xsdt;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} __attribute__((packed));

static const acpi_table_t *root;
static unsigned entry_size;

static int matches (
    const char *actual, const char *expected, size_t length
)
{
    for (size_t i = 0; i < length; i++)
    {
        if (actual[i] != expected[i])
            return 0;
    }
    return 1;
}

static int checksum_ok (
    const void *data, size_t length
)
{
    const uint8_t *bytes = data;
    uint8_t sum = 0;
    for (size_t i = 0; i < length; i++)
        sum += bytes[i];
    return sum == 0;
}

static const void *table_data (
    uint64_t address, size_t length
)
{
    uint64_t limit = physical_address_limit();
    if (address < PAGE_SIZE || address >= limit ||
        length > limit - address)
        return 0;
    if (address + length <= BOOT_IDENTITY_LIMIT)
        return (const void *)(uintptr_t)address;
    return vm_map_physical(address, length, VM_RAM);
}

static const acpi_table_t *read_table (
    uint64_t address, const char signature[4]
)
{
    const acpi_table_t *header =
        table_data(address, sizeof(*header));
    if (!header)
        return 0;
    uint32_t length = header->length;
    int correct = matches(header->signature, signature, 4);
    if (address + sizeof(*header) > BOOT_IDENTITY_LIMIT)
        vm_unmap((void *)header, sizeof(*header));

    if (!correct || length < sizeof(*header) ||
        length > TABLE_SIZE_LIMIT)
        return 0;

    const acpi_table_t *table = table_data(address, length);
    if (!table)
        return 0;
    if (!checksum_ok(table, length))
    {
        if (address + length > BOOT_IDENTITY_LIMIT)
            vm_unmap((void *)table, length);
        return 0;
    }
    return table;
}

static int set_root (
    const mb_tag_t *tag
)
{
    if (!tag || tag->size < sizeof(*tag) + 20)
        return 0;

    const struct rsdp *rsdp = (const void *)(tag + 1);
    if (!matches(rsdp->signature, "RSD PTR ", 8) ||
        !checksum_ok(rsdp, 20))
        return 0;

    uint32_t length = tag->size - sizeof(*tag);
    if (rsdp->revision >= 2 && length >= sizeof(*rsdp) &&
        rsdp->length >= sizeof(*rsdp) &&
        rsdp->length <= length &&
        checksum_ok(rsdp, rsdp->length))
    {
        root = read_table(rsdp->xsdt, "XSDT");
        entry_size = 8;
        if (root &&
            (root->length - sizeof(*root)) % entry_size ==
                0)
            return 1;
    }

    root = read_table(rsdp->rsdt, "RSDT");
    entry_size = 4;
    if (root &&
        (root->length - sizeof(*root)) % entry_size == 0)
        return 1;
    root = 0;
    return 0;
}

void acpi_init (
    const boot_info_t *boot
)
{
    if (!set_root(boot_find(boot, MB_ACPI_NEW)))
        set_root(boot_find(boot, MB_ACPI_OLD));
}

const acpi_table_t *acpi_find (
    const char signature[4]
)
{
    if (!root)
        return 0;

    const uint8_t *entries =
        (const uint8_t *)root + sizeof(*root);
    size_t size = root->length - sizeof(*root);
    for (size_t i = 0; i < size; i += entry_size)
    {
        uint64_t address = 0;
        memcpy(&address, entries + i, entry_size);
        const acpi_table_t *table =
            read_table(address, signature);
        if (table)
            return table;
    }
    return 0;
}

int acpi_has_legacy_keyboard (
    void
)
{
    const acpi_table_t *fadt = acpi_find("FACP");
    if (!fadt || fadt->revision < 2 || fadt->length < 111)
        return 1;
    const uint8_t *bytes = (const uint8_t *)fadt;

    // IA-PC boot architecture flags (WHAT?!)
    return (bytes[109] & 2) != 0;
}

const acpi_table_t *acpi_dsdt (
    const acpi_table_t *fadt
)
{
    if (fadt->length < 44)
        return 0;
    const uint8_t *bytes = (const void *)fadt;
    uint64_t address =
        fadt->length >= 148 ? le64(bytes + 140) : 0;
    if (!address)
        address = le32(bytes + 40);
    return read_table(address, "DSDT");
}

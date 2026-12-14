#include "../../include/acpi.h"
#include "../../include/clock.h"
#include "../../include/disk_endian.h"
#include "../../include/io.h"
#include "../../include/paging.h"
#include "../../include/serial.h"
#include "../../include/string.h"

enum
{
    SPACE_MEMORY = 0,
    SPACE_IO = 1,
    SCI_ENABLE = 1,
    SLEEP_TYPE = 7 << 10,
    SLEEP_ENABLE = 1 << 13,
    FADT_SMI_COMMAND = 48,
    FADT_ACPI_ENABLE = 52,
    FADT_PM1A_CONTROL = 64,
    FADT_PM1B_CONTROL = 68,
    FADT_PM1_CONTROL_LENGTH = 89,
    FADT_FLAGS = 112,
    FADT_X_PM1A_CONTROL = 172,
    FADT_X_PM1B_CONTROL = 184,
    FADT_HW_REDUCED = 1 << 20
};

typedef struct
{
    const uint8_t *at, *end;
} aml_t;

typedef struct
{
    uint64_t address;
    volatile void *mmio;
    unsigned space, bytes;
} pm1_t;

static int byte (
    aml_t *aml, unsigned *out
)
{
    if (aml->at == aml->end)
        return 0;
    *out = *aml->at++;
    return 1;
}

static int skip (
    aml_t *aml, size_t length
)
{
    if (length > (size_t)(aml->end - aml->at))
        return 0;
    aml->at += length;
    return 1;
}

static int package (
    aml_t *aml, aml_t *body
)
{
    const uint8_t *start = aml->at;
    unsigned lead;
    if (!byte(aml, &lead))
        return 0;
    unsigned following = lead >> 6;
    if (following && (lead & 0x30))
        return 0;
    unsigned length = lead & (following ? 15 : 63);
    for (unsigned i = 0; i < following; i++)
    {
        unsigned part;
        if (!byte(aml, &part))
            return 0;
        length |= part << (4 + i * 8);
    }
    if (length < (size_t)(aml->at - start) ||
        length > (size_t)(aml->end - start))
        return 0;
    *body = (aml_t){aml->at, start + length};
    aml->at = body->end;
    return 1;
}

static int name_char (
    uint8_t ch, unsigned position
)
{
    return ch == '_' || (ch >= 'A' && ch <= 'Z') ||
           (position && ch >= '0' && ch <= '9');
}

// Only the root namespace is interpreted. Other names are
// validated and skipped.
static int name (
    aml_t *aml, int *at_root, int *is_s5
)
{
    unsigned prefix;
    if (!byte(aml, &prefix))
        return 0;
    int absolute = prefix == '\\';
    if (absolute && !byte(aml, &prefix))
        return 0;
    if (at_root)
        *at_root = absolute && prefix == 0;
    if (is_s5)
        *is_s5 = 0;
    if (!prefix)
        return at_root && absolute;
    unsigned segments = 1;
    if (prefix == '.')
        segments = 2;
    else if (prefix == '/')
    {
        if (!byte(aml, &segments) || !segments)
            return 0;
    }
    else
        aml->at--;
    const uint8_t *start = aml->at;
    if (!skip(aml, segments * 4))
        return 0;
    for (unsigned i = 0; i < segments * 4; i++)
        if (!name_char(start[i], i % 4))
            return 0;
    if (is_s5)
        *is_s5 = segments == 1 &&
                 strncmp((const char *)start, "_S5_", 4);
    return 1;
}

static int integer (
    aml_t *aml, uint64_t *value
)
{
    unsigned op;
    if (!byte(aml, &op))
        return 0;
    switch (op)
    {
    case 0:
        *value = 0;
        return 1;
    case 1:
        *value = 1;
        return 1;
    case 0xFF:
        *value = UINT64_MAX;
        return 1;
    }
    unsigned length = op == 0x0E ? 8
                      : op >= 0x0A && op <= 0x0C
                          ? 1U << (op - 0x0A)
                          : 0;
    const uint8_t *data = aml->at;
    if (!length || !skip(aml, length))
        return 0;
    *value = 0;
    for (unsigned i = 0; i < length; i++)
        *value |= (uint64_t)data[i] << (8 * i);
    return 1;
}

static int skip_data (
    aml_t *aml
)
{
    if (aml->at == aml->end)
        return 0;
    unsigned op = *aml->at;
    if (op == 0 || op == 1 || op == 0xFF ||
        (op >= 0x0A && op <= 0x0C) || op == 0x0E)
    {
        uint64_t ignored;
        return integer(aml, &ignored);
    }
    if (op >= 0x11 && op <= 0x13)
    {
        aml_t body;
        aml->at++;
        return package(aml, &body);
    }
    if (op == 0x0D)
    {
        aml->at++;
        while (aml->at < aml->end)
            if (!*aml->at++)
                return 1;
        return 0;
    }
    return name(aml, 0, 0);
}

static int sleep_package (
    aml_t *aml, unsigned values[2]
)
{
    unsigned op, count;
    aml_t body;
    if (!byte(aml, &op) || op != 0x12 ||
        !package(aml, &body) || !byte(&body, &count) ||
        count < 2 || count > 4)
        return 0;
    for (unsigned i = 0; i < count; i++)
    {
        uint64_t value;
        if (!integer(&body, &value))
            return 0;
        if (i < 2)
        {
            if (value > 7)
                return 0;
            values[i] = value;
        }
    }
    return body.at == body.end;
}

static int skip_extended (
    aml_t *aml
)
{
    unsigned op;
    aml_t body;
    if (!byte(aml, &op))
        return 0;
    if (op >= 0x81 && op <= 0x87)
        return package(aml, &body);
    if (op == 0x80)
        return name(aml, 0, 0) && skip(aml, 1) &&
               skip_data(aml) && skip_data(aml);
    if (op == 1 || op == 2)
        return name(aml, 0, 0) && skip(aml, op == 1);
    return 0;
}

static int root_objects (
    aml_t aml,
    unsigned depth,
    int *found,
    unsigned values[2]
)
{
    while (aml.at < aml.end)
    {
        unsigned op = *aml.at++;
        aml_t body;
        int root, s5;
        switch (op)
        {
        case 0x08: // Name
            if (!name(&aml, 0, &s5))
                return 0;
            if (s5)
            {
                if (*found || !sleep_package(&aml, values))
                    return 0;
                *found = 1;
            }
            else if (!skip_data(&aml))
                return 0;
            break;
        case 0x10: // Scope
            if (!package(&aml, &body) ||
                !name(&body, &root, 0))
                return 0;
            if (root && (!depth || !root_objects(body,
                                                 depth - 1,
                                                 found,
                                                 values)))
                return 0;
            break;
        case 0x14: // Method
        case 0xA0: // If
        case 0xA1: // Else
            if (!package(&aml, &body))
                return 0;
            break;
        case 0x06: // Alias
            if (!name(&aml, 0, 0) || !name(&aml, 0, 0))
                return 0;
            break;
        case 0x15: // External
            if (!name(&aml, 0, 0) || !skip(&aml, 2))
                return 0;
            break;
        case 0x5B:
            if (!skip_extended(&aml))
                return 0;
            break;
        case 0xA3: // Noop
            break;
        default:
            return 0;
        }
    }
    return 1;
}

static int pm1_register (
    const acpi_table_t *table,
    unsigned legacy,
    unsigned gas,
    pm1_t *reg
)
{
    const uint8_t *fadt = (const void *)table;
    unsigned length = fadt[FADT_PM1_CONTROL_LENGTH];
    reg->address = le32(fadt + legacy);
    reg->space = SPACE_IO;
    reg->bytes = 2;
    if (table->length >= gas + 12 && le64(fadt + gas + 4))
    {
        const uint8_t *descriptor = fadt + gas;
        reg->address = le64(descriptor + 4);
        reg->space = descriptor[0];
        unsigned bits = descriptor[1],
                 access = descriptor[3];
        if (descriptor[2] || (bits != 16 && bits != 32) ||
            (access && access != 2 && access != 3))
            return 0;
        reg->bytes =
            access == 3 || (!access && bits == 32) ? 4 : 2;
    }
    if (!reg->address)
        return 1;
    if (length < reg->bytes ||
        (reg->address & (reg->bytes - 1)))
        return 0;
    if (reg->space == SPACE_IO)
        return reg->address <=
               UINT16_MAX - (reg->bytes - 1);
    if (reg->space != SPACE_MEMORY)
        return 0;
    reg->mmio = vm_map_physical(reg->address,
                                reg->bytes,
                                VM_DEVICE);
    return reg->mmio != 0;
}

static uint32_t pm1_read (
    const pm1_t *reg
)
{
    if (reg->space == SPACE_IO)
        return reg->bytes == 2 ? read_port16(reg->address)
                               : read_port32(reg->address);
    return reg->bytes == 2
               ? *(volatile uint16_t *)reg->mmio
               : *(volatile uint32_t *)reg->mmio;
}

static void pm1_write (
    const pm1_t *reg, uint32_t value
)
{
    if (reg->space == SPACE_IO)
    {
        if (reg->bytes == 2)
            write_port16(reg->address, value);
        else
            write_port32(reg->address, value);
    }
    else if (reg->bytes == 2)
        *(volatile uint16_t *)reg->mmio = value;
    else
        *(volatile uint32_t *)reg->mmio = value;
}

static int enable_acpi (
    const uint8_t *fadt, const pm1_t *a
)
{
    if (pm1_read(a) & SCI_ENABLE)
        return 1;
    uint32_t port = le32(fadt + FADT_SMI_COMMAND);
    unsigned command = fadt[FADT_ACPI_ENABLE];
    if (!port || port > UINT16_MAX || !command)
        return 0;
    write_port(port, command);
    uint64_t deadline = clock_ms() + 1000;
    do
    {
        if (pm1_read(a) & SCI_ENABLE)
            return 1;
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);
    return 0;
}

const char *acpi_request_s5 (
    void
)
{
    const acpi_table_t *fadt = acpi_find("FACP");
    if (!fadt || fadt->length < FADT_FLAGS + 4)
        return "ACPI power-off unavailable: missing or "
               "invalid FADT";
    const uint8_t *bytes = (const void *)fadt;
    if (le32(bytes + FADT_FLAGS) & FADT_HW_REDUCED)
        return "ACPI power-off unavailable: reduced "
               "hardware";

    const acpi_table_t *dsdt = acpi_dsdt(fadt);
    if (!dsdt)
        return "ACPI power-off unavailable: missing or "
               "invalid DSDT";
    const uint8_t *image = (const void *)dsdt;
    aml_t aml = {image + sizeof(*dsdt),
                 image + dsdt->length};
    unsigned values[2];
    int found = 0;
    if (!root_objects(aml, 4, &found, values) || !found)
        return "ACPI power-off unavailable: unsupported "
               "_S5";

    pm1_t a = {0}, b = {0};
    if (!pm1_register(
            fadt, FADT_PM1A_CONTROL, FADT_X_PM1A_CONTROL, &a
        ) ||
        !a.address ||
        !pm1_register(
            fadt, FADT_PM1B_CONTROL, FADT_X_PM1B_CONTROL, &b
        ))
        return "ACPI power-off unavailable: invalid PM1 "
               "controls";

    clock_init();
    if (!enable_acpi(bytes, &a))
        return "ACPI power-off unavailable: ACPI enable "
               "failed";

    uint32_t a_value =
        (pm1_read(&a) & ~(SLEEP_TYPE | SLEEP_ENABLE)) |
        (values[0] << 10);
    uint32_t b_value =
        b.address ? (pm1_read(&b) &
                     ~(SLEEP_TYPE | SLEEP_ENABLE)) |
                        (values[1] << 10)
                  : 0;
    serial_write_string("[ ACPI ] S5 types ");
    serial_write_hex32(values[0]);
    serial_write_char('/');
    serial_write_hex32(values[1]);
    serial_write_string(" PM1a ");
    serial_write_hex64(a.address);
    if (b.address)
    {
        serial_write_string(" PM1b ");
        serial_write_hex64(b.address);
    }
    serial_write_char('\n');

    pm1_write(&a, a_value);
    if (b.address)
        pm1_write(&b, b_value);
    pm1_write(&a, a_value | SLEEP_ENABLE);
    if (b.address)
        pm1_write(&b, b_value | SLEEP_ENABLE);

    uint64_t deadline = clock_ms() + 500;
    while (clock_ms() < deadline)
        __asm__ volatile("pause");
    return "ACPI S5 requested but firmware left the system "
           "running";
}

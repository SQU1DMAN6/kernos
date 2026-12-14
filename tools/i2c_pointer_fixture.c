#include "../kernel/include/disk_endian.h"
#include "../kernel/include/elitebook_touchpad.h"
#include "../kernel/include/i2c_designware.h"
#include "../kernel/include/io.h"
#include "../kernel/include/serial.h"

// Exercise the real transport against a FIFO model. COM2
// accepts test input from QEMU; COM1 remains the normal
// serial log.
#define COM2 0x2F8
#define FIFO 8
#define CHECK(test)                                        \
    do                                                     \
    {                                                      \
        if (!(test))                                       \
            fixture_failure(#test);                        \
    } while (0)

extern const uint8_t captured_syna_descriptor[],
    captured_syna_descriptor_end[];

static dw_i2c_t bus;
static struct
{
    uint8_t fifo[FIFO], outgoing[10], report, packet[64];
    unsigned head, tail, written, read_at, read_size;
    int enable, power, reset, mode, awaiting_mode, stop,
        abort, active, digitiser;
    const uint8_t *reply;
} model;

static const uint8_t header[] = {
    30,   0, 0,    1,    0x4C, 3, 0x21, 0, 0x24, 0,
    64,   0, 0,    0,    0,    0, 0x22, 0, 0x23, 0,
    0xCB, 6, 0x13, 0xD0, 0,    1, 0,    0, 0,    0};

static _Noreturn void fixture_failure (
    const char *reason
)
{
    serial_write_string(
        "[ I2C FIXTURE ] Assertion failed: "
    );
    serial_write_string(reason);
    serial_write_char('\n');
    for (;;)
    {
        __asm__ volatile("cli; hlt");
    }
}

static void new_report (
    void
)
{
    model.packet[0] = model.report == 'z'   ? 0
                      : model.report == 's' ? 3
                                            : 6;
    model.packet[1] = 0;
    model.packet[2] = model.report == 'i' ? 3 : 2;
    model.packet[3] = model.report == 'd';
    model.packet[4] = model.report == 'l'   ? (uint8_t)-40
                      : model.report == 'r' ? 40
                                            : 0;
    model.packet[5] = model.report == 'u'   ? (uint8_t)-35
                      : model.report == 'n' ? 35
                                            : 0;
    if (model.digitiser && model.report != 'z')
    {
        char request = model.report;
        model.packet[0] = request == 's' ? 8 : 37;
        model.packet[2] = 3;
        model.packet[3] = request == 't' ? 0 : 7;
        store16(model.packet + 4,
                request == 'p' ? 400 : 120);
        store16(model.packet + 6,
                request == 'p' ? 300 : 80);
        model.packet[35] = request == 't' ? 0 : 1;
        model.packet[36] = request == 'p';
    }
    model.read_size = sizeof(model.packet);
    model.reply = model.packet;
}

static void begin_read (
    unsigned command
)
{
    if (!model.written)
    {
        CHECK(model.report && !(command & (1U << 10)));
        new_report();
        return;
    }
    CHECK(model.written == 2 && model.outgoing[1] == 0 &&
          (command & (1U << 10)));
    if (model.outgoing[0] == 0x20)
    {
        model.reply = header;
        model.read_size = sizeof(header);
    }
    else
    {
        CHECK(model.outgoing[0] == 0x21 && model.reset &&
              !model.report);
        model.reply = captured_syna_descriptor;
        model.read_size = captured_syna_descriptor_end -
                          captured_syna_descriptor;
    }
}

static void finish_write (
    void
)
{
    CHECK(model.outgoing[0] == 0x22 &&
          model.outgoing[1] == 0);
    if (model.written == 4)
    {
        CHECK(model.outgoing[2] == 0);
        switch (model.outgoing[3])
        {
        case 8:
            model.power = 1;
            return;
        case 1:
            CHECK(model.power);
            model.reset = 1;
            model.report = 'z';
            return;
        default:
            fixture_failure("SET_POWER or RESET");
        }
    }
    CHECK(
        model.written == 10 && model.reset &&
        model.awaiting_mode && model.outgoing[2] == 0x34 &&
        model.outgoing[3] == 3 &&
        model.outgoing[4] == 0x23 &&
        model.outgoing[5] == 0 && model.outgoing[6] == 4 &&
        model.outgoing[7] == 0 && model.outgoing[8] == 4 &&
        model.outgoing[9] == (model.digitiser ? 3 : 0)
    );
    model.mode++;
    model.awaiting_mode = 0;
    serial_write_string(
        model.digitiser
            ? "[ I2C FIXTURE ] Digitiser mode selected\n"
            : "[ I2C FIXTURE ] Relative mode selected\n"
    );
}

static uint32_t read_register (
    void *context, unsigned offset
)
{
    (void)context;
    switch (offset)
    {
    case 0xFC:
        return 0x44570140;
    case 0xF8:
        return 0x3131312A;
    case 0xF4:
        return 0x70700;
    case 0x9C:
    case 0x6C:
        return model.enable;
    case 0x40:
        model.stop = model.abort = 0;
        return 0;
    case 0x34:
        return (model.stop << 9) | (model.abort << 6);
    case 0x80:
        return model.abort;
    case 0x70:
        return 2 | ((model.head != model.tail) << 3) |
               (model.active << 5);
    case 0x10:
        CHECK(model.head != model.tail);
        return model.fifo[model.tail++ % FIFO];
    default:
        return 0;
    }
}

static void write_register (
    void *context, unsigned offset, uint32_t value
)
{
    (void)context;
    if (offset == 0x6C)
    {
        model.enable = value & 1;
        if (!model.enable || value == 3)
        {
            model.written = model.read_at =
                model.read_size = 0;
            model.tail = model.head = 0;
            model.active = 0;
        }
        return;
    }
    if (offset == 4)
    {
        CHECK(value == 0x2C);
        return;
    }
    if (offset != 0x10)
    {
        return;
    }

    CHECK(model.enable);
    model.active = 1;
    if (value & (1U << 8))
    {
        if (!model.read_at)
        {
            begin_read(value);
        }
        if (model.report == 'e' && !model.written)
        {
            model.report = 0;
            model.abort = 1;
            return;
        }
        CHECK(model.read_at < model.read_size &&
              model.head - model.tail < FIFO);
        model.fifo[model.head++ % FIFO] =
            model.reply[model.read_at++];
    }
    else
    {
        CHECK(model.written < sizeof(model.outgoing) &&
              !model.read_at);
        model.outgoing[model.written++] = value;
    }
    if (value & (1U << 9))
    {
        if (!model.read_at)
        {
            finish_write();
        }
        else
        {
            CHECK(model.read_size == model.read_at);
            if (!model.written)
            {
                model.awaiting_mode = model.report == 'z';
                model.report = 0;
            }
        }
        model.written = model.read_at = model.read_size = 0;
        model.stop = 1;
        model.active = 0;
    }
}

static int pending (
    void *context
)
{
    (void)context;
    if (!model.report && model.mode &&
        (read_port(COM2 + 5) & 1))
    {
        model.report = read_port(COM2);
    }
    return model.report != 0;
}

static int transaction (
    void *context,
    const uint8_t *out,
    size_t out_len,
    uint8_t *in,
    size_t in_len,
    unsigned timeout_ms
)
{
    return dw_i2c_transfer(
        context, out, out_len, in, in_len, timeout_ms
    );
}

const char *__wrap_elitebook_touchpad_bind (
    const boot_info_t *boot, hid_i2c_pointer_t *device
)
{
    model.digitiser =
        boot_has_option(boot, "touchpad-digitiser");
    write_port(COM2 + 1, 0);
    write_port(COM2 + 3, 0x80);
    write_port(COM2, 1);
    write_port(COM2 + 1, 0);
    write_port(COM2 + 3, 3);
    write_port(COM2 + 2, 1);
    bus = (dw_i2c_t){.read = read_register,
                     .write = write_register};
    CHECK(dw_i2c_open(&bus, 0x2C));
    *device = (hid_i2c_pointer_t){.context = &bus,
                                  .transfer = transaction,
                                  .pending = pending};
    return 0;
}

#include "../include/touchpad.h"
#include "../include/clock.h"
#include "../include/elitebook_touchpad.h"
#include "../include/input.h"
#include "../include/serial.h"

static hid_i2c_pointer_t device;
static input_source_t source;
static touchpad_stats_t stats = {.status = "not detected"};
static uint64_t poll_at;
static unsigned errors;
static int enabled;
static const char *ready =
    "SYNA3132 relative pointer ready";

static void report_status (
    const char *status
)
{
    stats.status = status;
    serial_write_string("[ TOUCHPAD ] ");
    serial_write_string(status);
    serial_write_char('\n');
}

static void stop (
    const char *status
)
{
    enabled = 0;
    if (device.close)
    {
        device.close(device.context);
    }
    report_status(status);
}

void touchpad_init (
    const boot_info_t *boot
)
{
    if (boot_has_option(boot, "no-touchpad"))
    {
        report_status("disabled by boot option");
        return;
    }
    const char *error =
        elitebook_touchpad_bind(boot, &device);
    if (!error && device.transfer)
    {
        device.digitiser =
            boot_has_option(boot, "touchpad-digitiser");
        if (device.digitiser)
        {
            ready = "SYNA3132 digitiser pointer ready";
        }
        error = hid_i2c_synaptics_start(&device, 0x20);
        if (!error)
        {
            enabled = 1;
            report_status(ready);
            return;
        }
    }
    if (error)
    {
        stop(error);
    }
}

static void reset_input (
    void
)
{
    stats.resets++;
    device.contact = 0;
    input_release(&source);
}

void touchpad_poll (
    void
)
{
    if (!enabled)
    {
        return;
    }
    uint64_t now = clock_ms();
    if (now < poll_at)
    {
        return;
    }
    poll_at = now + 2;
    for (unsigned i = 0; i < 4; i++)
    {
        user_event_t event;
        hid_i2c_result_t result =
            hid_i2c_pointer_read(&device, &event);
        switch (result)
        {
        case HID_I2C_EMPTY:
            return;
        case HID_I2C_REPORT:
            stats.reports++;
            input_pointer(&source, event);
            break;
        case HID_I2C_IGNORED:
            stats.ignored++;
            break;
        case HID_I2C_RESET:
            reset_input();
            if (!hid_i2c_input_mode(&device))
            {
                stop("mouse mode restore failed");
                return;
            }
            break;
        case HID_I2C_ERROR:
            stats.errors++;
            if (++errors == 1)
            {
                reset_input();
                report_status(
                    "input transfer failed, retrying"
                );
            }
            if (errors == 4)
            {
                stop(
                    "disabled after repeated input failures"
                );
            }
            poll_at = now + 100;
            return;
        }
        if (errors)
        {
            errors = 0;
            report_status(ready);
        }
    }
}

touchpad_stats_t touchpad_stats (
    void
)
{
    return stats;
}

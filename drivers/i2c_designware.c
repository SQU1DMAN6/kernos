#include "../include/i2c_designware.h"
#include "../include/clock.h"

// DesignWare APB I2C registers used by the polled master.
enum
{
    IC_CON = 0x00,
    IC_TAR = 0x04,
    IC_DATA_CMD = 0x10,
    IC_FS_SCL_HCNT = 0x1C,
    IC_FS_SCL_LCNT = 0x20,
    IC_INTR_MASK = 0x30,
    IC_RAW_INTR_STAT = 0x34,
    IC_CLR_INTR = 0x40,
    IC_ENABLE = 0x6C,
    IC_STATUS = 0x70,
    IC_SDA_HOLD = 0x7C,
    IC_TX_ABRT_SOURCE = 0x80,
    IC_ENABLE_STATUS = 0x9C,
    IC_COMP_PARAM_1 = 0xF4,
    IC_COMP_VERSION = 0xF8,
    IC_COMP_TYPE = 0xFC
};

#define COMPONENT_TYPE 0x44570140U
#define SDA_HOLD_VERSION 0x3131312AU
#define CON_MASTER_FAST_RESTART                            \
    (1U | (2U << 1) | (1U << 5) | (1U << 6))
#define CMD_READ (1U << 8)
#define CMD_STOP (1U << 9)
#define CMD_RESTART (1U << 10)
#define RAW_ERRORS ((1U << 1) | (1U << 3) | (1U << 6))
#define RAW_STOP (1U << 9)
#define STATUS_TX_ROOM (1U << 1)
#define STATUS_RX_DATA (1U << 3)
#define STATUS_MASTER_ACTIVE (1U << 5)
#define CONTROLLER_ENABLE 1U
#define CONTROLLER_ABORT (1U << 1)

static int enable (
    dw_i2c_t *bus, int on
)
{
    bus->write(bus->context, IC_ENABLE, on);
    uint64_t start = clock_ms();
    do
    {
        if ((bus->read(bus->context, IC_ENABLE_STATUS) &
             1) == (unsigned)on)
        {
            return 1;
        }
        __asm__ volatile("pause");
    } while (clock_ms() - start < 5);
    return 0;
}

int dw_i2c_open (
    dw_i2c_t *bus, uint8_t address
)
{
    void *context = bus->context;
    if (address < 8 || address > 0x77 ||
        bus->read(context, IC_COMP_TYPE) !=
            COMPONENT_TYPE ||
        !enable(bus, 0))
    {
        return 0;
    }

    bus->receive_depth =
        ((bus->read(context, IC_COMP_PARAM_1) >> 8) &
         0xFF) +
        1;
    bus->write(context, IC_INTR_MASK, 0);
    bus->read(context, IC_CLR_INTR);
    bus->write(context, IC_CON, CON_MASTER_FAST_RESTART);
    bus->write(context, IC_TAR, address);
    // The Intel controller in 8D84 uses a 100 MHz clock.
    // Leave margin for the Fast-mode rise and fall times on
    // its 400 kHz bus.
    bus->write(context, IC_FS_SCL_HCNT, 98);
    bus->write(context, IC_FS_SCL_LCNT, 159);
    if (bus->read(context, IC_COMP_VERSION) >=
        SDA_HOLD_VERSION)
    {
        uint32_t hold = bus->read(context, IC_SDA_HOLD);
        bus->write(context,
                   IC_SDA_HOLD,
                   (hold & 0xFF0000U) | 5);
    }
    bus->enabled = enable(bus, 1);
    return bus->enabled;
}

void dw_i2c_close (
    dw_i2c_t *bus
)
{
    enable(bus, 0);
    bus->enabled = 0;
}

static void recover (
    dw_i2c_t *bus
)
{
    void *context = bus->context;
    if (bus->read(context, IC_STATUS) &
        STATUS_MASTER_ACTIVE)
    {
        bus->write(context,
                   IC_ENABLE,
                   CONTROLLER_ENABLE | CONTROLLER_ABORT);
        uint64_t start = clock_ms();
        while ((bus->read(context, IC_ENABLE) &
                CONTROLLER_ABORT) &&
               clock_ms() - start < 5)
        {
            __asm__ volatile("pause");
        }
    }
    bus->enabled = enable(bus, 0);
    bus->read(context, IC_CLR_INTR);
    bus->enabled = bus->enabled && enable(bus, 1);
}

int dw_i2c_transfer (
    dw_i2c_t *bus,
    const uint8_t *output,
    size_t written,
    uint8_t *input,
    size_t requested,
    unsigned timeout_ms
)
{
    if (!bus->enabled || (!written && !requested) ||
        written > 1024 || requested > 1024)
    {
        return 0;
    }
    void *context = bus->context;
    bus->abort_source = 0;
    bus->read(context, IC_CLR_INTR);
    size_t commands = 0, received = 0;
    const size_t total = written + requested;
    uint64_t start = clock_ms();
    do
    {
        uint32_t interrupt =
            bus->read(context, IC_RAW_INTR_STAT);
        if (interrupt & RAW_ERRORS)
        {
            bus->abort_source =
                bus->read(context, IC_TX_ABRT_SOURCE);
            break;
        }
        uint32_t status = bus->read(context, IC_STATUS);
        if ((status & STATUS_RX_DATA) &&
            received < requested)
        {
            input[received++] =
                bus->read(context, IC_DATA_CMD);
        }
        if ((interrupt & RAW_STOP) && commands == total &&
            received == requested)
        {
            bus->read(context, IC_CLR_INTR);
            return 1;
        }
        if (commands < total && (status & STATUS_TX_ROOM) &&
            (commands < written ||
             commands - written - received <
                 bus->receive_depth))
        {
            uint32_t word = commands < written
                                ? output[commands]
                                : CMD_READ;
            if (written && commands == written)
            {
                word |= CMD_RESTART;
            }
            if (++commands == total)
            {
                word |= CMD_STOP;
            }
            bus->write(context, IC_DATA_CMD, word);
        }
        else
        {
            __asm__ volatile("pause");
        }
    } while (clock_ms() - start < timeout_ms);
    recover(bus);
    return 0;
}

#include "../include/xhci.h"
#include "../include/clock.h"
#include "../include/hid_pointer.h"
#include "../include/paging.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/process.h"
#include "../include/serial.h"
#include "../include/string.h"
#include "../include/usb_keyboard.h"

#define MAX_HOSTS 4
#define MAX_PORTS 255
#define REGISTER_WINDOW 0x20000
#define RING_SIZE (PAGE_SIZE / sizeof(trb_t))

enum
{
    USBCMD = 0x00,
    USBSTS = 0x04,
    PAGESIZE = 0x08,
    CRCR = 0x18,
    DCBAAP = 0x30,
    CONFIG = 0x38,
    IMAN = 0x00,
    ERSTSZ = 0x08,
    ERSTBA = 0x10,
    ERDP = 0x18
};

#define LEGACY_BIOS_OWNED (1U << 16)
#define LEGACY_OS_OWNED (1U << 24)
#define LEGACY_SMI_PRESERVE 0x000E1FEEU
#define LEGACY_SMI_EVENTS 0xE0000000U

#define HC_RUN 1U
#define HC_RESET (1U << 1)
#define HC_HALTED 1U
#define HC_ERROR (1U << 2)
#define HC_NOT_READY (1U << 11)

#define PORT_CONNECTED 1U
#define PORT_ENABLED (1U << 1)
#define PORT_RESET (1U << 4)
#define PORT_POWER (1U << 9)
#define PORT_WARM_RESET (1U << 31)
#define PORT_CHANGES (0x7FU << 17)
#define PORT_CONTROL (PORT_POWER | (7U << 25))

#define TRB_CYCLE 1U
#define TRB_TC (1U << 1)
#define TRB_ISP (1U << 2)
#define TRB_CHAIN (1U << 4)
#define TRB_IOC (1U << 5)
#define TRB_IDT (1U << 6)
#define TRB_DIR_IN (1U << 16)
#define TRB_TYPE(type) ((uint32_t)(type) << 10)

enum
{
    TRB_NORMAL = 1,
    TRB_SETUP,
    TRB_DATA,
    TRB_STATUS,
    TRB_LINK = 6,
    CMD_ENABLE_SLOT = 9,
    CMD_DISABLE_SLOT,
    CMD_ADDRESS,
    CMD_CONFIGURE,
    CMD_EVALUATE,
    EVENT_TRANSFER = 32,
    EVENT_COMMAND,
    EVENT_PORT,
    COMPLETION_SUCCESS = 1,
    COMPLETION_SHORT = 13
};

typedef struct
{
    uint64_t address;
    uint32_t status;
    uint32_t control;
} trb_t;

typedef struct
{
    trb_t *entries;
    unsigned next;
    unsigned cycle;
} ring_t;

typedef struct
{
    uint64_t address;
    uint32_t size;
    uint32_t reserved;
} event_segment_t;

typedef struct
{
    uint32_t *output;
    ring_t control, input;
    usb_keyboard_t keyboard;
    hid_pointer_t report_pointer;
    trb_t *pending;
    uint8_t *report;
    uint64_t scan_at;
    uint16_t report_length;
    uint8_t slot, endpoint, protocol, slot_type, connected,
        attempted, control_error, pointer;
} port_t;

typedef struct
{
    const pci_device_t *device;
    volatile uint8_t *op, *doorbell, *interrupter;
    void *mmio;
    uint64_t *dcbaa;
    uint64_t *scratch;
    unsigned scratch_pages, scratch_count, slots, ports,
        stride;
    uint32_t *context;
    uint8_t *buffer;
    ring_t commands;
    trb_t *events;
    event_segment_t *segments;
    unsigned event_index, event_cycle;
    trb_t *waiting;
    trb_t completion;
    unsigned waiting_slot, waiting_endpoint;
    int completed, online, running, failed,
        configuration_info;
    uint64_t poll_at, ports_at;
    port_t port[MAX_PORTS];
    port_t *slot_port[256];
} host_t;

typedef struct
{
    uint8_t interface, config, address, interval, pointer;
    uint16_t packet, descriptor_length;
    uint8_t burst, select_report_protocol;
    uint16_t payload;
} hid_endpoint_t;

_Static_assert(sizeof(trb_t) == 16, "xHCI TRB layout");
_Static_assert(sizeof(event_segment_t) == 16,
               "xHCI event table entry layout");

static host_t hosts[MAX_HOSTS];
static uint64_t reports;
static xhci_pointer_stats_t pointer_stats;

static uint32_t reg_read (
    const volatile uint8_t *base, unsigned offset
)
{
    return *(const volatile uint32_t *)(base + offset);
}

static void reg_write (
    volatile uint8_t *base, unsigned offset, uint32_t value
)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static void reg_address (
    volatile uint8_t *base, unsigned offset, uint64_t value
)
{
    reg_write(base, offset, value);
    reg_write(base, offset + 4, value >> 32);
}

static uint64_t dma_address (
    const void *address
)
{
    return (
        uintptr_t
    )address; // DMA allocations use the low identity map.
}

static void *dma_alloc (
    unsigned pages
)
{
    void *memory =
        (void *)(uintptr_t)pmm_alloc(pages,
                                     BOOT_IDENTITY_LIMIT);
    if (memory)
        memset(memory, 0, pages * PAGE_SIZE);
    return memory;
}

static void dma_free (
    const void *memory, unsigned pages
)
{
    if (memory)
        pmm_free(dma_address(memory), pages);
}

static int wait_reg (
    const volatile uint8_t *base,
    unsigned offset,
    uint32_t mask,
    uint32_t expected,
    unsigned timeout
)
{
    uint64_t deadline = clock_ms() + timeout;
    do
    {
        uint32_t value = reg_read(base, offset);
        if (value == UINT32_MAX)
            return 0;
        if ((value & mask) == expected)
            return 1;
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);
    return 0;
}

static void log_host (
    const host_t *host, const char *message
)
{
    serial_write_string("[ USB ] xHCI ");
    serial_write_hex32(
        ((uint32_t)host->device->segment << 16) |
        ((uint32_t)host->device->bus << 8) |
        (host->device->slot << 3) | host->device->function
    );
    serial_write_string(" ");
    serial_write_string(message);
    serial_write_char('\n');
}

static int ring_init (
    ring_t *ring
)
{
    *ring = (ring_t){.entries = dma_alloc(1), .cycle = 1};
    return ring->entries != 0;
}

static void publish (
    volatile trb_t *entry,
    uint64_t address,
    uint32_t status,
    uint32_t control
)
{
    entry->address = address;
    entry->status = status;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    entry->control = control;
}

static trb_t *enqueue (
    ring_t *ring,
    uint64_t address,
    uint32_t status,
    uint32_t control,
    int td_continues
)
{
    trb_t *entry = &ring->entries[ring->next++];
    publish(entry, address, status, control | ring->cycle);
    if (ring->next == RING_SIZE - 1)
    {
        publish(&ring->entries[ring->next],
                dma_address(ring->entries),
                0,
                TRB_TYPE(TRB_LINK) | TRB_TC | ring->cycle |
                    (td_continues ? TRB_CHAIN : 0));
        ring->next = 0;
        ring->cycle ^= 1;
    }
    return entry;
}

static void doorbell (
    host_t *host, unsigned slot, unsigned endpoint
)
{
    __asm__ volatile("sfence" ::: "memory");
    reg_write(host->doorbell, 4 * slot, endpoint);
}

static void queue_report (
    host_t *host, port_t *port
)
{
    port->pending =
        enqueue(&port->input,
                dma_address(port->report),
                port->report_length,
                TRB_TYPE(TRB_NORMAL) | TRB_IOC | TRB_ISP,
                0);
    doorbell(host, port->slot, port->endpoint);
}

static void consume_events (
    host_t *host, uint64_t now
)
{
    unsigned count = 0;
    while (count < RING_SIZE)
    {
        volatile const trb_t *next =
            &host->events[host->event_index];
        uint32_t control = next->control;
        if ((control & TRB_CYCLE) != host->event_cycle)
            break;

        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        trb_t event = {
            next->address, next->status, control};
        unsigned type = (control >> 10) & 0x3F;
        unsigned slot = control >> 24;
        unsigned endpoint = (control >> 16) & 0x1F;
        if (++host->event_index == RING_SIZE)
        {
            host->event_index = 0;
            host->event_cycle ^= 1;
        }
        count++;

        if (type == EVENT_PORT)
            host->ports_at = now;
        unsigned result = event.status >> 24;
        int matching =
            host->waiting &&
            event.address == dma_address(host->waiting);
        int control_error = result != COMPLETION_SUCCESS &&
                            result != COMPLETION_SHORT;
        if (host->waiting &&
            ((type == EVENT_COMMAND &&
              !host->waiting_endpoint && matching) ||
             (type == EVENT_TRANSFER &&
              host->waiting_slot == slot &&
              host->waiting_endpoint == endpoint &&
              (matching || control_error))))
        {
            host->completed = 1;
            host->completion = event;
            continue;
        }
        if (type != EVENT_TRANSFER || !slot)
            continue;

        port_t *port = host->slot_port[slot];
        if (!port || !port->pending ||
            endpoint != port->endpoint ||
            event.address != dma_address(port->pending))
            continue;

        port->pending = 0;
        if (port->pointer)
        {
            pointer_stats.transfers++;
        }
        if (result != COMPLETION_SUCCESS &&
            result != COMPLETION_SHORT)
        {
            port->keyboard.repeat = 0;
            log_host(host,
                     port->pointer
                         ? "pointer transfer stopped"
                         : "keyboard transfer stopped");
            process_input_event(&(user_event_t){
                .type = INPUT_RESET});
            continue;
        }
        unsigned remaining = event.status & 0xFFFFFF;
        if (remaining <= port->report_length)
        {
            unsigned length =
                port->report_length - remaining;
            if (port->pointer)
            {
                user_event_t event;
                int valid;
                if (port->report_pointer.bits)
                {
                    valid = hid_pointer_report(
                        &port->report_pointer,
                        port->report,
                        length,
                        &event
                    );
                }
                else
                {
                    valid = length >= 3;
                    if (valid)
                    {
                        event = (user_event_t){
                            .type = INPUT_POINTER,
                            .x = (int8_t)port->report[1],
                            .y = (int8_t)port->report[2],
                            .wheel = length > 3
                                         ? (
                                               int8_t
                                           )port->report[3]
                                         : 0,
                            .buttons = port->report[0] & 7};
                    }
                }
                if (valid)
                {
                    pointer_stats.decoded++;
                    pointer_stats.motion +=
                        event.x || event.y;
                    pointer_stats.buttons +=
                        !!event.buttons;
                    process_input_event(&event);
                }
            }
            else if (!port->pointer && length >= 8)
            {
                reports++;
                usb_keyboard_report(&port->keyboard,
                                    port->report,
                                    now);
            }
        }
        queue_report(host, port);
    }

    if (count)
    {
        reg_address(host->interrupter,
                    ERDP,
                    dma_address(
                        &host->events[host->event_index]
                    ) | 8);
        reg_write(host->interrupter,
                  IMAN,
                  1); // Clear pending, keep IRQ disabled.
    }
}

static unsigned complete (
    host_t *host,
    trb_t *entry,
    unsigned slot,
    unsigned endpoint,
    const char *operation
)
{
    host->waiting = entry;
    host->waiting_slot = slot;
    host->waiting_endpoint = endpoint;
    host->completed = 0;
    doorbell(host, slot, endpoint);

    uint64_t now = clock_ms();
    uint64_t deadline = now + 500;
    do
    {
        consume_events(host, now);
        if (host->completed)
            break;
        __asm__ volatile("pause");
        now = clock_ms();
    } while (now < deadline);

    host->waiting = 0;
    if (!host->completed)
    {
        log_host(host, operation);
        // A control timeout is isolated by disabling its
        // slot. A timed-out command ring cannot submit that
        // recovery command.
        if (!endpoint)
            host->failed = 1;
        return 0;
    }
    return host->completion.status >> 24;
}

static int command (
    host_t *host,
    unsigned type,
    unsigned slot,
    uint64_t pointer,
    unsigned slot_type,
    const char *operation
)
{
    trb_t *entry = enqueue(&host->commands,
                           pointer,
                           0,
                           TRB_TYPE(type) | (slot << 24) |
                               (slot_type << 16),
                           0);
    unsigned code = complete(host, entry, 0, 0, operation);
    if (code && code != COMPLETION_SUCCESS)
    {
        serial_write_string("[ USB ] Command completion ");
        serial_write_hex32(code);
        serial_write_char('\n');
        log_host(host, operation);
    }
    return code == COMPLETION_SUCCESS;
}

static int control (
    host_t *host,
    port_t *port,
    uint8_t request_type,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    unsigned length
)
{
    uint64_t setup =
        request_type | ((uint64_t)request << 8) |
        ((uint64_t)value << 16) | ((uint64_t)index << 32) |
        ((uint64_t)length << 48);
    unsigned transfer_type =
        length ? 3 : 0; // IN data or no data.
    enqueue(&port->control,
            setup,
            8,
            TRB_TYPE(TRB_SETUP) | TRB_IDT |
                (transfer_type << 16),
            1);
    if (length)
    {
        memset(host->buffer, 0, length);
        enqueue(&port->control,
                dma_address(host->buffer),
                length,
                TRB_TYPE(TRB_DATA) | TRB_DIR_IN,
                1);
    }
    trb_t *status = enqueue(&port->control,
                            0,
                            0,
                            TRB_TYPE(TRB_STATUS) | TRB_IOC |
                                (length ? 0 : TRB_DIR_IN),
                            0);
    unsigned result =
        complete(host,
                 status,
                 port->slot,
                 1,
                 "control transfer timed out");
    port->control_error = result != COMPLETION_SUCCESS;
    return !port->control_error;
}

static uint16_t little16 (
    const uint8_t *bytes
)
{
    return bytes[0] | ((uint16_t)bytes[1] << 8);
}

static int find_hid (
    host_t *host,
    port_t *port,
    unsigned config_index,
    hid_endpoint_t *keyboard,
    int prefer_pointer
)
{
    unsigned value = 0x200 | config_index;
    if (!control(host, port, 0x80, 6, value, 0, 9) ||
        host->buffer[1] != 2)
        return 0;
    unsigned total = little16(host->buffer + 2);
    if (total < 9 || total > PAGE_SIZE ||
        !control(host, port, 0x80, 6, value, 0, total) ||
        host->buffer[0] < 9 || host->buffer[0] > total ||
        host->buffer[1] != 2 || !host->buffer[5])
        return 0;

    unsigned classification = 0, report_length = 0,
             best = 0;
    uint8_t interface = 0, boot = 0;
    for (unsigned offset = host->buffer[0];
         offset + 2 <= total;)
    {
        const uint8_t *desc = host->buffer + offset;
        unsigned length = desc[0];
        if (length < 2 || length > total - offset)
            return 0;
        if (desc[1] == 4)
        {
            classification = 0;
            report_length = 0;
            if (length >= 9 && !desc[3] && desc[5] == 3)
            {
                interface = desc[2];
                boot = desc[6] == 1 ? desc[7] : 0;
                classification =
                    desc[6] == 1 && desc[7] == 2 ? 3
                    : desc[6] == 1 && desc[7] == 1
                        ? (prefer_pointer ? 1 : 3)
                        : 2;
            }
            serial_write_string(
                "[ USB ] Interface class/subclass/protocol "
            );
            if (length >= 9)
            {
                serial_write_hex32((desc[5] << 16) |
                                   (desc[6] << 8) |
                                   desc[7]);
            }
            serial_write_char('\n');
        }
        if (classification && desc[1] == 0x21 &&
            length >= 6)
        {
            for (unsigned i = 6; i + 3 <= length; i += 3)
            {
                if (desc[i] == 0x22)
                {
                    report_length = little16(desc + i + 1);
                }
            }
        }
        if (classification > best && desc[1] == 5 &&
            length >= 7 && (desc[2] & 0x80) &&
            (desc[2] & 0xF) && (desc[3] & 3) == 3)
        {
            uint16_t packet = little16(desc + 4) & 0x7FF;
            int report_protocol =
                prefer_pointer && boot == 2;
            int use_descriptor =
                report_protocol || classification == 2;
            if (packet >= (boot == 1 ? 8 : 3) &&
                packet <= 1024 && desc[6] &&
                (!use_descriptor ||
                 (report_length &&
                  report_length <= PAGE_SIZE)))
            {
                *keyboard = (hid_endpoint_t){
                    .interface = interface,
                    .pointer =
                        boot == 2 || classification == 2,
                    .descriptor_length =
                        use_descriptor ? report_length : 0,
                    .select_report_protocol =
                        report_protocol,
                    .config = host->buffer[5],
                    .address = desc[2],
                    .interval = desc[6],
                    .packet = packet,
                    .payload = packet,
                };
                unsigned companion = offset + length;
                if (port->protocol >= 3 &&
                    companion + 6 <= total)
                {
                    const uint8_t *ss =
                        host->buffer + companion;
                    if (ss[0] >= 6 && ss[1] == 0x30)
                    {
                        keyboard->burst = ss[2];
                        keyboard->payload =
                            little16(ss + 4);
                    }
                }
                best = classification;
            }
        }
        offset += length;
    }
    return best != 0;
}

static void endpoint_context (
    uint32_t *context,
    const ring_t *ring,
    unsigned type,
    unsigned packet,
    unsigned interval,
    unsigned burst,
    unsigned payload
)
{
    context[0] = interval << 16;
    context[1] = (3 << 1) | (type << 3) | (burst << 8) |
                 (packet << 16);
    uint64_t dequeue = dma_address(ring->entries) | 1;
    context[2] = dequeue;
    context[3] = dequeue >> 32;
    context[4] = 8 | (payload << 16);
}

static unsigned endpoint_interval (
    unsigned speed, unsigned value, unsigned protocol
)
{
    if (speed == 3 || protocol >= 3)
        return (value <= 16 ? value : 16) - 1;

    unsigned exponent = 3;
    while (value > 1 && exponent < 10)
    {
        value >>= 1;
        exponent++;
    }
    return exponent;
}

static void release_port (
    host_t *host, port_t *port
)
{
    if (port->slot)
    {
        host->slot_port[port->slot] = 0;
        host->dcbaa[port->slot] = 0;
    }
    dma_free(port->output, 1);
    dma_free(port->control.entries, 1);
    dma_free(port->input.entries, 1);
    dma_free(port->report, 1);
    port->output = 0;
    port->control = (ring_t){0};
    port->input = (ring_t){0};
    port->report = 0;
    port->pending = 0;
    port->slot = port->endpoint = port->control_error = 0;
    port->keyboard = (usb_keyboard_t){0};
    port->pointer = 0;
    port->report_pointer = (hid_pointer_t){0};
}

static void close_port (
    host_t *host, port_t *port
)
{
    port->pending = 0;
    if (port->slot && !command(host,
                               CMD_DISABLE_SLOT,
                               port->slot,
                               0,
                               0,
                               "Disable Slot failed"))
    {
        host->failed = 1;
        return;
    }
    if (port->endpoint)
    {
        pointer_stats.resets += port->pointer;
        log_host(host,
                 port->pointer ? "pointer disconnected"
                               : "keyboard disconnected");
        process_input_event(&(user_event_t){
            .type = INPUT_RESET});
    }
    release_port(host, port);
}

static unsigned port_reg (
    unsigned index
)
{
    return 0x400 + index * 16;
}

static unsigned reset_port (
    host_t *host, unsigned index
)
{
    unsigned offset = port_reg(index);
    uint32_t status = reg_read(host->op, offset);
    unsigned protocol = host->port[index].protocol;
    uint32_t reset =
        protocol >= 3 ? PORT_WARM_RESET : PORT_RESET;
    if (!(status & PORT_CONNECTED))
        return 0;

    if (protocol < 3 || !(status & PORT_ENABLED))
    {
        reg_write(host->op,
                  offset,
                  (status & PORT_CONTROL) | reset);
        if (!wait_reg(host->op,
                      offset,
                      reset | PORT_ENABLED,
                      PORT_ENABLED,
                      250))
            return 0;
    }

    uint64_t recover_at = clock_ms() + 10;
    while (clock_ms() < recover_at)
        __asm__ volatile("pause");
    status = reg_read(host->op, offset);
    reg_write(host->op,
              offset,
              status & (PORT_CONTROL | PORT_CHANGES));
    return (status & PORT_CONNECTED) ? (status >> 10) & 0xF
                                     : 0;
}

static int open_port (
    host_t *host, unsigned index, unsigned speed
)
{
    port_t *port = &host->port[index];
    if (!command(host,
                 CMD_ENABLE_SLOT,
                 0,
                 0,
                 port->slot_type,
                 "Enable Slot failed"))
        return 0;

    unsigned slot = host->completion.control >> 24;
    if (!slot || slot > host->slots ||
        host->slot_port[slot])
    {
        host->failed = 1;
        return 0;
    }

    port->slot = slot;
    host->slot_port[slot] = port;
    port->output = dma_alloc(1);
    if (!port->output || !ring_init(&port->control))
        return 0;

    host->dcbaa[slot] = dma_address(port->output);
    unsigned first_packet =
        port->protocol >= 3 || speed >= 4 ? 512
        : speed == 3                      ? 64
                                          : 8;
    memset(host->context, 0, PAGE_SIZE);
    host->context[1] = 3;
    uint32_t *slot_ctx = host->context + host->stride;
    slot_ctx[0] = (speed << 20) | (1U << 27);
    slot_ctx[1] = (index + 1) << 16;
    uint32_t *ep0 = slot_ctx + host->stride;
    endpoint_context(
        ep0, &port->control, 4, first_packet, 0, 0, 0
    );
    if (!command(host,
                 CMD_ADDRESS,
                 slot,
                 dma_address(host->context),
                 0,
                 "Address Device failed") ||
        !control(host, port, 0x80, 6, 0x100, 0, 8) ||
        host->buffer[0] < 18 || host->buffer[1] != 1)
        return 0;

    if (speed == 1 && host->buffer[7] != first_packet)
    {
        unsigned packet = host->buffer[7];
        if (packet != 16 && packet != 32 && packet != 64)
            return 0;
        memset(host->context, 0, PAGE_SIZE);
        host->context[1] = 2;
        ep0[1] = packet << 16;
        if (!command(host,
                     CMD_EVALUATE,
                     slot,
                     dma_address(host->context),
                     0,
                     "Evaluate Context failed"))
            return 0;
    }

    if (!control(host, port, 0x80, 6, 0x100, 0, 18) ||
        host->buffer[1] != 1)
        return 0;

    uint16_t vendor = little16(host->buffer + 8);
    uint16_t product = little16(host->buffer + 10);
    serial_write_string("[ USB ] Enumerated port ");
    serial_write_hex32(index + 1);
    serial_write_string(" VID:PID ");
    serial_write_hex32((uint32_t)vendor << 16 | product);
    serial_write_char('\n');
    const int receiver =
        vendor == 0x046D && product == 0xC534;
    hid_endpoint_t keyboard = {0};
    unsigned configurations = host->buffer[17];
    unsigned config = 0;
    while (
        config < configurations &&
        !find_hid(host, port, config, &keyboard, receiver)
    )
    {
        if (host->failed || port->control_error)
            return 0;
        config++;
    }
    if (config == configurations)
        return 0;

    if (!ring_init(&port->input))
        return 0;
    port->report = dma_alloc(1);
    if (!port->report)
        return 0;

    unsigned endpoint = ((keyboard.address & 0xF) << 1) | 1;
    memset(host->context, 0, PAGE_SIZE);
    host->context[1] = 1U | (1U << endpoint);
    if (host->configuration_info)
        host->context[7] =
            keyboard.config |
            ((unsigned)keyboard.interface << 8);
    memcpy(slot_ctx,
           port->output,
           host->stride * sizeof(uint32_t));
    slot_ctx[0] =
        (slot_ctx[0] & 0x07FFFFFF) | (endpoint << 27);
    slot_ctx[3] = 0;
    endpoint_context(host->context +
                         (endpoint + 1) * host->stride,
                     &port->input,
                     7,
                     keyboard.packet,
                     endpoint_interval(speed,
                                       keyboard.interval,
                                       port->protocol),
                     keyboard.burst,
                     keyboard.payload);
    if (!command(host,
                 CMD_CONFIGURE,
                 slot,
                 dma_address(host->context),
                 0,
                 "Configure Endpoint failed") ||
        !control(host, port, 0, 9, keyboard.config, 0, 0))
    {
        return 0;
    }
    serial_write_string("[ USB ] Selected interface ");
    serial_write_hex32(keyboard.interface);
    serial_write_string(" report descriptor bytes ");
    serial_write_hex32(keyboard.descriptor_length);
    serial_write_char('\n');
    if (keyboard.descriptor_length)
    {
        if (!control(host,
                     port,
                     0x81,
                     6,
                     0x2200,
                     keyboard.interface,
                     keyboard.descriptor_length) ||
            !hid_pointer_descriptor(
                &port->report_pointer,
                host->buffer,
                keyboard.descriptor_length
            ) ||
            (port->report_pointer.bits + 7U) / 8U +
                    !!port->report_pointer.id >
                keyboard.packet)
        {
            log_host(host,
                     "relative HID report unsupported");
            return 0;
        }
        if (keyboard.select_report_protocol &&
            !control(host,
                     port,
                     0x21,
                     11,
                     1,
                     keyboard.interface,
                     0))
        {
            log_host(
                host, "HID report protocol selection failed"
            );
            return 0;
        }
        serial_write_string("[ USB ] Pointer report ID ");
        serial_write_hex32(port->report_pointer.id);
        serial_write_char('\n');
    }
    else if (!control(host,
                      port,
                      0x21,
                      11,
                      0,
                      keyboard.interface,
                      0))
    {
        return 0;
    }

    port->endpoint = endpoint;
    port->report_length = keyboard.packet;
    port->pointer = keyboard.pointer;
    log_host(host,
             port->report_pointer.bits
                 ? "report pointer ready"
             : port->pointer ? "boot pointer ready"
                             : "boot keyboard ready");
    queue_report(host, port);
    return 1;
}

static int take_ownership (
    host_t *host, volatile uint8_t *mmio, uint32_t caps
)
{
    unsigned offset = (caps >> 16) * 4;
    for (unsigned i = 0; offset && i < 256; i++)
    {
        if (offset > REGISTER_WINDOW - 16)
            return 0;
        uint32_t capability = reg_read(mmio, offset);
        unsigned type = capability & 0xFF;
        if (type == 1)
        {
            // Legacy Support semaphore. Leave the
            // controller to firmware if it does not
            // acknowledge the handover.
            reg_write(mmio,
                      offset,
                      capability | LEGACY_OS_OWNED);
            if (!wait_reg(
                    mmio, offset, LEGACY_BIOS_OWNED, 0, 1000
                ))
                return 0;
            // Preserve reserved bits and clear SMI enables
            // and status.
            uint32_t control = reg_read(mmio, offset + 4);
            reg_write(mmio,
                      offset + 4,
                      (control & LEGACY_SMI_PRESERVE) |
                          LEGACY_SMI_EVENTS);
        }
        if (type == 2)
        {
            uint32_t range = reg_read(mmio, offset + 8);
            unsigned first = range & 0xFF;
            unsigned count = (range >> 8) & 0xFF;
            unsigned slot_type =
                reg_read(mmio, offset + 12) & 0x1F;
            if (first && first <= host->ports &&
                count <= host->ports - first + 1)
            {
                for (unsigned port = first - 1;
                     port < first - 1 + count;
                     port++)
                {
                    host->port[port].protocol =
                        capability >> 24;
                    host->port[port].slot_type = slot_type;
                }
            }
        }

        unsigned next = (capability >> 8) & 0xFF;
        offset = next ? offset + next * 4 : 0;
    }
    return !offset;
}

static int start_host (
    host_t *host
)
{
    const pci_device_t *device = host->device;
    uint32_t bar = pci_read_config32(device, 0x10);
    unsigned bar_type = (bar >> 1) & 3;
    if ((bar & 1) || (bar_type != 0 && bar_type != 2))
        return 0;
    uint64_t physical = bar & ~0xFULL;
    if (bar_type == 2)
        physical |=
            (uint64_t)pci_read_config32(device, 0x14) << 32;
    if (!physical ||
        !(host->mmio = vm_map_physical(physical,
                                       REGISTER_WINDOW,
                                       VM_DEVICE)))
        return 0;

    uint16_t saved_command = pci_read_config32(device, 4);
    pci_update_command(device, PCI_COMMAND_MEMORY, 0);
    volatile uint8_t *mmio = host->mmio;
    uint32_t version = reg_read(mmio, 0);
    unsigned operational = version & 0xFF;
    uint32_t parameters = reg_read(mmio, 4);
    uint32_t capabilities = reg_read(mmio, 0x10);
    uint32_t doorbells = reg_read(mmio, 0x14) & ~3U;
    uint32_t runtime = reg_read(mmio, 0x18) & ~0x1FU;
    host->ports = parameters >> 24;
    host->slots = parameters & 0xFF;
    host->stride = (capabilities & 4) ? 16 : 8;
    host->configuration_info =
        (reg_read(mmio, 0x1C) >> 5) & 1;
    if ((version >> 16) < 0x100 || version == UINT32_MAX ||
        operational < 0x20 || !host->slots ||
        !host->ports || !doorbells ||
        doorbells >
            REGISTER_WINDOW - 4 * (host->slots + 1) ||
        !runtime || runtime > REGISTER_WINDOW - 0x40 ||
        !take_ownership(host, mmio, capabilities))
    {
        pci_update_command(device,
                           saved_command,
                           (uint16_t)~saved_command);
        return 0;
    }

    host->op = mmio + operational;
    host->doorbell = mmio + doorbells;
    host->interrupter = mmio + runtime + 0x20;
    if (!wait_reg(host->op, USBSTS, HC_NOT_READY, 0, 1000))
        return 0;
    reg_write(host->op, USBCMD, 0);
    if (!wait_reg(
            host->op, USBSTS, HC_HALTED, HC_HALTED, 250
        ))
        return 0;
    reg_write(host->op, USBCMD, HC_RESET);
    // Some Intel controllers require settling time after
    // HCRST.
    uint64_t settle_at = clock_ms() + 2;
    while (clock_ms() < settle_at)
        __asm__ volatile("pause");
    if (!wait_reg(host->op, USBCMD, HC_RESET, 0, 1000) ||
        !wait_reg(
            host->op, USBSTS, HC_NOT_READY, 0, 1000
        ) ||
        !(reg_read(host->op, PAGESIZE) & 1))
        return 0;

    host->dcbaa = dma_alloc(1);
    host->context = dma_alloc(1);
    host->buffer = dma_alloc(1);
    host->events = dma_alloc(1);
    host->segments = dma_alloc(1);
    if (!host->dcbaa || !host->context || !host->buffer ||
        !host->events || !host->segments ||
        !ring_init(&host->commands))
        return 0;

    uint32_t params2 = reg_read(mmio, 8);
    unsigned count =
        ((params2 >> 16) & 0x3E0) | (params2 >> 27);
    if (count)
    {
        host->scratch_pages =
            (count * sizeof(uint64_t) + PAGE_SIZE - 1) /
            PAGE_SIZE;
        host->scratch = dma_alloc(host->scratch_pages);
        if (!host->scratch)
            return 0;
        while (host->scratch_count < count)
        {
            void *page = dma_alloc(1);
            if (!page)
                return 0;
            host->scratch[host->scratch_count++] =
                dma_address(page);
        }
        host->dcbaa[0] = dma_address(host->scratch);
    }

    *host->segments = (event_segment_t){
        dma_address(host->events), RING_SIZE, 0};
    host->event_cycle = 1;

    // A controller can fetch the event ring segment
    // table as soon as ERSTBA is written, even while
    // halted. Firmware may have disabled bus mastering.
    uint16_t required =
        PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
    if ((pci_update_command(
             device, required | PCI_COMMAND_INTX_DISABLE, 0
         ) &
         required) != required)
    {
        return 0;
    }
    __asm__ volatile("sfence" ::: "memory");

    reg_write(host->op, CONFIG, host->slots);
    reg_address(host->op, DCBAAP, dma_address(host->dcbaa));
    reg_address(host->op,
                CRCR,
                dma_address(host->commands.entries) | 1);
    reg_write(host->interrupter, IMAN, 1);
    reg_write(host->interrupter, ERSTSZ, 1);
    reg_address(host->interrupter,
                ERDP,
                dma_address(host->events));
    reg_address(host->interrupter,
                ERSTBA,
                dma_address(host->segments));

    host->running = 1;
    reg_write(host->op, USBCMD, HC_RUN);
    if (!wait_reg(host->op,
                  USBSTS,
                  HC_HALTED | HC_NOT_READY,
                  0,
                  250))
        return 0;

    for (unsigned i = 0; i < host->ports; i++)
    {
        unsigned offset = port_reg(i);
        uint32_t status = reg_read(host->op, offset);
        if ((capabilities & 8) && !(status & PORT_POWER))
            reg_write(host->op,
                      offset,
                      (status & PORT_CONTROL) | PORT_POWER);
    }
    host->online = 1;
    log_host(host, "controller ready");
    return 1;
}

static void stop_host (
    host_t *host
)
{
    host->online = 0;
    if (host->op)
    {
        reg_write(host->op, USBCMD, 0);
        // Retain DMA allocations if a running controller
        // fails to halt.
        int halted = !host->running || wait_reg(host->op,
                                                4,
                                                HC_HALTED,
                                                HC_HALTED,
                                                250);
        pci_update_command(host->device,
                           PCI_COMMAND_INTX_DISABLE,
                           PCI_COMMAND_MASTER);
        if (!halted)
            return;
    }
    for (unsigned i = 0; host->dcbaa && i < host->ports;
         i++)
        release_port(host, &host->port[i]);
    for (unsigned i = 0; i < host->scratch_count; i++)
        dma_free((const void *)(uintptr_t)host->scratch[i],
                 1);
    dma_free(host->scratch, host->scratch_pages);
    dma_free(host->dcbaa, 1);
    dma_free(host->context, 1);
    dma_free(host->buffer, 1);
    dma_free(host->events, 1);
    dma_free(host->segments, 1);
    dma_free(host->commands.entries, 1);
    if (host->mmio)
        vm_unmap(host->mmio, REGISTER_WINDOW);
}

unsigned xhci_init (
    void
)
{
    unsigned count = 0;
    for (size_t i = 0;
         i < pci_device_count() && count < MAX_HOSTS;
         i++)
    {
        const pci_device_t *device = pci_device_at(i);
        if (device->class_code != 0x0C ||
            device->subclass != 3 ||
            device->interface != 0x30)
            continue;
        if (!count)
            clock_init();
        host_t *host = &hosts[count++];
        host->device = device;
        if (!start_host(host))
        {
            log_host(host, "initialisation failed");
            stop_host(host);
        }
    }
    unsigned online = 0;
    for (unsigned i = 0; i < count; i++)
        online += hosts[i].online;
    return online;
}

static void check_ports (
    host_t *host, uint64_t now
)
{
    host->ports_at = now + 25;
    for (unsigned i = 0; i < host->ports && !host->failed;
         i++)
    {
        port_t *port = &host->port[i];
        uint32_t status = reg_read(host->op, port_reg(i));
        if (status == UINT32_MAX)
        {
            host->failed = 1;
            break;
        }
        if (status & PORT_CHANGES)
            reg_write(host->op,
                      port_reg(i),
                      status &
                          (PORT_CONTROL | PORT_CHANGES));
        int connected = (status & PORT_CONNECTED) != 0;
        int disconnected =
            port->connected &&
            (!connected || (status & (1U << 17)));
        if (disconnected && port->slot)
            close_port(host, port);
        if (connected != port->connected || disconnected)
        {
            log_host(host,
                     connected ? "root port connected"
                               : "root port disconnected");
            port->connected = connected;
            port->attempted = 0;
            port->scan_at =
                now + 100; // Allow the root-port connection
                           // to settle.
        }

        if (connected && !port->attempted &&
            now >= port->scan_at && !host->failed)
        {
            port->attempted = 1;
            unsigned speed = reset_port(host, i);
            if (speed && !open_port(host, i, speed) &&
                !host->failed)
                close_port(host, port);
            return;
        }
    }
}

unsigned xhci_poll (
    void
)
{
    unsigned online = 0;
    uint64_t now = clock_ms();
    for (unsigned i = 0; i < MAX_HOSTS; i++)
    {
        host_t *host = &hosts[i];
        if (!host->online)
            continue;
        if (now >= host->poll_at)
        {
            host->poll_at = now + 1;
            uint32_t status = reg_read(host->op, USBSTS);
            if (status & (HC_ERROR | HC_HALTED))
                host->failed = 1;
            if (!host->failed)
            {
                consume_events(host, now);
                if (now >= host->ports_at)
                    check_ports(host, now);
                for (unsigned port = 0;
                     port < host->ports && !host->failed;
                     port++)
                    usb_keyboard_repeat(
                        &host->port[port].keyboard, now
                    );
            }
            if (host->failed)
            {
                log_host(host, "controller stopped");
                stop_host(host);
                continue;
            }
        }
        online++;
    }
    return online;
}

unsigned xhci_keyboard_count (
    void
)
{
    unsigned count = 0;
    for (unsigned i = 0; i < MAX_HOSTS; i++)
    {
        if (!hosts[i].online)
            continue;
        for (unsigned port = 0; port < hosts[i].ports;
             port++)
            count += hosts[i].port[port].pending != 0 &&
                     !hosts[i].port[port].pointer;
    }
    return count;
}

uint64_t xhci_keyboard_reports (
    void
)
{
    return reports;
}

xhci_pointer_stats_t xhci_pointer_stats (
    void
)
{
    return pointer_stats;
}

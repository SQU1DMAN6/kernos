#include "../include/xhci.h"
#include "../include/clock.h"
#include "../include/hid_keyboard.h"
#include "../include/hid_pointer.h"
#include "../include/logitech_dj.h"
#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/process.h"
#include "../include/serial.h"
#include "../include/string.h"
#include "../include/usb_keyboard.h"

#define MAX_HOSTS 4
#define MAX_INPUTS 6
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
    CMD_RESET_ENDPOINT,
    CMD_SET_DEQUEUE = 16,
    EVENT_TRANSFER = 32,
    EVENT_COMMAND,
    EVENT_PORT,
    COMPLETION_SUCCESS = 1,
    COMPLETION_STALL = 6,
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
    ring_t ring;
    usb_keyboard_t keyboard;
    logitech_dj_t *dj;
    hid_keyboard_t key_layout;
    hid_pointer_t pointer_layout;
    input_source_t pointer_source;
    trb_t *pending;
    uint8_t *report;
    uint16_t bytes;
    uint8_t endpoint, interface, pointer, active;
    uint8_t logged_rejection, recover, retried;
} input_endpoint_t;

typedef struct
{
    uint32_t *output;
    ring_t control;
    input_endpoint_t *inputs;
    unsigned input_count;
    logitech_dj_t *receiver;
    uint64_t scan_at;
    uint8_t slot, protocol, slot_type, connected, attempted,
        control_error;
} port_t;

typedef struct
{
    const pci_device_t *device;
    volatile uint8_t *op, *doorbell, *interrupter;
    void *mmio;
    size_t mmio_size;
    unsigned extended_end;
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
    trb_t *waiting, *control_data;
    unsigned control_remaining;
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
    uint8_t interface, config, address, interval, boot;
    uint16_t packet, descriptor_length;
    uint8_t burst;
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
    host_t *host, port_t *port, input_endpoint_t *input
)
{
    input->pending =
        enqueue(&input->ring,
                dma_address(input->report),
                input->bytes,
                TRB_TYPE(TRB_NORMAL) | TRB_IOC | TRB_ISP,
                0);
    doorbell(host, port->slot, input->endpoint);
}

static void clear_input (
    input_endpoint_t *input
)
{
    if (input->pointer)
    {
        input_release(&input->pointer_source);
    }
    else
    {
        usb_keyboard_reset(&input->keyboard);
        if (input->dj)
        {
            logitech_dj_reset(input->dj);
        }
    }
}

static void report_completion (
    host_t *host,
    port_t *port,
    input_endpoint_t *input,
    unsigned result,
    unsigned remaining,
    uint64_t now
)
{
    input->pending = 0;
    pointer_stats.transfers += input->pointer;
    if (result != COMPLETION_SUCCESS &&
        result != COMPLETION_SHORT)
    {
        input->active = 0;
        input->recover =
            result == COMPLETION_STALL && !input->retried;
        clear_input(input);
        pointer_stats.resets += input->pointer;
        serial_write_string(
            "[ USB ] Transfer stopped "
            "slot/interface/endpoint/code "
        );
        serial_write_hex32((port->slot << 24) |
                           (input->interface << 16) |
                           (input->endpoint << 8) | result);
        serial_write_char('\n');
        return;
    }

    unsigned length = remaining <= input->bytes
                          ? input->bytes - remaining
                          : 0;
    const uint8_t *data = input->report;
    int valid = 0;
    if (input->dj)
    {
        int selected = input->dj->selected;
        user_event_t pointer;
        int decoded = logitech_dj_report(
            input->dj, data, length, now, &pointer
        );
        valid = decoded != DJ_IGNORED;
        if (decoded == DJ_POINTER)
        {
            pointer_stats.transfers++;
            pointer_stats.decoded++;
            pointer_stats.motion += pointer.x || pointer.y;
            pointer_stats.buttons += !!pointer.buttons;
        }
        if (!selected && input->dj->selected)
        {
            for (unsigned i = 0; i < port->input_count; i++)
            {
                if (&port->inputs[i] != input)
                {
                    clear_input(&port->inputs[i]);
                }
            }
            log_host(host, "Unifying paired input ready");
        }
    }
    else if (port->receiver && port->receiver->selected)
    {
        queue_report(host, port, input);
        return;
    }
    else if (input->pointer)
    {
        user_event_t event;
        if (input->pointer_layout.bits)
        {
            valid = hid_pointer_report(
                &input->pointer_layout, data, length, &event
            );
        }
        else if (length >= 3)
        {
            valid = 1;
            event = (user_event_t){
                .type = INPUT_POINTER,
                .x = (int8_t)data[1],
                .y = (int8_t)data[2],
                .wheel = length > 3 ? (int8_t)data[3] : 0,
                .buttons = data[0] & 7};
        }
        if (valid)
        {
            pointer_stats.decoded++;
            pointer_stats.motion += event.x || event.y;
            pointer_stats.buttons += !!event.buttons;
            input_pointer(&input->pointer_source, event);
        }
    }
    else if (input->key_layout.count)
    {
        uint8_t keys[32];
        int decoded = hid_keyboard_decode(
            &input->key_layout, data, length, keys
        );
        if (decoded > 0)
        {
            usb_keyboard_usages(&input->keyboard,
                                keys,
                                now);
            valid = 1;
        }
        else if (decoded < 0)
        {
            clear_input(input);
        }
    }
    else if (length >= 8)
    {
        usb_keyboard_report(&input->keyboard, data, now);
        valid = 1;
    }

    if (!input->pointer && valid &&
        (!input->dj || (length && data[2] == 1)))
    {
        reports++;
    }
    if (!valid && !input->logged_rejection)
    {
        input->logged_rejection = 1;
        serial_write_string(
            "[ USB ] Rejected report slot/interface/length "
        );
        serial_write_hex32((port->slot << 24) |
                           (input->interface << 16) |
                           length);
        if (input->pointer && input->pointer_layout.id &&
            length)
        {
            serial_write_string(" pointer ID ");
            serial_write_hex32(data[0]);
        }
        serial_write_char('\n');
    }
    queue_report(host, port, input);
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
        if (host->control_data && type == EVENT_TRANSFER &&
            slot == host->waiting_slot && endpoint == 1 &&
            event.address ==
                dma_address(host->control_data) &&
            result == COMPLETION_SHORT)
        {
            host->control_remaining =
                event.status & 0xFFFFFF;
            continue;
        }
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
        if (!port)
        {
            continue;
        }
        for (unsigned i = 0; i < port->input_count; i++)
        {
            input_endpoint_t *input = &port->inputs[i];
            if (input->pending &&
                endpoint == input->endpoint &&
                event.address ==
                    dma_address(input->pending))
            {
                report_completion(host,
                                  port,
                                  input,
                                  result,
                                  event.status & 0xFFFFFF,
                                  now);
                break;
            }
        }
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
    unsigned in = request_type & 0x80;
    unsigned transfer_type = length ? (in ? 3 : 2) : 0;
    host->control_remaining = 0;
    host->control_data = 0;
    enqueue(&port->control,
            setup,
            8,
            TRB_TYPE(TRB_SETUP) | TRB_IDT |
                (transfer_type << 16),
            1);
    if (length)
    {
        if (in)
        {
            memset(host->buffer, 0, length);
        }
        host->control_data =
            enqueue(&port->control,
                    dma_address(host->buffer),
                    length,
                    TRB_TYPE(TRB_DATA) |
                        (in ? TRB_DIR_IN | TRB_ISP : 0),
                    1);
    }
    trb_t *status =
        enqueue(&port->control,
                0,
                0,
                TRB_TYPE(TRB_STATUS) | TRB_IOC |
                    (length && in ? 0 : TRB_DIR_IN),
                0);
    unsigned result =
        complete(host,
                 status,
                 port->slot,
                 1,
                 "control transfer timed out");
    host->control_data = 0;
    port->control_error =
        result != COMPLETION_SUCCESS ||
        (in && host->control_remaining != 0);
    if (result == COMPLETION_STALL &&
        command(host,
                CMD_RESET_ENDPOINT,
                port->slot,
                0,
                1,
                "Reset EP0 failed"))
    {
        uint64_t dequeue =
            dma_address(
                &port->control.entries[port->control.next]
            ) |
            port->control.cycle;
        if (command(host,
                    CMD_SET_DEQUEUE,
                    port->slot,
                    dequeue,
                    1,
                    "Set EP0 dequeue failed"))
        {
            port->control_error = 0;
        }
        return 0;
    }
    return !port->control_error;
}

static void recover_endpoint (
    host_t *host, port_t *port, input_endpoint_t *input
)
{
    input->recover = 0;
    input->retried = 1;
    unsigned endpoint = input->endpoint;
    unsigned address = 0x80 | (endpoint >> 1);
    uint64_t dequeue =
        dma_address(
            &input->ring.entries[input->ring.next]
        ) |
        input->ring.cycle;
    if (command(host,
                CMD_RESET_ENDPOINT,
                port->slot,
                0,
                endpoint,
                "Reset interrupt endpoint failed") &&
        control(host, port, 0x02, 1, 0, address, 0) &&
        command(host,
                CMD_SET_DEQUEUE,
                port->slot,
                dequeue,
                endpoint,
                "Restore interrupt dequeue failed"))
    {
        input->active = 1;
        log_host(host, "interrupt endpoint recovered");
        queue_report(host, port, input);
    }
}

static int dj_setup (
    host_t *host, port_t *port, unsigned interface
)
{
    memset(host->buffer, 0, 15);
    host->buffer[0] = 0x20;
    host->buffer[1] = 0xFF;
    host->buffer[2] = 0x80;
    host->buffer[3] = 0x3F;
    if (!control(
            host, port, 0x21, 9, 0x0220, interface, 15
        ))
    {
        return 0;
    }
    uint64_t start = clock_ms();
    while (clock_ms() - start < 50)
    {
        __asm__ volatile("pause");
    }
    memset(host->buffer, 0, 15);
    host->buffer[0] = 0x20;
    host->buffer[1] = 0xFF;
    host->buffer[2] = 0x81;
    return control(
        host, port, 0x21, 9, 0x0220, interface, 15
    );
}

static uint16_t little16 (
    const uint8_t *bytes
)
{
    return bytes[0] | ((uint16_t)bytes[1] << 8);
}

static unsigned find_hid (
    host_t *host,
    port_t *port,
    unsigned config_index,
    hid_endpoint_t choices[MAX_INPUTS]
)
{
    unsigned value = 0x200 | config_index;
    if (!control(host, port, 0x80, 6, value, 0, 9) ||
        host->buffer[1] != 2)
    {
        return 0;
    }
    unsigned total = little16(host->buffer + 2);
    if (total < 9 || total > PAGE_SIZE ||
        !control(host, port, 0x80, 6, value, 0, total) ||
        host->buffer[0] < 9 || host->buffer[0] > total ||
        host->buffer[1] != 2 || !host->buffer[5])
    {
        return 0;
    }
    unsigned count = 0, seen = 0, report_length = 0;
    uint8_t interface = 0, boot = 0;
    int hid = 0;
    for (unsigned offset = host->buffer[0]; offset < total;)
    {
        const uint8_t *desc = host->buffer + offset;
        unsigned length = desc[0];
        if (length < 2 || length > total - offset)
        {
            return 0;
        }
        if (desc[1] == 4)
        {
            report_length = 0;
            hid = length >= 9 && !desc[3] && desc[5] == 3;
            if (hid)
            {
                interface = desc[2];
                boot = desc[6] == 1 && desc[7] <= 2
                           ? desc[7]
                           : 0;
            }
        }
        if (hid && desc[1] == 0x21 && length >= 6)
        {
            for (unsigned i = 6; i + 3 <= length; i += 3)
            {
                if (desc[i] == 0x22)
                {
                    report_length = little16(desc + i + 1);
                }
            }
        }
        if (hid && count < MAX_INPUTS && desc[1] == 5 &&
            length >= 7 && (desc[2] & 0x80) &&
            (desc[2] & 15) && (desc[3] & 3) == 3)
        {
            unsigned endpoint = desc[2] & 15;
            unsigned packet = little16(desc + 4) & 0x7FF;
            if (!(seen & (1U << endpoint)) &&
                packet >= (boot == 1 ? 8U : 1U) &&
                packet <= 1024 && desc[6] &&
                (boot || report_length))
            {
                hid_endpoint_t *choice = &choices[count++];
                seen |= 1U << endpoint;
                *choice = (hid_endpoint_t){
                    .interface = interface,
                    .boot = boot,
                    .descriptor_length =
                        report_length <= PAGE_SIZE
                            ? report_length
                            : 0,
                    .config = host->buffer[5],
                    .address = desc[2],
                    .interval = desc[6],
                    .packet = packet,
                    .payload = packet};
                unsigned companion = offset + length;
                if (port->protocol >= 3 &&
                    companion + 6 <= total)
                {
                    const uint8_t *ss =
                        host->buffer + companion;
                    if (ss[0] >= 6 && ss[1] == 0x30)
                    {
                        choice->burst = ss[2];
                        choice->payload = little16(ss + 4);
                    }
                }
            }
        }
        offset += length;
    }
    return count;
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
    for (unsigned i = 0; i < port->input_count; i++)
    {
        input_endpoint_t *input = &port->inputs[i];
        clear_input(input);
        dma_free(input->ring.entries, 1);
        dma_free(input->report, 1);
    }
    if (port->inputs)
    {
        kfree(port->inputs);
    }
    if (port->receiver)
    {
        kfree(port->receiver);
        port->receiver = 0;
    }
    port->inputs = 0;
    port->input_count = 0;
    port->output = 0;
    port->control = (ring_t){0};
    port->slot = port->control_error = 0;
}

static void close_port (
    host_t *host, port_t *port
)
{
    for (unsigned i = 0; i < port->input_count; i++)
    {
        input_endpoint_t *input = &port->inputs[i];
        input->pending = 0;
        if (input->active)
        {
            pointer_stats.resets += input->pointer;
            log_host(host,
                     input->pointer
                         ? "pointer disconnected"
                         : "keyboard disconnected");
        }
        clear_input(input);
    }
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
    const int report_mouse =
        vendor == 0x046D &&
        (product == 0xC534 || product == 0xC52B ||
         product == 0xC548);
    hid_endpoint_t choices[MAX_INPUTS];
    unsigned configurations = host->buffer[17];
    unsigned count = 0;
    for (unsigned config = 0;
         config < configurations && !count;
         config++)
    {
        count = find_hid(host, port, config, choices);
        if (host->failed || port->control_error)
        {
            return 0;
        }
    }
    if (!count ||
        !control(host, port, 0, 9, choices[0].config, 0, 0))
    {
        return 0;
    }

    port->inputs = kmalloc(count * sizeof(*port->inputs));
    if (!port->inputs)
    {
        return 0;
    }
    memset(port->inputs, 0, count * sizeof(*port->inputs));
    for (unsigned i = 0; i < count; i++)
    {
        const hid_endpoint_t *choice = &choices[i];
        input_endpoint_t *input =
            &port->inputs[port->input_count];
        int descriptor =
            !choice->boot ||
            (report_mouse && choice->boot == 2);
        int pointer = choice->boot == 2;
        if (descriptor)
        {
            if (!choice->descriptor_length ||
                !control(host,
                         port,
                         0x81,
                         6,
                         0x2200,
                         choice->interface,
                         choice->descriptor_length))
            {
                if (port->control_error)
                {
                    return 0;
                }
                continue;
            }
            if (vendor == 0x046D && product == 0xC52B &&
                !choice->boot && !port->receiver &&
                choice->packet >= 15 &&
                logitech_dj_descriptor(
                    host->buffer, choice->descriptor_length
                ))
            {
                port->receiver =
                    kmalloc(sizeof(*port->receiver));
                if (port->receiver)
                {
                    if (dj_setup(host,
                                 port,
                                 choice->interface))
                    {
                        *port->receiver =
                            (logitech_dj_t){0};
                        input->dj = port->receiver;
                    }
                    else
                    {
                        kfree(port->receiver);
                        port->receiver = 0;
                        if (port->control_error ||
                            host->failed)
                        {
                            return 0;
                        }
                        continue;
                    }
                }
            }
            pointer =
                !input->dj &&
                hid_pointer_descriptor(
                    &input->pointer_layout,
                    host->buffer,
                    choice->descriptor_length
                ) &&
                (input->pointer_layout.bits + 7U) / 8U +
                        !!input->pointer_layout.id <=
                    choice->packet;
            if (!pointer && !input->dj &&
                (choice->boot ||
                 !hid_keyboard_descriptor(
                     &input->key_layout,
                     host->buffer,
                     choice->descriptor_length,
                     choice->packet
                 )))
            {
                *input = (input_endpoint_t){0};
                continue;
            }
        }
        if (choice->boot && !control(host,
                                     port,
                                     0x21,
                                     11,
                                     descriptor,
                                     choice->interface,
                                     0))
        {
            if (port->control_error || host->failed)
            {
                return 0;
            }
            if (!descriptor)
            {
                *input = (input_endpoint_t){0};
                continue;
            }
        }
        port->input_count++;
        input->interface = choice->interface;
        input->pointer = pointer;
        input->endpoint = ((choice->address & 15) << 1) | 1;
        input->bytes = choice->packet;
        if (!ring_init(&input->ring) ||
            !(input->report = dma_alloc(1)))
        {
            return 0;
        }
    }

    if (!port->input_count)
    {
        return 0;
    }
    memset(host->context, 0, PAGE_SIZE);
    host->context[1] = 1;
    unsigned highest = 1;
    for (unsigned i = 0; i < port->input_count; i++)
    {
        input_endpoint_t *input = &port->inputs[i];
        const hid_endpoint_t *choice = choices;
        while (((choice->address & 15) << 1 | 1) !=
               input->endpoint)
        {
            choice++;
        }
        unsigned endpoint = input->endpoint;
        host->context[1] |= 1U << endpoint;
        if (endpoint > highest)
        {
            highest = endpoint;
        }
        endpoint_context(host->context +
                             (endpoint + 1) * host->stride,
                         &input->ring,
                         7,
                         choice->packet,
                         endpoint_interval(speed,
                                           choice->interval,
                                           port->protocol),
                         choice->burst,
                         choice->payload);
    }
    if (host->configuration_info)
    {
        host->context[7] = choices[0].config;
    }
    memcpy(slot_ctx,
           port->output,
           host->stride * sizeof(uint32_t));
    slot_ctx[0] =
        (slot_ctx[0] & 0x07FFFFFF) | (highest << 27);
    slot_ctx[3] = 0;
    if (!command(host,
                 CMD_CONFIGURE,
                 slot,
                 dma_address(host->context),
                 0,
                 "Configure Endpoints failed"))
    {
        return 0;
    }
    for (unsigned i = 0; i < port->input_count; i++)
    {
        input_endpoint_t *input = &port->inputs[i];
        input->active = 1;
        serial_write_string("[ USB ] Selected interface ");
        serial_write_hex32(input->interface);
        serial_write_string(" endpoint ");
        serial_write_hex32(input->endpoint);
        serial_write_char('\n');
        if (input->pointer_layout.bits)
        {
            serial_write_string(
                "[ USB ] Pointer report ID "
            );
            serial_write_hex32(input->pointer_layout.id);
            serial_write_char('\n');
        }
        log_host(host,
                 input->pointer
                     ? (input->pointer_layout.bits
                            ? "report pointer ready"
                            : "boot pointer ready")
                     : (input->key_layout.count
                            ? "report keyboard ready"
                        : input->dj
                            ? "Unifying endpoint ready"
                            : "boot keyboard ready"));
        queue_report(host, port, input);
    }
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
        host->extended_end = offset + 16;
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
    pci_memory_bar_t bar;
    if (!pci_memory_bar(device, 0x10, &bar) || !bar.base ||
        !(host->mmio = vm_map_physical(bar.base,
                                       REGISTER_WINDOW,
                                       VM_DEVICE)))
    {
        return 0;
    }
    uint64_t physical = bar.base;
    host->mmio_size = REGISTER_WINDOW;
    serial_write_string("[ USB ] xHCI PCI ");
    serial_write_hex32(((uint32_t)device->segment << 16) |
                       (device->bus << 8) |
                       (device->slot << 3) |
                       device->function);
    serial_write_string(" BAR ");
    serial_write_hex64(physical);
    serial_write_char('\n');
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
    // Measure the assigned BAR after firmware handover
    // and halting the controller, before enabling DMA.
    if (!pci_probe_bar(device, 0x10, &bar) ||
        bar.size < (size_t)operational +
                       port_reg(host->ports - 1) + 4 ||
        bar.size < doorbells + 4 * (host->slots + 1) ||
        bar.size < runtime + 0x40 ||
        bar.size < host->extended_end ||
        bar.base != physical)
    {
        log_host(host,
                 "BAR size or register offsets invalid");
        return 0;
    }
    size_t size = bar.size < REGISTER_WINDOW
                      ? bar.size
                      : REGISTER_WINDOW;
    vm_unmap(host->mmio, host->mmio_size);
    host->op = 0;
    host->mmio = vm_map_physical(physical, size, VM_DEVICE);
    if (!host->mmio)
    {
        return 0;
    }
    host->mmio_size = size;
    mmio = host->mmio;
    host->op = mmio + operational;
    host->doorbell = mmio + doorbells;
    host->interrupter = mmio + runtime + 0x20;
    serial_write_string("[ USB ] Validated xHCI BAR size ");
    serial_write_hex64(bar.size);
    serial_write_char('\n');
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
    for (unsigned i = 0; i < host->ports; i++)
    {
        port_t *port = &host->port[i];
        for (unsigned j = 0; j < port->input_count; j++)
        {
            clear_input(&port->inputs[j]);
        }
    }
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
        vm_unmap(host->mmio, host->mmio_size);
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
                for (unsigned i = 0;
                     i < host->ports && !host->failed;
                     i++)
                {
                    port_t *port = &host->port[i];
                    for (unsigned j = 0;
                         j < port->input_count;
                         j++)
                    {
                        input_endpoint_t *input =
                            &port->inputs[j];
                        usb_keyboard_repeat(
                            &input->keyboard, now
                        );
                        if (input->recover && !host->failed)
                        {
                            recover_endpoint(host,
                                             port,
                                             input);
                        }
                        if (input->dj)
                        {
                            logitech_dj_repeat(input->dj,
                                               now);
                        }
                    }
                }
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
        for (unsigned j = 0; j < hosts[i].ports; j++)
        {
            const port_t *port = &hosts[i].port[j];
            for (unsigned k = 0; k < port->input_count; k++)
            {
                const input_endpoint_t *input =
                    &port->inputs[k];
                count += input->active && !input->pointer &&
                         !input->dj &&
                         (!port->receiver ||
                          !port->receiver->selected);
                if (input->active && input->dj &&
                    input->dj->selected)
                {
                    for (unsigned d = 0; d < 6; d++)
                    {
                        count += !!(
                            input->dj->devices[d].reports &
                            2
                        );
                    }
                }
            }
        }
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

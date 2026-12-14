/* Host-side USB redirection peripheral for the C534
 * integration test. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <usbredirparser.h>

enum
{
    KEYBOARD_ENDPOINT = 0x81,
    MOUSE_ENDPOINT = 0x82
};

static uint8_t device_descriptor[] = {18,
                                      1,
                                      0x00,
                                      0x02,
                                      0,
                                      0,
                                      0,
                                      8,
                                      0x6d,
                                      0x04,
                                      0x34,
                                      0xc5,
                                      0x00,
                                      0x29,
                                      0,
                                      0,
                                      0,
                                      1};

/* Representative descriptor from the captured field layout.
 * Report ID 3 is present to confirm that non-mouse reports
 * do not affect input. */
static uint8_t mouse_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02, 0x09,
    0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81,
    0x02, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01,
    0xf8, 0x26, 0xff, 0x07, 0x75, 0x0c, 0x95, 0x02, 0x81,
    0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08,
    0x95, 0x01, 0x81, 0x06, 0x05, 0x0c, 0x0a, 0x38, 0x02,
    0x81, 0x06, 0xc0, 0xc0, 0x05, 0x0c, 0x09, 0x01, 0xa1,
    0x01, 0x85, 0x03, 0x09, 0xe9, 0x15, 0x00, 0x25, 0x01,
    0x81, 0x02, 0xc0};

static uint8_t dj_descriptor[] = {
    0x06, 0,    0xFF, 0x09, 4,    0xA1, 1,    0x85, 0x20,
    0x75, 8,    0x95, 14,   0x15, 0,    0x26, 0xFF, 0,
    0x09, 0x41, 0x81, 0,    0x09, 0x41, 0x91, 0,    0xC0};
static uint8_t key_descriptor[] = {
    0x05, 1,    0x09, 6,    0xA1, 1,    0x05, 7,    0x85,
    5,    0x19, 0xE0, 0x29, 0xE7, 0x15, 0,    0x25, 1,
    0x75, 1,    0x95, 8,    0x81, 2,    0x85, 6,    0x19,
    4,    0x29, 0x0B, 0x81, 2,    0xC0};
static uint8_t configuration_descriptor[] = {
    9,
    2,
    59,
    0,
    2,
    1,
    0,
    0x80,
    50,
    9,
    4,
    0,
    0,
    1,
    3,
    1,
    1,
    0,
    9,
    0x21,
    0x11,
    1,
    0,
    1,
    0x22,
    59,
    0,
    7,
    5,
    KEYBOARD_ENDPOINT,
    3,
    8,
    0,
    8,
    9,
    4,
    1,
    0,
    1,
    3,
    1,
    2,
    0,
    9,
    0x21,
    0x11,
    1,
    0,
    1,
    0x22,
    sizeof(mouse_descriptor),
    0,
    7,
    5,
    MOUSE_ENDPOINT,
    3,
    20,
    0,
    2,
    9,
    4,
    2,
    0,
    1,
    3,
    0,
    0,
    0,
    9,
    0x21,
    0x11,
    1,
    0,
    1,
    0x22,
    sizeof(dj_descriptor),
    0,
    7,
    5,
    0x83,
    3,
    32,
    0,
    2};

typedef struct
{
    struct usbredirparser *parser;
    int in, out;
    uint8_t configuration;
    int connected, hello, receiving, report_mode;
    int unifying, report_keyboard, dj_enabled, dj_query,
        dj_receiving, key_receiving;
} fixture_t;

static int transfer (
    int fd, uint8_t *bytes, int length, int writing
)
{
    ssize_t result = writing ? write(fd, bytes, length)
                             : read(fd, bytes, length);
    return result < 0 && errno == EAGAIN ? 0 : (int)result;
}

static int read_peer (
    void *private, uint8_t *bytes, int length
)
{
    fixture_t *fixture = private;
    return transfer(fixture->in, bytes, length, 0);
}

static int write_peer (
    void *private, uint8_t *bytes, int length
)
{
    fixture_t *fixture = private;
    return transfer(fixture->out, bytes, length, 1);
}

static void log_message (
    void *private, int level, const char *message
)
{
    (void)private;
    if (level <= usbredirparser_warning)
    {
        fprintf(stderr, "usbredir: %s\n", message);
    }
}

static void packet (
    fixture_t *fixture,
    uint8_t endpoint,
    uint8_t *data,
    unsigned size
)
{
    struct usb_redir_interrupt_packet_header header = {
        .endpoint = endpoint, .length = size};
    usbredirparser_send_interrupt_packet(
        fixture->parser, 0, &header, data, size
    );
}

static void connect_receiver (
    fixture_t *fixture
)
{
    struct usb_redir_interface_info_header interfaces = {
        .interface_count = 2,
        .interface = {0, 1},
        .interface_class = {3, 3},
        .interface_subclass = {1, 1},
        .interface_protocol = {1, 2}};
    struct usb_redir_ep_info_header endpoints = {0};
    memset(endpoints.type,
           usb_redir_type_invalid,
           sizeof(endpoints.type));
    endpoints.type[0] = endpoints.type[16] =
        usb_redir_type_control;
    endpoints.type[17] = endpoints.type[18] =
        usb_redir_type_interrupt;
    endpoints.max_packet_size[0] =
        endpoints.max_packet_size[16] = 8;
    endpoints.max_packet_size[17] = 8;
    endpoints.max_packet_size[18] = 20;
    endpoints.interval[17] = 8;
    endpoints.interval[18] = 2;
    endpoints.interface[18] = 1;
    struct usb_redir_device_connect_header identity = {
        .speed = usb_redir_speed_full,
        .vendor_id = 0x046d,
        .product_id = 0xc534,
        .device_version_bcd = 0x2900};
    if (fixture->unifying)
    {
        interfaces.interface_count = 3;
        interfaces.interface[2] = 2;
        interfaces.interface_class[2] = 3;
        endpoints.type[19] = usb_redir_type_interrupt;
        endpoints.max_packet_size[19] = 32;
        endpoints.interval[19] = 2;
        endpoints.interface[19] = 2;
        identity.product_id = 0xc52b;
        device_descriptor[10] = 0x2b;
        configuration_descriptor[2] =
            sizeof(configuration_descriptor);
        configuration_descriptor[4] = 3;
    }
    if (fixture->report_keyboard)
    {
        interfaces.interface_subclass[0] = 0;
        interfaces.interface_protocol[0] = 0;
        configuration_descriptor[15] =
            configuration_descriptor[16] = 0;
        configuration_descriptor[25] =
            sizeof(key_descriptor);
    }
    fixture->connected = 1;
    usbredirparser_send_interface_info(fixture->parser,
                                       &interfaces);
    usbredirparser_send_ep_info(fixture->parser,
                                &endpoints);
    usbredirparser_send_device_connect(fixture->parser,
                                       &identity);
    fprintf(stderr, "Receiver connected\n");
}

static void hello (
    void *private, struct usb_redir_hello_header *header
)
{
    (void)header;
    fixture_t *fixture = private;
    fixture->hello = 1;
    fprintf(stderr, "QEMU USB redirection ready\n");
}

static void reset (
    void *private
)
{
    fixture_t *fixture = private;
    fixture->configuration = 0;
    fixture->receiving = 0;
    fixture->report_mode = 0;
    fixture->key_receiving = fixture->dj_receiving =
        fixture->dj_enabled = fixture->dj_query = 0;
}

static void configuration (
    void *private, uint64_t id
)
{
    fixture_t *fixture = private;
    struct usb_redir_configuration_status_header status = {
        .configuration = fixture->configuration};
    usbredirparser_send_configuration_status(
        fixture->parser, id, &status
    );
}

static void set_configuration (
    void *private,
    uint64_t id,
    struct usb_redir_set_configuration_header *header
)
{
    fixture_t *fixture = private;
    fixture->configuration = header->configuration;
    configuration(private, id);
}

static void start_interrupt (
    void *private,
    uint64_t id,
    struct usb_redir_start_interrupt_receiving_header
        *header
)
{
    fixture_t *fixture = private;
    struct usb_redir_interrupt_receiving_status_header
        status = {.endpoint = header->endpoint,
                  .status = usb_redir_inval};
    if (header->endpoint == KEYBOARD_ENDPOINT)
    {
        status.status = usb_redir_success;
        fixture->key_receiving = 1;
        fprintf(stderr, "Keyboard endpoint receiving\n");
    }
    if (header->endpoint == MOUSE_ENDPOINT &&
        fixture->report_mode)
    {
        status.status = usb_redir_success;
        fixture->receiving = 1;
        fprintf(stderr, "Mouse endpoint receiving\n");
    }
    if (header->endpoint == 0x83 && fixture->dj_enabled &&
        fixture->dj_query)
    {
        status.status = usb_redir_success;
        fixture->dj_receiving = 1;
    }
    usbredirparser_send_interrupt_receiving_status(
        fixture->parser, id, &status
    );
    if (header->endpoint == 0x83 && fixture->dj_receiving)
    {
        uint8_t keyboard[15] = {0x20, 1, 0x41, 0, 0, 0, 2};
        uint8_t mouse[15] = {0x20, 2, 0x41, 0, 0, 0, 4};
        packet(fixture, 0x83, keyboard, sizeof(keyboard));
        packet(fixture, 0x83, mouse, sizeof(mouse));
        fprintf(stderr, "DJ notifications sent\n");
    }
}

static void stop_interrupt (
    void *private,
    uint64_t id,
    struct usb_redir_stop_interrupt_receiving_header *header
)
{
    (void)id;
    (void)header;
    fixture_t *fixture = private;
    fixture->receiving = 0;
}

static void cancel (
    void *private, uint64_t id
)
{
    (void)private;
    (void)id;
}

static void control (
    void *private,
    uint64_t id,
    struct usb_redir_control_packet_header *header,
    uint8_t *data,
    int length
)
{
    (void)length;
    fixture_t *fixture = private;
    uint8_t *reply = NULL;
    unsigned size = 0;
    header->status = usb_redir_stall;
    if (header->request == 6 &&
        (header->requesttype & 0x80))
    {
        switch (header->value >> 8)
        {
        case 1:
            reply = device_descriptor;
            size = sizeof(device_descriptor);
            break;
        case 2:
            reply = configuration_descriptor;
            size = configuration_descriptor[2];
            break;
        case 0x22:
            if (header->index == 0 &&
                fixture->report_keyboard)
            {
                reply = key_descriptor;
                size = sizeof(key_descriptor);
            }
            if (header->index == 2 && fixture->unifying)
            {
                reply = dj_descriptor;
                size = sizeof(dj_descriptor);
            }
            if (header->index == 1)
            {
                reply = mouse_descriptor;
                size = sizeof(mouse_descriptor);
                fprintf(stderr,
                        "Mouse report descriptor read\n");
            }
            break;
        }
        if (reply)
        {
            header->status = usb_redir_success;
        }
    }
    if (header->requesttype == 0x21 && !header->index &&
        header->request == 0x0b && !header->value)
    {
        header->status = usb_redir_success;
    }
    if (header->requesttype == 0x21 && header->index == 1)
    {
        if (header->request == 0x0b && header->value == 1)
        {
            fixture->report_mode = 1;
            header->status = usb_redir_success;
            fprintf(stderr,
                    "Mouse report protocol selected\n");
        }
        if (header->request == 0x0a)
        {
            header->status = usb_redir_success;
        }
    }
    if (header->requesttype == 2 && header->request == 1 &&
        !header->value && header->index == MOUSE_ENDPOINT)
    {
        header->status = usb_redir_success;
        fprintf(stderr, "Mouse endpoint halt cleared\n");
    }
    if (fixture->unifying && header->requesttype == 0x21 &&
        header->index == 2 && header->request == 9 &&
        header->value == 0x0220 && length == 15 &&
        data[0] == 0x20 && data[1] == 0xFF)
    {
        if (data[2] == 0x80 && data[3] == 0x3F)
        {
            fixture->dj_enabled = 1;
            header->status = usb_redir_success;
        }
        if (data[2] == 0x81 && fixture->dj_enabled)
        {
            fixture->dj_query = 1;
            header->status = usb_redir_success;
        }
    }
    if (size > header->length)
    {
        size = header->length;
    }
    header->length = size;
    usbredirparser_send_control_packet(
        fixture->parser, id, header, reply, size
    );
    if (data)
    {
        usbredirparser_free_packet_data(fixture->parser,
                                        data);
    }
}

static void report (
    fixture_t *fixture,
    unsigned id,
    unsigned buttons,
    int x,
    int y,
    int wheel
)
{
    if (!fixture->receiving)
    {
        fprintf(stderr,
                "Report sent before mouse endpoint was "
                "enabled\n");
        exit(1);
    }
    unsigned axes = ((unsigned)x & 0xfff) |
                    (((unsigned)y & 0xfff) << 12);
    if (fixture->unifying)
    {
        uint8_t dj[15] = {0x20,
                          2,
                          id,
                          buttons,
                          buttons >> 8,
                          axes,
                          axes >> 8,
                          axes >> 16,
                          wheel,
                          0};
        packet(fixture, 0x83, dj, sizeof(dj));
    }
    else
    {
        uint8_t mouse[] = {id,
                           buttons,
                           buttons >> 8,
                           axes,
                           axes >> 8,
                           axes >> 16,
                           wheel,
                           0};
        packet(fixture,
               MOUSE_ENDPOINT,
               mouse,
               id == 2 ? sizeof(mouse) : 2);
    }
}

static void key (
    fixture_t *fixture, unsigned modifiers, unsigned usage
)
{
    if (!fixture->key_receiving)
    {
        exit(1);
    }
    if (fixture->unifying)
    {
        uint8_t dj[15] = {0x20, 1, 1, modifiers, usage};
        packet(fixture, 0x83, dj, sizeof(dj));
    }
    else if (fixture->report_keyboard)
    {
        uint8_t mod[] = {5, modifiers};
        uint8_t keys[] = {6,
                          usage >= 4 && usage <= 11
                              ? 1U << (usage - 4)
                              : 0};
        packet(
            fixture, KEYBOARD_ENDPOINT, mod, sizeof(mod)
        );
        packet(
            fixture, KEYBOARD_ENDPOINT, keys, sizeof(keys)
        );
    }
    else
    {
        uint8_t boot[8] = {modifiers, 0, usage};
        packet(
            fixture, KEYBOARD_ENDPOINT, boot, sizeof(boot)
        );
    }
}

static int command (
    fixture_t *fixture
)
{
    char line[80];
    unsigned id, buttons;
    int x, y, wheel;
    if (!fgets(line, sizeof(line), stdin))
    {
        return 0;
    }
    if (!strcmp(line, "attach\n") && fixture->hello &&
        !fixture->connected)
    {
        connect_receiver(fixture);
    }
    else if (!strcmp(line, "detach\n") &&
             fixture->connected)
    {
        fixture->connected = 0;
        reset(fixture);
        usbredirparser_send_device_disconnect(
            fixture->parser
        );
        fprintf(stderr, "Receiver disconnected\n");
    }
    else if (sscanf(line, "key %u %u", &id, &buttons) == 2)
    {
        key(fixture, id, buttons);
    }
    else if (!strcmp(line, "stall-pointer\n"))
    {
        struct usb_redir_interrupt_packet_header header = {
            .endpoint = MOUSE_ENDPOINT,
            .status = usb_redir_stall};
        usbredirparser_send_interrupt_packet(
            fixture->parser, 0, &header, NULL, 0
        );
    }
    else if (!strcmp(line, "short\n"))
    {
        uint8_t short_packet[] = {6};
        packet(fixture,
               KEYBOARD_ENDPOINT,
               short_packet,
               sizeof(short_packet));
    }
    else if (sscanf(line,
                    "%u %u %d %d %d",
                    &id,
                    &buttons,
                    &x,
                    &y,
                    &wheel) == 5)
    {
        report(fixture, id, buttons, x, y, wheel);
    }
    else
    {
        fprintf(stderr,
                "Unexpected fixture command: %s",
                line);
        exit(1);
    }
    return 1;
}

int main (
    int argc, char **argv
)
{
    if (argc != 4)
    {
        return 1;
    }
    setvbuf(stdin, NULL, _IONBF, 0);
    fixture_t fixture = {
        .in = open(argv[1], O_RDWR | O_NONBLOCK),
        .out = open(argv[2], O_RDWR | O_NONBLOCK),
        .parser = usbredirparser_create(),
        .unifying = !strcmp(argv[3], "unifying"),
        .report_keyboard =
            !strcmp(argv[3], "report-keyboard")};
    if (fixture.in < 0 || fixture.out < 0 ||
        !fixture.parser)
    {
        return 1;
    }
    struct usbredirparser *parser = fixture.parser;
    parser->priv = &fixture;
    parser->log_func = log_message;
    parser->read_func = read_peer;
    parser->write_func = write_peer;
    parser->hello_func = hello;
    parser->reset_func = reset;
    parser->get_configuration_func = configuration;
    parser->set_configuration_func = set_configuration;
    parser->start_interrupt_receiving_func =
        start_interrupt;
    parser->stop_interrupt_receiving_func = stop_interrupt;
    parser->cancel_data_packet_func = cancel;
    parser->control_packet_func = control;
    uint32_t caps[USB_REDIR_CAPS_SIZE] = {0};
    usbredirparser_caps_set_cap(
        caps, usb_redir_cap_connect_device_version
    );
    usbredirparser_caps_set_cap(
        caps, usb_redir_cap_ep_info_max_packet_size
    );
    usbredirparser_caps_set_cap(caps,
                                usb_redir_cap_64bits_ids);
    usbredirparser_caps_set_cap(
        caps, usb_redir_cap_32bits_bulk_length
    );
    usbredirparser_init(parser,
                        "Kernos C534 fixture",
                        caps,
                        USB_REDIR_CAPS_SIZE,
                        usbredirparser_fl_usb_host);
    struct pollfd fds[] = {
        {.fd = fixture.in, .events = POLLIN},
        {.fd = STDIN_FILENO, .events = POLLIN}};
    int result = 1;
    for (;;)
    {
        if (usbredirparser_do_write(parser) ||
            poll(fds, 2, -1) < 0)
        {
            break;
        }
        if ((fds[0].revents & POLLIN) &&
            usbredirparser_do_read(parser))
        {
            break;
        }
        if (fds[1].revents && !command(&fixture))
        {
            result = 0;
            break;
        }
    }
    usbredirparser_destroy(parser);
    close(fixture.in);
    close(fixture.out);
    return result;
}

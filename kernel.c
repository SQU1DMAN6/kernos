#include "include/framebuffer.h"
#include "include/idt.h"
#include "include/kedr.h"
#include "include/kernos8x16.h"
#include "include/memory.h"
#include "include/pic.h"
#include "include/serial.h"
#include "include/terminal.h"
#include "include/timer.h"
#include "include/vfs.h"
#include <stdint.h>

#define MULTIBOOT2_BOOTLOADER_MAGIC 0x36D76289
#define MB_TAG_END 0
#define MB_TAG_COMMAND_LINE 1
#define MB_TAG_FRAMEBUFFER 8
#define MB_FRAMEBUFFER_RGB 1

struct mb_tag
{
    uint32_t type;
    uint32_t size;
};

struct mb_framebuffer_tag
{
    struct mb_tag header;
    uint64_t address;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t type;
    uint16_t reserved;
    uint8_t red_position;
    uint8_t red_size;
    uint8_t green_position;
    uint8_t green_size;
    uint8_t blue_position;
    uint8_t blue_size;
} __attribute__((packed));

_Static_assert(sizeof(struct mb_framebuffer_tag) == 38,
               "Incorrect Multiboot2 RGB tag layout");

static void halt (void) __attribute__((noreturn));

static void halt (
    void
)
{
    __asm__ volatile("cli");
    for (;;)
    {
        __asm__ volatile("hlt");
    }
}

static void boot_error (
    const char *message
)
{
    serial_write_string("[ FATAL ] ");
    serial_write_string(message);
    serial_write_char('\n');
    halt();
}

static int kedr_requested (
    const struct mb_tag *tag
)
{
    static const char option[] = "kedr";
    if (tag->size < sizeof(*tag) + sizeof(option))
    {
        return 0;
    }

    const char *command_line = (const char *)(tag + 1);
    for (unsigned int i = 0; i < sizeof(option); i++)
    {
        if (command_line[i] != option[i])
        {
            return 0;
        }
    }

    return 1;
}

static void read_multiboot (
    uint32_t info, framebuffer_mode_t *mode, int *diagnostic
)
{
    if (!info || (info & 7) || info > UINT32_MAX - 7)
    {
        boot_error(
            "Invalid Multiboot2 information address"
        );
    }

    uint32_t size = *(const uint32_t *)(uintptr_t)info;
    if (size < 16 || (size & 7) || size > UINT32_MAX - info)
    {
        boot_error("Invalid Multiboot2 information size");
    }

    const struct mb_framebuffer_tag *fb = 0;
    uint32_t offset = 8;
    while (offset <= size - sizeof(struct mb_tag))
    {
        const struct mb_tag *tag =
            (const struct mb_tag *)(uintptr_t)(info +
                                               offset);
        if (tag->size < sizeof(*tag) ||
            tag->size > size - offset)
        {
            boot_error("Invalid Multiboot2 tag size");
        }

        if (tag->type == MB_TAG_END)
        {
            if (tag->size != sizeof(*tag) ||
                offset != size - sizeof(*tag))
            {
                boot_error("Invalid Multiboot2 end tag");
            }
            if (!fb)
            {
                boot_error("No Multiboot2 framebuffer tag");
            }

            *mode = (framebuffer_mode_t){
                .physical_address = fb->address,
                .width = fb->width,
                .height = fb->height,
                .pitch = fb->pitch,
                .bpp = fb->bpp,
                .red = {fb->red_position, fb->red_size},
                .green = {fb->green_position,
                          fb->green_size},
                .blue = {fb->blue_position, fb->blue_size},
            };
            return;
        }

        if (tag->type == MB_TAG_COMMAND_LINE)
        {
            *diagnostic = kedr_requested(tag);
        }
        else if (tag->type == MB_TAG_FRAMEBUFFER)
        {
            fb = (const struct mb_framebuffer_tag *)tag;
            if (tag->size < sizeof(*fb) ||
                fb->type != MB_FRAMEBUFFER_RGB)
            {
                boot_error("Multiboot2 framebuffer is not "
                           "direct RGB");
            }
        }

        // Both the total size and the current offset are
        // 8-byte aligned, so rounding cannot cross the end.
        offset += (tag->size + 7U) & ~7U;
    }

    boot_error("Missing Multiboot2 end tag");
}

static void log_framebuffer (
    const framebuffer_mode_t *mode
)
{
    serial_write_string("[ BOOT ] Framebuffer address ");
    serial_write_hex64(mode->physical_address);
    serial_write_string(", width ");
    serial_write_hex32(mode->width);
    serial_write_string(", height ");
    serial_write_hex32(mode->height);
    serial_write_string(", pitch ");
    serial_write_hex32(mode->pitch);
    serial_write_string(", bpp ");
    serial_write_hex32(mode->bpp);
    serial_write_char('\n');
}

void kmain (
    uint32_t magic, uint32_t mb_info
)
{
    serial_init();
    serial_write_string("[ BOOT ] Entered kmain\n");
    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC)
    {
        boot_error("Invalid Multiboot2 bootloader magic");
    }

    framebuffer_mode_t mode;
    int diagnostic = 0;
    read_multiboot(mb_info, &mode, &diagnostic);
    log_framebuffer(&mode);
    if (!framebuffer_init(&mode))
    {
        boot_error("Invalid or unmappable RGB framebuffer");
    }

    if (diagnostic)
    {
        kedr_run();
        serial_write_string(
            "[ BOOT ] KEDR red fill completed\n"
        );
        halt();
    }

    // Leave room for the prompt and one input character.
    if (mode.width < 4 * KERNOS_FONT_WIDTH ||
        mode.height < KERNOS_FONT_HEIGHT)
    {
        boot_error(
            "Framebuffer too small for the terminal"
        );
    }

    framebuffer_fill(0x000000);
    kprint("Booting Kernos...\n");
    render_terminal();
    serial_write_string(
        "[ BOOT ] First terminal frame drawn\n"
    );

    heap_init();
    kprint("[  OK  ] Heap initialisation successful\n");

    fs_init();
    kprint(
        "[  OK  ] File system initialisation successful\n"
    );

    idt_init();
    kprint("[  OK  ] IDT initialisation successful\n");

    timer_init();
    kprint("[  OK  ] Timer initialisation successful\n");

    pic_enable_timer_and_keyboard();
    kprint("[  OK  ] Timer and keyboard IRQs unmasked\n");
    kprintln();

    kprint("        Welcome to Kernos, v0, written by Quan "
           "Thai\n");
    kprint("        Type 'help' for information on "
           "available commands\n\n");

    shell_prompt();
    render_terminal();
    render_cursor();
    serial_write_string("[ BOOT ] Shell prompt drawn\n");
    __asm__ volatile("sti" ::: "memory");

    for (;;)
    {
        render_terminal();
        render_cursor();
        __asm__ volatile("hlt");
    }
}

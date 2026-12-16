#include "include/acpi.h"
#include "include/block.h"
#include "include/boot.h"
#include "include/clock.h"
#include "include/elf.h"
#include "include/elitebook_touchpad.h"
#include "include/exec_path.h"
#include "include/framebuffer.h"
#include "include/idt.h"
#include "include/keyboard.h"
#include "include/memory.h"
#include "include/paging.h"
#include "include/pci.h"
#include "include/pic.h"
#include "include/pmm.h"
#include "include/process.h"
#include "include/runtime.h"
#include "include/serial.h"
#include "include/shell.h"
#include "include/storage.h"
#include "include/terminal.h"
#include "include/timer.h"
#include "include/touchpad.h"
#include "include/version.h"
#include "include/vfs.h"
#include "include/xhci.h"

#define MB_FRAMEBUFFER_RGB 1
#define BOOT_INPUT_POLL_MS 1200

struct mb_framebuffer
{
    mb_tag_t header;
    uint64_t address;
    uint32_t pitch, width, height;
    uint8_t bpp, type;
    uint16_t reserved;
    framebuffer_channel_t red, green, blue;
} __attribute__((packed));

_Static_assert(sizeof(struct mb_framebuffer) == 38,
               "Multiboot2 RGB tag layout");

static _Noreturn void halt (
    void
)
{
    for (;;)
    {
        __asm__ volatile("cli; hlt" ::: "memory");
    }
}

static _Noreturn void boot_error (
    const char *message
)
{
    serial_write_string("[ FATAL ] ");
    serial_write_string(message);
    serial_write_char('\n');
    halt();
}

static framebuffer_mode_t boot_framebuffer (
    const boot_info_t *info
)
{
    const struct mb_framebuffer *fb =
        (const void *)boot_find(info, MB_FRAMEBUFFER);
    if (!fb || fb->header.size < sizeof(*fb) ||
        fb->type != MB_FRAMEBUFFER_RGB)
    {
        boot_error("No direct RGB framebuffer from GRUB");
    }

    return (framebuffer_mode_t){
        .physical_address = fb->address,
        .width = fb->width,
        .height = fb->height,
        .pitch = fb->pitch,
        .bpp = fb->bpp,
        .red = fb->red,
        .green = fb->green,
        .blue = fb->blue,
    };
}

static void log_cpu_mode (
    void
)
{
    uint32_t low, high;
    uint64_t cr3;
    uint16_t cs;
    __asm__ volatile("rdmsr"
                     : "=a"(low), "=d"(high)
                     : "c"(0xC0000080));
    __asm__ volatile("mov %%cr3, %0; mov %%cs, %1"
                     : "=r"(cr3), "=r"(cs));
    serial_write_string("[ BOOT ] x86_64 EFER ");
    serial_write_hex64(((uint64_t)high << 32) | low);
    serial_write_string(" CS ");
    serial_write_hex32(cs);
    serial_write_string(" CR3 ");
    serial_write_hex64(cr3);
    serial_write_char('\n');
}

static void poll_boot_input (
    void
)
{
    serial_write_string(
        "[ INPUT ] Polling devices before first prompt\n"
    );
    uint64_t start = clock_ms();
    while (clock_ms() - start < BOOT_INPUT_POLL_MS)
    {
        keyboard_poll_sources();
        __asm__ volatile("pause");
    }
    serial_write_string("[ INPUT ] Initial USB keyboards ");
    serial_write_hex32(xhci_keyboard_count());
    serial_write_char('\n');
}

void kmain (
    uint32_t magic, uint32_t mb_address
)
{
    idt_init();
    serial_init();
    paging_init();
    log_cpu_mode();

    boot_info_t boot;
    if (magic != MULTIBOOT2_MAGIC ||
        !boot_info_open(&boot, mb_address))
    {
        boot_error("Invalid Multiboot2 handover");
    }

    framebuffer_mode_t mode = boot_framebuffer(&boot);
    uint64_t size = framebuffer_size(&mode);

    if (!size)
    {
        boot_error("Invalid framebuffer mode");
    }
    if (!pmm_init(&boot, mode.physical_address, size))
    {
        boot_error(
            "Invalid or unavailable physical memory map"
        );
    }

    serial_write_string("[ BOOT ] Free physical pages ");
    serial_write_hex64(pmm_available_pages());
    serial_write_string("\n[ BOOT ] Framebuffer ");
    serial_write_hex64(mode.physical_address);
    serial_write_string(" size ");
    serial_write_hex32(mode.width);
    serial_write_char('x');
    serial_write_hex32(mode.height);
    serial_write_string(" bpp ");
    serial_write_hex32(mode.bpp);
    serial_write_string(" pitch ");
    serial_write_hex32(mode.pitch);
    serial_write_char('\n');

    if (!framebuffer_init(&mode))
    {
        boot_error("Unmappable framebuffer");
    }

    if (!terminal_init())
    {
        boot_error(
            "Framebuffer too small for the terminal"
        );
    }

    kprint("Booting Kernos " KERNOS_VERSION
           " in x86_64 long mode\n");
    render_terminal();
    serial_write_string(
        "[ BOOT ] First terminal frame drawn\n"
    );

    if (boot_has_option(&boot, "fault-test"))
    {
        // Exercise a real page fault while the diagnostic
        // console is live.
        __asm__ volatile("movq (%%rax), %%rax"
                         :
                         : "a"(0)
                         : "memory");
    }

    if (!heap_init())
    {
        boot_error("Could not reserve the kernel heap");
    }

    if (vfs_init() < 0)
    {
        boot_error("Could not mount RAM filesystem");
    }
    kprint("[  OK  ] Physical memory, heap and RAM file "
           "system\n");

    acpi_init(&boot);
    clock_init();
    pci_init();
    elitebook_touchpad_capture();
    ahci_init();
    nvme_init();
    storage_init();
    serial_write_string("[ BOOT ] PCI ");
    serial_write_string(pci_access_method());
    serial_write_string(" functions ");
    serial_write_hex32(pci_discovered_count());
    serial_write_char('\n');
    kprint("[  OK  ] PCI functions discovered: ");
    kprint_uint(pci_discovered_count());
    kprintln();

    pic_remap_and_mask();
    irq_set_handler(0, timer_handler_main);
    timer_start();
    int firmware_keyboard = acpi_has_legacy_keyboard();
    int force_keyboard_poll =
        boot_has_option(&boot, "i8042-probe");
    // Some firmware omits i8042 even though the ports
    // respond.
    int keyboard = keyboard_init();
    int poll_keyboard = keyboard && (!firmware_keyboard ||
                                     force_keyboard_poll);
    if (keyboard)
    {
        irq_set_handler(1, keyboard_irq);
        pic_unmask(1);
        if (ps2_pointer_init())
        {
            irq_set_handler(12, keyboard_irq);
            pic_unmask(12);
            serial_write_string(
                "[ INPUT ] PS/2 pointer ready\n"
            );
        }
    }
    if (!firmware_keyboard)
    {
        serial_write_string(
            "[ BOOT ] ACPI reports no i8042 controller\n"
        );
    }
    if (force_keyboard_poll)
    {
        serial_write_string(
            "[ BOOT ] i8042 diagnostic probe requested\n"
        );
    }
    serial_write_string(
        keyboard ? "[ BOOT ] i8042 input enabled\n"
                 : "[ BOOT ] i8042 input unavailable\n"
    );
    if (poll_keyboard)
    {
        serial_write_string(
            "[ BOOT ] i8042 polling enabled\n"
        );
    }

    unsigned usb_hosts = xhci_init();
    touchpad_init(&boot);
    keyboard_set_polling(poll_keyboard, usb_hosts);
    if (boot_has_option(&boot, "runtime"))
    {
        int status = runtime_import(&boot);
        if (!status)
        {
            kprint(
                "[  OK  ] Runtime files verified in RAM:/\n"
            );
            serial_write_string(
                "[ RUNTIME ] RAM files verified\n"
            );
            exec_mount_path(VFS_RAM);
        }
        else
        {
            kprint("[ WARN ] Runtime import failed. ");
            kprint(sys_error(status));
            kprintln();
            serial_write_string(
                "[ RUNTIME ] Import failed status "
            );
            serial_write_hex32(status);
            serial_write_char('\n');
        }
    }
    int root_status = storage_boot_root(&boot);
    if (root_status)
    {
        const char *message =
            root_status > 0
                ? "Persistent root available at X:/"
                : sys_error(root_status);
        serial_write_string("[ ROOT ] ");
        serial_write_string(message);
        serial_write_char('\n');
        kprint(root_status > 0
                   ? "[  OK  ] "
                   : "[ WARN ] Persistent root: ");
        kprint(message);
        kprintln();
    }
    terminal_expand_history();
    if (root_status > 0)
    {
        fs_info_t config;
        if (!vfs_stat("X:/config/system/storage.conf",
                      &config))
        {
            elf_run_storage_startup();
        }
    }
    if (poll_keyboard)
    {
        kprint("[  OK  ] PS/2 keyboard enabled\n");
    }
    else if (keyboard)
    {
        kprint(
            "[  OK  ] Timer and PS/2 keyboard enabled\n"
        );
    }
    else if (usb_hosts)
    {
        kprint("[ INFO ] PS/2 unavailable; scanning for "
               "USB keyboards\n");
    }
    else
    {
        kprint("[ INFO ] No usable PS/2 or USB keyboard "
               "controller\n");
    }
    kprint("\nWelcome to Kernos " KERNOS_VERSION
           ", written by Quan Thai\n"
           "Type 'help' for info on commands.\n\n");
    int input_diagnostic =
        boot_has_option(&boot, "input-diag");
    // Initialise USB input before exposing the first
    // prompt on a machine that depends on USB. Use the
    // same pre-interrupt polling as the diagnostic boot.
    if (input_diagnostic || (usb_hosts && !keyboard))
    {
        poll_boot_input();
    }
    if (input_diagnostic)
    {
        kprint("[ INPUT ] xHCI controllers started: ");
        kprint_uint(usb_hosts);
        kprint(", active keyboards: ");
        kprint_uint(xhci_keyboard_count());
        kprint("\n[ INPUT ] I2C touchpad: ");
        kprint(touchpad_stats().status);
        kprintln();
    }
    shell_prompt();
    render_terminal();
    serial_write_string("[ BOOT ] Shell prompt drawn\n");

    __asm__ volatile("sti" ::: "memory");
    for (;;)
    {
        storage_poll();
        int dispatched = process_pump();
        int polling = keyboard_poll_sources();
        keyboard_process();
        uint64_t tick = timer_ticks;
        render_terminal();

        // Close the gap where IRQ1 could enqueue input just
        // before halt.
        __asm__ volatile("cli" ::: "memory");
        if (timer_preemptive() && !dispatched && !polling &&
            !keyboard_pending() && timer_ticks == tick)
        {
            __asm__ volatile("sti; hlt" ::: "memory");
        }
        else
        {
            __asm__ volatile("sti; pause" ::: "memory");
        }
    }
}

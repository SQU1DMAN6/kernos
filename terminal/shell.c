#include "../include/shell.h"
#include "../include/keyboard.h"
#include "../include/memory.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/power.h"
#include "../include/selftest.h"
#include "../include/string.h"
#include "../include/terminal.h"
#include "../include/vfs.h"
#include "../include/xhci.h"

static char command_history[COMMAND_HISTORY_SIZE]
                           [INPUT_BUFFER_SIZE];
static uint64_t history_count, history_index;

static int parse_arguments (
    char *input, char *argv[]
)
{
    int argc = 0;
    int i = 0;

    while (input[i])
    {
        while (input[i] == ' ')
        {
            i++;
        }

        if (!input[i])
        {
            break;
        }

        argv[argc++] = &input[i];

        while (input[i] && input[i] != ' ')
        {
            i++;
        }

        if (input[i])
        {
            input[i] = 0;
            i++;
        }

        if (argc >= MAX_ARGUMENTS)
        {
            break;
        }
    }

    return argc;
}

static void join_arguments (
    char *dest,
    unsigned int max_len,
    char *argv[],
    int start,
    int argc
)
{
    int pos = 0;

    for (int i = start; i < argc; i++)
    {
        int j = 0;

        while (argv[i][j])
        {
            if (pos >= (int)(max_len - 1))
            {
                dest[pos] = 0;
                return;
            }

            dest[pos++] = argv[i][j++];
        }

        if (i != argc - 1)
        {
            if (pos >= (int)(max_len - 1))
            {
                dest[pos] = 0;
                return;
            }

            dest[pos++] = ' ';
        }
    }

    dest[pos] = 0;
}

static void list_pci (
    const char *offset
)
{
    size_t start = 0;
    if (offset)
    {
        for (; *offset; offset++)
        {
            if (*offset < '0' || *offset > '9' ||
                start > pci_device_count())
            {
                kprint("Usage: pci [start index]\n");
                return;
            }
            start = start * 10 + (*offset - '0');
        }
    }

    kprint("PCI via ");
    kprint(pci_access_method());
    kprint(", functions: ");
    kprint_uint(pci_discovered_count());
    kprintln();
    size_t i = start;
    for (; i < start + 12 && i < pci_device_count(); i++)
    {
        const pci_device_t *device = pci_device_at(i);
        kprint_hex(device->segment, 4);
        term_put_char(':');
        kprint_hex(device->bus, 2);
        term_put_char(':');
        kprint_hex(device->slot, 2);
        term_put_char('.');
        kprint_hex(device->function, 1);
        term_put_char(' ');
        kprint_hex(device->vendor, 4);
        term_put_char(':');
        kprint_hex(device->device, 4);
        term_put_char(' ');
        kprint(pci_device_class(device));
        kprint(" (");
        kprint_hex(device->class_code, 2);
        kprint_hex(device->subclass, 2);
        kprint_hex(device->interface, 2);
        kprint(")\n");
    }
    if (i < pci_device_count())
    {
        kprint("More devices: pci ");
        kprint_uint(i);
        kprintln();
    }
    if (pci_discovered_count() > pci_device_count())
        kprint("PCI inventory is full.\n");
}

static void print_input_stats (
    void
)
{
    keyboard_stats_t input = keyboard_stats();
    kprint("Keyboard bytes processed: ");
    kprint_uint(input.processed);
    kprint("\nKeyboard bytes dropped: ");
    kprint_uint(input.dropped);
    kprint("\nQueue delay in TSC cycles, mean: ");
    kprint_uint(input.processed
                    ? input.total_cycles / input.processed
                    : 0);
    kprint(", maximum: ");
    kprint_uint(input.longest_cycles);
    kprint("\nUSB keyboards: ");
    kprint_uint(xhci_keyboard_count());
    kprint(", USB reports: ");
    kprint_uint(xhci_keyboard_reports());
    kprint("\nGlyphs drawn: ");
    kprint_uint(terminal_rendered_cells());
    kprintln();
}

void execute_command (
    void
)
{
    input_buffer[input_length] = 0;
    terminal_submit_input();

    if (input_length > 0)
    {
        strcpy(command_history[history_count %
                               COMMAND_HISTORY_SIZE],
               input_buffer);

        history_count++;
        history_index = history_count;
    }

    kprintln();

    char *argv[MAX_ARGUMENTS];

    int argc = parse_arguments(input_buffer, argv);

    if (argc == 0)
        goto next_prompt;

    if (strcmp(argv[0], "help"))
    {
        kprint("Builtin commands:\n");
        kprint("    help:   Show available commands\n");
        kprint("    clear:  Clear the terminal\n");
        kprint("    echo:   Print out text\n");
        kprint("    reboot: Reboot the system\n");
        kprint("    ls:     List files\n");
        kprint("    new:    Create file\n");
        kprint(
            "    write:  Write text contents to a file\n"
        );
        kprint("    cat:    Read file\n");
        kprint("    mkd:    Make directory\n");
        kprint("    rm:     Remove file or directory\n");
        kprint("    mv:     Move or rename\n");
        kprint("    cp:     Copy file\n");
        kprint("    memi:   Heap and physical memory "
               "information\n");
        kprint("    pci:    List PCI functions\n");
        kprint("    input:  Show keyboard and rendering "
               "counters\n");
        kprint("    selftest: Check interrupts, paging and "
               "allocation\n");
    }
    else if (strcmp(argv[0], "clear"))
    {
        clear_screen();
    }
    else if (strcmp(argv[0], "reboot"))
    {
        kprint("Rebooting...\n");
        reboot();
    }
    else if (strcmp(argv[0], "ls"))
    {
        if (argc > 2)
        {
            kprint("Usage: ls <dir>\n");
        }
        else if (argc == 1)
        {
            fs_list();
        }
        else if (argc == 2)
        {
            fs_list_path(argv[1]);
        }
    }
    // These are temporary hard-coded tests. Until argument
    // parsing is a thing, just keep it this way for now.
    else if (strcmp(argv[0], "new"))
    {
        if (argc < 2)
        {
            kprint("Usage: new <name>\n");
        }
        else if (fs_create(argv[1]))
        {
            kprint("[  OK  ] NEW ");
            kprint(argv[1]);
            kprintln();
        }
    }
    else if (strcmp(argv[0], "mkd"))
    {
        if (argc < 2)
        {
            kprint("Usage: mkd <name>\n");
        }
        else if (fs_mkdir(argv[1]))
        {
            kprint("[  OK  ] MKD ");
            kprint(argv[1]);
            kprintln();
        }
        else
        {
            kprint("[FAILED] MKD ");
            kprint(argv[1]);
            kprintln();
        }
    }
    else if (strcmp(argv[0], "write"))
    {
        if (argc < 3)
        {
            kprint("Usage: write <name> <content>\n");
        }
        else
        {
            char *content =
                (char *)kmalloc(INPUT_BUFFER_SIZE);

            if (!content)
            {
                kprint("Out of heap memory\n");
                goto next_prompt;
            }

            join_arguments(
                content, INPUT_BUFFER_SIZE, argv, 2, argc
            );

            if (fs_write(argv[1], content))
            {
                kprint("[  OK  ] WRITE ");
                kprint(argv[1]);
                kprintln();
            }

            kfree(content);
        }
    }
    else if (strcmp(argv[0], "rm"))
    {
        if (argc < 2)
        {
            kprint("Usage: rm <path>\n");
        }
        else
        {
            for (int i = 1; i < argc; i++)
            {
                if (fs_remove(argv[i]))
                {
                    kprint("[  OK  ] RM ");
                    kprint(argv[i]);
                    kprintln();
                }
                else
                {
                    kprint("[FAILED] RM ");
                    kprint(argv[i]);
                    kprintln();
                }
            }
        }
    }
    else if (strcmp(argv[0], "mv"))
    {
        if (argc != 3)
        {
            kprint("Usage: mv <src> <dst>\n");
        }
        else
        {
            if (fs_move(argv[1], argv[2]))
            {
                kprint("[  OK  ] MV ");
                kprint(argv[1]);
                kprint(" -> ");
                kprint(argv[2]);
                kprintln();
            }
            else
            {
                kprint("[FAILED] MV ");
                kprint(argv[1]);
                kprint(" -> ");
                kprint(argv[2]);
                kprintln();
            }
        }
    }
    else if (strcmp(argv[0], "cp"))
    {
        if (argc != 3)
        {
            kprint("Usage: cp <src> <dst>\n");
        }
        else
        {
            if (fs_copy(argv[1], argv[2]))
            {
                kprint("[  OK  ] CP ");
                kprint(argv[1]);
                kprint(" -> ");
                kprint(argv[2]);
                kprintln();
            }
            else
            {
                kprint("[FAILED] CP ");
                kprint(argv[1]);
                kprint(" -> ");
                kprint(argv[2]);
                kprintln();
            }
        }
    }
    else if (strcmp(argv[0], "memi"))
    {
        if (argc != 2 && argc != 1)
        {
            kprint(
                "Usage: memi -total|-used|-free|-frames\n"
            );
        }
        else if (argc == 1)
        {
            kprint("Total: ");
            kprint_uint(heap_total());
            kprint("\nUsed: ");
            kprint_uint(heap_used());
            kprint("\nFree: ");
            kprint_uint(heap_free());
            kprintln();
        }
        else if (strcmp(argv[1], "-total"))
        {
            kprint_uint(heap_total());
            kprintln();
        }
        else if (strcmp(argv[1], "-used"))
        {
            kprint_uint(heap_used());
            kprintln();
        }
        else if (strcmp(argv[1], "-free"))
        {
            kprint_uint(heap_free());
            kprintln();
        }
        else if (strcmp(argv[1], "-frames"))
        {
            kprint("Free physical pages: ");
            kprint_uint(pmm_available_pages());
            kprintln();
        }
        else
        {
            kprint("Unknown flag: ");
            kprint(argv[1]);
            kprintln();
        }
    }
    else if (strcmp(argv[0], "pci"))
    {
        if (argc <= 2)
            list_pci(argc == 2 ? argv[1] : 0);
        else
            kprint("Usage: pci [start index]\n");
    }
    else if (strcmp(argv[0], "input"))
    {
        print_input_stats();
    }
    else if (strcmp(argv[0], "selftest"))
    {
        kprint(kernel_selftest()
                   ? "Kernel self-test passed\n"
                   : "Kernel self-test failed\n");
    }
    else if (strcmp(argv[0], "echo"))
    {
        for (int i = 1; i < argc; i++)
        {
            kprint(argv[i]);

            if (i != argc - 1)
            {
                kprint(" ");
            }
        }

        kprintln();
    }
    else if (strcmp(argv[0], "cat"))
    {
        if (argc != 2)
        {
            kprint("Usage: cat <path>\n");
        }
        else
        {
            char *data = fs_read(argv[1]);

            if (data)
            {
                kprint(data);
                kprintln();
            }
        }
    }
    else if (input_length != 0)
    {
        kprint("Unknown command: ");
        kprint(argv[0]);
        kprintln();
    }

next_prompt:
    input_buffer[0] = 0;
    input_length = 0;
    input_cursor = 0;
    shell_prompt();
}

int shell_history_move (
    int direction
)
{
    uint64_t oldest =
        history_count > COMMAND_HISTORY_SIZE
            ? history_count - COMMAND_HISTORY_SIZE
            : 0;
    if (direction < 0 && history_index > oldest)
        history_index--;
    else if (direction > 0 && history_index < history_count)
        history_index++;
    else
        return 0;

    if (history_index == history_count)
        input_buffer[0] = 0;
    else
        strcpy(input_buffer,
               command_history[history_index %
                               COMMAND_HISTORY_SIZE]);
    input_length = strlen(input_buffer);
    input_cursor = input_length;
    return 1;
}

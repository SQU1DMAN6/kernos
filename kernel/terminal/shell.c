#include "../include/shell.h"
#include "../include/exec_path.h"
#include "../include/file_display.h"
#include "../include/file_ops.h"
#include "../include/keyboard.h"
#include "../include/memory.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/power.h"
#include "../include/process.h"
#include "../include/selftest.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/system.h"
#include "../include/terminal.h"
#include "../include/touchpad.h"
#include "../include/xhci.h"

static char command_history[COMMAND_HISTORY_SIZE]
                           [INPUT_BUFFER_SIZE];
static uint64_t history_count, history_index;

// Expansion can be larger than the editable input line.
static char expanded_input[8192];

static size_t path_reference (
    const char *text
)
{
    if (strncmp(text, "{PATH}", 6))
    {
        return 6;
    }
    if (strncmp(text, "PATH", 4))
    {
        char next = text[4];
        if (!((next >= 'a' && next <= 'z') ||
              (next >= 'A' && next <= 'Z') ||
              (next >= '0' && next <= '9') || next == '_'))
        {
            return 4;
        }
    }
    return 0;
}

static int parse_arguments (
    const char *in, char *args[]
)
{
    int count = 0;
    char *out = expanded_input;
    const char *limit =
        expanded_input + sizeof(expanded_input);
    while (*in)
    {
        while (*in == ' ' || *in == '\t')
        {
            in++;
        }
        if (!*in)
        {
            break;
        }
        if (count == MAX_ARGUMENTS)
        {
            return K_INVALID;
        }
        args[count++] = out;
        char quote = 0;
        while (*in &&
               (quote || (*in != ' ' && *in != '\t')))
        {
            char c = *in++;
            if (c == quote)
            {
                quote = 0;
                continue;
            }
            if (!quote && (c == '"' || c == '\''))
            {
                quote = c;
                continue;
            }
            if (c == '\\' &&
                (!quote || (quote == '"' &&
                            (*in == '"' || *in == '\\' ||
                             *in == '$'))))
            {
                if (!*in)
                {
                    return K_INVALID;
                }
                c = *in++;
            }
            else if (c == '$' && quote != '\'')
            {
                size_t reference = path_reference(in);
                if (reference)
                {
                    const char *value = exec_path_value();
                    size_t length = strlen(value);
                    if (length >= (size_t)(limit - out))
                    {
                        return K_RANGE;
                    }
                    memcpy(out, value, length);
                    out += length;
                    in += reference;
                    continue;
                }
            }
            if (out == limit)
            {
                return K_RANGE;
            }
            *out++ = c;
        }
        if (quote)
        {
            return K_INVALID;
        }
        if (out == limit)
        {
            return K_RANGE;
        }
        *out++ = 0;
    }
    return count;
}

static void report (
    int status
)
{
    if (status < 0)
    {
        kprint(sys_error(status));
        kprintln();
    }
}

static int list (
    const char *path
)
{
    uint64_t cookie = 0;
    fs_info_t entry;
    int status;
    while ((status = sys_readdir(path, &cookie, &entry)) >
           0)
    {
        kprint(entry.type == FS_DIRECTORY ? "[D] "
                                          : "[*] ");
        kprint(entry.name);
        kprintln();
    }
    return status;
}

static int write_text (
    const char *path,
    unsigned flags,
    char *args[],
    int count
)
{
    char text[INPUT_BUFFER_SIZE];
    size_t length = 0;
    for (int i = 0; i < count; i++)
    {
        size_t size = strlen(args[i]);
        if (size + (i != 0) > sizeof(text) - length)
        {
            return K_RANGE;
        }
        if (i)
        {
            text[length++] = ' ';
        }
        memcpy(text + length, args[i], size);
        length += size;
    }
    int fd = sys_open(path, VFS_WRITE | VFS_CREATE | flags);
    if (fd < 0)
        return fd;
    int64_t written = sys_write(fd, text, length);
    int status = sys_close(fd);
    return written < 0                  ? written
           : written != (int64_t)length ? K_IO
                                        : status;
}

static int file_command (
    int argc, char *argv[]
)
{
    int status = K_INVALID;
    file_issue_t issue = {0};
    if (strcmp(argv[0], "rm"))
    {
        if (argc == 2)
            status = file_remove(argv[1], 0, &issue);
        else if (argc == 3 && strcmp(argv[1], "-r"))
            status = file_remove(argv[2], 1, &issue);
    }
    else if (strcmp(argv[0], "cp"))
    {
        if (argc == 3)
            status = file_copy(argv[1], argv[2], 0, &issue);
        else if (argc == 4 && strcmp(argv[1], "-r"))
            status = file_copy(argv[2], argv[3], 1, &issue);
    }
    else if (argc == 3)
        status = file_move(argv[1], argv[2], &issue);
    if (issue.path[0])
    {
        kprint(issue.path);
        kprintln();
    }
    return status;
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
        kprint(":");
        kprint_hex(device->bus, 2);
        kprint(":");
        kprint_hex(device->slot, 2);
        kprint(".");
        kprint_hex(device->function, 1);
        kprint(" ");
        kprint_hex(device->vendor, 4);
        kprint(":");
        kprint_hex(device->device, 4);
        kprint(" ");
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
    xhci_pointer_stats_t pointer = xhci_pointer_stats();
    kprint("\nUSB pointer transfers: ");
    kprint_uint(pointer.transfers);
    kprint(", decoded: ");
    kprint_uint(pointer.decoded);
    kprint(", resets: ");
    kprint_uint(pointer.resets);
    kprint("\nUSB pointer motion: ");
    kprint_uint(pointer.motion);
    kprint(", held-button reports: ");
    kprint_uint(pointer.buttons);
    touchpad_stats_t touchpad = touchpad_stats();
    kprint("\nI2C touchpad: ");
    kprint(touchpad.status);
    kprint("\nI2C reports: ");
    kprint_uint(touchpad.reports);
    kprint(", ignored: ");
    kprint_uint(touchpad.ignored);
    kprint(", errors: ");
    kprint_uint(touchpad.errors);
    kprint(", resets: ");
    kprint_uint(touchpad.resets);
    kprint("\nGlyphs drawn: ");
    kprint_uint(terminal_rendered_cells());
    kprintln();
}

static void print_memory (
    const char *flag
)
{
    uint64_t total = pmm_total_pages() * PAGE_SIZE;
    uint64_t free = pmm_available_pages() * PAGE_SIZE;
    if (!flag)
    {
        kprint("Managed RAM bytes: ");
        kprint_uint(total);
        kprint("\nUsed RAM bytes: ");
        kprint_uint(total - free);
        kprint("\nFree RAM bytes: ");
        kprint_uint(free);
    }
    else if (strcmp(flag, "-total"))
    {
        kprint_uint(total);
    }
    else if (strcmp(flag, "-used"))
    {
        kprint_uint(total - free);
    }
    else if (strcmp(flag, "-free"))
    {
        kprint_uint(free);
    }
    else if (strcmp(flag, "-frames"))
    {
        kprint("Free physical pages: ");
        kprint_uint(pmm_available_pages());
    }
    else if (strcmp(flag, "-heap"))
    {
        kprint("Kernel heap bytes, total: ");
        kprint_uint(heap_total());
        kprint(", free: ");
        kprint_uint(heap_free());
    }
    else
    {
        kprint(
            "Usage: memi -total|-used|-free|-frames|-heap"
        );
    }
    kprintln();
}

static void print_guid (
    const uint8_t *guid
)
{
    static const unsigned order[] = {3,
                                     2,
                                     1,
                                     0,
                                     5,
                                     4,
                                     7,
                                     6,
                                     8,
                                     9,
                                     10,
                                     11,
                                     12,
                                     13,
                                     14,
                                     15};
    for (unsigned i = 0; i < 16; i++)
    {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            kprint("-");
        kprint_hex(guid[order[i]], 2);
    }
}

static int list_disks (
    void
)
{
    storage_info_t info;
    size_t i = 0;
    int status;
    while ((status = sys_disk_list(i++, &info)) > 0)
    {
        if (info.kind == STORAGE_DISK)
        {
            kprint(info.transport == BLOCK_NVME ? "NVME"
                                                : "SATA");
            kprint_uint(info.disk);
            kprint(" ");
            kprint(info.model);
            kprint("  ");
            kprint_uint(info.sectors * info.sector_size /
                        (1024 * 1024));
            kprint(" MiB  ");
            kprint(info.table_status == 0 ? "GPT"
                   : info.table_status == K_UNSUPPORTED
                       ? "Unsupported partition table"
                       : sys_error(info.table_status));
            if (info.transport == BLOCK_NVME)
            {
                kprint("  NSID ");
                kprint_uint(info.namespace_id);
            }
            kprintln();
            continue;
        }
        kprint_uint(info.number);
        kprint(info.transport == BLOCK_NVME ? "  NVME"
                                            : "  SATA");
        kprint_uint(info.disk);
        kprint("  ");
        kprint(info.filesystem == STORAGE_FAT32
                   ? "FAT32"
                   : "Unsupported");
        kprint("  ");
        kprint_uint(info.sectors * info.sector_size /
                    (1024 * 1024));
        kprint(" MiB  ");
        kprint(info.mode == STORAGE_RO   ? "Mounted RO"
               : info.mode == STORAGE_RW ? "Mounted RW"
                                         : "Unmounted");
        kprint(info.writable ? " (RW available)\n"
                             : " (RO)\n");
        kprint("    GUID ");
        print_guid(info.guid);
        kprint("\n    Type ");
        print_guid(info.type_guid);
        kprintln();
        kprint("    LBA ");
        kprint_uint(info.start_lba);
        kprint("-");
        kprint_uint(info.end_lba);
        kprint("  sector ");
        kprint_uint(info.sector_size);
        kprint(" bytes\n");
    }
    if (i == 1 && !status)
        kprint("No storage devices found\n");
    return status;
}

static int partition_number (
    const char *text, unsigned *number
)
{
    uint64_t n = 0;
    if (!*text)
        return K_PARTITION;
    while (*text)
    {
        if (*text < '0' || *text > '9')
            return K_PARTITION;
        n = n * 10 + (*text++ - '0');
        if (n >= VFS_RAM)
            return K_PARTITION;
    }
    *number = n;
    return 0;
}

static int change_mount (
    int unmount, int argc, char *argv[]
)
{
    int writable = 0;
    const char *target = argc == 2 ? argv[1] : 0;
    if (!unmount && argc == 3 &&
        (strcmp(argv[1], "-rw") || strcmp(argv[1], "-ro")))
    {
        writable = strcmp(argv[1], "-rw");
        target = argv[2];
    }
    if (!target)
        return K_INVALID;
    if (unmount && strcmp(target, "RAM"))
        return K_READONLY;
    unsigned number;
    int status = partition_number(target, &number);
    if (status < 0)
        return status;
    status = unmount ? sys_umount(number)
                     : sys_mount(number, writable);
    if (!status)
    {
        kprint(unmount ? "Unmounted " : "Mounted ");
        kprint_uint(number);
        kprint(unmount    ? ":/\n"
               : writable ? ":/ read/write\n"
                          : ":/ read-only\n");
    }
    if (!status && !unmount)
    {
        exec_mount_path(number);
    }
    return status;
}

static int run (
    int argc, char *argv[]
)
{
    const char *cmd = argv[0];
    if (strcmp(cmd, "setfont"))
    {
        if (argc == 2 && strcmp(argv[1], "kernos8x16"))
            return sys_terminal_set_font(
                TERMINAL_FONT_8X16
            );
        if (argc == 2 && strcmp(argv[1], "kernos16x32"))
            return sys_terminal_set_font(
                TERMINAL_FONT_16X32
            );
        kprint("Usage: setfont kernos8x16|kernos16x32\n");
        return 0;
    }
    if (strcmp(cmd, "mount") || strcmp(cmd, "umount"))
        return change_mount(strcmp(cmd, "umount"),
                            argc,
                            argv);
    if (strcmp(cmd, "run"))
    {
        return argc >= 2
                   ? exec_command(argc - 1, argv + 1, 1)
                   : K_INVALID;
    }
    if (strcmp(cmd, "setpath"))
    {
        return argc == 2 ? exec_set_path(argv[1])
                         : K_INVALID;
    }
    if (strcmp(cmd, "lsdisk") && argc == 1)
        return list_disks();
    if (strcmp(cmd, "ls") && argc <= 2)
        return list(argc == 2 ? argv[1] : ".");
    if (strcmp(cmd, "cd") && argc == 2)
        return sys_chdir(argv[1]);
    if (strcmp(cmd, "pwd") && argc == 1)
    {
        char path[FS_MAX_PATH];
        int status = sys_pwd(path, sizeof(path));
        if (!status)
        {
            kprint(path);
            kprintln();
        }
        return status;
    }
    if ((strcmp(cmd, "new") || strcmp(cmd, "create")) &&
        argc == 2)
        return sys_create(argv[1]);
    if ((strcmp(cmd, "mkd") || strcmp(cmd, "mkdir")) &&
        argc == 2)
        return sys_mkdir(argv[1]);
    if (strcmp(cmd, "rmdir") && argc == 2)
        return sys_rmdir(argv[1]);
    if (strcmp(cmd, "rm") || strcmp(cmd, "cp") ||
        strcmp(cmd, "mv"))
        return file_command(argc, argv);
    if (strcmp(cmd, "delete") && argc == 2)
        return sys_delete(argv[1]);
    if (strcmp(cmd, "rename") && argc == 3)
        return sys_rename(argv[1], argv[2]);
    if (strcmp(cmd, "stat") && argc == 2)
    {
        fs_info_t entry;
        int status = sys_stat(argv[1], &entry);
        if (!status)
        {
            kprint(entry.type == FS_DIRECTORY ? "Directory"
                                              : "File");
            kprint("  ");
            kprint_uint(entry.size);
            kprint(entry.readonly ? " bytes  Read-only\n"
                                  : " bytes  Read/write\n");
        }
        return status;
    }
    if ((strcmp(cmd, "write") || strcmp(cmd, "append")) &&
        argc >= 3)
        return write_text(argv[1],
                          strcmp(cmd, "append")
                              ? VFS_APPEND
                              : VFS_TRUNCATE,
                          argv + 2,
                          argc - 2);
    if (strcmp(cmd, "cat") && argc == 2)
        return file_cat(argv[1]);
    if (strcmp(cmd, "bd") || strcmp(cmd, "xxd"))
    {
        return file_dump(argc, argv);
    }
    if (strcmp(cmd, "echo"))
    {
        for (int i = 1; i < argc; i++)
        {
            if (i > 1)
                kprint(" ");
            kprint(argv[i]);
        }
        kprintln();
        return 0;
    }
    if (strcmp(cmd, "poweroff") && argc == 1)
    {
        poweroff();
        return 0;
    }
    if (strcmp(cmd, "reboot") && argc == 1)
    {
        int status = sys_sync();
        if (status < 0)
            return status;
        reboot();
        return 0;
    }
    if (strcmp(cmd, "clear") && argc == 1)
        sys_terminal_clear();
    else if (strcmp(cmd, "memi") && argc <= 2)
        print_memory(argc == 2 ? argv[1] : 0);
    else if (strcmp(cmd, "pci") && argc <= 2)
        list_pci(argc == 2 ? argv[1] : 0);
    else if (strcmp(cmd, "input") && argc == 1)
        print_input_stats();
    else if (strcmp(cmd, "usertest") && argc == 1)
    {
        if (!vm_nx_supported())
        {
            return K_UNSUPPORTED;
        }
        kprint(process_selftest()
                   ? "Userspace protection tests passed\n"
                   : "Userspace protection tests failed\n");
    }
    else if (strcmp(cmd, "selftest") && argc == 1)
        kprint(kernel_selftest()
                   ? "Kernel self-test passed\n"
                   : "Kernel self-test failed\n");
    else if (strcmp(cmd, "help") && argc == 1)
        kprint(
            "Disk Operations:\n"
            "    lsdisk\n"
            "    mount [-ro|-rw] <number>\n"
            "    umount <number>\n\n"
            "Directory Navigation:\n"
            "    ls <path>\n"
            "    cd <path>\n"
            "    pwd\n"
            "    stat <path>\n\n"
            "File Operations:\n"
            "    new <path>\n"
            "    kvim <path>\n"
            "    mkdir <path>\n"
            "    rm [-r] <path>\n"
            "    rmdir <path>\n"
            "    mv <source> <destination>\n"
            "    cp [-r] <source> <destination>\n"
            "    write <path> <text>\n"
            "    append <path> <text>\n"
            "    cat <path>\n"
            "    bd [-H|-B] [-1] [-3] <path>\n"
            "    xxd <path>  Alias for bd\n\n"
            "System Operations:\n"
            "    echo [text|$PATH]\n"
            "    clear\n"
            "    setfont kernos8x16|kernos16x32\n"
            "    memi\n"
            "    pci\n"
            "    input\n"
            "    selftest\n"
            "    usertest\n"
            "    run <program|path> [args...]\n"
            "    setpath <file>\n"
            "    reboot\n"
            "    poweroff\n\n"
            "Navigation:\n"
            "[Ctrl]+[Up/Down] or [Shift]+[Up/Down] to "
            "scroll one "
            "line.\n"
            "[Ctrl]+[Shift]+[Up/Down] to scroll one page.\n"
            "[Ctrl]+[Left/Right] to move by word.\n"
            "[Ctrl]+[Backspace]/[Delete] to erase by "
            "word.\n"
        );
    else
    {
        int status = exec_command(argc, argv, 0);
        if (status != K_NOENT)
        {
            return status;
        }
        kprint("Unknown command or arguments: ");
        kprint(cmd);
        kprintln();
    }
    return 0;
}

void shell_prompt (
    void
)
{
    char cwd[FS_MAX_PATH], compact[FS_MAX_PATH + 4];
    if (sys_pwd(cwd, sizeof(cwd)) < 0)
        strcpy(cwd, "RAM:/");

    const char *path = cwd;
    char *out = compact;
    // Use the abbreviated RAM label for non-root paths.
    if (strncmp(path, "RAM:/", 5) && path[5])
    {
        *out++ = 'R';
        path += 3;
    }
    while (*path && *path != '/')
        *out++ = *path++;
    if (*path)
        *out++ = *path++;
    while (*path)
    {
        const char *end = path;
        while (*end && *end != '/')
            end++;
        if (!*end)
        {
            while (path < end)
                *out++ = *path++;
            break;
        }
        *out++ = *path;
        *out++ = '/';
        path = end + 1;
    }
    strcpy(out, " => ");
    terminal_prompt(compact);
}

void execute_command (
    void
)
{
    char line[INPUT_BUFFER_SIZE];
    terminal_submit_input();
    int64_t count = sys_terminal_read(line, sizeof(line));
    if (count > 0)
    {
        strcpy(command_history[history_count %
                               COMMAND_HISTORY_SIZE],
               line);
        history_index = ++history_count;
    }
    kprintln();
    if (count > 0)
    {
        char *args[MAX_ARGUMENTS];
        int argc = parse_arguments(line, args);
        if (argc)
            report(argc < 0 ? argc : run(argc, args));
    }
    terminal_edit("");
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

    terminal_edit(
        history_index == history_count
            ? ""
            : command_history[history_index %
                              COMMAND_HISTORY_SIZE]
    );
    return 1;
}

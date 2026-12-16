#include "../include/elf.h"
#include "../include/process.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/system.h"
#include "../include/terminal.h"

#define ELF_PROGRAM_LIMIT 64
#define ELF_PAGE_LIMIT 4096
#define ELF_IMAGE_LIMIT (VM_USER_IMAGE + (1ULL << 28))

enum
{
    PT_NULL,
    PT_LOAD,
    PT_DYNAMIC,
    PT_INTERP,
    PT_NOTE,
    PT_PHDR = 6,
    PT_GNU_STACK = 0x6474E551,
    PF_X = 1,
    PF_W = 2,
    PF_R = 4
};

typedef struct
{
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, ph_offset, sh_offset;
    uint32_t flags;
    uint16_t size, ph_size, ph_count, sh_size, sh_count,
        sh_names;
} elf_header_t;

typedef struct
{
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, file_size, mem_size,
        alignment;
} elf_segment_t;

_Static_assert(sizeof(elf_header_t) == 64, "ELF64 header");
_Static_assert(sizeof(elf_segment_t) == 56,
               "ELF64 program header");

static uintptr_t page_floor (
    uintptr_t address
)
{
    return address & ~(PAGE_SIZE - 1);
}

static uintptr_t page_ceiling (
    uintptr_t address
)
{
    return page_floor(address + PAGE_SIZE - 1);
}

static int read_exact (
    int fd, uint64_t offset, void *buffer, size_t length
)
{
    int64_t count = vfs_read_at(fd, offset, buffer, length);
    return count < 0                 ? (int)count
           : (size_t)count == length ? 0
                                     : K_CORRUPT;
}

static int load_header (
    int fd,
    uint64_t size,
    elf_header_t *header,
    elf_segment_t segments[ELF_PROGRAM_LIMIT]
)
{
    int status = read_exact(fd, 0, header, sizeof(*header));
    if (status < 0)
    {
        return status;
    }
    const uint8_t magic[] = {0x7F, 'E', 'L', 'F', 2, 1, 1};
    for (unsigned i = 0; i < sizeof(magic); i++)
    {
        if (header->ident[i] != magic[i])
        {
            return K_CORRUPT;
        }
    }
    if (header->type != 2 || header->machine != 62 ||
        header->version != 1 ||
        header->size != sizeof(*header) ||
        header->ph_size != sizeof(*segments) ||
        !header->ph_count ||
        header->ph_count > ELF_PROGRAM_LIMIT ||
        header->ph_offset < sizeof(*header) ||
        header->ph_offset > size ||
        header->ph_count >
            (size - header->ph_offset) / sizeof(*segments))
    {
        return K_CORRUPT;
    }
    return read_exact(fd,
                      header->ph_offset,
                      segments,
                      header->ph_count * sizeof(*segments));
}

static int supported_segment (
    const elf_segment_t *segment
)
{
    switch (segment->type)
    {
    case PT_NULL:
    case PT_NOTE:
    case PT_PHDR:
        return 1;
    case PT_GNU_STACK:
        return !(segment->flags & PF_X);
    default:
        return 0;
    }
}

static int validate_segments (
    const elf_header_t *header,
    const elf_segment_t *segments,
    uint64_t file_size
)
{
    size_t pages = 0;
    int entry_mapped = 0;
    for (unsigned i = 0; i < header->ph_count; i++)
    {
        const elf_segment_t *part = &segments[i];
        if (part->type != PT_LOAD)
        {
            if (!supported_segment(part))
            {
                return K_UNSUPPORTED;
            }
            continue;
        }
        if (!part->mem_size && !part->file_size)
        {
            continue;
        }
        if (part->vaddr < VM_USER_IMAGE ||
            part->vaddr >= ELF_IMAGE_LIMIT ||
            part->mem_size >
                ELF_IMAGE_LIMIT - part->vaddr ||
            part->file_size > part->mem_size ||
            part->offset > file_size ||
            part->file_size > file_size - part->offset ||
            (part->flags & ~(PF_R | PF_W | PF_X)) ||
            !(part->flags & PF_R) ||
            (part->flags & (PF_W | PF_X)) ==
                (PF_W | PF_X) ||
            ((part->vaddr ^ part->offset) &
             (PAGE_SIZE - 1)) ||
            (part->alignment > 1 &&
             ((part->alignment & (part->alignment - 1)) ||
              ((part->vaddr ^ part->offset) &
               (part->alignment - 1)))))
        {
            return K_CORRUPT;
        }

        uintptr_t first = page_floor(part->vaddr);
        uintptr_t end =
            page_ceiling(part->vaddr + part->mem_size);
        for (unsigned j = 0; j < i; j++)
        {
            const elf_segment_t *prior = &segments[j];
            if (prior->type == PT_LOAD && prior->mem_size &&
                first < page_ceiling(prior->vaddr +
                                     prior->mem_size) &&
                end > page_floor(prior->vaddr))
            {
                return K_CORRUPT;
            }
        }
        pages += (end - first) / PAGE_SIZE;
        if (pages > ELF_PAGE_LIMIT)
        {
            return K_RANGE;
        }
        if ((part->flags & PF_X) &&
            header->entry >= part->vaddr &&
            header->entry - part->vaddr < part->file_size)
        {
            entry_mapped = 1;
        }
    }
    return entry_mapped ? 0 : K_CORRUPT;
}

static int load_segment (
    vm_space_t *space, const elf_segment_t *part, int fd
)
{
    uintptr_t start = page_floor(part->vaddr);
    uintptr_t end =
        page_ceiling(part->vaddr + part->mem_size);
    uintptr_t file_end = part->vaddr + part->file_size;
    unsigned permissions =
        (part->flags & PF_X)   ? VM_USER_EXEC
        : (part->flags & PF_W) ? VM_USER_WRITE
                               : 0;
    for (uintptr_t page = start; page < end;
         page += PAGE_SIZE)
    {
        if (!vm_user_alloc(space, page, permissions))
        {
            return K_NOMEM;
        }
        uintptr_t source =
            page < part->vaddr ? part->vaddr : page;
        if (source < file_end)
        {
            uintptr_t next = page + PAGE_SIZE;
            uintptr_t last =
                file_end < next ? file_end : next;
            int status = read_exact(
                fd,
                part->offset + (source - part->vaddr),
                vm_user_translate(space, source, 0),
                last - source
            );
            if (status < 0)
            {
                return status;
            }
        }
    }
    return 0;
}

static void stack_write (
    vm_space_t *space,
    uintptr_t address,
    const void *data,
    size_t size
)
{
    const uint8_t *source = data;
    while (size)
    {
        size_t chunk =
            PAGE_SIZE - (address & (PAGE_SIZE - 1));
        if (chunk > size)
        {
            chunk = size;
        }
        memcpy(vm_user_translate(space,
                                 address,
                                 VM_USER_WRITE),
               source,
               chunk);
        source += chunk;
        address += chunk;
        size -= chunk;
    }
}

static int build_stack (
    vm_space_t *space,
    int argc,
    char *const argv[],
    uintptr_t *result
)
{
    enum
    {
        ARG_LIMIT = 32
    };
    if (argc < 1 || argc > ARG_LIMIT)
    {
        return K_RANGE;
    }
    uint64_t words[ARG_LIMIT + 5] = {(uint64_t)argc};
    uintptr_t stack = VM_USER_LIMIT;
    const uintptr_t bottom = stack - VM_USER_STACK_SIZE;
    for (int i = argc - 1; i >= 0; i--)
    {
        size_t length = strlen(argv[i]) + 1;
        if (length > stack - bottom)
        {
            return K_RANGE;
        }
        stack -= length;
        words[1 + i] = stack;
    }
    size_t table_size = (argc + 5) * sizeof(*words);
    if (stack - bottom < table_size)
    {
        return K_RANGE;
    }
    for (uintptr_t page = bottom; page < VM_USER_LIMIT;
         page += PAGE_SIZE)
    {
        if (!vm_user_alloc(space, page, VM_USER_WRITE))
        {
            return K_NOMEM;
        }
    }
    for (int i = 0; i < argc; i++)
    {
        stack_write(space,
                    words[1 + i],
                    argv[i],
                    strlen(argv[i]) + 1);
    }
    *result = (stack - table_size) & ~15ULL;
    stack_write(space, *result, words, table_size);
    return 0;
}

typedef enum
{
    LAUNCH_CHILD,
    LAUNCH_FOREGROUND,
    LAUNCH_STORAGE_STARTUP
} launch_mode_t;

static int64_t launch (
    const char *path,
    int argc,
    char *const argv[],
    launch_mode_t mode
)
{
    if (!vm_nx_supported())
    {
        return K_UNSUPPORTED;
    }
    char canonical[FS_MAX_PATH];
    int status = sys_path(path, canonical, 0);
    if (status < 0)
    {
        return status;
    }
    fs_info_t info;
    status = vfs_stat(canonical, &info);
    if (status < 0)
    {
        return status;
    }
    int fd = vfs_open(canonical, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }

    vm_space_t space = {0};
    elf_header_t header;
    elf_segment_t segments[ELF_PROGRAM_LIMIT];
    status = load_header(fd, info.size, &header, segments);
    if (!status)
    {
        status =
            validate_segments(&header, segments, info.size);
    }
    if (!status && !vm_space_create(&space))
    {
        status = K_NOMEM;
    }
    uintptr_t stack;
    if (!status)
    {
        for (unsigned i = 0; i < header.ph_count && !status;
             i++)
        {
            if (segments[i].type == PT_LOAD &&
                segments[i].mem_size)
            {
                status =
                    load_segment(&space, &segments[i], fd);
            }
        }
    }
    vfs_close(fd);
    if (!status)
    {
        status = build_stack(&space, argc, argv, &stack);
    }
    if (!status)
    {
        serial_write_string("[ ELF ] Starting ");
        serial_write_string(canonical);
        serial_write_char('\n');
        process_result_t result;
        if (mode == LAUNCH_CHILD)
        {
            int64_t pid = process_spawn_elf(
                &space, header.entry, stack, canonical
            );
            if (pid > 0)
            {
                return pid;
            }
            status = (int)pid;
        }
        else
        {
            status =
                mode == LAUNCH_STORAGE_STARTUP
                    ? process_enter_storage(&space,
                                            header.entry,
                                            stack,
                                            &result)
                    : process_enter_elf(&space,
                                        header.entry,
                                        stack,
                                        &result,
                                        canonical);
        }
        if (!status && result.faulted)
        {
            kprint("Process terminated by exception ");
            kprint_uint(result.vector);
            kprint("\n");
        }
        else if (!status)
        {
            kprint("Process exited with status ");
            int64_t code = result.status;
            if (code < 0)
            {
                kprint("-");
                code = -code;
            }
            kprint_uint(code);
            kprintln();
        }
    }
    if (space.root)
    {
        vm_space_destroy(&space);
    }
    if (status < 0)
    {
        serial_write_string("[ ELF ] Launch failed ");
        serial_write_string(canonical);
        serial_write_string(" status ");
        serial_write_hex32(status);
        serial_write_char('\n');
    }
    return status;
}

int elf_run (
    const char *path, int argc, char *const argv[]
)
{
    return (int)launch(path, argc, argv, LAUNCH_FOREGROUND);
}

int elf_run_storage_startup (
    void
)
{
    char path[] = "RAM:/system/bin/storage-init.elf";
    char *args[] = {path};
    return (int)launch(
        path, 1, args, LAUNCH_STORAGE_STARTUP
    );
}

int64_t elf_spawn (
    const char *path
)
{
    char *args[] = {(char *)path};
    return launch(path, 1, args, LAUNCH_CHILD);
}

int64_t elf_spawn_args (
    const char *path, int argc, char *const argv[]
)
{
    return launch(path, argc, argv, LAUNCH_CHILD);
}

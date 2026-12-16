#ifndef KERNOS_SYSTEM_H
#define KERNOS_SYSTEM_H

#include "status.h"
#include "storage.h"
#include "vfs.h"

// The in-kernel dispatcher accepts trusted kernel pointers.
enum syscall_number
{
    SYS_OPEN = 1,
    SYS_READ,
    SYS_WRITE,
    SYS_CLOSE,
    SYS_CREATE,
    SYS_DELETE,
    SYS_MKDIR,
    SYS_RMDIR,
    SYS_RENAME,
    SYS_STAT,
    SYS_READDIR,
    SYS_CHDIR,
    SYS_PWD,
    SYS_DISK_LIST,
    SYS_MOUNT,
    SYS_UMOUNT,
    SYS_SYNC,
    SYS_PATH,
    SYS_SYNC_PATH,
    SYS_TERMINAL_WRITE = 32,
    SYS_TERMINAL_READ,
    SYS_TERMINAL_CLEAR,
    SYS_TERMINAL_SCROLL,
    SYS_TERMINAL_STATE,
    SYS_TERMINAL_ALTERNATE,
    SYS_TERMINAL_PRESENT,
    SYS_TERMINAL_KEY,
    SYS_TERMINAL_FONT
};

typedef enum
{
    TERMINAL_FONT_8X16 = 16,
    TERMINAL_FONT_16X32 = 32
} terminal_font_t;

#define TERMINAL_COLUMNS_LIMIT 512
#define TERMINAL_ROWS_LIMIT 256

// Text and common control keys use their usual byte values.
enum terminal_key
{
    TERM_KEY_LEFT = 256,
    TERM_KEY_RIGHT,
    TERM_KEY_UP,
    TERM_KEY_DOWN,
    TERM_KEY_HOME,
    TERM_KEY_END,
    TERM_KEY_DELETE,
    TERM_KEY_PAGE_UP,
    TERM_KEY_PAGE_DOWN,
    TERM_KEY_WORD_LEFT,
    TERM_KEY_WORD_RIGHT,
    TERM_KEY_WORD_BACKSPACE,
    TERM_KEY_WORD_DELETE,
    TERM_KEY_RESIZE
};

typedef struct
{
    unsigned column, row;
} terminal_cursor_t;

typedef struct
{
    unsigned columns, rows;
    unsigned retained_lines, lines_back;
} terminal_state_t;

void sys_use_cwd (char *directory);
int64_t sys_dispatch (unsigned number,
                      uintptr_t a,
                      uintptr_t b,
                      uintptr_t c);
int sys_open (const char *path, unsigned flags);
int64_t sys_read (int fd, void *buffer, size_t size);
int64_t sys_write (int fd, const void *buffer, size_t size);
int sys_close (int fd);
int sys_create (const char *path);
int sys_delete (const char *path);
int sys_mkdir (const char *path);
int sys_rmdir (const char *path);
int sys_rename (const char *from, const char *to);
int sys_stat (const char *path, fs_info_t *info);
int sys_readdir (const char *path,
                 uint64_t *cookie,
                 fs_info_t *info);
int sys_chdir (const char *path);
int sys_pwd (char *out, size_t size);
int sys_sync (void);
// Resolve an absolute path, using stored names for existing
// components. allow_missing permits a new final component
// in an existing directory.
int sys_path (const char *path,
              char out[FS_MAX_PATH],
              int allow_missing);
int sys_sync_path (const char *path);
int sys_disk_list (size_t index, storage_info_t *info);
int sys_mount (unsigned partition, int writable);
int sys_umount (unsigned partition);
int64_t sys_terminal_write (const void *text, size_t size);
int64_t sys_terminal_read (char *out, size_t size);
void sys_terminal_clear (void);
// Positive lines scroll towards older output, negative
// towards new, zero to latest.
void sys_terminal_scroll (int lines);
int sys_terminal_get_state (terminal_state_t *state);
int sys_terminal_set_font (terminal_font_t font);
// An alternate screen leaves the shell's history and
// viewport in place.
int sys_terminal_alternate (int enabled);
// Present exactly columns * rows cells. A null cursor hides
// the caret.
int sys_terminal_present (const char *cells,
                          size_t count,
                          const terminal_cursor_t *cursor);
int sys_terminal_key (void);

#endif

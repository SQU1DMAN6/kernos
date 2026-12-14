#ifndef KERNOS_FILE_OPS_H
#define KERNOS_FILE_OPS_H

#include "vfs.h"

typedef struct
{
    char path[FS_MAX_PATH];
} file_issue_t;

int file_copy (const char *from,
               const char *to,
               int recursive,
               file_issue_t *issue);
int file_remove (const char *path,
                 int recursive,
                 file_issue_t *issue);
int file_move (const char *from,
               const char *to,
               file_issue_t *issue);

// Replace through a sibling temporary file. A nonempty
// issue path identifies a retained temporary file or backup
// if cleanup or recovery fails.
int file_save (const char *canonical,
               const void *data,
               size_t size,
               int replace,
               file_issue_t *issue);

#endif

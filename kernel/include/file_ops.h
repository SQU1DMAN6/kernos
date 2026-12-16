#ifndef KERNOS_FILE_OPS_H
#define KERNOS_FILE_OPS_H

#include "vfs.h"

typedef struct
{
    char path[FS_MAX_PATH];
} file_issue_t;

typedef struct
{
    char destination[FS_MAX_PATH], temporary[FS_MAX_PATH];
    uint64_t revision;
    int descriptor, active, replace, record_recovery;
} file_stage_t;

int file_stage_begin (file_stage_t *stage,
                      const char *canonical,
                      int replace,
                      uint64_t expected_revision);
int64_t file_stage_append (file_stage_t *stage,
                           const void *data,
                           size_t size);
int file_stage_commit (file_stage_t *stage,
                       file_issue_t *issue);
int file_stage_abort (file_stage_t *stage,
                      file_issue_t *issue);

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

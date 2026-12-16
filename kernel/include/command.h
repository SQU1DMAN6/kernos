#ifndef KERNOS_COMMAND_H
#define KERNOS_COMMAND_H

#include "vfs.h"

int command_parse (const char *input,
                   char *arguments[],
                   int argument_limit,
                   char *output,
                   size_t capacity,
                   const char *path_value);

typedef struct
{
    void *context;
    void (*write)(void *context, const char *text);
    void (*clear)(void *context);
    int (*pwd)(void *context, char path[FS_MAX_PATH]);
    int (*cd)(void *context, const char *path);
    int (*cat)(void *context, const char *path);
    int (*set_path)(void *context, const char *path);
    int (*readdir)(void *context,
                   const char *path,
                   uint64_t *cookie,
                   fs_info_t *info);
    int (*stat)(void *context,
                const char *path,
                fs_info_t *info);
} command_console_t;

int command_builtin (const command_console_t *console,
                     int argc,
                     char *argv[],
                     int *status);

#endif

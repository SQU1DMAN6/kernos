#ifndef KERNOS_EXEC_PATH_H
#define KERNOS_EXEC_PATH_H

#include <stdint.h>

int exec_set_path (const char *file);
const char *exec_path_value (void);
void exec_mount_path (uint32_t volume);
int exec_find_program (const char *name,
                       char *candidate,
                       int current_directory);
int exec_command (int argc, char *argv[], int explicit_run);

#endif

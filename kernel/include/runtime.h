#ifndef KERNOS_RUNTIME_H
#define KERNOS_RUNTIME_H

#include "boot.h"

const boot_module_t *
runtime_module (const boot_info_t *boot);
int runtime_import (const boot_info_t *boot);

#endif

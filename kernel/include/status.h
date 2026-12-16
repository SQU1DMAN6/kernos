#ifndef KERNOS_STATUS_H
#define KERNOS_STATUS_H

// Services return zero, a non-negative count/handle, or one
// of these errors.
enum
{
    K_INVALID = -1,
    K_NOENT = -2,
    K_READONLY = -3,
    K_UNSUPPORTED = -4,
    K_PARTITION = -5,
    K_IO = -6,
    K_NOMEM = -7,
    K_BUSY = -8,
    K_PATH = -9,
    K_EXISTS = -10,
    K_NOTDIR = -11,
    K_ISDIR = -12,
    K_NOTEMPTY = -13,
    K_NOSPACE = -14,
    K_RANGE = -15,
    K_CORRUPT = -16,
    K_CROSS_DEVICE = -17,
    K_AGAIN = -18,
    K_AMBIGUOUS = -19,
    K_CHANGED = -20,
    K_DENIED = -21,
    K_CANCELLED = -22
};

const char *sys_error (int status);

#endif

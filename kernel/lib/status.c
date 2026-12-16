#include "../include/status.h"

const char *sys_error (
    int status
)
{
    switch (status)
    {
    case K_INVALID:
        return "Invalid arguments";
    case K_NOENT:
        return "File or directory not found";
    case K_READONLY:
        return "Read-only";
    case K_UNSUPPORTED:
        return "Unsupported";
    case K_PARTITION:
        return "Invalid partition number";
    case K_IO:
        return "Device I/O failure";
    case K_NOMEM:
        return "Out of memory";
    case K_BUSY:
        return "Resource busy";
    case K_PATH:
        return "Invalid or unmounted path";
    case K_EXISTS:
        return "Already exists";
    case K_NOTDIR:
        return "Not a directory";
    case K_ISDIR:
        return "Is a directory";
    case K_NOTEMPTY:
        return "Directory is not empty";
    case K_NOSPACE:
        return "No space available";
    case K_RANGE:
        return "Value out of range";
    case K_CORRUPT:
        return "Invalid on-disk structure";
    case K_CROSS_DEVICE:
        return "Cannot rename across filesystems";
    case K_AGAIN:
        return "No input available";
    case K_AMBIGUOUS:
        return "Duplicate partition UUID";
    case K_CHANGED:
        return "Volume changed since the file was "
               "inspected";
    case K_DENIED:
        return "Access denied";
    case K_CANCELLED:
        return "Operation cancelled";
    default:
        return "Unknown error";
    }
}

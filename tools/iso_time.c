#include <sys/time.h>
#include <time.h>

// Some GRUB releases use wall-clock time for the media
// identifier, and mformat uses it to seed the FAT serial.
// This shim runs only in the ISO construction processes.
time_t time (
    time_t *result
)
{
    if (result)
    {
        *result = KERNOS_BUILD_EPOCH;
    }
    return KERNOS_BUILD_EPOCH;
}

int gettimeofday (
    struct timeval *value, void *zone
)
{
    (void)zone;
    *value = (struct timeval){.tv_sec = KERNOS_BUILD_EPOCH};
    return 0;
}

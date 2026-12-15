#include "image.h"
#include "../../kernel/include/user_memory.h"
#include "../../kernel/include/user_services.h"
#include "../../kernel/include/vfs.h"
#include "../kernos.h"
#include <string.h>

#define IMAGE_COMPRESSED_LIMIT (16U * 1024 * 1024)
#define IMAGE_DIMENSION_LIMIT 4096U
#define IMAGE_PIXEL_LIMIT (4096U * 4096U)

static void *allocate (
    size_t size
)
{
    if (!size || size > USER_MEMORY_LIMIT - 16)
    {
        return 0;
    }
    user_memory_request_t request = {
        .header = {USER_MEMORY_VERSION, sizeof(request), 0},
        .value = size + 16};
    int64_t address = kernos_call(USER_MEMORY_V1,
                                  USER_MEMORY_ALLOCATE,
                                  &request,
                                  sizeof(request));
    if (address < 0)
    {
        return 0;
    }
    size_t *allocation = (void *)(uintptr_t)address;
    allocation[0] = size;
    return allocation + 2;
}

static void release (
    void *pointer
)
{
    if (pointer)
    {
        user_memory_request_t request = {
            .header = {USER_MEMORY_VERSION,
                       sizeof(request),
                       0},
            .value = (uintptr_t)((size_t *)pointer - 2)};
        kernos_call(USER_MEMORY_V1,
                    USER_MEMORY_FREE,
                    &request,
                    sizeof(request));
    }
}

static void *resize (
    void *old, size_t size
)
{
    void *next = allocate(size);
    if (next && old)
    {
        size_t old_size = ((size_t *)old)[-2];
        memcpy(next,
               old,
               old_size < size ? old_size : size);
        release(old);
    }
    return next;
}

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS IMAGE_DIMENSION_LIMIT
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(n) allocate(n)
#define STBI_FREE(p) release(p)
#define STBI_REALLOC_SIZED(p, old, n) resize(p, n)

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#include "vendor/stb_image.h"
#pragma clang diagnostic pop

int memcmp (
    const void *left, const void *right, size_t bytes
)
{
    const uint8_t *a = left, *b = right;
    for (size_t i = 0; i < bytes; i++)
    {
        if (a[i] != b[i])
        {
            return a[i] - b[i];
        }
    }
    return 0;
}

int image_load (
    const char *path, image_t *image
)
{
    *image = (image_t){0};
    fs_info_t info = {0};
    if (kernos_call(
            USER_FILE_STAT, (uintptr_t)path, &info, 0
        ) < 0 ||
        info.type != FS_FILE || !info.size ||
        info.size > IMAGE_COMPRESSED_LIMIT)
    {
        return 0;
    }
    uint8_t *compressed = allocate(info.size);
    if (!compressed)
    {
        return 0;
    }
    int64_t fd =
        kernos_call(USER_FILE_OPEN, (uintptr_t)path, 0, 0);
    if (fd < 0)
    {
        release(compressed);
        return 0;
    }
    size_t bytes = 0;
    while (bytes < info.size)
    {
        size_t left = info.size - bytes;
        int64_t read =
            kernos_call(USER_FILE_READ,
                        fd,
                        compressed + bytes,
                        left > 4096 ? 4096 : left);
        if (read <= 0)
        {
            break;
        }
        bytes += read;
    }
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    int w, h, channels;
    uint8_t *pixels = 0;
    if (bytes == info.size &&
        stbi_info_from_memory(
            compressed, bytes, &w, &h, &channels
        ) &&
        w > 0 && h > 0 &&
        (unsigned)w <= IMAGE_DIMENSION_LIMIT &&
        (unsigned)h <= IMAGE_DIMENSION_LIMIT &&
        (size_t)w * h <= IMAGE_PIXEL_LIMIT)
    {
        pixels = stbi_load_from_memory(
            compressed, bytes, &w, &h, &channels, 4
        );
    }
    release(compressed);
    if (!pixels)
    {
        return 0;
    }
    for (size_t i = 0; i < (size_t)w * h * 4; i += 4)
    {
        uint8_t red = pixels[i];
        pixels[i] = pixels[i + 2];
        pixels[i + 2] = red;
    }
    *image = (image_t){.pixels = (uint32_t *)pixels,
                       .width = w,
                       .height = h};
    return 1;
}

void image_release (
    image_t *image
)
{
    release(image->pixels);
    *image = (image_t){0};
}

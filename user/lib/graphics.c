#include "graphics.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../kernos.h"

static uint32_t min (
    uint32_t left, uint32_t right
)
{
    return left < right ? left : right;
}

static uint32_t max (
    uint32_t left, uint32_t right
)
{
    return left > right ? left : right;
}

static gfx_rect_t clip (
    const gfx_surface_t *surface, gfx_rect_t rect
)
{
    int64_t x = rect.x < 0 ? 0 : rect.x;
    int64_t y = rect.y < 0 ? 0 : rect.y;
    int64_t right = (int64_t)rect.x + rect.width;
    int64_t bottom = (int64_t)rect.y + rect.height;
    right = right > surface->width ? surface->width : right;
    bottom =
        bottom > surface->height ? surface->height : bottom;
    if (x >= right || y >= bottom)
    {
        return (gfx_rect_t){0};
    }
    return (gfx_rect_t){x, y, right - x, bottom - y};
}

static int64_t handle_call (
    unsigned operation, uint64_t handle
)
{
    const gfx_handle_request_t request = {
        .header = GFX_REQUEST(gfx_handle_request_t),
        .handle = handle};
    return kernos_call(USER_GRAPHICS_V1,
                       operation,
                       &request,
                       sizeof(request));
}

int gfx_display_info (
    gfx_display_t *display
)
{
    gfx_display_request_t request = {
        .header = GFX_REQUEST(gfx_display_request_t)};
    int status = kernos_call(USER_GRAPHICS_V1,
                             GFX_DISPLAY_INFO,
                             &request,
                             sizeof(request));
    if (!status)
    {
        *display = request.display;
    }
    return status;
}

int gfx_info (
    uint64_t handle, gfx_info_request_t *info
)
{
    gfx_info_request_t request = {
        .header = GFX_REQUEST(gfx_info_request_t),
        .handle = handle};
    int status = kernos_call(USER_GRAPHICS_V1,
                             GFX_SURFACE_INFO,
                             &request,
                             sizeof(request));
    if (!status)
    {
        *info = request;
    }
    return status;
}

int64_t gfx_session (
    unsigned operation
)
{
    const user_request_header_t request =
        GFX_REQUEST(user_request_header_t);
    return kernos_call(USER_GRAPHICS_V1,
                       operation,
                       &request,
                       sizeof(request));
}

int64_t gfx_publish (
    unsigned operation, uint64_t handle, uint64_t session
)
{
    const gfx_publish_request_t request = {
        .header = GFX_REQUEST(gfx_publish_request_t),
        .handle = handle,
        .session = session};
    return kernos_call(USER_GRAPHICS_V1,
                       operation,
                       &request,
                       sizeof(request));
}

int64_t gfx_next_view (
    uint64_t after
)
{
    return handle_call(GFX_VIEW_NEXT, after);
}

int gfx_view_map (
    uint64_t handle, const uint32_t **pixels
)
{
    int64_t address = handle_call(GFX_SURFACE_MAP, handle);
    if (address < 0)
    {
        return address;
    }
    *pixels = (const uint32_t *)(uintptr_t)address;
    return 0;
}

int gfx_view_unmap (
    uint64_t handle
)
{
    return handle_call(GFX_VIEW_UNMAP, handle);
}

int gfx_create (
    gfx_surface_t *surface, uint32_t width, uint32_t height
)
{
    const gfx_create_request_t request = {
        .header = GFX_REQUEST(gfx_create_request_t),
        .width = width,
        .height = height,
        .format = GFX_BGRA8888};
    int64_t handle = kernos_call(USER_GRAPHICS_V1,
                                 GFX_SURFACE_CREATE,
                                 &request,
                                 sizeof(request));
    if (handle < 0)
    {
        return handle;
    }
    int64_t address = handle_call(GFX_SURFACE_MAP, handle);
    if (address < 0)
    {
        handle_call(GFX_SURFACE_DESTROY, handle);
        return address;
    }
    *surface = (gfx_surface_t){
        .handle = handle,
        .pixels = (uint32_t *)(uintptr_t)address,
        .width = width,
        .height = height};
    return 0;
}

int gfx_destroy (
    gfx_surface_t *surface
)
{
    int status =
        handle_call(GFX_SURFACE_DESTROY, surface->handle);
    if (!status)
    {
        *surface = (gfx_surface_t){0};
    }
    return status;
}

int gfx_acquire (
    const gfx_surface_t *surface
)
{
    return handle_call(GFX_DISPLAY_ACQUIRE,
                       surface->handle);
}

int gfx_release (
    const gfx_surface_t *surface
)
{
    return handle_call(GFX_DISPLAY_RELEASE,
                       surface->handle);
}

int gfx_view_read (
    uint64_t handle,
    gfx_rect_t source,
    void *destination,
    uint64_t capacity,
    uint32_t pitch
)
{
    const gfx_read_request_t request = {
        .header = GFX_REQUEST(gfx_read_request_t),
        .handle = handle,
        .destination = (uintptr_t)destination,
        .capacity = capacity,
        .source = source,
        .pitch = pitch};
    return kernos_call(USER_GRAPHICS_V1,
                       GFX_VIEW_READ,
                       &request,
                       sizeof(request));
}

uint32_t gfx_bgra (
    uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha
)
{
    return blue | (uint32_t)green << 8 |
           (uint32_t)red << 16 | (uint32_t)alpha << 24;
}

void gfx_damage (
    gfx_surface_t *surface, gfx_rect_t rect
)
{
    rect = clip(surface, rect);
    if (!rect.width)
    {
        return;
    }
    for (unsigned i = 0; i < surface->damage_count; i++)
    {
        gfx_rect_t previous = surface->damage[i];
        if (previous.x <= rect.x && previous.y <= rect.y &&
            previous.x + previous.width >=
                rect.x + rect.width &&
            previous.y + previous.height >=
                rect.y + rect.height)
        {
            return;
        }
    }
    if (surface->damage_count == GFX_DAMAGE_LIMIT)
    {
        for (unsigned i = 0; i < surface->damage_count; i++)
        {
            gfx_rect_t previous = surface->damage[i];
            uint32_t x = min(rect.x, previous.x);
            uint32_t y = min(rect.y, previous.y);
            uint32_t right =
                max(rect.x + rect.width,
                    previous.x + previous.width);
            uint32_t bottom =
                max(rect.y + rect.height,
                    previous.y + previous.height);
            rect =
                (gfx_rect_t){x, y, right - x, bottom - y};
        }
        surface->damage_count = 0;
    }
    surface->damage[surface->damage_count++] = rect;
}

int gfx_present (
    gfx_surface_t *surface
)
{
    for (unsigned i = 0; i < surface->damage_count; i++)
    {
        const gfx_commit_request_t request = {
            .header = GFX_REQUEST(gfx_commit_request_t),
            .handle = surface->handle,
            .damage = surface->damage[i]};
        int status = kernos_call(USER_GRAPHICS_V1,
                                 GFX_SURFACE_COMMIT,
                                 &request,
                                 sizeof(request));
        if (status < 0)
        {
            return status;
        }
    }
    surface->damage_count = 0;
    return 0;
}

void gfx_pixel (
    gfx_surface_t *surface,
    int32_t x,
    int32_t y,
    uint32_t colour
)
{
    gfx_fill(surface, (gfx_rect_t){x, y, 1, 1}, colour);
}

void gfx_fill (
    gfx_surface_t *surface, gfx_rect_t rect, uint32_t colour
)
{
    rect = clip(surface, rect);
    for (uint32_t row = 0; row < rect.height; row++)
    {
        uint32_t *pixels =
            surface->pixels +
            (size_t)(rect.y + row) * surface->width +
            rect.x;
        for (uint32_t col = 0; col < rect.width; col++)
        {
            pixels[col] = colour;
        }
    }
    gfx_damage(surface, rect);
}

static uint32_t source_over (
    uint32_t source, uint32_t destination
)
{
    uint32_t a = source >> 24;
    if (!a)
    {
        return destination;
    }
    if (a == 255)
    {
        return source;
    }
    uint32_t source_weight = a * 255;
    uint32_t destination_weight =
        (destination >> 24) * (255 - a);
    uint32_t weight = source_weight + destination_weight;
    uint32_t result = ((weight + 127) / 255) << 24;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        uint32_t s = (source >> shift) & 255;
        uint32_t d = (destination >> shift) & 255;
        result |= ((s * source_weight +
                    d * destination_weight + weight / 2) /
                   weight)
                  << shift;
    }
    return result;
}

void gfx_copy (
    gfx_surface_t *destination,
    int32_t x,
    int32_t y,
    const gfx_surface_t *source,
    gfx_rect_t rect,
    int blend
)
{
    gfx_rect_t from = clip(source, rect);
    if (!from.width)
    {
        return;
    }
    int64_t dx = (int64_t)x + from.x - rect.x;
    int64_t dy = (int64_t)y + from.y - rect.y;
    if (dx >= destination->width ||
        dy >= destination->height)
    {
        return;
    }
    // Clipping the source only moves the destination origin
    // right and down. The display bounds above keep the
    // casts in range.
    gfx_rect_t to =
        clip(destination,
             (gfx_rect_t){dx, dy, from.width, from.height});
    if (!to.width)
    {
        return;
    }
    size_t start =
        (size_t)(from.y + to.y - dy) * source->width +
        (from.x + to.x - dx);
    size_t end = (size_t)to.y * destination->width + to.x;
    int reverse = destination->pixels == source->pixels &&
                  end > start;
    for (uint32_t i = 0; i < to.height; i++)
    {
        uint32_t row = reverse ? to.height - i - 1 : i;
        const uint32_t *src = source->pixels + start +
                              (size_t)row * source->width;
        uint32_t *dst = destination->pixels + end +
                        (size_t)row * destination->width;
        if (!blend)
        {
            memmove(dst, src, to.width * sizeof(*dst));
            continue;
        }
        for (uint32_t j = 0; j < to.width; j++)
        {
            uint32_t col = reverse ? to.width - j - 1 : j;
            dst[col] = source_over(src[col], dst[col]);
        }
    }
    gfx_damage(destination, to);
}

int gfx_scale (
    gfx_surface_t *destination,
    gfx_rect_t area,
    const gfx_surface_t *source,
    gfx_rect_t rect,
    int blend
)
{
    if (!rect.width || !rect.height || rect.x < 0 ||
        rect.y < 0 ||
        (uint64_t)rect.x + rect.width > source->width ||
        (uint64_t)rect.y + rect.height > source->height ||
        destination->pixels == source->pixels)
    {
        return K_INVALID;
    }
    gfx_rect_t to = clip(destination, area);
    if (!to.width)
    {
        return 0;
    }
    // Keep the phase of the unclipped destination
    // rectangle, using the quotient and remainder to step
    // without a divide per pixel.
    uint64_t dx = (int64_t)to.x - area.x;
    uint64_t phase = dx * rect.width;
    uint32_t first_x = rect.x + phase / area.width;
    uint32_t step = rect.width / area.width;
    uint32_t remainder = rect.width % area.width;
    phase %= area.width;

    for (uint32_t row = 0; row < to.height; row++)
    {
        size_t dy = (int64_t)to.y + row - area.y;
        size_t sy = rect.y + dy * rect.height / area.height;
        const uint32_t *src =
            source->pixels + sy * source->width;
        uint32_t *dst =
            destination->pixels +
            (size_t)(to.y + row) * destination->width +
            to.x;
        uint32_t sx = first_x;
        uint64_t fraction = phase;
        for (uint32_t col = 0; col < to.width; col++)
        {
            dst[col] = blend
                           ? source_over(src[sx], dst[col])
                           : src[sx];
            sx += step;
            fraction += remainder;
            if (fraction >= area.width)
            {
                fraction -= area.width;
                sx++;
            }
        }
    }
    gfx_damage(destination, to);
    return 0;
}

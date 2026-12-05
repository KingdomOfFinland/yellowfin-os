#include "y3d_depth.h"

#define Y3D_DEPTH_MAX_WIDTH  1280
#define Y3D_DEPTH_MAX_HEIGHT 720
#define Y3D_DEPTH_MAX_PIXELS \
    (Y3D_DEPTH_MAX_WIDTH * Y3D_DEPTH_MAX_HEIGHT)

static float depth_buffer[Y3D_DEPTH_MAX_PIXELS];

static uint32_t depth_width;
static uint32_t depth_height;
static int depth_ready;

/* Initialize the depth buffer. */
int y3d_depth_init(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
        return 0;

    if (width > Y3D_DEPTH_MAX_WIDTH ||
        height > Y3D_DEPTH_MAX_HEIGHT)
        return 0;

    depth_width = width;
    depth_height = height;
    depth_ready = 1;

    y3d_depth_clear(1.0f);

    return 1;
}

/* Clear the depth buffer (rep stosl fills 4 bytes per iteration). */
void y3d_depth_clear(float depth)
{
    if (!depth_ready)
        return;

    union { float f; uint32_t u; } bits;
    bits.f = depth;

    uint32_t count = depth_width * depth_height;
    float *dst = depth_buffer;

    __asm__ volatile (
        "cld\n"
        "rep stosl\n"
        : "+D"(dst), "+c"(count)
        : "a"(bits.u)
        : "memory", "cc"
    );
}

/* Test and write a depth value. */
int y3d_depth_test(int x, int y, float depth)
{
    if (!depth_ready)
        return 0;

    if (x < 0 || y < 0 ||
        (uint32_t)x >= depth_width ||
        (uint32_t)y >= depth_height)
        return 0;

    if (depth < 0.0f || depth > 1.0f)
        return 0;

    uint32_t index =
        (uint32_t)y * depth_width + (uint32_t)x;

    if (depth < depth_buffer[index]) {
        depth_buffer[index] = depth;
        return 1;
    }

    return 0;
}

/* Read a depth value. */
float y3d_depth_get(int x, int y)
{
    if (!depth_ready)
        return 1.0f;

    if (x < 0 || y < 0 ||
        (uint32_t)x >= depth_width ||
        (uint32_t)y >= depth_height)
        return 1.0f;

    return depth_buffer[(uint32_t)y * depth_width +
                        (uint32_t)x];
}

float *y3d_depth_data(void)
{
    return depth_ready ? depth_buffer : (float *)0;
}

uint32_t y3d_depth_width(void)
{
    return depth_width;
}

uint32_t y3d_depth_height(void)
{
    return depth_height;
}

/* Shut down the depth buffer. */
void y3d_depth_shutdown(void)
{
    depth_width = 0;
    depth_height = 0;
    depth_ready = 0;
}
#include "y3d_raster.h"
#include "y3d_depth.h"
#include "../graphics.h"

#include <stdint.h>

static int y3d_abs(int value)
{
    return value < 0 ? -value : value;
}

void y3d_raster_clear(uint32_t color)
{
    gfx_clear(color);
}

void y3d_raster_pixel(int x, int y, uint32_t color)
{
    gfx_pixel(x, y, color);
}

void y3d_raster_line(
    int x0, int y0,
    int x1, int y1,
    uint32_t color)
{
    int dx = y3d_abs(x1 - x0);
    int dy = y3d_abs(y1 - y0);

    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;

    int err = dx - dy;

    for (;;) {
        gfx_pixel(x0, y0, color);

        if (x0 == x1 && y0 == y1)
            break;

        int e2 = err * 2;

        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }

        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/*
 * Snap a screen coordinate to 28.4 fixed point (1/16 pixel).
 * Coordinates are clamped to +-16000 pixels so the edge math
 * below always fits in int64. Only triangles with vertices
 * absurdly far off screen are affected.
 */
static int y3d_snap(float v)
{
    if (!(v == v))              /* NaN */
        return 0;

    if (v > 16000.0f)
        v = 16000.0f;
    else if (v < -16000.0f)
        v = -16000.0f;

    v *= 16.0f;

    return (int)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

static int64_t y3d_edge(
    int ax, int ay,
    int bx, int by,
    int px, int py)
{
    return (int64_t)(px - ax) * (by - ay) -
           (int64_t)(py - ay) * (bx - ax);
}

void y3d_raster_triangle_depth(
    float fx0, float fy0, float z0,
    float fx1, float fy1, float z1,
    float fx2, float fy2, float z2,
    uint32_t color)
{
    float *depth = y3d_depth_data();

    if (!depth)
        return;

    int dstride = (int)y3d_depth_width();
    int width = (int)gfx_w();
    int height = (int)gfx_h();

    if (width > dstride)
        width = dstride;
    if (height > (int)y3d_depth_height())
        height = (int)y3d_depth_height();

    if (width <= 0 || height <= 0)
        return;

    int x0 = y3d_snap(fx0), y0 = y3d_snap(fy0);
    int x1 = y3d_snap(fx1), y1 = y3d_snap(fy1);
    int x2 = y3d_snap(fx2), y2 = y3d_snap(fy2);

    int64_t area = y3d_edge(x0, y0, x1, y1, x2, y2);

    if (area == 0)
        return;

    /* Make the winding positive so the inner loop has no
       per-pixel winding branch. */
    if (area < 0) {
        int ti;
        float tf;

        ti = x1; x1 = x2; x2 = ti;
        ti = y1; y1 = y2; y2 = ti;
        tf = z1; z1 = z2; z2 = tf;

        area = -area;
    }

    /* Bounding box in whole pixels, clamped to the screen. */
    int min_x = x0, max_x = x0;
    int min_y = y0, max_y = y0;

    if (x1 < min_x) min_x = x1;
    if (x2 < min_x) min_x = x2;
    if (x1 > max_x) max_x = x1;
    if (x2 > max_x) max_x = x2;

    if (y1 < min_y) min_y = y1;
    if (y2 < min_y) min_y = y2;
    if (y1 > max_y) max_y = y1;
    if (y2 > max_y) max_y = y2;

    min_x >>= 4;
    max_x >>= 4;
    min_y >>= 4;
    max_y >>= 4;

    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= width) max_x = width - 1;
    if (max_y >= height) max_y = height - 1;

    if (min_x > max_x || min_y > max_y)
        return;

    /* Edge functions at the first pixel centre. */
    int px = (min_x << 4) + 8;
    int py = (min_y << 4) + 8;

    int64_t w0_row = y3d_edge(x1, y1, x2, y2, px, py);
    int64_t w1_row = y3d_edge(x2, y2, x0, y0, px, py);
    int64_t w2_row = y3d_edge(x0, y0, x1, y1, px, py);

    /* Per-pixel steps (one pixel = 16 fixed-point units). */
    int64_t dw0dx = (int64_t)(y2 - y1) * 16;
    int64_t dw1dx = (int64_t)(y0 - y2) * 16;
    int64_t dw2dx = (int64_t)(y1 - y0) * 16;

    int64_t dw0dy = -(int64_t)(x2 - x1) * 16;
    int64_t dw1dy = -(int64_t)(x0 - x2) * 16;
    int64_t dw2dy = -(int64_t)(x1 - x0) * 16;

    /* Depth is linear in screen space, so it is a plane:
       one gradient per axis, computed once per triangle. */
    float inv_area = 1.0f / (float)area;

    float dzdx = ((float)dw0dx * z0 +
                  (float)dw1dx * z1 +
                  (float)dw2dx * z2) * inv_area;

    for (int y = min_y; y <= max_y; y++) {
        int64_t w0 = w0_row;
        int64_t w1 = w1_row;
        int64_t w2 = w2_row;

        float z = ((float)w0 * z0 +
                   (float)w1 * z1 +
                   (float)w2 * z2) * inv_area;

        float *drow = depth + (int)((uint32_t)y * (uint32_t)dstride);
        int inside = 0;

        for (int x = min_x; x <= max_x; x++) {
            /* Sign bit of the OR is set if any edge value is
               negative, i.e. the pixel centre is outside. */
            if ((w0 | w1 | w2) >= 0) {
                inside = 1;

                if (z < drow[x]) {
                    drow[x] = z;
                    gfx_pixel(x, y, color);
                }
            } else if (inside) {
                /* Triangles are convex: once we leave, the rest
                   of this row is outside. */
                break;
            }

            w0 += dw0dx;
            w1 += dw1dx;
            w2 += dw2dx;
            z += dzdx;
        }

        w0_row += dw0dy;
        w1_row += dw1dy;
        w2_row += dw2dy;
    }
}

/* Compatibility wrapper: draws at a constant depth. */
void y3d_raster_triangle(
    int x0, int y0,
    int x1, int y1,
    int x2, int y2,
    uint32_t color)
{
    y3d_raster_triangle_depth(
        (float)x0, (float)y0, 0.5f,
        (float)x1, (float)y1, 0.5f,
        (float)x2, (float)y2, 0.5f,
        color
    );
}
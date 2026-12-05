#ifndef Y3D_RASTER_H
#define Y3D_RASTER_H

#include <stdint.h>

void y3d_raster_clear(uint32_t color);
void y3d_raster_pixel(int x, int y, uint32_t color);

void y3d_raster_line(
    int x0, int y0,
    int x1, int y1,
    uint32_t color
);

/* Integer-coordinate triangle at constant depth 0.5 (compat wrapper). */
void y3d_raster_triangle(
    int x0, int y0,
    int x1, int y1,
    int x2, int y2,
    uint32_t color
);

/* Triangle with per-vertex depth (0..1) and float screen coordinates.
   Pixel i covers [i, i+1); coordinates are snapped to 1/16 pixel.
   Either winding order is accepted. */
void y3d_raster_triangle_depth(
    float x0, float y0, float z0,
    float x1, float y1, float z1,
    float x2, float y2, float z2,
    uint32_t color
);

#endif
#ifndef Y3D_H
#define Y3D_H

#include <stdint.h>
#include "y3d_math.h"
#include "y3d_raster.h"
#include "y3d_depth.h"

/* Renderer information */
#define Y3D_VERSION_MAJOR 0
#define Y3D_VERSION_MINOR 1

/* Renderer initialization */
int y3d_init(void);
void y3d_shutdown(void);

/* Frame operations */
void y3d_begin_frame(uint32_t clear_color);
void y3d_end_frame(void);

/* Viewport */
void y3d_viewport(
    int x,
    int y,
    int width,
    int height
);

/* Basic 3D drawing */
void y3d_draw_triangle(
    y3d_vec3 a,
    y3d_vec3 b,
    y3d_vec3 c,
    uint32_t color
);

/* Backface culling (on by default). Front faces are
   counter-clockwise when seen from outside. */
void y3d_set_backface_culling(int enable);

/* Camera matrices */
void y3d_set_view(y3d_mat4 view);
void y3d_set_projection(y3d_mat4 projection);

/* Renderer state */
int y3d_is_initialized(void);

#endif
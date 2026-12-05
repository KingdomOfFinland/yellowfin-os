#ifndef Y3D_DEPTH_H
#define Y3D_DEPTH_H

#include <stdint.h>

/* Initialize the depth buffer to the requested dimensions. */
int y3d_depth_init(uint32_t width, uint32_t height);

/* Clear all depth values. */
void y3d_depth_clear(float depth);

/* Test and optionally write a depth value.
   Returns 1 if the fragment passes, otherwise 0. */
int y3d_depth_test(int x, int y, float depth);

/* Release the depth buffer. */
void y3d_depth_shutdown(void);

/* Read a depth value. */
float y3d_depth_get(int x, int y);

/* Direct access for the rasterizer inner loop.
   y3d_depth_data() returns NULL if the buffer is not initialized.
   Row stride (in floats) is y3d_depth_width(). */
float *y3d_depth_data(void);
uint32_t y3d_depth_width(void);
uint32_t y3d_depth_height(void);

#endif
#include "y3d.h"
#include "../graphics.h"

/* Renderer state */
static int y3d_ready;

static int vp_x;
static int vp_y;
static int vp_w;
static int vp_h;

static int cull_backfaces = 1;

static y3d_mat4 view_matrix;
static y3d_mat4 projection_matrix;
static y3d_mat4 viewproj_matrix;      /* projection * view */

typedef struct {
    float x, y, z;                    /* screen x/y, depth 0..1 */
} y3d_svert;

static void y3d_update_viewproj(void)
{
    viewproj_matrix =
        y3d_mat4_multiply(projection_matrix, view_matrix);
}

/* Initialize renderer. */
int y3d_init(void)
{
    uint32_t width = gfx_w();
    uint32_t height = gfx_h();

    if (!width || !height)
        return 0;

    if (!y3d_depth_init(width, height))
        return 0;

    vp_x = 0;
    vp_y = 0;
    vp_w = (int)width;
    vp_h = (int)height;

    view_matrix = y3d_mat4_identity();
    projection_matrix = y3d_mat4_identity();
    y3d_update_viewproj();

    cull_backfaces = 1;
    y3d_ready = 1;
    return 1;
}

/* Shut down renderer. */
void y3d_shutdown(void)
{
    y3d_depth_shutdown();
    y3d_ready = 0;
}

/* Begin frame. */
void y3d_begin_frame(uint32_t clear_color)
{
    if (!y3d_ready)
        return;

    y3d_raster_clear(clear_color);
    y3d_depth_clear(1.0f);
}

/* Present frame. */
void y3d_end_frame(void)
{
    if (!y3d_ready)
        return;

    gfx_flip();
}

/* Set viewport. */
void y3d_viewport(int x, int y, int width, int height)
{
    if (!y3d_ready || width <= 0 || height <= 0)
        return;

    vp_x = x;
    vp_y = y;
    vp_w = width;
    vp_h = height;
}

/* Set camera view matrix. */
void y3d_set_view(y3d_mat4 view)
{
    view_matrix = view;
    y3d_update_viewproj();
}

/* Set projection matrix. */
void y3d_set_projection(y3d_mat4 projection)
{
    projection_matrix = projection;
    y3d_update_viewproj();
}

/* Enable or disable backface culling (on by default). */
void y3d_set_backface_culling(int enable)
{
    cull_backfaces = enable ? 1 : 0;
}

/* Return renderer state. */
int y3d_is_initialized(void)
{
    return y3d_ready;
}

/*
 * Clip a triangle against the near plane (z + w >= 0) in clip
 * space. One plane turns a triangle into at most 4 vertices.
 * Returns the vertex count (0, 3 or 4). Winding is preserved.
 */
static int y3d_clip_near(const y3d_vec4 in[3], y3d_vec4 out[4])
{
    int n = 0;

    for (int i = 0; i < 3; i++) {
        y3d_vec4 a = in[i];
        y3d_vec4 b = in[(i + 1) % 3];

        float da = a.z + a.w;
        float db = b.z + b.w;

        int a_in = da >= 0.0f;
        int b_in = db >= 0.0f;

        if (a_in)
            out[n++] = a;

        if (a_in != b_in) {
            float t = da / (da - db);
            y3d_vec4 p;

            p.x = a.x + (b.x - a.x) * t;
            p.y = a.y + (b.y - a.y) * t;
            p.z = a.z + (b.z - a.z) * t;
            p.w = a.w + (b.w - a.w) * t;

            out[n++] = p;
        }
    }

    return n;
}

/* Clip-space vertex to screen space. Returns 0 if invalid. */
static int y3d_project(y3d_vec4 clip, y3d_svert *out)
{
    if (clip.w <= 0.000001f)
        return 0;

    float inv_w = 1.0f / clip.w;

    float nx = clip.x * inv_w;
    float ny = clip.y * inv_w;
    float nz = clip.z * inv_w;

    out->x = (float)vp_x + (nx * 0.5f + 0.5f) * (float)vp_w;
    out->y = (float)vp_y + (1.0f - (ny * 0.5f + 0.5f)) * (float)vp_h;
    out->z = nz * 0.5f + 0.5f;

    return 1;
}

/*
 * Cull and rasterize one screen-space triangle.
 * With y3d's conventions (counter-clockwise when seen from
 * outside, screen y pointing down), front faces have a
 * positive area.
 */
static void y3d_emit(
    const y3d_svert *a,
    const y3d_svert *b,
    const y3d_svert *c,
    uint32_t color)
{
    float area = (c->x - a->x) * (b->y - a->y) -
                 (c->y - a->y) * (b->x - a->x);

    if (area == 0.0f)
        return;

    if (cull_backfaces && area < 0.0f)
        return;

    y3d_raster_triangle_depth(
        a->x, a->y, a->z,
        b->x, b->y, b->z,
        c->x, c->y, c->z,
        color
    );
}

/*
 * Transform, clip, cull and draw a triangle.
 * Vertices must be counter-clockwise when seen from outside.
 */
void y3d_draw_triangle(
    y3d_vec3 a,
    y3d_vec3 b,
    y3d_vec3 c,
    uint32_t color)
{
    if (!y3d_ready)
        return;

    y3d_vec4 in[3];

    in[0].x = a.x; in[0].y = a.y; in[0].z = a.z; in[0].w = 1.0f;
    in[1].x = b.x; in[1].y = b.y; in[1].z = b.z; in[1].w = 1.0f;
    in[2].x = c.x; in[2].y = c.y; in[2].z = c.z; in[2].w = 1.0f;

    for (int i = 0; i < 3; i++)
        in[i] = y3d_mat4_transform(viewproj_matrix, in[i]);

    y3d_vec4 poly[4];
    int n = y3d_clip_near(in, poly);

    if (n < 3)
        return;

    y3d_svert s[4];

    for (int i = 0; i < n; i++) {
        if (!y3d_project(poly[i], &s[i]))
            return;
    }

    /* Fan-triangulate the clipped polygon. */
    y3d_emit(&s[0], &s[1], &s[2], color);

    if (n == 4)
        y3d_emit(&s[0], &s[2], &s[3], color);
}
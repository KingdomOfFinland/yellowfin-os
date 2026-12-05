#include "y3d_demo.h"
#include "y3d.h"
#include "../graphics.h"

#define Y3D_DEMO_PI 3.14159265358979323846f

static float angle_x;
static float angle_y;
static float angle_z;

static const y3d_vec3 cube_vertices[8] = {
    {-1.0f, -1.0f, -1.0f},
    { 1.0f, -1.0f, -1.0f},
    { 1.0f,  1.0f, -1.0f},
    {-1.0f,  1.0f, -1.0f},

    {-1.0f, -1.0f,  1.0f},
    { 1.0f, -1.0f,  1.0f},
    { 1.0f,  1.0f,  1.0f},
    {-1.0f,  1.0f,  1.0f}
};

/* Two triangles per face, counter-clockwise seen from outside. */
static const uint8_t cube_triangles[12][3] = {
    {0, 2, 1}, {0, 3, 2},
    {4, 5, 6}, {4, 6, 7},
    {0, 1, 5}, {0, 5, 4},
    {2, 3, 7}, {2, 7, 6},
    {0, 4, 7}, {0, 7, 3},
    {1, 2, 6}, {1, 6, 5}
};

static const uint32_t face_colors[6] = {
    0x00E85D5D,
    0x005D9CE8,
    0x005DE88A,
    0x00E8D45D,
    0x00B65DE8,
    0x005DE8E0
};

/* Scale the RGB channels of a 0x00RRGGBB colour by k (0..1). */
static uint32_t shade(uint32_t color, float k)
{
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;

    uint32_t r = (uint32_t)((float)((color >> 16) & 0xFF) * k);
    uint32_t g = (uint32_t)((float)((color >> 8) & 0xFF) * k);
    uint32_t b = (uint32_t)((float)(color & 0xFF) * k);

    return (color & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

int y3d_demo_init(void)
{
    if (!y3d_is_initialized()) {
        if (!y3d_init())
            return 0;
    }

    angle_x = 0.0f;
    angle_y = 0.0f;
    angle_z = 0.0f;

    return 1;
}

void y3d_demo_update(float delta_time)
{
    if (delta_time < 0.0f)
        return;

    angle_x += delta_time * 0.65f;
    angle_y += delta_time * 0.90f;
    angle_z += delta_time * 0.35f;

    /* Keep angles bounded. */
    if (angle_x > 6.2831853f) angle_x -= 6.2831853f;
    if (angle_y > 6.2831853f) angle_y -= 6.2831853f;
    if (angle_z > 6.2831853f) angle_z -= 6.2831853f;
}

void y3d_demo_render(void)
{
    if (!y3d_is_initialized())
        return;

    uint32_t width = gfx_w();
    uint32_t height = gfx_h();

    if (!width || !height)
        return;

    y3d_begin_frame(0x00182030);

    y3d_mat4 rx = y3d_mat4_rotate_x(angle_x);
    y3d_mat4 ry = y3d_mat4_rotate_y(angle_y);
    y3d_mat4 rz = y3d_mat4_rotate_z(angle_z);

    y3d_mat4 rotation =
        y3d_mat4_multiply(rz,
            y3d_mat4_multiply(ry, rx));

    /* The perspective matrix now has the correct field of view
       (it used tan instead of cot before), so the cube is
       larger on screen; move it back a little. */
    y3d_mat4 translation =
        y3d_mat4_translate(0.0f, 0.0f, -5.5f);

    y3d_mat4 model =
        y3d_mat4_multiply(translation, rotation);

    y3d_set_view(y3d_mat4_identity());

    y3d_set_projection(
        y3d_mat4_perspective(
            Y3D_DEMO_PI / 3.0f,
            (float)width / (float)height,
            0.1f,
            100.0f
        )
    );

    /* Transform the 8 corners once instead of 36 times. */
    y3d_vec3 world[8];

    for (int i = 0; i < 8; i++) {
        y3d_vec4 v = {
            cube_vertices[i].x,
            cube_vertices[i].y,
            cube_vertices[i].z,
            1.0f
        };

        v = y3d_mat4_transform(model, v);

        world[i].x = v.x;
        world[i].y = v.y;
        world[i].z = v.z;
    }

    /* Direction towards the light (view space = world space here). */
    y3d_vec3 light_dir = {0.35f, 0.55f, 0.75f};
    light_dir = y3d_vec3_normalize(light_dir);

    for (int i = 0; i < 12; i++) {
        y3d_vec3 a = world[cube_triangles[i][0]];
        y3d_vec3 b = world[cube_triangles[i][1]];
        y3d_vec3 c = world[cube_triangles[i][2]];

        /* Flat shading: outward normal from the winding order. */
        y3d_vec3 n = y3d_vec3_normalize(
            y3d_vec3_cross(
                y3d_vec3_sub(b, a),
                y3d_vec3_sub(c, a)));

        float diffuse = y3d_vec3_dot(n, light_dir);

        if (diffuse < 0.0f)
            diffuse = 0.0f;

        float light = 0.25f + 0.75f * diffuse;

        y3d_draw_triangle(
            a, b, c,
            shade(face_colors[i / 2], light)
        );
    }

    y3d_end_frame();
}

void y3d_demo_shutdown(void)
{
    y3d_shutdown();
}
#include "y3d_math.h"

#define Y3D_PI 3.14159265358979323846f

static float y3d_sqrt(float value)
{
    float result;

    if (value <= 0.0f)
        return 0.0f;

    __asm__ volatile (
        "flds %1\n"
        "fsqrt\n"
        "fstps %0\n"
        : "=m"(result)
        : "m"(value)
    );

    return result;
}

static void y3d_sincos(float angle, float *s, float *c)
{
    float sv, cv;

    __asm__ volatile (
        "flds %2\n"
        "fsincos\n"          /* ST(0) = cos, ST(1) = sin */
        "fstps %0\n"         /* cos -> cv */
        "fstps %1\n"         /* sin -> sv */
        : "=m"(cv), "=m"(sv)
        : "m"(angle)
        : "st", "st(1)"
    );

    *s = sv;
    *c = cv;
}

/* Vector operations */

y3d_vec3 y3d_vec3_add(y3d_vec3 a, y3d_vec3 b)
{
    y3d_vec3 r = {a.x+b.x, a.y+b.y, a.z+b.z};
    return r;
}

y3d_vec3 y3d_vec3_sub(y3d_vec3 a, y3d_vec3 b)
{
    y3d_vec3 r = {a.x-b.x, a.y-b.y, a.z-b.z};
    return r;
}

y3d_vec3 y3d_vec3_scale(y3d_vec3 v, float s)
{
    y3d_vec3 r = {v.x*s, v.y*s, v.z*s};
    return r;
}

float y3d_vec3_dot(y3d_vec3 a, y3d_vec3 b)
{
    return a.x*b.x + a.y*b.y + a.z*b.z;
}

y3d_vec3 y3d_vec3_cross(y3d_vec3 a, y3d_vec3 b)
{
    y3d_vec3 r = {
        a.y*b.z - a.z*b.y,
        a.z*b.x - a.x*b.z,
        a.x*b.y - a.y*b.x
    };
    return r;
}

float y3d_vec3_length(y3d_vec3 v)
{
    return y3d_sqrt(y3d_vec3_dot(v, v));
}

y3d_vec3 y3d_vec3_normalize(y3d_vec3 v)
{
    float len = y3d_vec3_length(v);

    if (len <= 0.000001f)
        return (y3d_vec3){0.0f, 0.0f, 0.0f};

    return y3d_vec3_scale(v, 1.0f / len);
}

/* Matrix operations */

y3d_mat4 y3d_mat4_identity(void)
{
    y3d_mat4 r = {0};

    r.m[0][0] = 1.0f;
    r.m[1][1] = 1.0f;
    r.m[2][2] = 1.0f;
    r.m[3][3] = 1.0f;

    return r;
}

y3d_mat4 y3d_mat4_multiply(y3d_mat4 a, y3d_mat4 b)
{
    y3d_mat4 r = {0};

    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            for (int k = 0; k < 4; k++)
                r.m[i][j] += a.m[i][k] * b.m[k][j];

    return r;
}

y3d_vec4 y3d_mat4_transform(y3d_mat4 m, y3d_vec4 v)
{
    y3d_vec4 r;

    r.x = m.m[0][0]*v.x + m.m[0][1]*v.y +
          m.m[0][2]*v.z + m.m[0][3]*v.w;

    r.y = m.m[1][0]*v.x + m.m[1][1]*v.y +
          m.m[1][2]*v.z + m.m[1][3]*v.w;

    r.z = m.m[2][0]*v.x + m.m[2][1]*v.y +
          m.m[2][2]*v.z + m.m[2][3]*v.w;

    r.w = m.m[3][0]*v.x + m.m[3][1]*v.y +
          m.m[3][2]*v.z + m.m[3][3]*v.w;

    return r;
}

y3d_mat4 y3d_mat4_translate(float x, float y, float z)
{
    y3d_mat4 r = y3d_mat4_identity();

    r.m[0][3] = x;
    r.m[1][3] = y;
    r.m[2][3] = z;

    return r;
}

y3d_mat4 y3d_mat4_scale(float x, float y, float z)
{
    y3d_mat4 r = {0};

    r.m[0][0] = x;
    r.m[1][1] = y;
    r.m[2][2] = z;
    r.m[3][3] = 1.0f;

    return r;
}

y3d_mat4 y3d_mat4_rotate_x(float radians)
{
    float s, c;
    y3d_sincos(radians, &s, &c);

    y3d_mat4 r = y3d_mat4_identity();

    r.m[1][1] = c;
    r.m[1][2] = -s;
    r.m[2][1] = s;
    r.m[2][2] = c;

    return r;
}

y3d_mat4 y3d_mat4_rotate_y(float radians)
{
    float s, c;
    y3d_sincos(radians, &s, &c);

    y3d_mat4 r = y3d_mat4_identity();

    r.m[0][0] = c;
    r.m[0][2] = s;
    r.m[2][0] = -s;
    r.m[2][2] = c;

    return r;
}

y3d_mat4 y3d_mat4_rotate_z(float radians)
{
    float s, c;
    y3d_sincos(radians, &s, &c);

    y3d_mat4 r = y3d_mat4_identity();

    r.m[0][0] = c;
    r.m[0][1] = -s;
    r.m[1][0] = s;
    r.m[1][1] = c;

    return r;
}

y3d_mat4 y3d_mat4_perspective(
    float fov_radians,
    float aspect,
    float near_plane,
    float far_plane)
{
    float s, c;
    y3d_sincos(fov_radians * 0.5f, &s, &c);

    y3d_mat4 r = {0};

    if (aspect <= 0.0f || near_plane <= 0.0f ||
        far_plane <= near_plane || s == 0.0f)
        return r;

    float f = c / s;

    r.m[0][0] = f / aspect;
    r.m[1][1] = f;
    r.m[2][2] = (far_plane + near_plane) /
                (near_plane - far_plane);
    r.m[2][3] = (2.0f * far_plane * near_plane) /
                (near_plane - far_plane);
    r.m[3][2] = -1.0f;

    return r;
}
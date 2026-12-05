#ifndef Y3D_MATH_H
#define Y3D_MATH_H

typedef struct {
    float x, y, z;
} y3d_vec3;

typedef struct {
    float x, y, z, w;
} y3d_vec4;

typedef struct {
    float m[4][4];
} y3d_mat4;

/* Vector operations */
y3d_vec3 y3d_vec3_add(y3d_vec3 a, y3d_vec3 b);
y3d_vec3 y3d_vec3_sub(y3d_vec3 a, y3d_vec3 b);
y3d_vec3 y3d_vec3_scale(y3d_vec3 v, float s);
float y3d_vec3_dot(y3d_vec3 a, y3d_vec3 b);
y3d_vec3 y3d_vec3_cross(y3d_vec3 a, y3d_vec3 b);
float y3d_vec3_length(y3d_vec3 v);
y3d_vec3 y3d_vec3_normalize(y3d_vec3 v);

/* Matrix operations */
y3d_mat4 y3d_mat4_identity(void);
y3d_mat4 y3d_mat4_multiply(y3d_mat4 a, y3d_mat4 b);
y3d_vec4 y3d_mat4_transform(y3d_mat4 m, y3d_vec4 v);

y3d_mat4 y3d_mat4_translate(float x, float y, float z);
y3d_mat4 y3d_mat4_scale(float x, float y, float z);
y3d_mat4 y3d_mat4_rotate_x(float radians);
y3d_mat4 y3d_mat4_rotate_y(float radians);
y3d_mat4 y3d_mat4_rotate_z(float radians);

y3d_mat4 y3d_mat4_perspective(
    float fov_radians,
    float aspect,
    float near_plane,
    float far_plane
);

#endif
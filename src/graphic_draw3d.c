/* SPDX-License-Identifier: MIT */
#include <math.h>
#include <stddef.h>

#include "graphic_internal.h"
#include "graphic_camera.h"
#include "graphic_texture.h"

/*
 * Three dimensional shapes, built from the same immediate mode calls
 * as everything else. No Vulkan, no vertex buffers of their own: a
 * scene of these is still one submit.
 */

static void color_apply3d(graphic_color_t color)
{
    graphic_color4ub(color.r, color.g, color.b, color.a);
}

/*
 * The normal is sticky like the colour, so on a curved surface every
 * vertex names its own. Set once per triangle, all three corners
 * would carry the first one's, and a custom shader lighting the
 * shape would see it faceted.
 */
static void vertex_normal(vec3_t position, vec3_t normal)
{
    graphic_normal3f(normal.x, normal.y, normal.z);
    graphic_vertex3f(position.x, position.y, position.z);
}

/*
 * Any vector perpendicular to the direction will do for the first
 * basis vector. Crossing with the world up fails when the direction is
 * the world up, hence the fallback.
 */
static void basis_from_direction(vec3_t  direction,
                                 vec3_t *right,
                                 vec3_t *up)
{
    vec3_t reference = { 0.0f, 1.0f, 0.0f };

    direction = vec3_normalize(direction);

    if (fabsf(direction.y) > 0.99f)
        reference = (vec3_t){ 1.0f, 0.0f, 0.0f };

    *right = vec3_normalize(vec3_cross(direction, reference));
    *up    = vec3_normalize(vec3_cross(*right, direction));
}

/* ------------------------------------------------------------------ */
/* lines, points and triangles                                        */
/* ------------------------------------------------------------------ */

void graphic_draw_line3d(vec3_t start, vec3_t end, graphic_color_t color)
{
    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);
    graphic_vertex3f(start.x, start.y, start.z);
    graphic_vertex3f(end.x, end.y, end.z);
    graphic_end();
}

/* a tiny cross, since the pipeline has no point topology */
void graphic_draw_point3d(vec3_t position, graphic_color_t color)
{
    const float size = 0.05f;

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);

    graphic_vertex3f(position.x - size, position.y, position.z);
    graphic_vertex3f(position.x + size, position.y, position.z);
    graphic_vertex3f(position.x, position.y - size, position.z);
    graphic_vertex3f(position.x, position.y + size, position.z);
    graphic_vertex3f(position.x, position.y, position.z - size);
    graphic_vertex3f(position.x, position.y, position.z + size);

    graphic_end();
}

void graphic_draw_circle3d(vec3_t          center,
                           float           radius,
                           vec3_t          rotation_axis,
                           float           rotation_angle,
                           graphic_color_t color)
{
    const int segments = 36;
    mat4_t rotation = mat4_rotate_get(rotation_axis, rotation_angle * DEG2RAD);
    int       i;

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);

    for (i = 0; i < segments; i++) {
        float  a      = (float)i * 360.0f / (float)segments * DEG2RAD;
        float  b      = (float)(i + 1) * 360.0f / (float)segments * DEG2RAD;
        vec3_t first  = { sinf(a) * radius, cosf(a) * radius, 0.0f };
        vec3_t second = { sinf(b) * radius, cosf(b) * radius, 0.0f };

        first  = vec3_add(center, vec3_transform(first, rotation));
        second = vec3_add(center, vec3_transform(second, rotation));

        graphic_vertex3f(first.x, first.y, first.z);
        graphic_vertex3f(second.x, second.y, second.z);
    }

    graphic_end();
}

void graphic_draw_triangle3d(vec3_t          v1,
                             vec3_t          v2,
                             vec3_t          v3,
                             graphic_color_t color)
{
    graphic_begin(GRAPHIC_DRAW_TRIANGLES);
    color_apply3d(color);
    graphic_vertex3f(v1.x, v1.y, v1.z);
    graphic_vertex3f(v2.x, v2.y, v2.z);
    graphic_vertex3f(v3.x, v3.y, v3.z);
    graphic_end();
}

void graphic_draw_triangle_strip3d(const vec3_t   *points,
                                   int             point_count,
                                   graphic_color_t color)
{
    int i;

    if (points == NULL || point_count < 3)
        return;

    graphic_begin(GRAPHIC_DRAW_TRIANGLES);
    color_apply3d(color);

    /* every other triangle is reversed, as a real strip would be */
    for (i = 2; i < point_count; i++) {
        if (i % 2 == 0) {
            graphic_vertex3f(points[i].x, points[i].y, points[i].z);
            graphic_vertex3f(points[i - 2].x, points[i - 2].y, points[i - 2].z);
            graphic_vertex3f(points[i - 1].x, points[i - 1].y, points[i - 1].z);
        } else {
            graphic_vertex3f(points[i].x, points[i].y, points[i].z);
            graphic_vertex3f(points[i - 1].x, points[i - 1].y, points[i - 1].z);
            graphic_vertex3f(points[i - 2].x, points[i - 2].y, points[i - 2].z);
        }
    }

    graphic_end();
}

/* ------------------------------------------------------------------ */
/* cubes                                                              */
/* ------------------------------------------------------------------ */

void graphic_draw_cube_v(vec3_t          position,
                         vec3_t          size,
                         graphic_color_t color)
{
    float x = size.x / 2.0f;
    float y = size.y / 2.0f;
    float z = size.z / 2.0f;

    graphic_matrix_push();
    graphic_translatef(position.x, position.y, position.z);

    graphic_begin(GRAPHIC_DRAW_QUADS);
    color_apply3d(color);

    graphic_normal3f(0.0f, 0.0f, 1.0f);
    graphic_vertex3f(-x, -y,  z);
    graphic_vertex3f( x, -y,  z);
    graphic_vertex3f( x,  y,  z);
    graphic_vertex3f(-x,  y,  z);

    graphic_normal3f(0.0f, 0.0f, -1.0f);
    graphic_vertex3f( x, -y, -z);
    graphic_vertex3f(-x, -y, -z);
    graphic_vertex3f(-x,  y, -z);
    graphic_vertex3f( x,  y, -z);

    graphic_normal3f(0.0f, 1.0f, 0.0f);
    graphic_vertex3f(-x,  y,  z);
    graphic_vertex3f( x,  y,  z);
    graphic_vertex3f( x,  y, -z);
    graphic_vertex3f(-x,  y, -z);

    graphic_normal3f(0.0f, -1.0f, 0.0f);
    graphic_vertex3f(-x, -y, -z);
    graphic_vertex3f( x, -y, -z);
    graphic_vertex3f( x, -y,  z);
    graphic_vertex3f(-x, -y,  z);

    graphic_normal3f(1.0f, 0.0f, 0.0f);
    graphic_vertex3f( x, -y,  z);
    graphic_vertex3f( x, -y, -z);
    graphic_vertex3f( x,  y, -z);
    graphic_vertex3f( x,  y,  z);

    graphic_normal3f(-1.0f, 0.0f, 0.0f);
    graphic_vertex3f(-x, -y, -z);
    graphic_vertex3f(-x, -y,  z);
    graphic_vertex3f(-x,  y,  z);
    graphic_vertex3f(-x,  y, -z);

    graphic_end();
    graphic_matrix_pop();
}

void graphic_draw_cube(vec3_t          position,
                       float           width,
                       float           height,
                       float           length,
                       graphic_color_t color)
{
    graphic_draw_cube_v(position, (vec3_t){ width, height, length }, color);
}

void graphic_draw_cube_wires_v(vec3_t          position,
                               vec3_t          size,
                               graphic_color_t color)
{
    float x = size.x / 2.0f;
    float y = size.y / 2.0f;
    float z = size.z / 2.0f;

    graphic_matrix_push();
    graphic_translatef(position.x, position.y, position.z);

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);

    /* the four verticals, then the two rings */
    graphic_vertex3f(-x, -y, -z); graphic_vertex3f(-x,  y, -z);
    graphic_vertex3f( x, -y, -z); graphic_vertex3f( x,  y, -z);
    graphic_vertex3f( x, -y,  z); graphic_vertex3f( x,  y,  z);
    graphic_vertex3f(-x, -y,  z); graphic_vertex3f(-x,  y,  z);

    graphic_vertex3f(-x, -y, -z); graphic_vertex3f( x, -y, -z);
    graphic_vertex3f( x, -y, -z); graphic_vertex3f( x, -y,  z);
    graphic_vertex3f( x, -y,  z); graphic_vertex3f(-x, -y,  z);
    graphic_vertex3f(-x, -y,  z); graphic_vertex3f(-x, -y, -z);

    graphic_vertex3f(-x,  y, -z); graphic_vertex3f( x,  y, -z);
    graphic_vertex3f( x,  y, -z); graphic_vertex3f( x,  y,  z);
    graphic_vertex3f( x,  y,  z); graphic_vertex3f(-x,  y,  z);
    graphic_vertex3f(-x,  y,  z); graphic_vertex3f(-x,  y, -z);

    graphic_end();
    graphic_matrix_pop();
}

void graphic_draw_cube_wires(vec3_t          position,
                             float           width,
                             float           height,
                             float           length,
                             graphic_color_t color)
{
    graphic_draw_cube_wires_v(position,
                              (vec3_t){ width, height, length },
                              color);
}

void graphic_draw_bounding_box(bounding_box_t box, graphic_color_t color)
{
    vec3_t center = vec3_scale(vec3_add(box.min, box.max), 0.5f);
    vec3_t size   = vec3_subtract(box.max, box.min);

    graphic_draw_cube_wires_v(center, size, color);
}

/* ------------------------------------------------------------------ */
/* spheres                                                            */
/* ------------------------------------------------------------------ */

static vec3_t sphere_point(float radius,
                           int   ring,
                           int   slice,
                           int   rings,
                           int   slices)
{
    float  phi   = (float)ring * 180.0f / (float)rings * DEG2RAD;
    float  theta = (float)slice * 360.0f / (float)slices * DEG2RAD;
    vec3_t point;

    point.x = radius * sinf(phi) * sinf(theta);
    point.y = radius * cosf(phi);
    point.z = radius * sinf(phi) * cosf(theta);

    return point;
}

void graphic_draw_sphere_ex(vec3_t          center,
                            float           radius,
                            int             rings,
                            int             slices,
                            graphic_color_t color)
{
    int ring;
    int slice;

    if (rings < 3)
        rings = 3;
    if (slices < 3)
        slices = 3;

    graphic_matrix_push();
    graphic_translatef(center.x, center.y, center.z);

    graphic_begin(GRAPHIC_DRAW_TRIANGLES);
    color_apply3d(color);

    for (ring = 0; ring < rings; ring++) {
        for (slice = 0; slice < slices; slice++) {
            vec3_t a = sphere_point(radius, ring, slice, rings, slices);
            vec3_t b = sphere_point(radius, ring + 1, slice, rings, slices);
            vec3_t c = sphere_point(radius, ring + 1, slice + 1, rings, slices);
            vec3_t d = sphere_point(radius, ring, slice + 1, rings, slices);

            /*
             * Counter clockwise seen from outside, which is
             * what the pipeline treats as the front face.
             * Wound the other way the sphere shows only its
             * far surface and everything in between shows
             * through it. The poles collapse to a point, so
             * one of the two triangles there is left out as
             * degenerate. On a sphere the normal is the
             * point itself, scaled to unit length.
             */
            if (ring > 0) {
                vertex_normal(a, vec3_scale(a, 1.0f / radius));
                vertex_normal(c, vec3_scale(c, 1.0f / radius));
                vertex_normal(d, vec3_scale(d, 1.0f / radius));
            }

            if (ring < rings - 1) {
                vertex_normal(a, vec3_scale(a, 1.0f / radius));
                vertex_normal(b, vec3_scale(b, 1.0f / radius));
                vertex_normal(c, vec3_scale(c, 1.0f / radius));
            }
        }
    }

    graphic_end();
    graphic_matrix_pop();
}

void graphic_draw_sphere(vec3_t center, float radius, graphic_color_t color)
{
    graphic_draw_sphere_ex(center, radius, 16, 16, color);
}

void graphic_draw_sphere_wires(vec3_t          center,
                               float           radius,
                               int             rings,
                               int             slices,
                               graphic_color_t color)
{
    int ring;
    int slice;

    if (rings < 3)
        rings = 3;
    if (slices < 3)
        slices = 3;

    graphic_matrix_push();
    graphic_translatef(center.x, center.y, center.z);

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);

    for (ring = 0; ring <= rings; ring++) {
        for (slice = 0; slice < slices; slice++) {
            vec3_t a     = sphere_point(radius, ring, slice, rings, slices);
            vec3_t along = sphere_point(radius, ring, slice + 1, rings, slices);

            graphic_vertex3f(a.x, a.y, a.z);
            graphic_vertex3f(along.x, along.y, along.z);

            if (ring < rings) {
                vec3_t down = sphere_point(radius,
                                           ring + 1,
                                           slice,
                                           rings,
                                           slices);

                graphic_vertex3f(a.x, a.y, a.z);
                graphic_vertex3f(down.x, down.y, down.z);
            }
        }
    }

    graphic_end();
    graphic_matrix_pop();
}

/* ------------------------------------------------------------------ */
/* cylinders, cones and capsules                                      */
/* ------------------------------------------------------------------ */

/*
 * The general case: a truncated cone between two arbitrary points. A
 * radius of zero at one end makes it a cone, equal radii a cylinder,
 * which is why the axis aligned versions below just call through.
 */
void graphic_draw_cylinder_ex(vec3_t          start,
                              vec3_t          end,
                              float           start_radius,
                              float           end_radius,
                              int             sides,
                              graphic_color_t color)
{
    vec3_t direction = vec3_subtract(end, start);
    vec3_t right;
    vec3_t up;
    vec3_t axis;
    float  length;
    float  slope;
    int    i;

    if (sides < 3)
        sides = 3;

    if (vec3_length(direction) < MATH_EPSILON)
        return;

    basis_from_direction(direction, &right, &up);
    axis   = vec3_normalize(direction);
    length = vec3_length(direction);
    slope  = start_radius - end_radius;

    graphic_begin(GRAPHIC_DRAW_TRIANGLES);
    color_apply3d(color);

    for (i = 0; i < sides; i++) {
        float a = (float)i * 360.0f / (float)sides * DEG2RAD;
        float b = (float)(i + 1) * 360.0f / (float)sides * DEG2RAD;
        vec3_t offset_a = vec3_add(vec3_scale(right, cosf(a)),
                                   vec3_scale(up, sinf(a)));
        vec3_t offset_b = vec3_add(vec3_scale(right, cosf(b)),
                                   vec3_scale(up, sinf(b)));
        vec3_t bottom_a = vec3_add(start, vec3_scale(offset_a, start_radius));
        vec3_t bottom_b = vec3_add(start, vec3_scale(offset_b, start_radius));
        vec3_t top_a    = vec3_add(end, vec3_scale(offset_a, end_radius));
        vec3_t top_b    = vec3_add(end, vec3_scale(offset_b, end_radius));
        vec3_t normal_a;
        vec3_t normal_b;

        /*
         * The wall's normal leans along the axis by as much as
         * the radius shrinks over the length, which is what makes
         * it right for a cone as well as a cylinder.
         */
        normal_a = vec3_normalize(vec3_add(vec3_scale(offset_a, length),
                                           vec3_scale(axis, slope)));
        normal_b = vec3_normalize(vec3_add(vec3_scale(offset_b, length),
                                           vec3_scale(axis, slope)));

        /* the wall, counter clockwise seen from outside */
        if (start_radius > 0.0f) {
            vertex_normal(bottom_a, normal_a);
            vertex_normal(top_b, normal_b);
            vertex_normal(bottom_b, normal_b);
        }

        if (end_radius > 0.0f) {
            vertex_normal(bottom_a, normal_a);
            vertex_normal(top_a, normal_a);
            vertex_normal(top_b, normal_b);
        }

        /* and the caps, which face the other way from each other */
        if (start_radius > 0.0f) {
            vertex_normal(start, vec3_scale(axis, -1.0f));
            vertex_normal(bottom_a, vec3_scale(axis, -1.0f));
            vertex_normal(bottom_b, vec3_scale(axis, -1.0f));
        }

        if (end_radius > 0.0f) {
            vertex_normal(end, axis);
            vertex_normal(top_b, axis);
            vertex_normal(top_a, axis);
        }
    }

    graphic_end();
}

void graphic_draw_cylinder(vec3_t          position,
                           float           radius_top,
                           float           radius_bottom,
                           float           height,
                           int             slices,
                           graphic_color_t color)
{
    vec3_t start = position;
    vec3_t end   = { position.x, position.y + height, position.z };

    graphic_draw_cylinder_ex(start,
                             end,
                             radius_bottom,
                             radius_top,
                             slices,
                             color);
}

void graphic_draw_cylinder_wires_ex(vec3_t          start,
                                    vec3_t          end,
                                    float           start_radius,
                                    float           end_radius,
                                    int             sides,
                                    graphic_color_t color)
{
    vec3_t direction = vec3_subtract(end, start);
    vec3_t right;
    vec3_t up;
    int    i;

    if (sides < 3)
        sides = 3;

    if (vec3_length(direction) < MATH_EPSILON)
        return;

    basis_from_direction(direction, &right, &up);

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);

    for (i = 0; i < sides; i++) {
        float a = (float)i * 360.0f / (float)sides * DEG2RAD;
        float b = (float)(i + 1) * 360.0f / (float)sides * DEG2RAD;
        vec3_t offset_a = vec3_add(vec3_scale(right, cosf(a)),
                                   vec3_scale(up, sinf(a)));
        vec3_t offset_b = vec3_add(vec3_scale(right, cosf(b)),
                                   vec3_scale(up, sinf(b)));
        vec3_t bottom_a = vec3_add(start, vec3_scale(offset_a, start_radius));
        vec3_t bottom_b = vec3_add(start, vec3_scale(offset_b, start_radius));
        vec3_t top_a    = vec3_add(end, vec3_scale(offset_a, end_radius));
        vec3_t top_b    = vec3_add(end, vec3_scale(offset_b, end_radius));

        graphic_vertex3f(bottom_a.x, bottom_a.y, bottom_a.z);
        graphic_vertex3f(bottom_b.x, bottom_b.y, bottom_b.z);
        graphic_vertex3f(top_a.x, top_a.y, top_a.z);
        graphic_vertex3f(top_b.x, top_b.y, top_b.z);
        graphic_vertex3f(bottom_a.x, bottom_a.y, bottom_a.z);
        graphic_vertex3f(top_a.x, top_a.y, top_a.z);
    }

    graphic_end();
}

void graphic_draw_cylinder_wires(vec3_t          position,
                                 float           radius_top,
                                 float           radius_bottom,
                                 float           height,
                                 int             slices,
                                 graphic_color_t color)
{
    vec3_t end = { position.x, position.y + height, position.z };

    graphic_draw_cylinder_wires_ex(position,
                                   end,
                                   radius_bottom,
                                   radius_top,
                                   slices,
                                   color);
}

/*
 * A capsule is the cylinder between the two points plus a hemisphere
 * at each end, oriented along the segment rather than the world axes.
 */
static void hemisphere_draw(vec3_t          center,
                            vec3_t          axis,
                            float           radius,
                            int             slices,
                            int             rings,
                            bool            wires,
                            graphic_color_t color)
{
    vec3_t right;
    vec3_t up;
    int    ring;
    int    slice;

    basis_from_direction(axis, &right, &up);
    axis = vec3_normalize(axis);

    graphic_begin(wires ? GRAPHIC_DRAW_LINES : GRAPHIC_DRAW_TRIANGLES);
    color_apply3d(color);

    for (ring = 0; ring < rings; ring++) {
        for (slice = 0; slice < slices; slice++) {
            float  phi0 = (float)ring * 90.0f / (float)rings * DEG2RAD;
            float  phi1 = (float)(ring + 1) * 90.0f / (float)rings * DEG2RAD;
            float  th0  = (float)slice * 360.0f / (float)slices * DEG2RAD;
            float  th1  = (float)(slice + 1) * 360.0f / (float)slices * DEG2RAD;
            vec3_t corner[4];
            vec3_t normal[4];
            int    i;

            /* ring, slice pairs in the local frame */
            const float phi[4]   = { phi0, phi0, phi1, phi1 };
            const float theta[4] = {  th0,  th1,  th1,  th0 };

            for (i = 0; i < 4; i++) {
                vec3_t offset = vec3_add(vec3_scale(right,
                                                    cosf(theta[i]) *
                                                    sinf(phi[i])),
                                         vec3_scale(up,
                                                    sinf(theta[i]) *
                                                    sinf(phi[i])));

                offset = vec3_add(offset, vec3_scale(axis, cosf(phi[i])));
                /* as on the sphere, the normal is the offset */
                normal[i] = offset;
                corner[i] = vec3_add(center, vec3_scale(offset, radius));
            }

            if (wires) {
                graphic_vertex3f(corner[0].x, corner[0].y, corner[0].z);
                graphic_vertex3f(corner[1].x, corner[1].y, corner[1].z);
                graphic_vertex3f(corner[0].x, corner[0].y, corner[0].z);
                graphic_vertex3f(corner[3].x, corner[3].y, corner[3].z);
            } else {
                static const int order[] = { 0, 1, 2, 0, 2, 3 };

                for (i = 0; i < 6; i++)
                    vertex_normal(corner[order[i]], normal[order[i]]);
            }
        }
    }

    graphic_end();
}

void graphic_draw_capsule(vec3_t          start,
                          vec3_t          end,
                          float           radius,
                          int             slices,
                          int             rings,
                          graphic_color_t color)
{
    vec3_t direction = vec3_subtract(end, start);

    if (slices < 3)
        slices = 3;
    if (rings < 2)
        rings = 2;

    if (vec3_length(direction) < MATH_EPSILON) {
        graphic_draw_sphere_ex(start, radius, rings * 2, slices, color);
        return;
    }

    graphic_draw_cylinder_ex(start, end, radius, radius, slices, color);
    hemisphere_draw(end, direction, radius, slices, rings, false, color);
    hemisphere_draw(start,
                    vec3_scale(direction, -1.0f),
                    radius,
                    slices,
                    rings,
                    false,
                    color);
}

void graphic_draw_capsule_wires(vec3_t          start,
                                vec3_t          end,
                                float           radius,
                                int             slices,
                                int             rings,
                                graphic_color_t color)
{
    vec3_t direction = vec3_subtract(end, start);

    if (slices < 3)
        slices = 3;
    if (rings < 2)
        rings = 2;

    if (vec3_length(direction) < MATH_EPSILON) {
        graphic_draw_sphere_wires(start, radius, rings * 2, slices, color);
        return;
    }

    graphic_draw_cylinder_wires_ex(start, end, radius, radius, slices, color);
    hemisphere_draw(end, direction, radius, slices, rings, true, color);
    hemisphere_draw(start,
                    vec3_scale(direction, -1.0f),
                    radius,
                    slices,
                    rings,
                    true,
                    color);
}

/* ------------------------------------------------------------------ */
/* ground and scaffolding                                             */
/* ------------------------------------------------------------------ */

void graphic_draw_plane(vec3_t center, vec2_t size, graphic_color_t color)
{
    float x = size.x / 2.0f;
    float z = size.y / 2.0f;

    graphic_matrix_push();
    graphic_translatef(center.x, center.y, center.z);

    graphic_begin(GRAPHIC_DRAW_QUADS);
    color_apply3d(color);
    graphic_normal3f(0.0f, 1.0f, 0.0f);
    graphic_vertex3f(-x, 0.0f, -z);
    graphic_vertex3f(-x, 0.0f,  z);
    graphic_vertex3f( x, 0.0f,  z);
    graphic_vertex3f( x, 0.0f, -z);
    graphic_end();

    graphic_matrix_pop();
}

/* a unit long ray would be invisible, so it is drawn far enough to see */
void graphic_draw_ray(ray_t ray, graphic_color_t color)
{
    const float length = 1000.0f;

    graphic_begin(GRAPHIC_DRAW_LINES);
    color_apply3d(color);
    graphic_vertex3f(ray.position.x, ray.position.y, ray.position.z);
    graphic_vertex3f(ray.position.x + ray.direction.x * length,
                     ray.position.y + ray.direction.y * length,
                     ray.position.z + ray.direction.z * length);
    graphic_end();
}

void graphic_draw_grid(int slices, float spacing)
{
    float half = (float)slices * spacing / 2.0f;
    int   i;

    graphic_begin(GRAPHIC_DRAW_LINES);

    for (i = 0; i <= slices; i++) {
        float offset = -half + (float)i * spacing;

        /*
         * The two lines through the origin are brighter, as a
         * marker. With an odd number of slices no line passes
         * through it, and none is marked.
         */
        if (slices % 2 == 0 && i == slices / 2)
            graphic_color4ub(160, 160, 170, 255);
        else
            graphic_color4ub(80, 84, 96, 255);

        graphic_vertex3f(offset, 0.0f, -half);
        graphic_vertex3f(offset, 0.0f, half);
        graphic_vertex3f(-half, 0.0f, offset);
        graphic_vertex3f(half, 0.0f, offset);
    }

    graphic_end();
}

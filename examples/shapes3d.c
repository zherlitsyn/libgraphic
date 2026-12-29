/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include "graphic.h"

/*
 * Every 3D primitive. Picking, a ray cast from the pointer, arrives
 * with the intersection tests.
 */

static const graphic_color_t white = { 235, 237, 245, 255 };
static const graphic_color_t grey  = { 120, 126, 145, 255 };
static const graphic_color_t red   = { 220,  70,  70, 255 };
static const graphic_color_t green = {  70, 200, 120, 255 };
static const graphic_color_t blue  = {  80, 130, 240, 255 };
static const graphic_color_t amber = { 240, 180,  60, 255 };

int main(void)
{
    graphic_color_t    background    = { 20, 22, 30, 255 };
    graphic_camera3d_t camera;
    vec3_t             sphere_center = { -4.0f, 1.0f, -2.0f };
    bounding_box_t     cube_box;
    float              sphere_radius = 1.2f;
    bool               sphere_hit    = false;
    bool               cube_hit      = false;
    char status[128] = "picking arrives with the collision tests";

    camera.position   = (vec3_t){ 8.0f, 6.0f, 8.0f };
    camera.target     = (vec3_t){ 0.0f, 1.0f, 0.0f };
    camera.up         = (vec3_t){ 0.0f, 1.0f, 0.0f };
    camera.fovy       = 45.0f;
    camera.projection = GRAPHIC_CAMERA_PERSPECTIVE;

    cube_box.min = (vec3_t){ -1.0f, 0.0f, -1.0f };
    cube_box.max = (vec3_t){ 1.0f, 2.0f, 1.0f };

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE | GRAPHIC_WINDOW_VSYNC |
                             GRAPHIC_WINDOW_MSAA_4X |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(1000, 680, "graphic - 3d shapes"))
        return 1;

    printf("multisampling: %dx\n", graphic_window_msaa_samples_get());

    graphic_fps_target_set(60);
    printf("hold the right button to look around, wasd to move\n");

    while (!graphic_window_should_close()) {
        float time = (float)graphic_time_get();

        if (graphic_is_mouse_button_down(GRAPHIC_MOUSE_BUTTON_RIGHT))
            graphic_cursor_disable();
        else
            graphic_cursor_enable();

        graphic_camera_update(&camera, GRAPHIC_CAMERA_MODE_FREE);

        graphic_drawing_begin();
        graphic_background_clear(background);

        graphic_mode3d_begin(camera);

        graphic_draw_grid(20, 1.0f);

        graphic_draw_cube_v((vec3_t){ 0.0f, 1.0f, 0.0f },
                            (vec3_t){ 2.0f, 2.0f, 2.0f },
                            cube_hit ? green : blue);
        graphic_draw_bounding_box(cube_box, cube_hit ? white : grey);

        graphic_draw_sphere_ex(sphere_center,
                               sphere_radius,
                               16,
                               16,
                               sphere_hit ? green : red);
        graphic_draw_sphere_wires(sphere_center,
                                  sphere_radius + 0.02f,
                                  8,
                                  8,
                                  grey);

        graphic_draw_cylinder((vec3_t){ 4.0f, 0.0f, -2.0f },
                              0.6f,
                              1.0f,
                              2.0f,
                              24,
                              amber);
        graphic_draw_cylinder_wires((vec3_t){ 4.0f, 0.0f, -2.0f },
                                    0.62f,
                                    1.02f,
                                    2.02f,
                                    12,
                                    grey);

        /* a cone is a cylinder with one radius at zero */
        graphic_draw_cylinder_ex((vec3_t){ 4.0f, 0.0f, 2.0f },
                                 (vec3_t){ 4.0f, 2.2f, 2.0f },
                                 1.0f,
                                 0.0f,
                                 24,
                                 green);

        graphic_draw_capsule((vec3_t){ -2.0f, 0.5f, 3.0f },
                             (vec3_t){ 0.0f, 2.5f, 3.0f },
                             0.5f,
                             16,
                             8,
                             blue);
        graphic_draw_capsule_wires((vec3_t){ -5.0f, 0.5f, 3.0f },
                                   (vec3_t){ -3.5f, 2.5f, 3.0f },
                                   0.5f,
                                   12,
                                   6,
                                   white);

        graphic_draw_plane((vec3_t){ 0.0f, 0.0f, -5.0f },
                           (vec2_t){ 4.0f, 4.0f },
                           (graphic_color_t){ 50, 56, 74, 255 });

        graphic_draw_circle3d((vec3_t){ 0.0f, 3.0f, 0.0f },
                              1.5f,
                              (vec3_t){ 1.0f, 0.0f, 0.0f },
                              time * 40.0f,
                              amber);

        graphic_draw_triangle3d((vec3_t){ -6.0f, 0.1f, -4.0f },
                                (vec3_t){ -4.0f, 0.1f, -4.0f },
                                (vec3_t){ -5.0f, 2.0f, -4.0f },
                                green);

        graphic_draw_line3d((vec3_t){ 0.0f, 0.0f, 0.0f },
                            (vec3_t){ 0.0f, 4.0f, 0.0f },
                            white);
        graphic_draw_point3d((vec3_t){ 0.0f, 4.0f, 0.0f }, red);

        graphic_mode3d_end();

        graphic_draw_text(status,
                          20,
                          20,
                          22,
                          (sphere_hit || cube_hit) ? green : white);
        graphic_draw_text("правая кнопка - обзор, wasd - движение",
                          20,
                          50,
                          18,
                          grey);
        graphic_draw_fps(20, 80);

        graphic_drawing_end();
    }

    graphic_window_close();

    return 0;
}

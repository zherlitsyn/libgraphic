/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include "graphic.h"

/*
 * Offscreen rendering. A 3D cube is drawn into a 320x320 target, and
 * the finished target is then drawn back onto the window as an
 * ordinary texture, several times over, tinted and rotated.
 *
 * F12 reads the window back from the GPU and writes a screenshot,
 * which is the other half of this block: getting pixels out again.
 */

static void cube_draw(vec3_t position, float size, graphic_color_t color)
{
    float h = size / 2.0f;

    graphic_matrix_push();
    graphic_translatef(position.x, position.y, position.z);

    graphic_begin(GRAPHIC_DRAW_QUADS);
    graphic_color4ub(color.r, color.g, color.b, color.a);

    graphic_vertex3f(-h, -h,  h);
    graphic_vertex3f( h, -h,  h);
    graphic_vertex3f( h,  h,  h);
    graphic_vertex3f(-h,  h,  h);

    graphic_vertex3f( h, -h, -h);
    graphic_vertex3f(-h, -h, -h);
    graphic_vertex3f(-h,  h, -h);
    graphic_vertex3f( h,  h, -h);

    graphic_vertex3f(-h,  h,  h);
    graphic_vertex3f( h,  h,  h);
    graphic_vertex3f( h,  h, -h);
    graphic_vertex3f(-h,  h, -h);

    graphic_vertex3f(-h, -h, -h);
    graphic_vertex3f( h, -h, -h);
    graphic_vertex3f( h, -h,  h);
    graphic_vertex3f(-h, -h,  h);

    graphic_vertex3f( h, -h,  h);
    graphic_vertex3f( h, -h, -h);
    graphic_vertex3f( h,  h, -h);
    graphic_vertex3f( h,  h,  h);

    graphic_vertex3f(-h, -h, -h);
    graphic_vertex3f(-h, -h,  h);
    graphic_vertex3f(-h,  h,  h);
    graphic_vertex3f(-h,  h, -h);

    graphic_end();
    graphic_matrix_pop();
}

int main(void)
{
    graphic_color_t          background        = {  24,  26,  34, 255 };
    graphic_color_t          target_background = {  40,  46,  66, 255 };
    graphic_color_t          white             = { 255, 255, 255, 255 };
    graphic_color_t          cube_color        = { 220, 120,  60, 255 };
    graphic_render_texture_t target;
    graphic_camera3d_t       camera;
    rect_t                   source;
    int                      shot              = 0;

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE | GRAPHIC_WINDOW_VSYNC |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(900, 600, "graphic - render texture"))
        return 1;

    target = graphic_render_texture_load(320, 320);

    if (!graphic_render_texture_is_valid(target)) {
        printf("could not create the render target\n");
        graphic_window_close();
        return 1;
    }

    /*
     * No vertical flip in the source rectangle. The target uses the
     * same negative viewport height as the window, so it is not
     * stored upside down the way an OpenGL framebuffer would be.
     */
    source = (rect_t){ 0.0f,
                       0.0f,
                       (float)target.texture.width,
                       (float)target.texture.height };

    camera.position   = (vec3_t){ 3.0f, 3.0f, 4.0f };
    camera.target     = (vec3_t){ 0.0f, 0.0f, 0.0f };
    camera.up         = (vec3_t){ 0.0f, 1.0f, 0.0f };
    camera.fovy       = 45.0f;
    camera.projection = GRAPHIC_CAMERA_PERSPECTIVE;

    graphic_fps_target_set(60);
    printf("f12 writes a screenshot\n");

    while (!graphic_window_should_close()) {
        float time = (float)graphic_time_get();

        graphic_drawing_begin();

        /* first pass: into the target */
        graphic_mode_texture_begin(target);
        graphic_background_clear(target_background);

        graphic_mode3d_begin(camera);
        graphic_matrix_push();
        graphic_rotatef(time * 40.0f, 0.0f, 1.0f, 0.0f);
        graphic_rotatef(time * 25.0f, 1.0f, 0.0f, 0.0f);
        cube_draw((vec3_t){ 0.0f, 0.0f, 0.0f }, 2.0f, cube_color);
        graphic_matrix_pop();
        graphic_mode3d_end();

        /* 2D over the same target, to prove the modes compose */
        graphic_draw_rectangle_lines_ex((rect_t){ 4.0f, 4.0f, 312.0f, 312.0f },
                                        4.0f,
                                        white);
        graphic_mode_texture_end();

        /* second pass: the window, drawing the target back */
        graphic_background_clear(background);

        graphic_texture_draw_rec(target.texture,
                                 source,
                                 (vec2_t){ 30.0f, 30.0f },
                                 white);

        graphic_texture_draw_pro(target.texture,
                                 source,
                                 (rect_t){ 600.0f, 180.0f, 200.0f, 200.0f },
                                 (vec2_t){ 100.0f, 100.0f },
                                 time * 30.0f,
                                 white);

        graphic_texture_draw_ex(target.texture,
                                (vec2_t){ 420.0f, 400.0f },
                                0.0f,
                                0.45f,
                                (graphic_color_t){ 120, 220, 160, 220 });

        graphic_draw_circle(760,
                            500,
                            40.0f,
                            (graphic_color_t){ 240, 180, 60, 255 });

        /*
         * Reading the window ends the frame, so it comes after
         * the last draw: once graphic_drawing_end() has presented
         * the image, it is no longer ours to read.
         */
        if (graphic_is_key_pressed(GRAPHIC_KEY_F12)) {
            graphic_image_t screen = graphic_image_load_from_screen();

            if (graphic_image_is_valid(screen)) {
                char name[64];

                snprintf(name, sizeof(name), "screenshot_%03d.bmp", shot++);

                if (graphic_image_export(screen, name))
                    printf("wrote %s (%dx%d)\n",
                           name,
                           screen.width,
                           screen.height);

                graphic_image_free(screen);
            } else {
                printf("read back failed\n");
            }
        }

        graphic_drawing_end();
    }

    graphic_render_texture_free(target);
    graphic_window_close();

    return 0;
}

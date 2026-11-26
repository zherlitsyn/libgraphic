#include <stdio.h>

#include "graphic_color.h"
#include "graphic_image.h"

/*
 * The image API has no window: it runs on the CPU and writes files.
 * This builds a small scene out of generators and image drawing, then
 * exports it, so the result can be looked at rather than only asserted
 * about.
 *
 * Textures are the next block; once they exist this same image becomes
 * something to upload rather than something to save.
 */

int main(void)
{
    graphic_color_t sky_top    = {  40,  60, 120, 255 };
    graphic_color_t sky_bottom = { 180, 140, 110, 255 };
    graphic_color_t sun        = { 255, 220, 120, 255 };
    graphic_color_t ground     = {  30,  40,  35, 255 };
    graphic_color_t white      = { 255, 255, 255, 255 };

    graphic_image_t canvas;
    canvas = graphic_image_generate_gradient_linear(512,
                                                    320,
                                                    GRAPHIC_GRADIENT_VERTICAL,
                                                    sky_top,
                                                    sky_bottom);

    if (!graphic_image_is_valid(canvas)) {
        printf("could not allocate the canvas\n");
        return 1;
    }

    /*
     * A soft sun: a radial gradient from the sun colour to fully
     * clear, composited over the sky. Fading discs drawn straight
     * onto the canvas would not do, because the drawing calls write
     * pixels, alpha included, and only graphic_image_draw blends.
     */
    graphic_image_t glow;
    glow = graphic_image_generate_gradient_radial(160,
                                                  160,
                                                  0.0f,
                                                  graphic_color_alpha(sun,
                                                                      0.6f),
                                                  graphic_color_alpha(sun,
                                                                      0.0f));
    graphic_image_draw(&canvas,
                       glow,
                       (rect_t){ 0.0f, 0.0f, 160.0f, 160.0f },
                       (rect_t){ 300.0f, 10.0f, 160.0f, 160.0f },
                       white);
    graphic_image_free(glow);
    graphic_image_draw_circle(&canvas, 380, 90, 26, sun);

    /* perlin noise, blurred, used as a cloud layer */
    graphic_image_t clouds;
    clouds = graphic_image_generate_perlin_noise(512, 160, 0, 0, 48.0f);
    graphic_image_blur_gaussian(&clouds, 2);
    graphic_image_draw(&canvas,
                       clouds,
                       (rect_t){ 0.0f, 0.0f, 512.0f, 160.0f },
                       (rect_t){ 0.0f, 0.0f, 512.0f, 160.0f },
                       graphic_color_alpha(white, 0.35f));
    graphic_image_free(clouds);

    /* a checked ground plane below the horizon */
    graphic_image_t checks;
    checks = graphic_image_generate_checked(512,
                                            120,
                                            16,
                                            16,
                                            ground,
                                            graphic_color_brightness(ground,
                                                                     0.25f));
    graphic_image_draw(&canvas,
                       checks,
                       (rect_t){ 0.0f, 0.0f, 512.0f, 120.0f },
                       (rect_t){ 0.0f, 200.0f, 512.0f, 120.0f },
                       white);
    graphic_image_free(checks);

    /* a few mountains as filled triangles */
    for (int i = 0; i < 5; i++) {
        float base = (float)i * 110.0f - 20.0f;
        graphic_color_t rock = graphic_color_brightness(
                (graphic_color_t){ 60, 70, 90, 255 },
                -0.1f * (float)i);

        graphic_image_draw_triangle(&canvas,
                                    (vec2_t){ base + 60.0f, 110.0f },
                                    (vec2_t){ base, 205.0f },
                                    (vec2_t){ base + 130.0f, 205.0f },
                                    rock);
    }

    graphic_image_draw_rectangle_lines(&canvas,
                                       (rect_t){ 0.0f, 0.0f, 512.0f, 320.0f },
                                       3,
                                       white);

    if (!graphic_image_export(canvas, "image_example.bmp")) {
        printf("export failed\n");
        graphic_image_free(canvas);
        return 1;
    }

    printf("wrote image_example.bmp, %dx%d\n", canvas.width, canvas.height);

    /* the same picture at icon size, ready for graphic_window_icon_set */
    graphic_image_resize(&canvas, 64, 40);
    graphic_image_export(canvas, "image_example_small.bmp");
    printf("wrote image_example_small.bmp, %dx%d\n",
           canvas.width,
           canvas.height);

    graphic_image_free(canvas);

    return 0;
}
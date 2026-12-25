#include <math.h>
#include <stdio.h>

#include "graphic.h"

/*
 * Textures end to end: an image built on the CPU, uploaded, then drawn
 * every way the API allows. Nothing is loaded from disk, so the
 * example runs with no assets.
 */

graphic_color_t white = { 255, 255, 255, 255 };
graphic_color_t red   = { 220,  70,  70, 255 };
graphic_color_t green = {  70, 200, 120, 255 };
graphic_color_t blue  = {  80, 130, 240, 255 };
graphic_color_t clear = {   0,   0,   0,   0 };

static graphic_image_t atlas_build(void)
{
    graphic_image_t atlas = graphic_image_generate_color(256, 256, clear);

    if (!graphic_image_is_valid(atlas))
        return atlas;

    /*
     * Top left is a solid white block. Pointing the shapes texture
     * at it lets plain shapes and sprites share one draw call.
     */
    graphic_image_draw_rectangle(&atlas, 0, 0, 16, 16, white);

    /* a sprite: concentric rings */
    for (int i = 60; i > 0; i -= 6) {
        graphic_color_t ring = ((i / 6) % 2 == 0) ? red : white;

        graphic_image_draw_circle(&atlas, 96, 96, i, ring);
    }

    /* a nine patch panel: border, then a lighter middle */
    graphic_image_draw_rectangle(&atlas, 160, 0, 96, 96, blue);
    graphic_image_draw_rectangle(&atlas,
                                 172,
                                 12,
                                 72,
                                 72,
                                 graphic_color_brightness(blue, 0.4f));

    /* a checked tile, where filtering shows best when scaled */
    graphic_image_t tile = graphic_image_generate_checked(
                                    64, 64, 8, 8, green,
                                    graphic_color_brightness(green, -0.4f));

    graphic_image_draw(&atlas,
                        tile,
                        (rect_t){ 0.0f, 0.0f, 64.0f, 64.0f },
                        (rect_t){ 0.0f, 160.0f, 64.0f, 64.0f },
                        white);
    graphic_image_free(tile);

    return atlas;
}

int main(void)
{
    int filter = GRAPHIC_TEXTURE_FILTER_BILINEAR;

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE |
                             GRAPHIC_WINDOW_VSYNC     |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(1280, 720, "graphic - textures"))
        return 1;

    graphic_image_t   atlas   = atlas_build();
    graphic_texture_t texture = graphic_texture_load_from_image(atlas);

    if (!graphic_texture_is_valid(texture)) {
        printf("texture upload failed\n");
        graphic_image_free(atlas);
        graphic_window_close();
        return 1;
    }

    printf("uploaded %dx%d, %d mip levels\n",
           texture.width,
           texture.height,
           texture.mipmaps);

    /* shapes now sample the white block, so they batch with sprites */
    graphic_draw_texture_set(texture, (rect_t){ 0.0f, 0.0f, 16.0f, 16.0f });

    graphic_npatch_info_t npatch;
    npatch.source = (rect_t){ 160.0f, 0.0f, 96.0f, 96.0f };
    npatch.left   = 12;
    npatch.top    = 12;
    npatch.right  = 12;
    npatch.bottom = 12;
    npatch.layout = GRAPHIC_NPATCH_NINE_PATCH;

    graphic_fps_target_set(60);

    printf("space cycles the filter, the panel follows the pointer\n");

    while (!graphic_window_should_close()) {
        float  time    = (float)graphic_time_get();
        vec2_t pointer = graphic_mouse_position_get();

        if (graphic_is_key_pressed(GRAPHIC_KEY_SPACE)) {
            filter = (filter +
                      1) % (GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_16X + 1);
            graphic_texture_filter_set(texture, filter);
            printf("filter %d\n", filter);
        }

        graphic_drawing_begin();

        graphic_color_t background = { 64, 64, 64, 255 };
        graphic_background_clear(background);

        /* the whole atlas, unscaled */
        graphic_texture_draw(texture, 20, 20, white);

        /* one sprite, spinning about its centre */
        rect_t sprite = { 32.0f, 32.0f, 128.0f, 128.0f };
        graphic_texture_draw_pro(texture,
                                 sprite,
                                 (rect_t){ 380.0f, 100.0f, 128.0f, 128.0f },
                                 (vec2_t){ 64.0f, 64.0f },
                                 time * 40.0f,
                                 white);

        /* the same sprite mirrored, by a negative source width */
        graphic_texture_draw_rec(texture,
                                 (rect_t){ sprite.x,
                                           sprite.y,
                                           -sprite.width,
                                           sprite.height },
                                 (vec2_t){ 540.0f, 40.0f },
                                 white);

        /* tinted and scaled */
        graphic_texture_draw_ex(texture,
                                (vec2_t){ 700.0f, 40.0f },
                                0.0f,
                                0.5f,
                                (graphic_color_t){ 255, 200, 120, 200 });

        /* a nine patch stretched to follow the pointer */
        {
            float width  = pointer.x - 380.0f;
            float height = pointer.y - 300.0f;

            if (width < 48.0f)
                width = 48.0f;
            if (height < 48.0f)
                height = 48.0f;

            graphic_texture_draw_npatch(texture,
                                        npatch,
                                        (rect_t){ 380.0f,
                                                  300.0f,
                                                  width,
                                                  height },
                                        (vec2_t){ 0.0f, 0.0f },
                                        0.0f,
                                        white);
        }

        /*
         * Plain shapes, drawn after the sprites. They sample the
         * white block of the same atlas, so no texture change
         * happens: draw calls split only where the primitive
         * type does.
         */
        graphic_draw_circle(120,
                            480,
                            50.0f,
                            (graphic_color_t){ 240, 180, 60, 255 });

        graphic_draw_rectangle_rec((rect_t){ 200.0f, 430.0f, 120.0f, 100.0f },
                                   (graphic_color_t){ 70, 200, 120, 255 });

        graphic_draw_line_ex((vec2_t){ 40.0f, 560.0f },
                             (vec2_t){ 340.0f, 560.0f },
                             6.0f,
                             white);


        graphic_drawing_end();
    }

    graphic_texture_free(texture);
    graphic_image_free(atlas);
    graphic_window_close();

    return 0;
}
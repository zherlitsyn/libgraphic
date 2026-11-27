#include <math.h>
#include <stdio.h>

#include "graphic.h"

/*
 * Textures, the first step: an image built on the CPU goes up to the
 * GPU and comes back down again, written out to a file that can be
 * compared with the original. Drawing arrives with the descriptors.
 */

static graphic_image_t atlas_build(void)
{
    graphic_color_t white = { 255, 255, 255, 255 };
    graphic_color_t red   = { 220,  70,  70, 255 };
    graphic_color_t green = {  70, 200, 120, 255 };
    graphic_color_t blue  = {  80, 130, 240, 255 };
    graphic_color_t clear = {   0,   0,   0,   0 };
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
    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE |
                             GRAPHIC_WINDOW_VSYNC     |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(960, 480, "graphic - textures"))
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

    /* the round trip: back from the GPU, out to a file */
    graphic_image_t back = graphic_image_load_from_texture(texture);

    if (graphic_image_export(back, "texture_readback.bmp"))
        printf("wrote texture_readback.bmp\n");
    graphic_image_free(back);

    graphic_fps_target_set(60);

    while (!graphic_window_should_close()) {
        graphic_drawing_begin();

        graphic_color_t background = { 64, 64, 64, 255 };
        graphic_background_clear(background);

        graphic_drawing_end();
    }

    graphic_texture_free(texture);
    graphic_image_free(atlas);
    graphic_window_close();

    return 0;
}
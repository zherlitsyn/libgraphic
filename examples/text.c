/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "graphic.h"

/*
 * Text drawing with the embedded Inter, which covers ASCII and
 * Cyrillic. Nothing is loaded from disk.
 */

int main(void)
{
    graphic_color_t background = {  22,  24,  32, 255 };
    graphic_color_t white      = { 235, 237, 245, 255 };
    graphic_color_t grey       = { 130, 136, 155, 255 };
    graphic_color_t amber      = { 240, 180,  60, 255 };
    graphic_color_t green      = {  90, 210, 140, 255 };
    graphic_font_t  font;
    const char     *sample     = "Привет, мир! Hello, world!";
    const char     *multiline  = "Первая строка\nSecond line\nТретья строка";
    char            typed[256] = "Введите текст: ";
    int             typed_length;

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE | GRAPHIC_WINDOW_VSYNC |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(900, 640, "graphic - text"))
        return 1;

    font = graphic_font_default_get();

    if (!graphic_font_is_valid(font)) {
        printf("the default font failed to build\n");
        graphic_window_close();
        return 1;
    }

    printf("font: %d glyphs baked at %d px into a %dx%d atlas\n",
           font.glyph_count,
           font.base_size,
           font.texture.width,
           font.texture.height);

    typed_length = (int)strlen(typed);
    graphic_fps_target_set(60);

    while (!graphic_window_should_close()) {
        float time = (float)graphic_time_get();
        int   codepoint;

        /* collect typing, so the utf-8 encoder gets exercised */
        while ((codepoint = graphic_char_pressed_get()) != 0) {
            int         size    = 0;
            const char *encoded = graphic_codepoint_to_utf8(codepoint, &size);

            if (typed_length + size < (int)sizeof(typed) - 1) {
                memcpy(typed + typed_length, encoded, (size_t)size);
                typed_length       += size;
                typed[typed_length] = '\0';
            }
        }

        if (graphic_is_key_pressed(GRAPHIC_KEY_BACKSPACE) ||
            graphic_is_key_pressed_repeat(GRAPHIC_KEY_BACKSPACE)) {
            /* one character back, not one byte */
            while (typed_length > 0) {
                int size = 0;

                graphic_codepoint_previous_get(typed + typed_length, &size);

                if (size <= 0)
                    size = 1;

                typed_length       -= size;
                typed[typed_length] = '\0';
                break;
            }
        }

        graphic_drawing_begin();
        graphic_background_clear(background);

        graphic_draw_text("graphic_draw_text, размер 30", 30, 30, 30, white);
        graphic_draw_text("а это 16", 30, 70, 16, grey);

        /* the same string at several sizes, from one atlas */
        {
            int   size;
            float y = 110.0f;

            for (size = 12; size <= 40; size += 7) {
                graphic_draw_text_ex(font,
                                     sample,
                                     (vec2_t){ 30.0f, y },
                                     (float)size,
                                     (float)size / 10.0f,
                                     white);
                y += (float)size + 8.0f;
            }
        }

        graphic_draw_text_ex(font,
                             multiline,
                             (vec2_t){ 30.0f, 300.0f },
                             24.0f,
                             2.0f,
                             green);

        /* rotation goes through the matrix stack, so the run holds */
        graphic_draw_text_pro(font,
                              "вращение / rotation",
                              (vec2_t){ 640.0f, 420.0f },
                              (vec2_t){ 0.0f, 0.0f },
                              time * 30.0f,
                              26.0f,
                              2.0f,
                              amber);

        /* measuring, drawn as a box around the text it measured */
        {
            vec2_t position = { 30.0f, 420.0f };
            vec2_t measured = graphic_font_measure_text_ex(font,
                                                           sample,
                                                           28.0f,
                                                           2.0f);

            graphic_draw_text_ex(font, sample, position, 28.0f, 2.0f, white);
            graphic_draw_rectangle_lines((int)position.x - 2,
                                         (int)position.y - 2,
                                         (int)measured.x + 4,
                                         (int)measured.y + 4,
                                         grey);
        }

        graphic_draw_text_ex(font,
                             typed,
                             (vec2_t){ 30.0f, 500.0f },
                             24.0f,
                             2.0f,
                             amber);

        /* a caret sized by measuring what has been typed so far */
        if ((int)(time * 2.0f) % 2 == 0) {
            vec2_t measured = graphic_font_measure_text_ex(font,
                                                           typed,
                                                           24.0f,
                                                           2.0f);

            graphic_draw_rectangle((int)(30.0f + measured.x) + 2,
                                   500,
                                   2,
                                   24,
                                   amber);
        }

        graphic_draw_text_ex(font,
                             "backspace удаляет символ, а не байт",
                             (vec2_t){ 30.0f, 540.0f },
                             16.0f,
                             1.0f,
                             grey);

        graphic_draw_fps(30, 590);

        graphic_drawing_end();
    }

    graphic_font_free(font);
    graphic_window_close();

    return 0;
}

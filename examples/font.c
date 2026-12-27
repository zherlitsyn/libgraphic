/* SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "graphic.h"

/*
 * The built in font, rasterised at whatever size is asked for.
 *
 * Inter Regular travels with the library as outlines, so a size is not
 * a magnification: graphic_font_default_load(48) draws glyphs at
 * forty eight pixels, not sixteen stretched three times. The ladder of
 * sizes down the left shows that directly; the text and the atlas on
 * the right follow the zoom, rebuilt whenever it crosses a whole
 * pixel.
 */

#define TYPED_MAX    128

static void codepoint_append(char *text, int *length, int codepoint)
{
    int         size = 0;
    const char *at   = graphic_codepoint_to_utf8(codepoint, &size);

    if (size <= 0 || *length + size >= TYPED_MAX)
        return;

    memcpy(text + *length, at, (size_t)size);
    *length      += size;
    text[*length] = '\0';
}

/* back off one whole codepoint, not one byte */
static void codepoint_remove(char *text, int *length)
{
    while (*length > 0) {
        unsigned char c = (unsigned char)text[--(*length)];

        if ((c & 0xC0) != 0x80)
            break;
    }

    text[*length] = '\0';
}

int main(void)
{
    static const int ladder[]     = { 10, 12, 14, 16, 20, 24, 32 };
    graphic_color_t  background   = {  20,  22,  30, 255 };
    graphic_color_t  panel        = {  15,  17,  23, 235 };
    graphic_color_t  white        = { 235, 237, 245, 255 };
    graphic_color_t  grey         = { 130, 136, 155, 255 };
    graphic_color_t  amber        = { 240, 180,  60, 255 };
    const int        ladder_count = (int)(sizeof(ladder) / sizeof(ladder[0]));
    graphic_font_t sizes[sizeof(ladder) / sizeof(ladder[0])];
    graphic_font_t zoomed               = { 0 };
    char           typed[TYPED_MAX + 8] = "Жираф 0O 123 Wg&@ №5";
    int            typed_length         = (int)strlen(typed);
    int            zoomed_size          = 0;
    vec2_t         pan                  = { 0.0f, 0.0f };
    float          zoom                 = 2.0f;
    bool           show_atlas           = true;
    size_t         i;

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE | GRAPHIC_WINDOW_VSYNC);

    if (!graphic_window(1280, 820, "graphic - the built in font"))
        return 1;

    for (i = 0; i < ladder_count; i++)
        sizes[i] = graphic_font_default_load(ladder[i]);

    graphic_fps_target_set(60);

    while (!graphic_window_should_close()) {
        float step          = graphic_frame_time_get();
        float wheel         = graphic_mouse_wheel_move_get();
        int   screen_width  = graphic_screen_width_get();
        int   screen_height = graphic_screen_height_get();
        int   wanted;
        int   codepoint;

        while ((codepoint = graphic_char_pressed_get()) != 0)
            codepoint_append(typed, &typed_length, codepoint);

        if (graphic_is_key_pressed(GRAPHIC_KEY_BACKSPACE) ||
            graphic_is_key_down(GRAPHIC_KEY_BACKSPACE))
            codepoint_remove(typed, &typed_length);

        if (wheel != 0.0f)
            zoom *= 1.0f + wheel * 0.12f;
        if (graphic_is_key_down(GRAPHIC_KEY_UP))
            zoom *= 1.0f + step;
        if (graphic_is_key_down(GRAPHIC_KEY_DOWN))
            zoom /= 1.0f + step;

        zoom = (zoom < 0.5f) ? 0.5f : ((zoom > 12.0f) ? 12.0f : zoom);

        if (graphic_is_mouse_button_down(GRAPHIC_MOUSE_BUTTON_LEFT)) {
            vec2_t delta = graphic_mouse_delta_get();

            pan.x += delta.x;
            pan.y += delta.y;
        }

        if (graphic_is_key_pressed(GRAPHIC_KEY_F1))
            show_atlas = !show_atlas;

        if (graphic_is_key_pressed(GRAPHIC_KEY_F2)) {
            zoom = 2.0f;
            pan  = (vec2_t){ 0.0f, 0.0f };
        }

        /*
         * A font of its own for the zoomed size, rebuilt only when
         * the size crosses a whole pixel. Rasterising is not free,
         * and doing it every frame would show.
         */
        wanted = (int)(16.0f * zoom + 0.5f);

        if (wanted != zoomed_size) {
            graphic_font_free(zoomed);
            zoomed      = graphic_font_default_load(wanted);
            zoomed_size = wanted;
        }

        graphic_drawing_begin();
        graphic_background_clear(background);

        /* the ladder: one font per size, each rasterised at it */
        {
            float y = 150.0f;

            for (i = 0; i < ladder_count; i++) {
                char label[16];

                snprintf(label, sizeof(label), "%d", ladder[i]);
                graphic_draw_text_ex(sizes[i],
                                     label,
                                     (vec2_t){ 20.0f, y },
                                     (float)ladder[i],
                                     1.0f,
                                     grey);
                graphic_draw_text_ex(sizes[i],
                                     typed,
                                     (vec2_t){ 60.0f, y },
                                     (float)ladder[i],
                                     1.0f,
                                     white);
                y += (float)ladder[i] * 1.5f;
            }
        }

        /* the zoomed one, and its atlas, which follow the wheel */
        {
            float left = 40.0f + pan.x;
            float top  = 520.0f + pan.y;

            graphic_draw_text_ex(zoomed,
                                 typed,
                                 (vec2_t){ left, top },
                                 (float)zoomed_size,
                                 (float)zoomed_size / 16.0f,
                                 amber);

            if (show_atlas)
                graphic_texture_draw(zoomed.texture,
                                     (int)left,
                                     (int)(top + (float)zoomed_size * 1.6f),
                                     white);
        }

        {
            char line[256];

            graphic_draw_rectangle(0, 0, screen_width, 126, panel);

            snprintf(line,
                     sizeof(line),
                     "встроенный шрифт, растеризован в %d px, атлас %dx%d",
                     zoomed_size,
                     zoomed.texture.width,
                     zoomed.texture.height);
            graphic_draw_text(line, 20, 14, 21, white);
            graphic_draw_text("слева - лестница размеров, каждый растеризован под себя, а не растянут", 20, 44, 18, grey);
            graphic_draw_text("печатайте - текст меняется везде; колесо - размер, перетаскивание - сдвиг", 20, 68, 18, grey);
            graphic_draw_text("F1 - атлас, F2 - сброс", 20, 92, 18, grey);
        }

        graphic_draw_fps(20, screen_height - 30);
        graphic_drawing_end();
    }

    graphic_font_free(zoomed);

    for (i = 0; i < ladder_count; i++)
        graphic_font_free(sizes[i]);

    graphic_window_close();

    return 0;
}

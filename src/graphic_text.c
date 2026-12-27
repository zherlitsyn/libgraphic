/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include "graphic_internal.h"
#include "graphic_font.h"

/*
 * Text drawing. Every one of these ends up in
 * graphic_texture_draw_pro() against the font atlas, so a screen full
 * of text is one draw call as long as nothing else changes texture in
 * between.
 */

void graphic_draw_text_codepoint(graphic_font_t  font,
                                 int             codepoint,
                                 vec2_t          position,
                                 float           font_size,
                                 graphic_color_t tint)
{
    int    index;
    float  scale;
    float  padding;
    rect_t source;
    rect_t destination;

    if (!graphic_font_is_valid(font))
        return;

    index = graphic_font_glyph_index_get(font, codepoint);

    if (font.recs[index].width <= 0.0f || font.recs[index].height <= 0.0f)
        return; /* a space, or a missing glyph */

    scale   = font_size / (float)font.base_size;
    padding = (float)font.glyph_padding;

    /*
     * The padding around each glyph in the atlas is sampled as well
     * as the glyph itself. Without it a scaled up glyph would pick
     * up its neighbour along the seam.
     */
    source = (rect_t){ font.recs[index].x - padding,
                       font.recs[index].y - padding,
                       font.recs[index].width + 2.0f * padding,
                       font.recs[index].height + 2.0f * padding };

    destination = (rect_t){
        position.x + (float)font.glyphs[index].offset_x * scale -
        padding * scale,
        position.y + (float)font.glyphs[index].offset_y * scale -
        padding * scale,
        source.width * scale,
        source.height * scale,
    };

    graphic_texture_draw_pro(font.texture,
                             source,
                             destination,
                             (vec2_t){ 0.0f, 0.0f },
                             0.0f,
                             tint);
}

void graphic_draw_text_codepoints(graphic_font_t  font,
                                  const int      *codepoints,
                                  int             codepoint_count,
                                  vec2_t          position,
                                  float           font_size,
                                  float           spacing,
                                  graphic_color_t tint)
{
    float offset_x = 0.0f;
    float offset_y = 0.0f;
    float scale;
    int   i;

    if (!graphic_font_is_valid(font) || codepoints == NULL)
        return;

    scale = font_size / (float)font.base_size;

    for (i = 0; i < codepoint_count; i++) {
        int index;

        if (codepoints[i] == '\n') {
            offset_x  = 0.0f;
            offset_y += font_size + (float)graphic_font_text_line_spacing_get();
            continue;
        }

        index = graphic_font_glyph_index_get(font, codepoints[i]);

        graphic_draw_text_codepoint(font,
                                    codepoints[i],
                                    (vec2_t){ position.x + offset_x,
                                              position.y + offset_y },
                                    font_size,
                                    tint);

        if (font.glyphs[index].advance_x != 0)
            offset_x += (float)font.glyphs[index].advance_x * scale;
        else
            offset_x += font.recs[index].width * scale;

        offset_x += spacing;
    }
}

void graphic_draw_text_ex(graphic_font_t  font,
                          const char     *text,
                          vec2_t          position,
                          float           font_size,
                          float           spacing,
                          graphic_color_t tint)
{
    int *codepoints;
    int  count = 0;

    if (text == NULL)
        return;

    codepoints = graphic_codepoints_load(text, &count);
    if (codepoints == NULL)
        return;

    graphic_draw_text_codepoints(font,
                                 codepoints,
                                 count,
                                 position,
                                 font_size,
                                 spacing,
                                 tint);

    graphic_codepoints_free(codepoints);
}

/*
 * Rotation is applied through the matrix stack rather than per glyph:
 * the glyphs then keep their relative positions exactly, and the whole
 * string still batches as one run.
 */
void graphic_draw_text_pro(graphic_font_t  font,
                           const char     *text,
                           vec2_t          position,
                           vec2_t          origin,
                           float           rotation,
                           float           font_size,
                           float           spacing,
                           graphic_color_t tint)
{
    graphic_matrix_push();

    graphic_translatef(position.x, position.y, 0.0f);
    graphic_rotatef(rotation, 0.0f, 0.0f, 1.0f);
    graphic_translatef(-origin.x, -origin.y, 0.0f);

    graphic_draw_text_ex(font,
                         text,
                         (vec2_t){ 0.0f, 0.0f },
                         font_size,
                         spacing,
                         tint);

    graphic_matrix_pop();
}

void graphic_draw_text(const char     *text,
                       int             x,
                       int             y,
                       int             font_size,
                       graphic_color_t color)
{
    graphic_font_t font = graphic_font_default_get();

    if (!graphic_font_is_valid(font))
        return;

    /*
     * A tenth of the size between letters.
     */
    graphic_draw_text_ex(font,
                         text,
                         (vec2_t){ (float)x, (float)y },
                         (float)font_size,
                         (float)font_size / 10.0f,
                         color);
}

void graphic_draw_fps(int x, int y)
{
    graphic_color_t color = { 0, 200, 90, 255 };
    int             fps   = graphic_fps_get();
    char            text[32];

    /* a traffic light, so a bad frame rate is obvious */
    if (fps < 15)
        color = (graphic_color_t){ 220, 60, 60, 255 };
    else if (fps < 30)
        color = (graphic_color_t){ 240, 180, 60, 255 };

    snprintf(text, sizeof(text), "%d FPS", fps);
    graphic_draw_text(text, x, y, 20, color);
}

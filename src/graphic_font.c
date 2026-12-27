/* SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "graphic_font.h"
#include "graphic_geometry.h"
#include "graphic_internal.h"
#include "graphic_font_default.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>

/*
 * Font loading and glyph rasterisation.
 *
 * stb_truetype does the outline work. It is isolated behind
 * graphic_font_data_load(), whose type argument is the seam where a
 * FreeType backend would go if hinted, per size atlases ever become
 * worth their build cost.
 */

#define DEFAULT_FONT_SIZE        32    /* graphic_font_load() */
#define BUILTIN_FONT_SIZE        16    /* the shared default font */
#define DEFAULT_GLYPH_PADDING    4
#define ATLAS_MAX_SIZE           4096

static int text_line_spacing = 2;
static graphic_font_t default_font;
static bool default_font_ready;

/* ------------------------------------------------------------------ */
/* codepoints and UTF-8                                               */
/* ------------------------------------------------------------------ */

/*
 * ASCII plus the Cyrillic block, which is exactly what the embedded
 * font covers. Used whenever a caller passes no codepoint list.
 */
static int *default_codepoints_get(int *count)
{
    int *codepoints;
    int  total = (0x7e - 0x20 + 1) + (0x45f - 0x400 + 1) + 1;
    int  i;
    int  at    = 0;

    codepoints = (int *)malloc((size_t)total * sizeof(int));
    if (codepoints == NULL) {
        *count = 0;
        return NULL;
    }

    for (i = 0x20; i <= 0x7e; i++)
        codepoints[at++] = i;
    for (i = 0x400; i <= 0x45f; i++)
        codepoints[at++] = i;

    codepoints[at++] = 0x2116; /* the numero sign, for Russian */

    *count = total;

    return codepoints;
}

int graphic_codepoint_next_get(const char *text, int *codepoint_size)
{
    const unsigned char *bytes     = (const unsigned char *)text;
    int                  codepoint = 0x3f; /* '?' on anything malformed */

    *codepoint_size = 1;

    if (text == NULL || bytes[0] == '\0')
        return 0;

    if (bytes[0] < 0x80) {
        *codepoint_size = 1;
        return bytes[0];
    }

    if ((bytes[0] & 0xe0) == 0xc0) {
        if ((bytes[1] & 0xc0) != 0x80)
            return codepoint;

        *codepoint_size = 2;
        codepoint       = ((bytes[0] & 0x1f) << 6) | (bytes[1] & 0x3f);

        /* an overlong encoding is not a valid character */
        return (codepoint < 0x80) ? 0x3f : codepoint;
    }

    if ((bytes[0] & 0xf0) == 0xe0) {
        if ((bytes[1] & 0xc0) != 0x80 || (bytes[2] & 0xc0) != 0x80)
            return codepoint;

        *codepoint_size = 3;
        codepoint = ((bytes[0] & 0x0f) <<
                     12) | ((bytes[1] & 0x3f) << 6) | (bytes[2] & 0x3f);

        /*
         * Overlong, or a UTF-16 surrogate: U+D800 to U+DFFF are
         * halves of a pair in UTF-16 and never characters, so
         * UTF-8 must not carry them.
         */
        if (codepoint < 0x800 || (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return 0x3f;

        return codepoint;
    }

    if ((bytes[0] & 0xf8) == 0xf0) {
        if ((bytes[1] & 0xc0) != 0x80 ||
            (bytes[2] & 0xc0) != 0x80 ||
            (bytes[3] & 0xc0) != 0x80)
            return codepoint;

        *codepoint_size = 4;
        codepoint = ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3f) << 12) |
                    ((bytes[2] & 0x3f) << 6) | (bytes[3] & 0x3f);

        if (codepoint < 0x10000 || codepoint > 0x10ffff)
            return 0x3f;

        return codepoint;
    }

    return codepoint;
}

int graphic_codepoint_get(const char *text, int *codepoint_size)
{
    return graphic_codepoint_next_get(text, codepoint_size);
}

/* walks back over continuation bytes, so it works from any position */
int graphic_codepoint_previous_get(const char *text, int *codepoint_size)
{
    const unsigned char *bytes = (const unsigned char *)text;
    int                  back  = 0;
    int                  size  = 0;

    *codepoint_size = 0;

    if (text == NULL)
        return 0;

    for (back = 1; back <= 4; back++) {
        if ((bytes[-back] & 0xc0) != 0x80) {
            int codepoint = graphic_codepoint_next_get((const char *)(bytes -
                                                                      back),
                                                       &size);

            *codepoint_size = back;

            return codepoint;
        }
    }

    return 0;
}

int graphic_codepoint_count_get(const char *text)
{
    int count = 0;
    int size  = 0;

    if (text == NULL)
        return 0;

    while (*text != '\0') {
        graphic_codepoint_next_get(text, &size);
        text += size;
        count++;
    }

    return count;
}

const char *graphic_codepoint_to_utf8(int codepoint, int *utf8_size)
{
    static char buffer[5];
    int         size = 0;

    memset(buffer, 0, sizeof(buffer));

    /* nothing the decoder would refuse is ever produced */
    if (codepoint < 0 ||
        codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff))
        codepoint = 0x3f;

    if (codepoint < 0x80) {
        buffer[0] = (char)codepoint;
        size      = 1;
    } else if (codepoint < 0x800) {
        buffer[0] = (char)(0xc0 | (codepoint >> 6));
        buffer[1] = (char)(0x80 | (codepoint & 0x3f));
        size      = 2;
    } else if (codepoint < 0x10000) {
        buffer[0] = (char)(0xe0 | (codepoint >> 12));
        buffer[1] = (char)(0x80 | ((codepoint >> 6) & 0x3f));
        buffer[2] = (char)(0x80 | (codepoint & 0x3f));
        size      = 3;
    } else {
        buffer[0] = (char)(0xf0 | (codepoint >> 18));
        buffer[1] = (char)(0x80 | ((codepoint >> 12) & 0x3f));
        buffer[2] = (char)(0x80 | ((codepoint >> 6) & 0x3f));
        buffer[3] = (char)(0x80 | (codepoint & 0x3f));
        size      = 4;
    }

    if (utf8_size != NULL)
        *utf8_size = size;

    return buffer;
}

char *graphic_utf8_load(const int *codepoints, int length)
{
    char *text;
    int   capacity;
    int   at = 0;
    int   i;

    if (codepoints == NULL || length <= 0)
        return NULL;

    capacity = length * 4 + 1;
    text     = (char *)calloc((size_t)capacity, 1);

    if (text == NULL)
        return NULL;

    for (i = 0; i < length; i++) {
        int         size    = 0;
        const char *encoded = graphic_codepoint_to_utf8(codepoints[i], &size);

        memcpy(text + at, encoded, (size_t)size);
        at += size;
    }

    return text;
}

void graphic_utf8_free(char *text)
{
    free(text);
}

int *graphic_codepoints_load(const char *text, int *count)
{
    int *codepoints;
    int  total;
    int  at = 0;

    if (count != NULL)
        *count = 0;

    if (text == NULL)
        return NULL;

    total = graphic_codepoint_count_get(text);
    if (total == 0)
        return NULL;

    codepoints = (int *)malloc((size_t)total * sizeof(int));
    if (codepoints == NULL)
        return NULL;

    while (*text != '\0' && at < total) {
        int size = 0;

        codepoints[at++] = graphic_codepoint_next_get(text, &size);
        text += size;
    }

    if (count != NULL)
        *count = at;

    return codepoints;
}

void graphic_codepoints_free(int *codepoints)
{
    free(codepoints);
}

/* ------------------------------------------------------------------ */
/* rasterisation                                                      */
/* ------------------------------------------------------------------ */

graphic_glyph_info_t *graphic_font_data_load(const unsigned char *file_data,
                                             int                  data_size,
                                             int                  font_size,
                                             const int           *codepoints,
                                             int                  codepoint_count,
                                             int                  type,
                                             int                 *glyph_count)
{
    graphic_glyph_info_t *glyphs;
    int                  *owned_codepoints = NULL;
    stbtt_fontinfo        info;
    float                 scale;
    int                   ascent;
    int                   descent;
    int                   line_gap;
    int                   i;

    if (glyph_count != NULL)
        *glyph_count = 0;

    if (file_data == NULL || data_size <= 0 || font_size <= 0)
        return NULL;

    if (codepoints == NULL || codepoint_count <= 0) {
        owned_codepoints = default_codepoints_get(&codepoint_count);
        codepoints       = owned_codepoints;

        if (codepoints == NULL)
            return NULL;
    }

    if (!stbtt_InitFont(&info,
                        file_data,
                        stbtt_GetFontOffsetForIndex(file_data, 0))) {
        free(owned_codepoints);
        return NULL;
    }

    glyphs = (graphic_glyph_info_t *)calloc((size_t)codepoint_count,
                                            sizeof(graphic_glyph_info_t));
    if (glyphs == NULL) {
        free(owned_codepoints);
        return NULL;
    }

    scale = stbtt_ScaleForPixelHeight(&info, (float)font_size);
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

    for (i = 0; i < codepoint_count; i++) {
        int            width    = 0;
        int            height   = 0;
        int            offset_x = 0;
        int            offset_y = 0;
        int            advance  = 0;
        int            bearing  = 0;
        unsigned char *coverage = NULL;

        glyphs[i].value = codepoints[i];

        stbtt_GetCodepointHMetrics(&info, codepoints[i], &advance, &bearing);
        glyphs[i].advance_x = (int)((float)advance * scale);

        if (type == GRAPHIC_FONT_SDF && codepoints[i] != ' ') {
            coverage = stbtt_GetCodepointSDF(&info,
                                             scale,
                                             codepoints[i],
                                             DEFAULT_GLYPH_PADDING,
                                             128,
                                             128.0f / 8.0f,
                                             &width,
                                             &height,
                                             &offset_x,
                                             &offset_y);
        } else if (codepoints[i] != ' ') {
            coverage = stbtt_GetCodepointBitmap(&info,
                                                scale,
                                                scale,
                                                codepoints[i],
                                                &width,
                                                &height,
                                                &offset_x,
                                                &offset_y);
        }

        /*
         * offset_y is measured from the baseline by stb and from
         * the line top by everything above, so the ascent is
         * folded in here once instead of at every draw.
         */
        glyphs[i].offset_x = offset_x;
        glyphs[i].offset_y = (int)((float)ascent * scale) + offset_y;

        if (coverage == NULL || width <= 0 || height <= 0) {
            if (coverage != NULL)
                stbtt_FreeBitmap(coverage, NULL);
            continue;
        }

        /*
         * Kept as white with the coverage in alpha rather than a
         * grey image: the one fragment shader multiplies the
         * sample by the vertex colour, so a tint then works out
         * of the box.
         */
        glyphs[i].image = graphic_image_generate_color(width,
                                                       height,
                                                       (graphic_color_t){ 255,
                                                                          255,
                                                                          255,
                                                                          0 });

        if (graphic_image_is_valid(glyphs[i].image)) {
            int x;
            int y;

            for (y = 0; y < height; y++) {
                for (x = 0; x < width; x++) {
                    unsigned char value = coverage[y * width + x];
                    graphic_color_t pixel = {
                        255, 255, 255, value,
                    };

                    if (type == GRAPHIC_FONT_BITMAP)
                        pixel.a = (value > 127) ? 255 : 0;

                    graphic_image_draw_pixel(&glyphs[i].image, x, y, pixel);
                }
            }
        }

        stbtt_FreeBitmap(coverage, NULL);
    }

    free(owned_codepoints);

    if (glyph_count != NULL)
        *glyph_count = codepoint_count;

    return glyphs;
}

void graphic_font_data_free(graphic_glyph_info_t *glyphs, int glyph_count)
{
    int i;

    if (glyphs == NULL)
        return;

    for (i = 0; i < glyph_count; i++)
        graphic_image_free(glyphs[i].image);

    free(glyphs);
}

/* ------------------------------------------------------------------ */
/* atlas                                                              */
/* ------------------------------------------------------------------ */

/*
 * Shelf packing: glyphs go left to right in rows whose height is the
 * tallest glyph placed in them. For a font, where glyphs are all
 * roughly one height, it wastes a few percent against a skyline packer
 * and is a fraction of the code.
 */
graphic_image_t graphic_image_generate_font_atlas(const graphic_glyph_info_t *glyphs,
                                                  rect_t                    **glyph_recs,
                                                  int                         glyph_count,
                                                  int                         font_size,
                                                  int                         padding,
                                                  int                         pack_method)
{
    graphic_image_t atlas      = { NULL, 0, 0, 0, 0 };
    rect_t         *recs;
    int             area       = 0;
    int             side;
    int             x          = padding;
    int             y          = padding;
    int             row_height = 0;
    int             i;

    (void)pack_method; /* rows for both, see the comment */

    if (glyph_recs != NULL)
        *glyph_recs = NULL;

    if (glyphs == NULL || glyph_count <= 0 || font_size <= 0)
        return atlas;

    if (padding < 0)
        padding = 0;

    /*
     * Each glyph is budgeted its own size plus padding on every
     * side, because the renderer samples that far out and the
     * neighbour must not be within reach.
     */
    for (i = 0; i < glyph_count; i++)
        area += (glyphs[i].image.width +
                 2 * padding) * (glyphs[i].image.height + 2 * padding);

    /*
     * Start from the square that would hold the glyphs exactly, with
     * room for the waste, then round up to a power of two.
     */
    side = (int)(sqrtf((float)area) * 1.35f);

    {
        int power = 1;

        while (power < side)
            power *= 2;

        side = power;
    }

    if (side > ATLAS_MAX_SIZE)
        side = ATLAS_MAX_SIZE;

    recs = (rect_t *)calloc((size_t)glyph_count, sizeof(rect_t));
    if (recs == NULL)
        return atlas;

    for (;;) {
        bool fits = true;

        atlas = graphic_image_generate_color(side,
                                             side,
                                             (graphic_color_t){ 255,
                                                                255,
                                                                255,
                                                                0 });

        if (!graphic_image_is_valid(atlas)) {
            free(recs);
            return atlas;
        }

        x          = padding;
        y          = padding;
        row_height = 0;

        for (i = 0; i < glyph_count; i++) {
            int width  = glyphs[i].image.width;
            int height = glyphs[i].image.height;

            if (width <= 0 || height <= 0) {
                recs[i] = (rect_t){ 0.0f, 0.0f, 0.0f, 0.0f };
                continue;
            }

            if (x + width + padding > side) {
                x          = padding;
                y         += row_height + 2 * padding;
                row_height = 0;
            }

            if (y + height + padding > side) {
                fits = false;
                break;
            }

            graphic_image_draw(&atlas,
                               glyphs[i].image,
                               (rect_t){ 0.0f,
                                         0.0f,
                                         (float)width,
                                         (float)height },
                               (rect_t){ (float)x,
                                         (float)y,
                                         (float)width,
                                         (float)height },
                               (graphic_color_t){ 255, 255, 255, 255 });

            recs[i] = (rect_t){ (float)x,
                                (float)y,
                                (float)width,
                                (float)height };

            /*
             * Two paddings between neighbours, not one: the
             * renderer samples one padding beyond each
             * glyph, so a single gap would leave the
             * outermost sampled texel sitting on the
             * neighbour's first column.
             */
            x += width + 2 * padding;
            if (height > row_height)
                row_height = height;
        }

        if (fits)
            break;

        graphic_image_free(atlas);
        atlas.data = NULL;

        if (side >= ATLAS_MAX_SIZE) {
            free(recs);
            return atlas;
        }

        side *= 2;
    }

    if (glyph_recs != NULL)
        *glyph_recs = recs;
    else
        free(recs);

    return atlas;
}

/* ------------------------------------------------------------------ */
/* fonts                                                              */
/* ------------------------------------------------------------------ */

static graphic_font_t font_build(const unsigned char *file_data,
                                 int                  data_size,
                                 int                  font_size,
                                 const int           *codepoints,
                                 int                  codepoint_count)
{
    graphic_font_t  font        = { 0 };
    graphic_image_t atlas;
    rect_t         *recs        = NULL;
    int             glyph_count = 0;

    font.glyphs = graphic_font_data_load(file_data,
                                         data_size,
                                         font_size,
                                         codepoints,
                                         codepoint_count,
                                         GRAPHIC_FONT_DEFAULT,
                                         &glyph_count);
    if (font.glyphs == NULL)
        return font;

    atlas = graphic_image_generate_font_atlas(font.glyphs,
                                              &recs,
                                              glyph_count,
                                              font_size,
                                              DEFAULT_GLYPH_PADDING,
                                              GRAPHIC_FONT_PACK_ROWS);

    if (!graphic_image_is_valid(atlas)) {
        graphic_font_data_free(font.glyphs, glyph_count);
        font.glyphs = NULL;
        return font;
    }

    font.base_size     = font_size;
    font.glyph_count   = glyph_count;
    font.glyph_padding = DEFAULT_GLYPH_PADDING;
    font.recs          = recs;
    /*
     * No mip chain. Text is nearly always drawn smaller than the
     * size it was baked at, so a mipmapped atlas would be sampled
     * from a reduced level where the padding between glyphs has
     * shrunk with everything else, and neighbours bleed in. That is
     * the faint bright fringe seen between characters.
     *
     * Clamped rather than repeating, so a glyph on the atlas border
     * does not sample the far side.
     */
    font.texture = graphic_texture_load_from_image_ex(atlas, false);
    graphic_texture_wrap_set(font.texture, GRAPHIC_TEXTURE_WRAP_CLAMP);

    graphic_image_free(atlas);

    /*
     * The per glyph bitmaps have served their purpose. Freeing them
     * here keeps the built in font's 192 glyphs from holding a megabyte
     * of small allocations for the rest of the program.
     */
    {
        int i;

        for (i = 0; i < glyph_count; i++) {
            graphic_image_free(font.glyphs[i].image);
            font.glyphs[i].image.data   = NULL;
            font.glyphs[i].image.width  = 0;
            font.glyphs[i].image.height = 0;
        }
    }

    return font;
}

/*
 * The built in font is carried as outlines and rasterised on request,
 * so there is no single baked size to be wrong for somebody. Asking
 * for 48 pixels gets glyphs drawn at 48, not 16 magnified three times.
 */
graphic_font_t graphic_font_default_load(int size)
{
    if (size <= 0)
        size = BUILTIN_FONT_SIZE;

    return font_build(graphic_font_default_ttf,
                      (int)sizeof(graphic_font_default_ttf),
                      size,
                      NULL,
                      0);
}

/*
 * The shared one, at the default size. It belongs to the library: it
 * is built on first use, kept, and freed when the window closes, and
 * graphic_font_free() refuses to free it early. A build that found
 * no texture system to upload to is not kept, so asking before the
 * window exists does not leave a font without an atlas behind.
 */
graphic_font_t graphic_font_default_get(void)
{
    if (!default_font_ready) {
        graphic_font_t font = graphic_font_default_load(BUILTIN_FONT_SIZE);

        if (font.texture.id == 0) {
            graphic_font_free(font);
            return (graphic_font_t){ 0 };
        }

        default_font       = font;
        default_font_ready = true;
    }

    return default_font;
}

/*
 * The texture system goes away with the window, and the shared font
 * with it: a cached handle would point into the table of the next
 * window. Cleared first, so that graphic_font_free() does not refuse.
 */
void graphic_font_system_shutdown(void)
{
    graphic_font_t font = default_font;

    if (!default_font_ready)
        return;

    default_font_ready = false;
    memset(&default_font, 0, sizeof(default_font));
    graphic_font_free(font);
}

graphic_font_t graphic_font_load_from_memory(const char          *file_type,
                                             const unsigned char *file_data,
                                             int                  data_size,
                                             int                  font_size,
                                             const int           *codepoints,
                                             int                  codepoint_count)
{
    graphic_font_t font = { 0 };

    (void)file_type; /* stb_truetype sniffs the header */

    return (file_data == NULL) ?
           font :
           font_build(file_data,
                      data_size,
                      font_size,
                      codepoints,
                      codepoint_count);
}

graphic_font_t graphic_font_load_ex(const char *file_name,
                                    int         font_size,
                                    const int  *codepoints,
                                    int         codepoint_count)
{
    graphic_font_t font = { 0 };
    unsigned char *data;
    long           size;
    FILE          *file;

    if (file_name == NULL)
        return font;

    file = fopen(file_name, "rb");
    if (file == NULL)
        return font;

    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);

    if (size <= 0) {
        fclose(file);
        return font;
    }

    data = (unsigned char *)malloc((size_t)size);
    if (data == NULL) {
        fclose(file);
        return font;
    }

    if (fread(data, 1, (size_t)size, file) == (size_t)size)
        font = font_build(data,
                          (int)size,
                          font_size,
                          codepoints,
                          codepoint_count);

    fclose(file);
    free(data);

    return font;
}

graphic_font_t graphic_font_load(const char *file_name)
{
    return graphic_font_load_ex(file_name, DEFAULT_FONT_SIZE, NULL, 0);
}

static bool pixel_is_key(graphic_image_t image,
                         int             x,
                         int             y,
                         graphic_color_t key)
{
    return graphic_color_is_equal(graphic_image_color_get(image, x, y), key);
}

/*
 * A bitmap font laid out as a grid of glyphs separated by the key
 * colour. Character cells are found by scanning for the first row and
 * column that are not the key, which is how such images are built by
 * hand.
 */
graphic_font_t graphic_font_load_from_image(graphic_image_t image,
                                            graphic_color_t key,
                                            int             first_char)
{
    graphic_font_t        font     = { 0 };
    graphic_image_t       working;
    rect_t               *recs;
    graphic_glyph_info_t *glyphs;
    int                   count    = 0;
    int                   capacity = 512;
    int                   x;
    int                   y;
    int                   i;

    if (!graphic_image_is_valid(image))
        return font;

    recs = (rect_t *)calloc((size_t)capacity, sizeof(rect_t));
    if (recs == NULL)
        return font;

    /* find the character cells */
    for (y = 0; y < image.height && count < capacity; y++) {
        for (x = 0; x < image.width && count < capacity; x++) {
            vec2_t point           = { (float)x, (float)y };
            int    width           = 0;
            int    height          = 0;
            bool   inside_previous = false;
            int    j;

            if (pixel_is_key(image, x, y, key))
                continue;

            /* skip anything already covered by a found cell */
            for (j = 0; j < count; j++) {
                if (graphic_point_in_rect(point, recs[j])) {
                    inside_previous = true;
                    break;
                }
            }

            if (inside_previous)
                continue;

            while (x + width < image.width &&
                   !pixel_is_key(image, x + width, y, key))
                width++;

            while (y + height < image.height &&
                   !pixel_is_key(image, x, y + height, key))
                height++;

            recs[count] = (rect_t){ (float)x,
                                    (float)y,
                                    (float)width,
                                    (float)height };
            count++;

            x += width;
        }
    }

    if (count == 0) {
        free(recs);
        return font;
    }

    glyphs = (graphic_glyph_info_t *)calloc((size_t)count,
                                            sizeof(graphic_glyph_info_t));
    if (glyphs == NULL) {
        free(recs);
        return font;
    }

    working = graphic_image_copy(image);
    graphic_image_color_replace(&working, key, (graphic_color_t){ 0, 0, 0, 0 });

    for (i = 0; i < count; i++) {
        glyphs[i].value     = first_char + i;
        glyphs[i].offset_x  = 0;
        glyphs[i].offset_y  = 0;
        glyphs[i].advance_x = (int)recs[i].width;
    }

    font.base_size     = (int)recs[0].height;
    font.glyph_count   = count;
    font.glyph_padding = 0;
    font.recs          = recs;
    font.glyphs        = glyphs;
    font.texture       = graphic_texture_load_from_image_ex(working, false);
    graphic_texture_wrap_set(font.texture, GRAPHIC_TEXTURE_WRAP_CLAMP);

    graphic_image_free(working);

    return font;
}

bool graphic_font_is_valid(graphic_font_t font)
{
    return font.glyph_count > 0 &&
           font.recs != NULL &&
           font.glyphs != NULL &&
           font.base_size > 0 &&
           graphic_texture_is_valid(font.texture);
}

void graphic_font_free(graphic_font_t font)
{
    /*
     * The default font is shared, and freeing it here would leave
     * the cache holding pointers into freed memory for the next
     * caller. Easy to do by accident now that
     * graphic_font_default_load() sits beside it, whose result
     * must be freed, so it is refused rather than trusted.
     */
    if (default_font_ready &&
        font.glyphs != NULL &&
        font.glyphs == default_font.glyphs)
        return;

    if (font.glyphs != NULL)
        graphic_font_data_free(font.glyphs, font.glyph_count);

    free(font.recs);

    if (font.texture.id != 0)
        graphic_texture_free(font.texture);
}

/* ------------------------------------------------------------------ */
/* glyph lookup                                                       */
/* ------------------------------------------------------------------ */

/*
 * A codepoint the font lacks is drawn as its question mark, as the
 * UTF-8 decoder reports malformed input. Index 0 stands in only for
 * a font without one; in the built in font that is the space, which
 * would make missing text silently vanish.
 */
int graphic_font_glyph_index_get(graphic_font_t font, int codepoint)
{
    int fallback = 0;
    int i;

    if (font.glyphs == NULL)
        return 0;

    for (i = 0; i < font.glyph_count; i++) {
        if (font.glyphs[i].value == codepoint)
            return i;
        if (font.glyphs[i].value == '?')
            fallback = i;
    }

    return fallback;
}

graphic_glyph_info_t graphic_font_glyph_info_get(graphic_font_t font,
                                                 int            codepoint)
{
    graphic_glyph_info_t empty = { 0, 0, 0, 0, { NULL, 0, 0, 0, 0 } };

    if (font.glyphs == NULL)
        return empty;

    return font.glyphs[graphic_font_glyph_index_get(font, codepoint)];
}

rect_t graphic_font_glyph_atlas_rec_get(graphic_font_t font, int codepoint)
{
    rect_t empty = { 0.0f, 0.0f, 0.0f, 0.0f };

    if (font.recs == NULL)
        return empty;

    return font.recs[graphic_font_glyph_index_get(font, codepoint)];
}

/* ------------------------------------------------------------------ */
/* metrics                                                            */
/* ------------------------------------------------------------------ */

void graphic_font_linespacing_set(int spacing)
{
    text_line_spacing = spacing;
}

int graphic_font_text_line_spacing_get(void)
{
    return text_line_spacing;
}

/*
 * Measuring needs the glyph table and nothing else. Requiring a valid
 * texture would mean no text could be laid out before a window exists,
 * which is exactly when a tool wants to measure it.
 */
static bool font_has_metrics(graphic_font_t font)
{
    return font.glyphs != NULL &&
           font.recs != NULL &&
           font.glyph_count > 0 &&
           font.base_size > 0;
}

vec2_t graphic_font_measure_text_codepoints(graphic_font_t font,
                                            const int     *codepoints,
                                            int            length,
                                            float          font_size,
                                            float          spacing)
{
    vec2_t size       = { 0.0f, 0.0f };
    float  line_width = 0.0f;
    float  scale;
    int    lines      = 1;
    int    i;

    if (!font_has_metrics(font) || codepoints == NULL || length <= 0)
        return size;

    scale = font_size / (float)font.base_size;

    for (i = 0; i < length; i++) {
        int index;

        if (codepoints[i] == '\n') {
            if (line_width > size.x)
                size.x = line_width;

            line_width = 0.0f;
            lines++;
            continue;
        }

        index = graphic_font_glyph_index_get(font, codepoints[i]);

        if (font.glyphs[index].advance_x != 0)
            line_width += (float)font.glyphs[index].advance_x * scale;
        else
            line_width += font.recs[index].width *
                          scale + (float)font.glyphs[index].offset_x * scale;

        line_width += spacing;
    }

    if (line_width > size.x)
        size.x = line_width;

    /* the trailing spacing after the last glyph is not part of it */
    if (size.x > 0.0f)
        size.x -= spacing;

    size.y = (float)lines *
             font_size + (float)(lines - 1) * (float)text_line_spacing;

    return size;
}

vec2_t graphic_font_measure_text_ex(graphic_font_t font,
                                    const char    *text,
                                    float          font_size,
                                    float          spacing)
{
    vec2_t size  = { 0.0f, 0.0f };
    int   *codepoints;
    int    count = 0;

    if (text == NULL)
        return size;

    codepoints = graphic_codepoints_load(text, &count);
    if (codepoints == NULL)
        return size;

    size = graphic_font_measure_text_codepoints(font,
                                                codepoints,
                                                count,
                                                font_size,
                                                spacing);

    graphic_codepoints_free(codepoints);

    return size;
}

int graphic_font_measure_text(const char *text, int font_size)
{
    graphic_font_t font    = graphic_font_default_get();
    float          spacing = (float)font_size / 10.0f;

    if (!font_has_metrics(font))
        return 0;

    return (int)graphic_font_measure_text_ex(font,
                                             text,
                                             (float)font_size,
                                             spacing).x;
}

/* ------------------------------------------------------------------ */
/* export                                                             */
/* ------------------------------------------------------------------ */

bool graphic_font_export_as_code(graphic_font_t font, const char *file_name)
{
    FILE *file;
    int   i;

    if (!graphic_font_is_valid(font) || file_name == NULL)
        return false;

    file = fopen(file_name, "w");
    if (file == NULL)
        return false;

    fprintf(file, "/* generated by graphic_font_export_as_code */\n\n");
    fprintf(file, "#define FONT_BASE_SIZE     %d\n", font.base_size);
    fprintf(file, "#define FONT_GLYPH_COUNT   %d\n", font.glyph_count);
    fprintf(file, "#define FONT_GLYPH_PADDING %d\n\n", font.glyph_padding);

    fprintf(file, "static const rect_t font_recs[FONT_GLYPH_COUNT] = {\n");
    for (i = 0; i < font.glyph_count; i++)
        fprintf(file,
                "\t{ %.0ff, %.0ff, %.0ff, %.0ff },\n",
                font.recs[i].x,
                font.recs[i].y,
                font.recs[i].width,
                font.recs[i].height);
    fprintf(file, "};\n\n");

    fprintf(file, "static const graphic_glyph_info_t font_glyphs[FONT_GLYPH_COUNT] = {\n");
    for (i = 0; i < font.glyph_count; i++)
        fprintf(file,
                "\t{ %d, %d, %d, %d, { 0 } },\n",
                font.glyphs[i].value,
                font.glyphs[i].offset_x,
                font.glyphs[i].offset_y,
                font.glyphs[i].advance_x);
    fprintf(file, "};\n\n");

    /*
     * The atlas is not written out: reading it back would mean a GPU
     * round trip, and the caller already has the image it built the
     * font from.
     */
    fprintf(file, "/* the atlas image is not included; export it with graphic_image_export_as_code */\n");

    fclose(file);

    return true;
}

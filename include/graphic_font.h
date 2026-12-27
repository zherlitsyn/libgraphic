/* SPDX-License-Identifier: MIT */
#ifndef GRAPHIC_FONT_H
#define GRAPHIC_FONT_H

#include <stdbool.h>

#include "graphic_color.h"
#include "graphic_image.h"
#include "graphic_linalg.h"
#include "graphic_texture.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fonts and text.
 *
 * Glyphs are rasterised once into an atlas at the font's base size and
 * scaled on the GPU when drawn. That is why the rasteriser does not
 * hint: hinting fits outlines to a pixel grid, and the grid is gone as
 * soon as the atlas is sampled at another size.
 *
 * The default font is Inter, subset to printable ASCII, Cyrillic and
 * the numero sign and embedded as outlines, so it rasterises at any
 * size rather than being a fixed bitmap.
 */

enum graphic_font_type {
    GRAPHIC_FONT_DEFAULT = 0,    /* antialiased coverage */
    GRAPHIC_FONT_BITMAP,         /* no antialiasing, hard threshold */
    GRAPHIC_FONT_SDF,            /* signed distance field */
};

enum graphic_font_pack {
    GRAPHIC_FONT_PACK_ROWS = 0,    /* shelf packing, deterministic */
    GRAPHIC_FONT_PACK_SKYLINE,     /* falls back to rows for now */
};

typedef struct graphic_glyph_info {
    int             value;     /* codepoint */
    int             offset_x;  /* from the pen position */
    int             offset_y;  /* from the line top */
    int             advance_x; /* 0 means use the atlas width */
    graphic_image_t image;     /* freed once the atlas is built */
} graphic_glyph_info_t;

typedef struct graphic_font {
    int                   base_size; /* the size the atlas was baked at */
    int                   glyph_count;
    int                   glyph_padding;

    graphic_texture_t     texture;
    rect_t               *recs; /* one per glyph, into the atlas */
    graphic_glyph_info_t *glyphs;
} graphic_font_t;

/* ------------------------------------------------------------------ */
/* fonts                                                               */
/*                                                                     */
/* A NULL codepoint list means ASCII plus Cyrillic, which is what the  */
/* embedded font covers.                                               */
/* ------------------------------------------------------------------ */

graphic_font_t graphic_font_default_get     (void);

graphic_font_t graphic_font_load            (const char *file_name);

graphic_font_t graphic_font_load_ex         (const char *file_name,
                                             int         font_size,
                                             const int  *codepoints,
                                             int         codepoint_count);

graphic_font_t graphic_font_load_from_image (graphic_image_t image,
                                             graphic_color_t key,
                                             int             first_char);

/*
 * The built in font rasterised at the size asked for, which the caller
 * owns and frees with graphic_font_free(). Inter Regular, printable
 * ASCII and Cyrillic, with a slashed zero.
 *
 * graphic_font_default_get() is the shared one at 16 pixels and must
 * not be freed; this is for any other size.
 */
graphic_font_t graphic_font_default_load (int size);

graphic_font_t graphic_font_load_from_memory(const char          *file_type,
                                             const unsigned char *file_data,
                                             int                  data_size,
                                             int                  font_size,
                                             const int           *codepoints,
                                             int                  codepoint_count);

bool           graphic_font_is_valid     (graphic_font_t font);

void           graphic_font_free         (graphic_font_t font);

graphic_glyph_info_t *graphic_font_data_load(const unsigned char *file_data,
                                             int                  data_size,
                                             int                  font_size,
                                             const int           *codepoints,
                                             int                  codepoint_count,
                                             int                  type,
                                             int                 *glyph_count);

void graphic_font_data_free(graphic_glyph_info_t *glyphs, int glyph_count);

graphic_image_t graphic_image_generate_font_atlas(const graphic_glyph_info_t *glyphs,
                                                  rect_t                    **glyph_recs,
                                                  int                         glyph_count,
                                                  int                         font_size,
                                                  int                         padding,
                                                  int                         pack_method);

bool graphic_font_export_as_code(graphic_font_t font, const char *file_name);

/* ------------------------------------------------------------------ */
/* text metrics                                                       */
/* ------------------------------------------------------------------ */

void graphic_font_linespacing_set(int spacing);

int graphic_font_measure_text(const char *text, int font_size);

vec2_t graphic_font_measure_text_ex(graphic_font_t font,
                                    const char    *text,
                                    float          font_size,
                                    float          spacing);

vec2_t graphic_font_measure_text_codepoints(graphic_font_t font,
                                            const int     *codepoints,
                                            int            length,
                                            float          font_size,
                                            float          spacing);

int graphic_font_glyph_index_get(graphic_font_t font, int codepoint);

graphic_glyph_info_t graphic_font_glyph_info_get(graphic_font_t font,
                                                 int            codepoint);

rect_t graphic_font_glyph_atlas_rec_get(graphic_font_t font, int codepoint);

/* ------------------------------------------------------------------ */
/* codepoints and UTF-8                                                */
/*                                                                     */
/* An invalid sequence decodes to U+003F, the question mark, and       */
/* reports the size it consumed, so a decoder loop always advances.    */
/* ------------------------------------------------------------------ */

char       *graphic_utf8_load              (const int *codepoints, int length);

void        graphic_utf8_free              (char *text);

int        *graphic_codepoints_load        (const char *text, int *count);

void        graphic_codepoints_free        (int *codepoints);

int         graphic_codepoint_count_get    (const char *text);

int         graphic_codepoint_get          (const char *text,
                                            int        *codepoint_size);

int         graphic_codepoint_next_get     (const char *text,
                                            int        *codepoint_size);

int         graphic_codepoint_previous_get (const char *text,
                                            int        *codepoint_size);

const char *graphic_codepoint_to_utf8      (int codepoint, int *utf8_size);

#ifdef __cplusplus
}
#endif

#endif /* GRAPHIC_FONT_H */

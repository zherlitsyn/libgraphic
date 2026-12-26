#ifndef GRAPHIC_TEXTURE_H
#define GRAPHIC_TEXTURE_H

#include <stdbool.h>

#include "graphic_color.h"
#include "graphic_image.h"
#include "graphic_linalg.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Textures live on the GPU. Like everything else public here, this
 * header carries no Vulkan: a texture is a handle into a table the
 * backend keeps, plus the geometry the caller needs for drawing.
 *
 * Handle 0 is the built in white 1x1 texture. Untextured geometry
 * samples it and multiplies by white, which is why there is only one
 * shader and one set of pipelines.
 */

typedef struct graphic_texture {
    unsigned int id;     /* 0 is the default white texture */
    int          width;
    int          height;
    int          mipmaps;
    int          format; /* enum graphic_pixel_format */
} graphic_texture_t;

enum graphic_texture_filter {
    GRAPHIC_TEXTURE_FILTER_POINT = 0,
    GRAPHIC_TEXTURE_FILTER_BILINEAR,
    GRAPHIC_TEXTURE_FILTER_TRILINEAR,    /* needs mipmaps */
    GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_4X,
    GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_8X,
    GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_16X,
};

enum graphic_texture_wrap {
    GRAPHIC_TEXTURE_WRAP_REPEAT = 0,
    GRAPHIC_TEXTURE_WRAP_CLAMP,
    GRAPHIC_TEXTURE_WRAP_MIRROR_REPEAT,
    GRAPHIC_TEXTURE_WRAP_MIRROR_CLAMP,
};

enum graphic_npatch_layout {
    GRAPHIC_NPATCH_NINE_PATCH = 0,            /* 3x3 */
    GRAPHIC_NPATCH_THREE_PATCH_VERTICAL,      /* 1x3 */
    GRAPHIC_NPATCH_THREE_PATCH_HORIZONTAL,    /* 3x1 */
};

/*
 * An offscreen target. Its colour attachment is an ordinary texture,
 * so once the target has been drawn into it can be sampled and drawn
 * like any other.
 *
 * The result is not stored upside down: the same negative viewport
 * height used for the window applies here, so a source rectangle
 * needs no flipping.
 */
typedef struct graphic_render_texture {
    unsigned int      id;    /* 0 is invalid, unlike a texture */
    graphic_texture_t texture;
    graphic_texture_t depth; /* size only: depth is not sampled */
} graphic_render_texture_t;

typedef struct graphic_npatch_info {
    rect_t source;
    int    left;
    int    top;
    int    right;
    int    bottom;
    int    layout; /* enum graphic_npatch_layout */
} graphic_npatch_info_t;

/* ------------------------------------------------------------------ */
/* resources                                                          */
/* ------------------------------------------------------------------ */

graphic_texture_t graphic_texture_load            (const char *file_name);

graphic_texture_t graphic_texture_load_from_image (graphic_image_t image);

/*
 * Mipmaps are right for a surface seen at many distances and wrong for
 * an atlas: a reduced level shrinks the gaps between its entries along
 * with everything else, and neighbours bleed into each other. Font
 * atlases use this with mipmaps off.
 */
graphic_texture_t graphic_texture_load_from_image_ex(graphic_image_t image,
                                                     bool            generate_mipmaps);

bool graphic_texture_is_valid(graphic_texture_t texture);

void graphic_texture_free(graphic_texture_t texture);

/* pixels must match the texture format and cover the whole surface */
void graphic_texture_update(graphic_texture_t texture, const void *pixels);

void graphic_texture_update_rec(graphic_texture_t texture,
                                 rect_t            rectangle,
                                 const void       *pixels);

graphic_render_texture_t graphic_render_texture_load(int width, int height);

bool graphic_render_texture_is_valid(graphic_render_texture_t target);

void graphic_render_texture_free(graphic_render_texture_t target);

/*
 * Everything drawn between these lands in the target instead of the
 * window. They do not nest.
 */
void graphic_mode_texture_begin (graphic_render_texture_t target);

void graphic_mode_texture_end   (void);

/*
 * Read pixels back from the GPU, which stalls until the queue drains.
 * A presented image can no longer be read, so reading the screen ends
 * the frame: call it after the last draw and before
 * graphic_drawing_end(), which then only polls events and waits.
 */
graphic_image_t graphic_image_load_from_texture  (graphic_texture_t texture);

graphic_image_t graphic_image_load_from_screen   (void);

void            graphic_texture_generate_mipmaps (graphic_texture_t *texture);

void            graphic_texture_filter_set       (graphic_texture_t texture,
                                                  int               filter);

void            graphic_texture_wrap_set         (graphic_texture_t texture,
                                                  int               wrap);

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/*                                                                     */
/* A negative width or height in the source rectangle mirrors the      */
/* texture on that axis, which is the usual way to flip a sprite.      */
/* ------------------------------------------------------------------ */

void graphic_texture_draw        (graphic_texture_t texture,
                                  int               x,
                                  int               y,
                                  graphic_color_t   tint);

void graphic_texture_draw_v      (graphic_texture_t texture,
                                  vec2_t            position,
                                  graphic_color_t   tint);

void graphic_texture_draw_ex     (graphic_texture_t texture,
                                  vec2_t            position,
                                  float             rotation,
                                  float             scale,
                                  graphic_color_t   tint);

void graphic_texture_draw_rec    (graphic_texture_t texture,
                                  rect_t            source,
                                  vec2_t            position,
                                  graphic_color_t   tint);

void graphic_texture_draw_pro    (graphic_texture_t texture,
                                  rect_t            source,
                                  rect_t            destination,
                                  vec2_t            origin,
                                  float             rotation,
                                  graphic_color_t   tint);

void graphic_texture_draw_npatch (graphic_texture_t     texture,
                                  graphic_npatch_info_t npatch_info,
                                  rect_t                destination,
                                  vec2_t                origin,
                                  float                 rotation,
                                  graphic_color_t       tint);

#ifdef __cplusplus
}
#endif

#endif /* GRAPHIC_TEXTURE_H */

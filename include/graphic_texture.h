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

/* reads pixels back from the GPU, which stalls until the queue drains */
graphic_image_t graphic_image_load_from_texture(graphic_texture_t texture);

#ifdef __cplusplus
}
#endif

#endif /* GRAPHIC_TEXTURE_H */
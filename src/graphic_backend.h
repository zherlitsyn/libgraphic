#ifndef GRAPHIC_BACKEND_H
#define GRAPHIC_BACKEND_H

#include <stdbool.h>
#include <stdint.h>

#include "graphic_internal.h"

bool graphic_backend_init(int         width,
                          int         height,
                          const char *title,
                          uint32_t    flags);

void graphic_backend_shutdown(void);

/*
 * Returns false when the frame must be skipped, either because the
 * window is minimised or because the swapchain went out of date.
 */
bool graphic_backend_frame_begin(struct graphic_vertex **vertices,
                                 uint32_t               *capacity);

void graphic_backend_frame_end(void);

void graphic_backend_clear_color_set(graphic_color_t color);
bool graphic_backend_swapchain_recreate(void);

/*
 * Handles the texture module needs. Declared with void * so this
 * header stays free of vulkan.h for everyone else; the texture code
 * casts them back.
 */
void    *graphic_backend_device_get          (void);

void    *graphic_backend_physical_device_get (void);

void    *graphic_backend_graphics_queue_get  (void);

uint32_t graphic_backend_graphics_family_get (void);

/*
 * A command buffer for work that must finish before the caller
 * continues, such as a texture upload. _end submits it and waits, so
 * the staging buffer can be freed immediately after.
 */
void *graphic_backend_command_once_begin (void);

void  graphic_backend_command_once_end   (void *command_buffer);

struct graphic_buffer;

/*
 * Reading the window back. Both work only inside a frame: _get
 * describes the window, and _request makes graphic_backend_frame_end()
 * copy it into the buffer before presenting it.
 */
bool graphic_backend_screen_get          (uint32_t *width,
                                          uint32_t *height,
                                          bool     *bgr_order);

void graphic_backend_screen_copy_request (const struct graphic_buffer *buffer);

#endif /* GRAPHIC_BACKEND_H */

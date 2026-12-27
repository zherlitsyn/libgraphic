#ifndef GRAPHIC_PLATFORM_H
#define GRAPHIC_PLATFORM_H

#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "graphic.h"

/*
 * Internal hooks the rest of the library needs from the platform.
 * The user facing window, monitor and cursor calls are declared in
 * graphic.h and implemented in the same file as these, because on the
 * desktop they are nothing but thin GLFW wrappers.
 *
 * Porting to another window system means writing one more
 * graphic_platform_*.c that implements both sets.
 */

bool graphic_platform_window_create(int         width,
                                    int         height,
                                    const char *title,
                                    uint32_t    flags);

void graphic_platform_window_destroy(void);

const char *const *graphic_platform_instance_extensions_get(uint32_t *count);

bool graphic_platform_surface_create(VkInstance    instance,
                                     VkSurfaceKHR *surface);

/* drawable size in pixels; 0x0 while minimised */
void graphic_platform_framebuffer_size_get(uint32_t *width,
                                           uint32_t *height);

/* cleared once per frame, drives graphic_window_is_resized() */
void graphic_platform_resized_flag_clear(void);

/* the flags the window was created with, for the backend to read */
uint32_t graphic_platform_window_flags_get(void);

/* implemented in graphic_input_glfw.c, driven by graphic_events_poll() */
void graphic_platform_input_init(void);

void graphic_platform_input_shutdown(void);

void graphic_platform_input_prepare(void);

void graphic_platform_input_gamepads_update(void);

#endif /* GRAPHIC_PLATFORM_H */

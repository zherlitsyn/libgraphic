#ifndef GRAPHIC_H
#define GRAPHIC_H

#include <stdbool.h>
#include <stdint.h>

#include "graphic_linalg.h"
#include "graphic_camera.h"
#include "graphic_color.h"
#include "graphic_image.h"
#include "graphic_texture.h"
#include "graphic_font.h"
#include "graphic_input.h"
#include "graphic_geometry.h"
#include "graphic_draw.h"

/*
 * Public API of the graphic library: an immediate mode drawing layer
 * over Vulkan, GLFW and VMA.
 *
 * Deliberately free of any Vulkan header dependency: every backend
 * handle lives behind an opaque context in src/graphic_backend.c
 */

/* ------------------------------------------------------------------ */
/* enumerations                                                       */
/* ------------------------------------------------------------------ */

enum graphic_draw_mode {
    GRAPHIC_DRAW_LINES = 1,
    GRAPHIC_DRAW_TRIANGLES,
    GRAPHIC_DRAW_QUADS,     /* expanded to triangles by index */
};

enum graphic_matrix_mode {
    GRAPHIC_MATRIX_MODELVIEW = 0,
    GRAPHIC_MATRIX_PROJECTION,
};

/*
 * Passed to graphic_window_flags_set() before creating the window, or
 * to graphic_window_state_set() afterwards. Flags marked "creation
 * only" are read once by graphic_window() and ignored later.
 */
enum graphic_window_flag {
    GRAPHIC_WINDOW_RESIZABLE         = 1 << 0,
    GRAPHIC_WINDOW_VSYNC             = 1 << 1,
    GRAPHIC_WINDOW_MSAA_4X           = 1 << 2,    /* creation only */
    GRAPHIC_WINDOW_VALIDATION        = 1 << 3,    /* creation only */
    GRAPHIC_WINDOW_FULLSCREEN        = 1 << 4,
    GRAPHIC_WINDOW_UNDECORATED       = 1 << 5,
    GRAPHIC_WINDOW_HIDDEN            = 1 << 6,
    GRAPHIC_WINDOW_MINIMIZED         = 1 << 7,
    GRAPHIC_WINDOW_MAXIMIZED         = 1 << 8,
    GRAPHIC_WINDOW_UNFOCUSED         = 1 << 9,
    GRAPHIC_WINDOW_TOPMOST           = 1 << 10,
    GRAPHIC_WINDOW_TRANSPARENT       = 1 << 11,   /* creation only */
    GRAPHIC_WINDOW_HIGHDPI           = 1 << 12,   /* creation only */
    GRAPHIC_WINDOW_MOUSE_PASSTHROUGH = 1 << 13,
    GRAPHIC_WINDOW_BORDERLESS        = 1 << 14,
};

/*
 * Blending is baked into the Vulkan pipeline, not a dynamic state, so
 * each mode used costs one more pipeline. They are compiled on first
 * use rather than up front.
 */
enum graphic_blend_mode {
    GRAPHIC_BLEND_ALPHA = 0,     /* src alpha over destination */
    GRAPHIC_BLEND_ADDITIVE,      /* glow, sparks, light */
    GRAPHIC_BLEND_MULTIPLIED,    /* shadow and tint */
    GRAPHIC_BLEND_ADD_COLORS,    /* straight sum, ignores alpha */
    GRAPHIC_BLEND_SUBTRACT_COLORS,
    GRAPHIC_BLEND_ALPHA_PREMULTIPLY,
    GRAPHIC_BLEND_MODE_COUNT,
};

enum graphic_cursor_mode {
    GRAPHIC_CURSOR_NORMAL = 0,
    GRAPHIC_CURSOR_HIDDEN,
    GRAPHIC_CURSOR_DISABLED,     /* captured and unbounded, for FPS */
};

/* ------------------------------------------------------------------ */
/* window                            (src/graphic_platform_glfw.c)    */
/* ------------------------------------------------------------------ */

void graphic_window_flags_set(uint32_t flags); /* before graphic_window() */

bool graphic_window(int         width,
                    int         height,
                    const char *title);

void graphic_window_close(void);

bool graphic_window_should_close(void);

bool   graphic_window_is_ready          (void);

bool   graphic_window_is_fullscreen     (void);

bool   graphic_window_is_hidden         (void);

bool   graphic_window_is_minimized      (void);

bool   graphic_window_is_maximized      (void);

bool   graphic_window_is_focused        (void);

bool   graphic_window_is_resized        (void);

bool   graphic_window_is_state          (uint32_t flag);

void   graphic_window_state_set         (uint32_t flags);

void   graphic_window_state_clear       (uint32_t flags);

void   graphic_window_fullscreen_toggle (void);

void   graphic_window_borderless_toggle (void);

void   graphic_window_maximize          (void);

void   graphic_window_minimize          (void);

void   graphic_window_restore           (void);

void   graphic_window_title_set         (const char *title);

void   graphic_window_icon_set          (graphic_image_t image);

void   graphic_window_icons_set         (const graphic_image_t *images,
                                         int                    count);

void   graphic_window_position_set      (int x, int y);

vec2_t graphic_window_position_get      (void);

void   graphic_window_monitor_set       (int monitor);

void   graphic_window_size_set          (int width, int height);

void   graphic_window_size_min_set      (int width, int height);

void   graphic_window_size_max_set      (int width, int height);

void   graphic_window_opacity_set       (float opacity);

void   graphic_window_focus_set         (void);

void  *graphic_window_handle_get        (void);

vec2_t graphic_window_scale_dpi_get     (void);

/*
 * How many samples the window is actually using. One means no
 * antialiasing, whether none was asked for or the device could not
 * give it.
 */
int graphic_window_msaa_samples_get(void);

/* ------------------------------------------------------------------ */
/* screen and monitors               (src/graphic_platform_glfw.c)    */
/* ------------------------------------------------------------------ */

/*
 * Screen size is in window coordinates, render size is in pixels.
 * They differ on a HiDPI display; the render size is what the
 * swapchain and the projection matrix use.
 */
int graphic_screen_width_get(void);
int graphic_screen_height_get(void);
int graphic_render_width_get(void);
int graphic_render_height_get(void);

int         graphic_monitor_count_get           (void);

int         graphic_monitor_current_get         (void);

vec2_t      graphic_monitor_position_get        (int monitor);

int         graphic_monitor_width_get           (int monitor);

int         graphic_monitor_height_get          (int monitor);

int         graphic_monitor_physical_width_get  (int monitor);

int         graphic_monitor_physical_height_get (int monitor);

int         graphic_monitor_refresh_rate_get    (int monitor);

const char *graphic_monitor_name_get            (int monitor);

/* ------------------------------------------------------------------ */
/* events, cursor and time           (src/graphic_platform_glfw.c)    */
/* ------------------------------------------------------------------ */

void   graphic_events_poll           (void);
void   graphic_event_waiting_enable  (void); /* block until input */
void   graphic_event_waiting_disable (void);
void   graphic_cursor_show           (void);
void   graphic_cursor_hide           (void);
bool   graphic_cursor_is_hidden      (void);
void   graphic_cursor_enable         (void);
void   graphic_cursor_disable        (void);
bool   graphic_cursor_is_on_screen   (void);
double graphic_time_get              (void); /* seconds since init */
void   graphic_time_wait             (double seconds);

/* ------------------------------------------------------------------ */
/* clipboard and dropped files       (src/graphic_platform_glfw.c)    */
/* ------------------------------------------------------------------ */

#define GRAPHIC_MAX_DROPPED_FILES    512

typedef struct graphic_file_path_list {
    unsigned int capacity;
    unsigned int count;
    char       **paths;
} graphic_file_path_list_t;

void                     graphic_clipboard_text_set  (const char *text);
const char              *graphic_clipboard_text_get  (void);
graphic_image_t          graphic_clipboard_image_get (void);
bool                     graphic_file_is_dropped     (void);
graphic_file_path_list_t graphic_file_dropped_load   (void);
void graphic_file_dropped_free(graphic_file_path_list_t files);

/* ------------------------------------------------------------------ */
/* frame lifecycle                   (src/graphic_core.c)             */
/* ------------------------------------------------------------------ */

void graphic_drawing_begin(void);
void graphic_drawing_end(void);

/*
 * graphic_drawing_end() is the sum of these three plus the frame
 * limiter. Call them yourself instead of it when you want full
 * control over the shape of the frame.
 */
void graphic_screen_buffer_swap (void); /* record, submit, present */

void graphic_background_clear   (graphic_color_t color);

/*
 * Reads the window back and writes it; the format follows the name.
 * It ends the frame, so it goes after the last draw and before
 * graphic_drawing_end().
 */
void graphic_screenshot         (const char *file_name);


void graphic_mode2d_begin(graphic_camera2d_t camera);
void graphic_mode2d_end(void);
void graphic_mode3d_begin(graphic_camera3d_t camera);
void graphic_mode3d_end(void);

void graphic_mode_blend_begin(int mode); /* enum graphic_blend_mode */
void graphic_mode_blend_end(void);
void graphic_mode_scissor_begin(int x, int y, int width, int height);
void graphic_mode_scissor_end(void);

/* ------------------------------------------------------------------ */
/* immediate mode geometry           (src/graphic.c)                  */
/* ------------------------------------------------------------------ */

void graphic_matrix_mode(int mode); /* enum graphic_matrix_mode */
void graphic_matrix_push(void);
void graphic_matrix_pop(void);
void graphic_matrix_identity(void);
void graphic_matrix_load(mat4_t matrix);
void graphic_matrix_multiply(mat4_t matrix);

void graphic_translatef(float x,
                        float y,
                        float z);

void graphic_rotatef(float angle, /* degrees */
                     float x,
                     float y,
                     float z); 

void graphic_scalef(float x,
                    float y,
                    float z);

void graphic_begin(int mode); /* enum graphic_draw_mode */
void graphic_end(void);

void graphic_color4ub(uint8_t r,
                      uint8_t g,
                      uint8_t b,
                      uint8_t a);

void graphic_color4f(float r,
                     float g,
                     float b,
                     float a);

void graphic_normal3f(float x,
                      float y,
                      float z);

void graphic_texcoord2f(float u,
                        float v);

void graphic_vertex3f(float x,
                      float y,
                      float z);

void graphic_vertex2f(float x,
                      float y);

#endif /* GRAPHIC_H */

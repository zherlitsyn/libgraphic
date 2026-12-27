#ifndef GRAPHIC_INTERNAL_H
#define GRAPHIC_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "graphic.h"

#define GRAPHIC_MAX_MATRIX_STACK          32
#define GRAPHIC_BATCH_VERTICES_DEFAULT    (8 * 1024)
#define GRAPHIC_MAX_DRAW_CALLS            256
#define GRAPHIC_FRAMES_IN_FLIGHT          2

/*
 * 36 bytes. The layout must stay in sync with the vertex input
 * description built in graphic_pipeline.c.
 */
struct graphic_vertex {
    float   position[3];
    float   normal[3];
    uint8_t color[4];
    float   texcoord[2];
};

/*
 * One recorded draw command. The view projection matrix is stored per
 * draw call: since it travels as a push constant, the camera can change
 * mid frame without ever flushing the vertex buffer.
 */
struct graphic_draw_call {
    int      mode;           /* enum graphic_draw_mode */
    uint32_t vertex_offset;
    uint32_t vertex_count;
    uint32_t index_count;    /* non zero only for GRAPHIC_DRAW_QUADS */
    uint32_t texture_id;
    uint32_t        target_id;   /* 0 is the window */
    bool            clear;       /* start the segment by clearing */
    graphic_color_t clear_color;
    bool     depth_test;
    int      blend_mode;     /* enum graphic_blend_mode */
    bool     scissor;
    int      scissor_x;
    int      scissor_y;
    int      scissor_width;
    int      scissor_height;
    mat4_t   view_projection;
};

/* implemented in graphic.c, driven by graphic_core.c */
void graphic_batch_frame_begin(struct graphic_vertex *mapped,
                               uint32_t               capacity);

void graphic_batch_frame_end(void);

void graphic_batch_view_set(mat4_t view);

void graphic_batch_projection_set(mat4_t projection);

void graphic_batch_depth_test_set(bool enabled);

void graphic_batch_texture_set(unsigned int texture_id);

void     graphic_batch_target_set            (unsigned int target_id);

void     graphic_batch_clear_request         (graphic_color_t color);

mat4_t    graphic_batch_view_projection_get   (void);

bool graphic_batch_depth_test_get(void);

uint32_t graphic_batch_capacity_required_get(void);

/* implemented in graphic_backend.c, called once per frame from graphic.c */
void graphic_backend_draw_calls_record(const struct graphic_draw_call *calls,
                                       uint32_t                        count);

/*
 * Compiles the pipelines a blend mode needs, if they do not exist yet.
 * Called while the batch is being built, never during recording, so a
 * pipeline is never created inside a command buffer.
 */
void graphic_backend_blend_mode_prepare(int blend_mode);

/*
 * Implemented in the input backend. Playback writes straight into the
 * input state, so everything downstream, including the gesture
 * recogniser, sees a replayed run exactly as it saw the live one.
 */
void graphic_input_key_inject(int  key,
                              bool down);

void graphic_input_mouse_button_inject(int  button,
                                       bool down);

void graphic_input_mouse_position_inject(vec2_t position);

void graphic_input_mouse_wheel_inject(vec2_t motion);

/* implemented in graphic_texture.c, called from graphic_backend.c */
bool graphic_texture_system_init     (void);

void graphic_texture_system_shutdown (void);

/* implemented in graphic_font.c */
void graphic_font_system_shutdown       (void);

int  graphic_font_text_line_spacing_get (void);

/* the VkDescriptorSet for a texture handle, as an opaque pointer */
void *graphic_texture_descriptor_get(unsigned int texture_id);

/*
 * Render target plumbing for the backend. Handles are void * so this
 * header stays free of vulkan.h for the files that never need it.
 */
void *graphic_texture_target_color_view_get (unsigned int target_id);

void *graphic_texture_target_resolve_view_get (unsigned int target_id);

void *graphic_texture_target_depth_view_get (unsigned int target_id);

bool  graphic_texture_target_size_get       (unsigned int target_id,
                                             uint32_t    *width,
                                             uint32_t    *height);

void  graphic_texture_target_layout_prepare (void        *command_buffer,
                                             unsigned int target_id,
                                             bool         for_rendering,
                                             bool         preserve);

#endif /* GRAPHIC_INTERNAL_H */

#include <stddef.h>
#include <stdio.h>

#include "graphic_internal.h"
#include "graphic_backend.h"
#include "graphic_platform.h"

/*
 * Frame orchestration. This file owns nothing: it only sequences the
 * batch layer and the backend, and keeps the camera bookkeeping that
 * neither of them should know about.
 */

struct graphic_core_state {
    uint32_t flags;
    bool     initialised;
    bool     frame_valid;     /* false when the frame was skipped */

    /* 0 means the window; otherwise the active render target */
    int      target_width;
    int      target_height;

    double   time_previous;
    double   frame_target;    /* seconds per frame, 0 disables */
    float    frame_time;
    float    fps_accumulator;
    uint32_t fps_frames;
    int      fps;
};

static struct graphic_core_state core;

/*
 * The size everything projects against: the render target while one is
 * active, the window otherwise. Without this the 3D aspect ratio would
 * be taken from the window even when drawing into a target of a
 * different shape. A minimised window reports zero, which would put a
 * division by zero into the aspect ratio, so it is clamped to one.
 */
static void draw_size_get(uint32_t *width, uint32_t *height)
{
    if (core.target_width > 0 && core.target_height > 0) {
        *width  = (uint32_t)core.target_width;
        *height = (uint32_t)core.target_height;
        return;
    }

    graphic_platform_framebuffer_size_get(width, height);

    if (*width == 0)
        *width = 1;

    if (*height == 0)
        *height = 1;
}

static void projection_2d_set(void)
{
    uint32_t width;
    uint32_t height;
    draw_size_get(&width, &height);

    /*
     * Top left origin: bottom and top are swapped on purpose, so
     * that Y grows downwards in screen space as users expect.
     */
    graphic_batch_projection_set(mat4_ortho_get(0.0f,
                                                (float)width,
                                                (float)height,
                                                0.0f,
                                               -1.0f,
                                                1.0f));

    graphic_batch_view_set(mat4_identity_get());
    graphic_batch_depth_test_set(false);
}

void graphic_window_flags_set(uint32_t flags)
{
    core.flags = flags;
}

bool graphic_window(int         width,
                    int         height,
                    const char *title)
{
    if (!graphic_backend_init(width, height, title, core.flags))
        return false;

    core.time_previous = graphic_time_get();
    core.initialised   = true;

    return true;
}

void graphic_window_close(void)
{
    if (!core.initialised)
        return;

    graphic_font_system_shutdown();
    graphic_backend_shutdown();
    core.initialised = false;
}

/*
 * graphic_window_should_close() lives in the platform layer, but the
 * event pump has to run somewhere every frame. Doing it here would
 * duplicate whatever the caller already does, so the loop condition
 * pumps and this file only consumes the results.
 */
void graphic_fps_target_set(int fps)
{
    core.frame_target = (fps > 0) ? 1.0 / (double)fps : 0.0;
}

float graphic_frame_time_get(void)
{
    return core.frame_time;
}

int graphic_fps_get(void)
{
    return core.fps;
}

void graphic_drawing_begin(void)
{
    double now = graphic_time_get();

    core.frame_time    = (float)(now - core.time_previous);
    core.time_previous = now;

    /* a stalled frame must not turn into a huge time step */
    if (core.frame_time > 0.25f)
        core.frame_time = 0.25f;

    core.fps_accumulator += core.frame_time;
    core.fps_frames++;

    if (core.fps_accumulator >= 0.5f) {
        core.fps = (int)((float)core.fps_frames / core.fps_accumulator + 0.5f);
        core.fps_accumulator = 0.0f;
        core.fps_frames = 0;
    }

    core.target_width  = 0;
    core.target_height = 0;

    struct graphic_vertex *vertices = NULL;
    uint32_t capacity = 0;
    core.frame_valid = graphic_backend_frame_begin(&vertices, &capacity);

    /*
     * The batch is started even for a skipped frame: with a null
     * pointer it silently drops vertices while still counting how
     * many were wanted, which is what sizes the buffer next frame.
     */
    graphic_batch_frame_begin(vertices, capacity);

    projection_2d_set();
}

/*
 * Recorded into the batch rather than applied now: the clear becomes
 * the load op of the next rendering block, which is free on a tiled
 * GPU. It therefore applies to whichever target is active.
 */
void graphic_background_clear(graphic_color_t color)
{
    graphic_backend_clear_color_set(color);
    graphic_batch_clear_request(color);
}

/*
 * Everything drawn until graphic_mode_texture_end() goes to the
 * target. The 2D projection follows its size, so coordinates stay in
 * pixels of the target rather than of the window.
 */
void graphic_mode_texture_begin(graphic_render_texture_t target)
{
    if (!graphic_render_texture_is_valid(target))
        return;

    graphic_batch_target_set(target.id);

    core.target_width  = target.texture.width;
    core.target_height = target.texture.height;

    projection_2d_set();

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

void graphic_mode_texture_end(void)
{
    graphic_batch_target_set(0);

    core.target_width  = 0;
    core.target_height = 0;

    projection_2d_set();

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

/*
 * The 2D mode keeps the screen space projection and puts the camera
 * into the view matrix instead, so pixel coordinates stay pixel
 * coordinates and zoom is just a scale.
 */
void graphic_mode2d_begin(graphic_camera2d_t camera)
{
    projection_2d_set();
    graphic_batch_view_set(graphic_camera2d_matrix_get(camera));

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

void graphic_mode2d_end(void)
{
    projection_2d_set();

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

void graphic_mode3d_begin(graphic_camera3d_t camera)
{
    uint32_t width, height;
    draw_size_get(&width, &height);

    float aspect = (float)width / (float)height;

    if (camera.projection == GRAPHIC_CAMERA_ORTHOGRAPHIC) {
        float top   = camera.fovy / 2.0f;
        float right = top * aspect;

        graphic_batch_projection_set(mat4_ortho_get(-right,
                                                     right,
                                                    -top,
                                                     top,
                                                     0.01f,
                                                     1000.0f));
    } else {
        graphic_batch_projection_set(mat4_perspective_get(camera.fovy * DEG2RAD,
                                                          aspect,
                                                          0.01f,
                                                          1000.0f));
    }

    graphic_batch_view_set(mat4_look_at_get(camera.position,
                                            camera.target,
                                            camera.up));

    graphic_batch_depth_test_set(true);

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

void graphic_mode3d_end(void)
{
    projection_2d_set();

    graphic_matrix_mode(GRAPHIC_MATRIX_MODELVIEW);
    graphic_matrix_identity();
}

/*
 * Records the draw calls into the command buffer, submits and
 * presents. On a skipped frame the backend ignores the recording, so
 * no branch is needed around it.
 */
void graphic_screen_buffer_swap(void)
{
    graphic_batch_frame_end();

    if (core.frame_valid) {
        graphic_backend_frame_end();
        core.frame_valid = false;
    }
}

/*
 * Reads the window back and writes it out. The extension decides the
 * format, so a .png needs stb_image_write and a .bmp always works.
 * Reading the window ends the frame, so this is the frame's last call
 * before graphic_drawing_end().
 */
void graphic_screenshot(const char *file_name)
{
    graphic_image_t screen;

    if (file_name == NULL)
        return;

    screen = graphic_image_load_from_screen();

    if (!graphic_image_is_valid(screen)) {
        fprintf(stderr, "[graphic] screenshot: nothing to read\n");
        return;
    }

    if (!graphic_image_export(screen, file_name))
        fprintf(stderr,
                "[graphic] screenshot: could not write %s\n",
                file_name);

    graphic_image_free(screen);
}

/*
 * Convenience: present, pump input, then hold the frame back to the
 * target rate. Anyone who wants a different order calls the three
 * pieces directly and never calls this.
 */
void graphic_drawing_end(void)
{
    graphic_screen_buffer_swap();
    graphic_events_poll();

    if (core.frame_target > 0.0) {
        double elapsed = graphic_time_get() - core.time_previous;

        if (elapsed < core.frame_target)
            graphic_time_wait(core.frame_target - elapsed);
    }
}

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

/*
 * Mouse passthrough, a window that clicks fall through, arrived in
 * GLFW 3.4 and the project asks for 3.3. Naming it here keeps the
 * calls compiling; on 3.3 glfwWindowHint and glfwGetWindowAttrib
 * ignore an attribute they do not know, so the flag simply has no
 * effect rather than breaking the build.
 */
#ifndef GLFW_MOUSE_PASSTHROUGH
#define GLFW_MOUSE_PASSTHROUGH    0x0002000D
#endif

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include <time.h>
#endif

#include "graphic_platform.h"

/*
 * Desktop platform layer. The only file in the library that knows GLFW
 * exists. It carries both the internal hooks from graphic_platform.h
 * and the public window, monitor, cursor and time API, since on the
 * desktop those are one line wrappers and an extra indirection would
 * only add code without adding a seam.
 */

struct graphic_window_state {
    GLFWwindow *handle;
    uint32_t    flags;   /* requested at creation time */

    bool         ready;
    bool        resized; /* set by the callback, cleared per frame */
    bool         event_waiting;
    bool        cursor_hidden;

    char        *dropped        [GRAPHIC_MAX_DROPPED_FILES];
    unsigned int dropped_count;

    /* size limits, 0 while unset */
    int min_width;
    int min_height;
    int max_width;
    int max_height;

    /* remembered across a fullscreen or borderless round trip */
    int         windowed_x;
    int         windowed_y;
    int         windowed_width;
    int         windowed_height;

    double time_start;
};

static struct graphic_window_state window;

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static GLFWmonitor *monitor_get(int index)
{
    int count = 0;
    GLFWmonitor **monitors = glfwGetMonitors(&count);

    if (monitors == NULL || index < 0 || index >= count)
        return NULL;

    return monitors[index];
}

static void framebuffer_size_callback(GLFWwindow *handle,
                                      int         width,
                                      int         height)
{
    (void)handle;
    (void)width;
    (void)height;

    /*
     * Nothing is resized here on purpose. The swapchain notices by
     * itself through VK_ERROR_OUT_OF_DATE_KHR; this flag only feeds
     * graphic_window_is_resized() for the caller.
     */
    window.resized = true;
}

/*
 * The paths are copied: GLFW owns its array only for the duration of
 * the callback, and the caller will ask for them some time later in
 * the frame.
 */
static void drop_callback(GLFWwindow *handle, int count, const char **paths)
{
    int i;

    (void)handle;

    for (i = 0; i < (int)window.dropped_count; i++)
        free(window.dropped[i]);

    window.dropped_count = 0;

    for (i = 0;
         i < count && window.dropped_count < GRAPHIC_MAX_DROPPED_FILES;
         i++) {
        size_t length = strlen(paths[i]) + 1;
        char  *copy   = (char *)malloc(length);

        if (copy == NULL)
            break;

        memcpy(copy, paths[i], length);
        window.dropped[window.dropped_count++] = copy;
    }
}

static int size_limit_get(int value)
{
    return (value > 0) ? value : GLFW_DONT_CARE;
}

/*
 * GLFW takes both limits in one call, so each setter passes the other
 * pair as last set. Passing GLFW_DONT_CARE for it instead would
 * quietly lift a minimum whenever a maximum is set, and back. Limits
 * set before the window exists are applied when it is created.
 */
static void size_limits_apply(void)
{
    if (window.handle != NULL)
        glfwSetWindowSizeLimits(window.handle,
                                size_limit_get(window.min_width),
                                size_limit_get(window.min_height),
                                size_limit_get(window.max_width),
                                size_limit_get(window.max_height));
}

static void windowed_geometry_save(void)
{
    glfwGetWindowPos(window.handle,
                     &window.windowed_x,
                     &window.windowed_y);

    glfwGetWindowSize(window.handle,
                      &window.windowed_width,
                      &window.windowed_height);
}

/* ------------------------------------------------------------------ */
/* creation and teardown                                              */
/* ------------------------------------------------------------------ */

bool graphic_platform_window_create(int         width,
                                    int         height,
                                    const char *title,
                                    uint32_t    flags)
{
    GLFWmonitor *monitor = NULL;

    if (!glfwInit()) {
        return false;
    }

    if (!glfwVulkanSupported()) {
        glfwTerminate();
        return false;
    }

    /* GLFW must not create any OpenGL context for us */
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    glfwWindowHint(GLFW_RESIZABLE,
                   (flags & GRAPHIC_WINDOW_RESIZABLE) ? 
                    GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_DECORATED,
                   (flags & GRAPHIC_WINDOW_UNDECORATED) ? 
                    GLFW_FALSE : GLFW_TRUE);
                  
    glfwWindowHint(GLFW_VISIBLE,
                   (flags & GRAPHIC_WINDOW_HIDDEN) ?
                    GLFW_FALSE : GLFW_TRUE);

    glfwWindowHint(GLFW_MAXIMIZED,
                   (flags & GRAPHIC_WINDOW_MAXIMIZED) ? 
                    GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_FOCUSED,
                   (flags & GRAPHIC_WINDOW_UNFOCUSED) ?
                    GLFW_FALSE : GLFW_TRUE);

    glfwWindowHint(GLFW_FLOATING,
                   (flags & GRAPHIC_WINDOW_TOPMOST) ?
                    GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER,
                   (flags & GRAPHIC_WINDOW_TRANSPARENT) ?
                    GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_SCALE_TO_MONITOR,
                   (flags & GRAPHIC_WINDOW_HIGHDPI) ?
                    GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_MOUSE_PASSTHROUGH,
                   (flags & GRAPHIC_WINDOW_MOUSE_PASSTHROUGH) ?
                    GLFW_TRUE : GLFW_FALSE);

    if (flags & GRAPHIC_WINDOW_FULLSCREEN)
        monitor = glfwGetPrimaryMonitor();

    window.handle = glfwCreateWindow(width, height, title, monitor, NULL);

    if (window.handle == NULL) {
        glfwTerminate();
        return false;
    }

    window.flags = flags;
    window.time_start = glfwGetTime();

    glfwSetFramebufferSizeCallback(window.handle, framebuffer_size_callback);
    glfwSetDropCallback(window.handle, drop_callback);
    size_limits_apply();

    if (flags & GRAPHIC_WINDOW_MINIMIZED)
        glfwIconifyWindow(window.handle);

    windowed_geometry_save();
    graphic_platform_input_init();

#ifdef _WIN32
    /*
     * Windows wakes a sleeping thread on its system timer, which
     * ticks every 15.6 ms unless asked otherwise: graphic_time_wait()
     * would overshoot any frame. One millisecond while a window is
     * open is what games ask for.
     */
    timeBeginPeriod(1);
#endif
    window.ready = true;

    return true;
}

void graphic_platform_window_destroy(void)
{
    unsigned int i;

    for (i = 0; i < window.dropped_count; i++)
        free(window.dropped[i]);

    window.dropped_count = 0;

    graphic_platform_input_shutdown();

    if (window.handle != NULL) {
        glfwDestroyWindow(window.handle);
        window.handle = NULL;
    }

#ifdef _WIN32
    timeEndPeriod(1);
#endif
    window.ready = false;
    glfwTerminate();
}


/* ------------------------------------------------------------------ */
/* Vulkan facing hooks                                                */
/* ------------------------------------------------------------------ */

const char *const *graphic_platform_instance_extensions_get(uint32_t *count)
{
    return glfwGetRequiredInstanceExtensions(count);
}

bool graphic_platform_surface_create(VkInstance instance,
                                     VkSurfaceKHR *surface)
{
    return glfwCreateWindowSurface(instance, window.handle, NULL,
                                   surface) == VK_SUCCESS;
}

void graphic_platform_framebuffer_size_get(uint32_t *width,
                                           uint32_t *height)
{
    int w = 0;
    int h = 0;

    if (window.handle != NULL)
        glfwGetFramebufferSize(window.handle, &w, &h);

    *width  = (uint32_t)w;
    *height = (uint32_t)h;
}

void graphic_platform_resized_flag_clear(void)
{
    window.resized = false;
}

/* ------------------------------------------------------------------ */
/* window state queries                                               */
/* ------------------------------------------------------------------ */

bool graphic_window_should_close(void)
{
    if (window.handle == NULL)
        return true;

    return glfwWindowShouldClose(window.handle) != 0;
}

bool graphic_window_is_ready(void)
{
    return window.ready;
}

bool graphic_window_is_fullscreen(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowMonitor(window.handle) != NULL;
}

bool graphic_window_is_hidden(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowAttrib(window.handle, GLFW_VISIBLE) == 0;
}

bool graphic_window_is_minimized(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowAttrib(window.handle, GLFW_ICONIFIED) != 0;
}

bool graphic_window_is_maximized(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowAttrib(window.handle, GLFW_MAXIMIZED) != 0;
}

bool graphic_window_is_focused(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowAttrib(window.handle, GLFW_FOCUSED) != 0;
}

bool graphic_window_is_resized(void)
{
    return window.resized;
}

bool graphic_window_is_state(uint32_t flag)
{
    if (window.handle == NULL)
        return false;

    /*
     * Queried live where the window system can answer, so the result
     * stays right after the user has dragged or maximised the window
     * behind our back.
     */
    switch (flag) {
        case GRAPHIC_WINDOW_FULLSCREEN:
            return graphic_window_is_fullscreen();
        case GRAPHIC_WINDOW_HIDDEN:
            return graphic_window_is_hidden();
        case GRAPHIC_WINDOW_MINIMIZED:
            return graphic_window_is_minimized();
        case GRAPHIC_WINDOW_MAXIMIZED:
            return graphic_window_is_maximized();
        case GRAPHIC_WINDOW_UNFOCUSED:
            return !graphic_window_is_focused();
        case GRAPHIC_WINDOW_RESIZABLE:
            return glfwGetWindowAttrib(window.handle, GLFW_RESIZABLE) != 0;
        case GRAPHIC_WINDOW_UNDECORATED:
            return glfwGetWindowAttrib(window.handle, GLFW_DECORATED) == 0;
        case GRAPHIC_WINDOW_TOPMOST:
            return glfwGetWindowAttrib(window.handle, GLFW_FLOATING) != 0;
        case GRAPHIC_WINDOW_MOUSE_PASSTHROUGH:
            return glfwGetWindowAttrib(window.handle,
                                       GLFW_MOUSE_PASSTHROUGH) != 0;
        default:
            /* creation only flags are answered from what was asked */
            return (window.flags & flag) != 0;
    }
}

/* ------------------------------------------------------------------ */
/* window state changes                                                */
/* ------------------------------------------------------------------ */

void graphic_window_state_set(uint32_t flags)
{
    if (window.handle == NULL) {
        window.flags |= flags; /* before creation */
        return;
    }

    if (flags & GRAPHIC_WINDOW_FULLSCREEN && !graphic_window_is_fullscreen())
        graphic_window_fullscreen_toggle();
    /* a toggle, so only when it would switch borderless on */
    if (flags & GRAPHIC_WINDOW_BORDERLESS &&
        !(window.flags & GRAPHIC_WINDOW_BORDERLESS) &&
        !graphic_window_is_fullscreen())
        graphic_window_borderless_toggle();
    if (flags & GRAPHIC_WINDOW_RESIZABLE)
        glfwSetWindowAttrib(window.handle, GLFW_RESIZABLE, GLFW_TRUE);
    if (flags & GRAPHIC_WINDOW_UNDECORATED)
        glfwSetWindowAttrib(window.handle, GLFW_DECORATED, GLFW_FALSE);
    if (flags & GRAPHIC_WINDOW_HIDDEN)
        glfwHideWindow(window.handle);
    if (flags & GRAPHIC_WINDOW_MINIMIZED)
        glfwIconifyWindow(window.handle);
    if (flags & GRAPHIC_WINDOW_MAXIMIZED)
        glfwMaximizeWindow(window.handle);
    if (flags & GRAPHIC_WINDOW_TOPMOST)
        glfwSetWindowAttrib(window.handle, GLFW_FLOATING, GLFW_TRUE);
    if (flags & GRAPHIC_WINDOW_MOUSE_PASSTHROUGH)
        glfwSetWindowAttrib(window.handle, GLFW_MOUSE_PASSTHROUGH, GLFW_TRUE);

    window.flags |= flags;
}

void graphic_window_state_clear(uint32_t flags)
{
    if (window.handle == NULL) {
        window.flags &= ~flags;
        return;
    }

    if (flags & GRAPHIC_WINDOW_FULLSCREEN && graphic_window_is_fullscreen())
        graphic_window_fullscreen_toggle();
    if (flags & GRAPHIC_WINDOW_BORDERLESS &&
        window.flags & GRAPHIC_WINDOW_BORDERLESS)
        graphic_window_borderless_toggle();
    if (flags & GRAPHIC_WINDOW_RESIZABLE)
        glfwSetWindowAttrib(window.handle, GLFW_RESIZABLE, GLFW_FALSE);
    if (flags & GRAPHIC_WINDOW_UNDECORATED)
        glfwSetWindowAttrib(window.handle, GLFW_DECORATED, GLFW_TRUE);
    if (flags & GRAPHIC_WINDOW_HIDDEN)
        glfwShowWindow(window.handle);
    if (flags & (GRAPHIC_WINDOW_MINIMIZED | GRAPHIC_WINDOW_MAXIMIZED))
        glfwRestoreWindow(window.handle);
    if (flags & GRAPHIC_WINDOW_TOPMOST)
        glfwSetWindowAttrib(window.handle, GLFW_FLOATING, GLFW_FALSE);
    if (flags & GRAPHIC_WINDOW_MOUSE_PASSTHROUGH)
        glfwSetWindowAttrib(window.handle, GLFW_MOUSE_PASSTHROUGH, GLFW_FALSE);

    window.flags &= ~flags;
}

void graphic_window_fullscreen_toggle(void)
{
    if (window.handle == NULL)
        return;

    if (graphic_window_is_fullscreen()) {
        glfwSetWindowMonitor(window.handle,
                             NULL,
                             window.windowed_x,
                             window.windowed_y,
                             window.windowed_width,
                             window.windowed_height,
                             GLFW_DONT_CARE);

        window.flags &= ~(uint32_t)GRAPHIC_WINDOW_FULLSCREEN;
        return;
    }

    GLFWmonitor *monitor;
    monitor = monitor_get(graphic_monitor_current_get());
    if (monitor == NULL)
        monitor = glfwGetPrimaryMonitor();
    if (monitor == NULL)
        return;

    const GLFWvidmode *mode = glfwGetVideoMode(monitor);
    if (mode == NULL)
        return;

    windowed_geometry_save();

    glfwSetWindowMonitor(window.handle,
                         monitor,
                         0,
                         0,
                         mode->width,
                         mode->height,
                         mode->refreshRate);

    window.flags |= GRAPHIC_WINDOW_FULLSCREEN;
}

/*
 * Borderless windowed: an undecorated window covering one monitor. It
 * keeps the compositor in charge, so alt tab stays instant, unlike a
 * real fullscreen mode switch.
 */
void graphic_window_borderless_toggle(void)
{
    GLFWmonitor       *monitor;
    const GLFWvidmode *mode;
    int                x = 0;
    int                y = 0;

    if (window.handle == NULL)
        return;

    if (window.flags & GRAPHIC_WINDOW_BORDERLESS) {
        glfwSetWindowAttrib(window.handle, GLFW_DECORATED, GLFW_TRUE);
        glfwSetWindowPos(window.handle, window.windowed_x, window.windowed_y);
        glfwSetWindowSize(window.handle,
                          window.windowed_width,
                          window.windowed_height);
        window.flags &= ~(uint32_t)GRAPHIC_WINDOW_BORDERLESS;
        return;
    }

    monitor = monitor_get(graphic_monitor_current_get());
    if (monitor == NULL)
        monitor = glfwGetPrimaryMonitor();
    if (monitor == NULL)
        return;

    mode = glfwGetVideoMode(monitor);
    if (mode == NULL)
        return;

    windowed_geometry_save();
    glfwGetMonitorPos(monitor, &x, &y);

    glfwSetWindowAttrib(window.handle, GLFW_DECORATED, GLFW_FALSE);
    glfwSetWindowPos(window.handle, x, y);
    glfwSetWindowSize(window.handle, mode->width, mode->height);

    window.flags |= GRAPHIC_WINDOW_BORDERLESS;
}

void graphic_window_maximize(void)
{
    if (window.handle != NULL)
        glfwMaximizeWindow(window.handle);
}

void graphic_window_minimize(void)
{
    if (window.handle != NULL)
        glfwIconifyWindow(window.handle);
}

void graphic_window_restore(void)
{
    if (window.handle != NULL)
        glfwRestoreWindow(window.handle);
}

/* ------------------------------------------------------------------ */
/* window properties                                                   */
/* ------------------------------------------------------------------ */

void graphic_window_title_set(const char *title)
{
    if (window.handle != NULL && title != NULL)
        glfwSetWindowTitle(window.handle, title);
}

void graphic_window_icons_set(const graphic_image_t *images, int count)
{
    GLFWimage       native[8];
    graphic_image_t converted[8];
    int             usable = 0;
    int             i;

    if (window.handle == NULL || images == NULL || count <= 0)
        return;

    if (count > (int)(sizeof(native) / sizeof(native[0])))
        count = (int)(sizeof(native) / sizeof(native[0]));

    /*
     * GLFW only accepts 32 bit RGBA, so anything else is converted
     * on a copy. The copies are freed before returning: GLFW takes
     * its own snapshot of the pixels.
     */
    for (i = 0; i < count; i++) {
        if (!graphic_image_is_valid(images[i]))
            continue;

        converted[usable] = graphic_image_copy(images[i]);
        graphic_image_format(&converted[usable],
                             GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8);

        if (converted[usable].data == NULL)
            continue;

        native[usable].width  = converted[usable].width;
        native[usable].height = converted[usable].height;
        native[usable].pixels = converted[usable].data;
        usable++;
    }

    if (usable > 0)
        glfwSetWindowIcon(window.handle, usable, native);

    for (i = 0; i < usable; i++)
        graphic_image_free(converted[i]);
}

void graphic_window_icon_set(graphic_image_t image)
{
    graphic_window_icons_set(&image, 1);
}

void graphic_window_position_set(int x, int y)
{
    if (window.handle != NULL)
        glfwSetWindowPos(window.handle, x, y);
}

vec2_t graphic_window_position_get(void)
{
    vec2_t position = { 0.0f, 0.0f };
    int    x        = 0;
    int    y        = 0;

    if (window.handle != NULL) {
        glfwGetWindowPos(window.handle, &x, &y);
        position.x = (float)x;
        position.y = (float)y;
    }

    return position;
}

void graphic_window_monitor_set(int monitor)
{
    GLFWmonitor       *target = monitor_get(monitor);
    const GLFWvidmode *mode;
    int                x      = 0;
    int                y      = 0;
    int                width  = 0;
    int                height = 0;

    if (window.handle == NULL || target == NULL)
        return;

    mode = glfwGetVideoMode(target);
    if (mode == NULL)
        return;

    if (graphic_window_is_fullscreen()) {
        glfwSetWindowMonitor(window.handle,
                             target,
                             0,
                             0,
                             mode->width,
                             mode->height,
                             mode->refreshRate);
        return;
    }

    /*
     * Windowed: centre it on the requested monitor instead. The
     * size goes into locals, not windowed_width and _height, which
     * hold what a fullscreen or borderless window returns to.
     */
    glfwGetMonitorPos(target, &x, &y);
    glfwGetWindowSize(window.handle, &width, &height);
    glfwSetWindowPos(window.handle,
                     x + (mode->width - width) / 2,
                     y + (mode->height - height) / 2);
}

void graphic_window_size_set(int width, int height)
{
    if (window.handle != NULL)
        glfwSetWindowSize(window.handle, width, height);
}

void graphic_window_size_min_set(int width, int height)
{
    window.min_width  = width;
    window.min_height = height;
    size_limits_apply();
}

void graphic_window_size_max_set(int width, int height)
{
    window.max_width  = width;
    window.max_height = height;
    size_limits_apply();
}

void graphic_window_opacity_set(float opacity)
{
    if (window.handle == NULL)
        return;

    if (opacity < 0.0f)
        opacity = 0.0f;
    if (opacity > 1.0f)
        opacity = 1.0f;

    glfwSetWindowOpacity(window.handle, opacity);
}

void graphic_window_focus_set(void)
{
    if (window.handle != NULL)
        glfwFocusWindow(window.handle);
}

void *graphic_window_handle_get(void)
{
    return window.handle;
}

vec2_t graphic_window_scale_dpi_get(void)
{
    vec2_t scale = { 1.0f, 1.0f };

    if (window.handle != NULL)
        glfwGetWindowContentScale(window.handle, &scale.x, &scale.y);

    return scale;
}

/* ------------------------------------------------------------------ */
/* screen and monitors                                                 */
/* ------------------------------------------------------------------ */

int graphic_screen_width_get(void)
{
    int width  = 0;
    int height = 0;

    if (window.handle != NULL)
        glfwGetWindowSize(window.handle, &width, &height);

    return width;
}

int graphic_screen_height_get(void)
{
    int width  = 0;
    int height = 0;

    if (window.handle != NULL)
        glfwGetWindowSize(window.handle, &width, &height);

    return height;
}

int graphic_render_width_get(void)
{
    uint32_t width  = 0;
    uint32_t height = 0;

    graphic_platform_framebuffer_size_get(&width, &height);

    return (int)width;
}

int graphic_render_height_get(void)
{
    uint32_t width  = 0;
    uint32_t height = 0;

    graphic_platform_framebuffer_size_get(&width, &height);

    return (int)height;
}

int graphic_monitor_count_get(void)
{
    int count = 0;

    glfwGetMonitors(&count);

    return count;
}

/*
 * GLFW only reports a monitor for a fullscreen window, so for a
 * windowed one the monitor is deduced from where the window sits.
 */
int graphic_monitor_current_get(void)
{
    if (window.handle == NULL)
        return 0;

    int count = 0;
    GLFWmonitor **monitors = glfwGetMonitors(&count);
    if (monitors == NULL || count == 0)
        return 0;

    GLFWmonitor *current = glfwGetWindowMonitor(window.handle);

    if (current == NULL) {
        int window_x = 0;
        int window_y = 0;
        glfwGetWindowPos(window.handle, &window_x, &window_y);

        for (int i = 0; i < count; i++) {
            const GLFWvidmode *mode = glfwGetVideoMode(monitors[i]);

            if (mode == NULL)
                continue;

            int x = 0;
            int y = 0;
            glfwGetMonitorPos(monitors[i], &x, &y);

            if (window_x >= x && window_x < x + mode->width &&
                window_y >= y && window_y < y + mode->height)
                return i;
        }

        return 0;
    }

    for (int i = 0; i < count; i++) {
        if (monitors[i] == current)
            return i;
    }

    return 0;
}

vec2_t graphic_monitor_position_get(int monitor)
{
    vec2_t       position = { 0.0f, 0.0f };
    GLFWmonitor *target   = monitor_get(monitor);
    int          x        = 0;
    int          y        = 0;

    if (target != NULL) {
        glfwGetMonitorPos(target, &x, &y);
        position.x = (float)x;
        position.y = (float)y;
    }

    return position;
}

int graphic_monitor_width_get(int monitor)
{
    GLFWmonitor       *target = monitor_get(monitor);
    const GLFWvidmode *mode;

    if (target == NULL)
        return 0;

    mode = glfwGetVideoMode(target);

    return (mode != NULL) ? mode->width : 0;
}

int graphic_monitor_height_get(int monitor)
{
    GLFWmonitor       *target = monitor_get(monitor);
    const GLFWvidmode *mode;

    if (target == NULL)
        return 0;

    mode = glfwGetVideoMode(target);

    return (mode != NULL) ? mode->height : 0;
}

int graphic_monitor_physical_width_get(int monitor)
{
    GLFWmonitor *target = monitor_get(monitor);
    int          width  = 0;
    int          height = 0;

    if (target != NULL)
        glfwGetMonitorPhysicalSize(target, &width, &height);

    return width;
}

int graphic_monitor_physical_height_get(int monitor)
{
    GLFWmonitor *target = monitor_get(monitor);
    int          width  = 0;
    int          height = 0;

    if (target != NULL)
        glfwGetMonitorPhysicalSize(target, &width, &height);

    return height;
}

int graphic_monitor_refresh_rate_get(int monitor)
{
    GLFWmonitor       *target = monitor_get(monitor);
    const GLFWvidmode *mode;

    if (target == NULL)
        return 0;

    mode = glfwGetVideoMode(target);

    return (mode != NULL) ? mode->refreshRate : 0;
}

const char *graphic_monitor_name_get(int monitor)
{
    GLFWmonitor *target = monitor_get(monitor);
    const char  *name;

    if (target == NULL)
        return "";

    /* NULL on an error, and callers print it */
    name = glfwGetMonitorName(target);

    return (name != NULL) ? name : "";
}

/* ------------------------------------------------------------------ */
/* events, cursor and time                                            */
/* ------------------------------------------------------------------ */

/*
 * The one place per frame where the window system is pumped. Input
 * history is rolled over before the pump so that the callbacks fired
 * inside it land in the current frame, and gamepads are read after,
 * since GLFW has no callback for them.
 */
void graphic_events_poll(void)
{
    window.resized = false;
 
    graphic_platform_input_prepare();

    if (window.event_waiting)
        glfwWaitEvents(); /* sleeps until something happens */
    else
    glfwPollEvents();

    graphic_platform_input_gamepads_update();
}

void graphic_event_waiting_enable(void)
{
    window.event_waiting = true;
}

void graphic_event_waiting_disable(void)
{
    window.event_waiting = false;
}

static void cursor_mode_set(int mode)
{
    if (window.handle != NULL)
        glfwSetInputMode(window.handle, GLFW_CURSOR, mode);
}

void graphic_cursor_show(void)
{
    cursor_mode_set(GLFW_CURSOR_NORMAL);
    window.cursor_hidden = false;
}

void graphic_cursor_hide(void)
{
    cursor_mode_set(GLFW_CURSOR_HIDDEN);
    window.cursor_hidden = true;
}

bool graphic_cursor_is_hidden(void)
{
    return window.cursor_hidden;
}

void graphic_cursor_enable(void)
{
    cursor_mode_set(GLFW_CURSOR_NORMAL);
    window.cursor_hidden = false;
}

/* captured and unbounded, the mode a first person camera wants */
void graphic_cursor_disable(void)
{
    cursor_mode_set(GLFW_CURSOR_DISABLED);
    window.cursor_hidden = true;
}

bool graphic_cursor_is_on_screen(void)
{
    if (window.handle == NULL)
        return false;

    return glfwGetWindowAttrib(window.handle, GLFW_HOVERED) != 0;
}

uint32_t graphic_platform_window_flags_get(void)
{
    return window.flags;
}

double graphic_time_get(void)
{
    return glfwGetTime() - window.time_start;
}

/* ------------------------------------------------------------------ */
/* clipboard and dropped files                                        */
/* ------------------------------------------------------------------ */

void graphic_clipboard_text_set(const char *text)
{
    if (window.handle != NULL && text != NULL)
        glfwSetClipboardString(window.handle, text);
}

const char *graphic_clipboard_text_get(void)
{
    const char *text;

    if (window.handle == NULL)
        return "";

    text = glfwGetClipboardString(window.handle);

    return (text != NULL) ? text : "";
}

/*
 * Not implemented: GLFW's clipboard carries text and nothing else.
 * Reading an image would mean talking to the window system directly,
 * differently on every one of them, which belongs in a platform
 * backend rather than here.
 */
graphic_image_t graphic_clipboard_image_get(void)
{
    graphic_image_t image = { NULL, 0, 0, 0, 0 };

    return image;
}

bool graphic_file_is_dropped(void)
{
    return window.dropped_count > 0;
}

/*
 * Handing over the list clears it, so the same drop is not processed
 * twice. The caller owns what it gets back.
 */
graphic_file_path_list_t graphic_file_dropped_load(void)
{
    graphic_file_path_list_t list;
    unsigned int             i;

    memset(&list, 0, sizeof(list));

    if (window.dropped_count == 0)
        return list;

    list.paths = (char **)calloc(window.dropped_count, sizeof(char *));

    if (list.paths == NULL)
        return list;

    list.capacity = window.dropped_count;

    for (i = 0; i < window.dropped_count; i++) {
        list.paths[i]     = window.dropped[i];
        window.dropped[i] = NULL;
    }

    list.count           = window.dropped_count;
    window.dropped_count = 0;

    return list;
}

void graphic_file_dropped_free(graphic_file_path_list_t files)
{
    unsigned int i;

    if (files.paths == NULL)
        return;

    for (i = 0; i < files.count; i++)
        free(files.paths[i]);

    free(files.paths);
}

/* the part of a wait that is spun rather than slept */
#define TIME_WAIT_SPIN    0.002

static void thread_sleep(double seconds)
{
#ifdef _WIN32
    Sleep((DWORD)(seconds * 1000.0));
#else
    struct timespec duration;

    duration.tv_sec = (time_t)seconds;
    duration.tv_nsec = (long)((seconds -
                               (double)duration.tv_sec) * 1000000000.0);
    nanosleep(&duration, NULL);
#endif
}

/*
 * Sleeps through all but the last two milliseconds and spins those.
 * A sleeping thread is woken late, never early, by up to a millisecond
 * on a desktop scheduler, so sleeping the whole wait would overshoot;
 * spinning the whole wait, as this function once did, kept a core
 * busy for nothing while the frame limiter held a frame back.
 */
void graphic_time_wait(double seconds)
{
    if (seconds <= 0.0)
        return;

    double target = glfwGetTime() + seconds;

    if (seconds > TIME_WAIT_SPIN)
        thread_sleep(seconds - TIME_WAIT_SPIN);
    while (glfwGetTime() < target);
}

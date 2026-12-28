#include <stdio.h>

#include "graphic.h"

/*
 * Minimal exercise of the window, monitor and cursor layer. It prints
 * what the platform reports, then runs a loop where the window state
 * changes on a timer, so every call gets executed at least once
 * without anyone touching the keyboard.
 */

static void monitors_report(void)
{
    int count = graphic_monitor_count_get();
    int i;

    printf("monitors: %d, current: %d\n", count, graphic_monitor_current_get());

    for (i = 0; i < count; i++) {
        vec2_t position = graphic_monitor_position_get(i);

        printf("  [%d] %-24s %dx%d @%dHz  %dx%d mm  at %.0f,%.0f\n",
               i,
               graphic_monitor_name_get(i),
               graphic_monitor_width_get(i),
               graphic_monitor_height_get(i),
               graphic_monitor_refresh_rate_get(i),
               graphic_monitor_physical_width_get(i),
               graphic_monitor_physical_height_get(i),
               position.x,
               position.y);
    }
}

static void window_report(void)
{
    vec2_t position = graphic_window_position_get();
    vec2_t scale    = graphic_window_scale_dpi_get();

    printf("window: screen %dx%d, render %dx%d, dpi scale %.2fx%.2f\n",
           graphic_screen_width_get(),
           graphic_screen_height_get(),
           graphic_render_width_get(),
           graphic_render_height_get(),
           scale.x,
           scale.y);
    printf("        position %.0f,%.0f, ready %d, focused %d\n",
           position.x,
           position.y,
           graphic_window_is_ready(),
           graphic_window_is_focused());
    printf("        handle %p\n", graphic_window_handle_get());
}

int main(void)
{
    int step = 0;
    double next_step = 2.0;

    graphic_window_flags_set(GRAPHIC_WINDOW_RESIZABLE |
                             GRAPHIC_WINDOW_VSYNC     |
                             GRAPHIC_WINDOW_VALIDATION);

    if (!graphic_window(960, 480, "graphic - window test"))
        return 1;

    graphic_window_size_min_set(320, 240);
    graphic_fps_target_set(60);

    monitors_report();
    window_report();

    while (!graphic_window_should_close()) {
        
        if (graphic_window_is_resized())
            printf("resized to %dx%d\n",
                   graphic_render_width_get(),
                   graphic_render_height_get());

        char title[128];
        if (graphic_time_get() > next_step) {
            next_step += 2.0;

            switch (step++) {
                case 0:
                    graphic_window_title_set("graphic - moved");
                    graphic_window_position_set(120, 120);
                    break;
                case 1:
                    graphic_window_size_set(1024, 640);
                    break;
                case 2:
                    graphic_window_opacity_set(0.75f);
                    break;
                case 3:
                    graphic_window_opacity_set(1.0f);
                    graphic_cursor_hide();
                    break;
                case 4:
                    graphic_cursor_show();
                    graphic_window_maximize();
                    break;
                case 5:
                    graphic_window_restore();
                    break;
                case 6:
                    graphic_window_borderless_toggle();
                    break;
                case 7:
                    graphic_window_borderless_toggle();
                    break;
                default:
                    break;
            }

            printf("state: fullscreen %d, maximized %d, minimized %d, hidden %d, cursor hidden %d, cursor on screen %d\n", graphic_window_is_fullscreen(), graphic_window_is_maximized(), graphic_window_is_minimized(), graphic_window_is_hidden(), graphic_cursor_is_hidden(), graphic_cursor_is_on_screen());
        }

        snprintf(title,
                 sizeof(title),
                 "graphic - window test - %d fps",
                 graphic_fps_get());

        graphic_window_title_set(title);

        graphic_drawing_begin();

        graphic_color_t background = { 64, 64, 64, 255 };
        graphic_background_clear(background);

        graphic_drawing_end();
    }

    graphic_window_close();

    return 0;
}

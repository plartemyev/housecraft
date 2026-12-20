/* bridge.h — SDL3 glue for LVGL: window, display, input, filesystem, fonts. */
#ifndef HC_BRIDGE_H
#define HC_BRIDGE_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "lvgl.h"

/* Called once by SDL_AppInit after lv_init(). */
bool bridge_open(void);

/* Every SDL event arrives here (SDL_AppEvent). */
void bridge_handle_event(SDL_Event * event);

/* Called by SDL_AppQuit. */
void bridge_close(void);

/* The LVGL tick callback (lv_tick_set_cb). */
uint32_t tick_cb(void);

/* Convert a design dp (360x640 logical pixels) to native pixels at the
 * display density (the window content scale; 1 on the host). */
int32_t bridge_dp(int32_t n);

/* The DejaVu fonts; NULL falls back to the built-in Latin font. */
lv_font_t * bridge_font_body(void);
lv_font_t * bridge_font_caption(void);
lv_font_t * bridge_font_heading(void);
lv_font_t * bridge_font_title(void);
lv_font_t * bridge_font_tab(void);

/* Put a focusable widget into the keyboard navigation group. */
void bridge_group_add(lv_obj_t * obj);
void bridge_group_clear(void);

/* The kind of keyboard a field asks for: plain text, a whole number or a
 * decimal number (the digital numpad on Android). */
typedef enum {
    HC_INPUT_TEXT = 0,
    HC_INPUT_INT,
    HC_INPUT_DECIMAL
} bridge_input_t;

void bridge_input_type_set(lv_obj_t * obj, bridge_input_t type);

/* Register on editable widgets (LV_EVENT_ALL): shows and hides the system
 * keyboard when focus enters and leaves. */
void bridge_textarea_event_cb(lv_event_t * e);

/* Lower the system keyboard (after the build's auto-focus). */
void bridge_keyboard_down(void);

/* HC_BARS calibration: fill the window surface with eight known byte patterns. */
void bridge_color_bars(void);

#endif /*HC_BRIDGE_H*/

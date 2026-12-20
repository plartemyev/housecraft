/* bridge.c — the SDL3 glue that LVGL does not ship (as of v9.6.0 its SDL
 * driver speaks SDL2 only): a window, a software-rendered display buffer
 * flushed directly onto the window surface at its pixel resolution, input,
 * a filesystem over SDL_IOStream, and the DejaVu fonts with Cyrillic.
 */

#include "bridge.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "font/lv_tiny_ttf.h"
#include "screens.h"

#define HC_WINDOW_W 360        /* the phone-shaped size; host windows resize */
#define HC_WINDOW_H 640
#define HC_KEY_QUEUE_LEN 32U   /* bounded: overflow drops, never grows */

static SDL_Window * win;
static lv_display_t * disp;
static uint8_t * draw_buf;
static uint32_t draw_stride;
static int32_t remake_w = -1;   /* the size the display buffer was made for */
static int32_t remake_h = -1;
static int32_t display_w = HC_WINDOW_W;
static int32_t display_h = HC_WINDOW_H;
static float ui_scale = 1.0f;   /* display density: logical pixel -> native pixel */

static lv_indev_t * indev_mouse;
static lv_indev_t * indev_keypad;
static lv_group_t * group;

static lv_font_t * font_body;    /* DejaVu Sans 16 dp: Latin and Cyrillic */
static lv_font_t * font_caption; /* DejaVu Sans 13 dp */
static lv_font_t * font_heading; /* DejaVu Sans 19 dp */
static lv_font_t * font_title;   /* DejaVu Sans 23 dp */
static lv_font_t * font_tab;     /* DejaVu Sans 13 dp: four bottom destinations */

/* Keyboard events arrive as SDL events; the keypad read callback drains
 * this ring buffer. SDL_AppEvent and the read callback run on one thread. */
static uint16_t key_queue[HC_KEY_QUEUE_LEN];
static uint32_t key_head;
static uint32_t key_tail;

/* Frame-time measurement: the interval between presents, logged once a
 * second (the overlay of LV_USE_PERF_MONITOR shows the same on screen). */
static uint32_t last_present_tick;
static uint32_t frame_count;
static uint32_t frame_sum_ms;
static uint32_t frame_max_ms;
static uint32_t last_log_tick;

/* ---------------- display ---------------- */

static void log_frames(void)
{
    uint32_t now = (uint32_t)SDL_GetTicks();
    if(frame_count > 0 && now - last_log_tick >= 1000) {
        SDL_Log("frames=%u avg_ms=%u max_ms=%u",
                frame_count, frame_sum_ms / frame_count, frame_max_ms);
        frame_count = 0;
        frame_sum_ms = 0;
        frame_max_ms = 0;
        last_log_tick = now;
    }
}

/* The common tail of a present: account the interval between presents. */
static void present_account(void)
{
    uint32_t now = (uint32_t)SDL_GetTicks();
    if(last_present_tick != 0) {
        uint32_t ms = now - last_present_tick;
        frame_sum_ms += ms;
        frame_count++;
        if(ms > frame_max_ms) frame_max_ms = ms;
    }
    last_present_tick = now;
    log_frames();
}

/* The design's logical pixels become native pixels by the display density:
 * 360x640 dp on a 3x phone fills 1080x1920 physical pixels. LVGL renders at
 * the window's real pixel resolution; the flush is 1:1 and nothing is
 * scaled (the low-resolution render with a scaled texture is parked, D66). */
int32_t bridge_dp(int32_t n)
{
    if(n == 0) return 0;
    return (int32_t)((float)n * ui_scale + (n > 0 ? 0.5f : -0.5f));
}

static void flush_cb(lv_display_t * d, const lv_area_t * area, uint8_t * px_map)
{
    static uint32_t flush_no;
    uint32_t t0_flush = (uint32_t)SDL_GetTicks();
    flush_no++;
    if(flush_no < 12) {
        SDL_Log("flush %u: area %dx%d at (%d,%d)",
                flush_no, (int)(area->x2 - area->x1 + 1), (int)(area->y2 - area->y1 + 1),
                (int)area->x1, (int)area->y1);
    }

    /* In partial mode LVGL packs the flushed rows at the area's own stride,
     * not the screen's (see LVGL's lv_sdl_sw.c). */
    uint32_t pitch = lv_draw_buf_width_to_stride(
        lv_area_get_width(area), LV_COLOR_FORMAT_ARGB8888);

    SDL_Rect src_r = {
        (int)area->x1, (int)area->y1,
        (int)(area->x2 - area->x1 + 1), (int)(area->y2 - area->y1 + 1),
    };
    SDL_Rect dst_r = src_r;

    /* Blit the flushed area 1:1 onto the window surface at the same pixel
     * coordinates. LVGL's ARGB8888 byte layout (blue, green, red, alpha) is
     * what SDL calls SDL_PIXELFORMAT_ARGB8888 on a little-endian host; the
     * blit converts to whatever the window surface wants. */
    SDL_Surface * src = SDL_CreateSurfaceFrom(src_r.w, src_r.h, SDL_PIXELFORMAT_ARGB8888,
                                              px_map, (int)pitch);
    if(src != NULL) {
        SDL_Surface * dst = SDL_GetWindowSurface(win);
        if(dst != NULL) {
            SDL_BlitSurface(src, NULL, dst, &dst_r);
            if(lv_display_flush_is_last(d)) {
                uint32_t t_blit = (uint32_t)SDL_GetTicks();
                SDL_UpdateWindowSurface(win);
                uint32_t now = (uint32_t)SDL_GetTicks();
                if(now - t_blit > 200 || now - t0_flush > 200) {
                    SDL_Log("frame: blit=%u ms, update=%u ms",
                            t_blit - t0_flush, now - t_blit);
                }
                present_account();
            }
        }
        SDL_DestroySurface(src);
    }
    lv_display_flush_ready(d);
}

static void display_remake(int32_t w, int32_t h)
{
    if(w < 1 || h < 1 || (remake_w == w && remake_h == h)) return;
    uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_ARGB8888);
    uint8_t *fresh = malloc((size_t)stride * (size_t)h);
    if(fresh == NULL) {
        SDL_Log("display buffer allocation failed");
        return;
    }
    SDL_Log("display_remake %dx%d at t=%u", (int)w, (int)h,
            (uint32_t)SDL_GetTicks());
    remake_w = w;
    remake_h = h;
    display_w = w;
    display_h = h;
    free(draw_buf);
    draw_stride = stride;
    draw_buf = fresh;
    lv_display_set_resolution(disp, w, h);
    lv_display_set_buffers(disp, draw_buf, NULL,
                           draw_stride * (uint32_t)h,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    /* probe: paint the whole target magenta once, so any later magenta
     * marks a region LVGL never flushed */
    SDL_Surface * ws = SDL_GetWindowSurface(win);
    if(ws != NULL) {
        (void)SDL_FillSurfaceRect(ws, NULL, SDL_MapSurfaceRGB(ws, 255, 0, 255));
    }
}

/* ---------------- input ---------------- */

static void mouse_read_cb(lv_indev_t * indev, lv_indev_data_t * data)
{
    (void)indev;
    float x = 0.0f;
    float y = 0.0f;
    SDL_MouseButtonFlags b = SDL_GetMouseState(&x, &y);
    /* window coordinates -> display pixels */
    int ww = 0;
    int wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);
    if(ww > 0 && wh > 0) {
        x = x * (float)display_w / (float)ww;
        y = y * (float)display_h / (float)wh;
    }
    data->point.x = (int32_t)x;
    data->point.y = (int32_t)y;
    data->state = (b & SDL_BUTTON_MASK(SDL_BUTTON_LEFT))
        ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void keypad_read_cb(lv_indev_t * indev, lv_indev_data_t * data)
{
    (void)indev;
    if(key_head == key_tail) return; /* queue empty */
    data->key = key_queue[key_tail];
    data->state = LV_INDEV_STATE_PRESSED;
    key_tail = (key_tail + 1U) % HC_KEY_QUEUE_LEN;
}

static void key_push(uint16_t key)
{
    uint32_t next = (key_head + 1U) % HC_KEY_QUEUE_LEN;
    if(next == key_tail) return; /* full: drop */
    key_queue[key_head] = key;
    key_head = next;
}

static void handle_key_down(SDL_KeyboardEvent * e)
{
    uint16_t key = 0;
    switch(e->scancode) {
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:    key = LV_KEY_ENTER; break;
        case SDL_SCANCODE_TAB:         key = LV_KEY_NEXT;  break;
        case SDL_SCANCODE_ESCAPE:      if(screens_back()) return; break;
        case SDL_SCANCODE_LEFT:        key = LV_KEY_LEFT;  break;
        case SDL_SCANCODE_RIGHT:       key = LV_KEY_RIGHT; break;
        case SDL_SCANCODE_UP:          key = LV_KEY_UP;    break;
        case SDL_SCANCODE_DOWN:        key = LV_KEY_DOWN;  break;
        case SDL_SCANCODE_AC_BACK:     if(screens_back()) return; break;
        case SDL_SCANCODE_BACKSPACE:   key = LV_KEY_BACKSPACE; break;
        case SDL_SCANCODE_DELETE:      key = LV_KEY_DEL;   break;
        default:                       break;
    }
    if(key != 0) key_push(key);
}

static void handle_text_input(SDL_TextInputEvent * e)
{
    lv_obj_t * focused = lv_group_get_focused(group);
    if(focused == NULL) return;
    if(!lv_obj_check_type(focused, &lv_textarea_class)) return;
    lv_textarea_add_text(focused, e->text);
}

/* ---------------- filesystem ---------------- */

static lv_fs_drv_t fs_drv; /* must outlive every file; static by design */

static void * fs_open_cb(lv_fs_drv_t * drv, const char * path, lv_fs_mode_t mode)
{
    (void)drv;
    if(mode != LV_FS_MODE_RD) return NULL;

    SDL_IOStream * io = SDL_IOFromFile(path, "rb");
    if(io == NULL) {
        /* the host has no APK assets: try the source tree's asset folder */
        char alt[512];
        (void)snprintf(alt, sizeof(alt), "client/android/assets/%s", path);
        io = SDL_IOFromFile(alt, "rb");
        if(io == NULL) {
            (void)snprintf(alt, sizeof(alt), "android/assets/%s", path);
            io = SDL_IOFromFile(alt, "rb");
        }
    }
    return io;
}

static lv_fs_res_t fs_close_cb(lv_fs_drv_t * drv, void * file_p)
{
    (void)drv;
    return SDL_CloseIO((SDL_IOStream *)file_p) ? LV_FS_RES_OK : LV_FS_RES_UNKNOWN;
}

static lv_fs_res_t fs_read_cb(lv_fs_drv_t * drv, void * file_p, void * buf,
                              uint32_t btr, uint32_t * br)
{
    (void)drv;
    size_t got = SDL_ReadIO((SDL_IOStream *)file_p, buf, (size_t)btr);
    *br = (uint32_t)got;
    return LV_FS_RES_OK;
}

static lv_fs_res_t fs_seek_cb(lv_fs_drv_t * drv, void * file_p, uint32_t pos,
                              lv_fs_whence_t whence)
{
    (void)drv;
    SDL_IOWhence w = SDL_IO_SEEK_SET;
    if(whence == LV_FS_SEEK_CUR) w = SDL_IO_SEEK_CUR;
    if(whence == LV_FS_SEEK_END) w = SDL_IO_SEEK_END;
    return (SDL_SeekIO((SDL_IOStream *)file_p, (Sint64)pos, w) < 0)
        ? LV_FS_RES_UNKNOWN : LV_FS_RES_OK;
}

static lv_fs_res_t fs_tell_cb(lv_fs_drv_t * drv, void * file_p, uint32_t * pos)
{
    (void)drv;
    Sint64 p = SDL_TellIO((SDL_IOStream *)file_p);
    if(p < 0) return LV_FS_RES_UNKNOWN;
    *pos = (uint32_t)p;
    return LV_FS_RES_OK;
}

static void fs_register(void)
{
    lv_fs_drv_init(&fs_drv);
    fs_drv.letter = 'A';
    fs_drv.open_cb = fs_open_cb;
    fs_drv.close_cb = fs_close_cb;
    fs_drv.read_cb = fs_read_cb;
    fs_drv.seek_cb = fs_seek_cb;
    fs_drv.tell_cb = fs_tell_cb;
    lv_fs_drv_register(&fs_drv);
}

/* ---------------- fonts ---------------- */

/* DejaVuSans.ttf, loaded whole into RAM once: tiny_ttf's file mode keeps
 * the font as an lv_fs stream and seeks+reads through it on every glyph
 * query — on Android assets each query costs milliseconds, and the first
 * paint paid seconds of them. In memory the same queries are microseconds.
 * The buffer must outlive the fonts; it is freed by bridge_close. */
static uint8_t * font_data;
static uint32_t font_data_size;

static bool font_data_load(void)
{
    if(font_data != NULL) return true;
    lv_fs_file_t f;
    if(lv_fs_open(&f, "A:DejaVuSans.ttf", LV_FS_MODE_RD) != LV_FS_RES_OK) return false;
    /* Sequential read only: the Android asset stream behind lv_fs does not
     * answer a seek-to-end for a size probe. */
    uint32_t cap = 4u * 1024u * 1024u;
    uint8_t * buf = malloc(cap);
    if(buf == NULL) {
        (void)lv_fs_close(&f);
        return false;
    }
    uint32_t have = 0;
    for(;;) {
        if(have >= cap) {   /* larger than the cap: refuse, never grow */
            free(buf);
            (void)lv_fs_close(&f);
            return false;
        }
        uint32_t br = 0;
        lv_fs_res_t res = lv_fs_read(&f, buf + have, cap - have, &br);
        if(res != LV_FS_RES_OK || br == 0) break;
        have += br;
    }
    (void)lv_fs_close(&f);
    if(have == 0) {
        free(buf);
        return false;
    }
    uint8_t *grown = realloc(buf, have);
    if(grown == NULL) {
        free(buf);
        return false;
    }
    font_data = grown;
    font_data_size = have;
    SDL_Log("font data loaded, %u kB", (unsigned)(have / 1024u));
    return true;
}

static lv_font_t * font_open(int32_t size)
{
    lv_font_t * f = NULL;
    if(font_data_load()) {
        f = lv_tiny_ttf_create_data(font_data, (size_t)font_data_size, size);
    }
    if(f == NULL) SDL_Log("DejaVu font (%d) failed; Latin fallback in use",
                          (int)size);
    return f;
}

/* ---------------- lifecycle ---------------- */

bool bridge_open(void)
{
    /* the Android IME is the only keyboard this device has; without the
     * hint SDL may decide no screen keyboard is needed */
    SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "1");
    win = SDL_CreateWindow("housecraft", HC_WINDOW_W, HC_WINDOW_H,
                           SDL_WINDOW_RESIZABLE);
    if(win == NULL) {
        SDL_Log("window failed: %s", SDL_GetError());
        return false;
    }
    SDL_DisplayID display_id = SDL_GetDisplayForWindow(win);
    ui_scale = SDL_GetDisplayContentScale(display_id);
    if(ui_scale < 1.0f) ui_scale = 1.0f;
    SDL_Surface * ws = SDL_GetWindowSurface(win);
    if(ws != NULL) {
        SDL_Log("window surface: %s, UI scale %.2f",
                SDL_GetPixelFormatName(ws->format), (double)ui_scale);
    }
    /* SDL3 starts with text input enabled; the keyboard belongs to the
     * focused field only (bridge_textarea_event_cb raises and lowers it). */
    SDL_StopTextInput(win);

    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(win, &w, &h);
    if(w < 1 || h < 1) {
        w = HC_WINDOW_W;
        h = HC_WINDOW_H;
    }

    disp = lv_display_create(w, h);
    lv_display_set_flush_cb(disp, flush_cb);
    /* Keep the theme's dp-based metrics in step with the UI scale. */
    lv_display_set_dpi(disp, (int32_t)(130.0f * ui_scale + 0.5f));
    display_remake(w, h);
    if(draw_buf == NULL) return false;

    fs_register();
    font_body = font_open(bridge_dp(16));
    font_caption = font_open(bridge_dp(13));
    font_heading = font_open(bridge_dp(19));
    font_title = font_open(bridge_dp(23));
    font_tab = font_open(bridge_dp(13));
    /* DejaVu has no glyphs for LVGL's symbols (the dropdown arrow and
     * friends live in the private-use area); the built-in Montserrat
     * carries them, chained as the fallback. */
    if(font_body != NULL) font_body->fallback = &lv_font_montserrat_14;
    if(font_caption != NULL) font_caption->fallback = &lv_font_montserrat_14;
    if(font_heading != NULL) font_heading->fallback = &lv_font_montserrat_14;
    if(font_title != NULL) font_title->fallback = &lv_font_montserrat_14;
    if(font_tab != NULL) font_tab->fallback = &lv_font_montserrat_14;

    /* Re-init the default theme with our font: the theme carries font_normal
     * to every widget (the tab bar, labels, buttons), which a style on the
     * screen alone does not reach. */
    lv_theme_t * theme = lv_theme_default_init(disp,
        lv_color_hex(0x0E6256), lv_color_hex(0x9B2525),
        false, font_body);
    lv_display_set_theme(disp, theme);

    group = lv_group_create();

    indev_mouse = lv_indev_create();
    lv_indev_set_type(indev_mouse, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev_mouse, mouse_read_cb);
    indev_keypad = lv_indev_create();
    lv_indev_set_type(indev_keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(indev_keypad, keypad_read_cb);
    lv_indev_set_group(indev_keypad, group);

    return true;
}

/* After screens_build: whatever the group auto-focused during the build is
 * off-screen; make sure the keyboard is down. */
void bridge_keyboard_down(void)
{
    SDL_StopTextInput(win);
}

void bridge_handle_event(SDL_Event * e)
{
    switch(e->type) {
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            /* LVGL polls the mouse state; nothing to do here */
            break;
        case SDL_EVENT_KEY_DOWN:
            handle_key_down(&e->key);
            break;
        case SDL_EVENT_TEXT_INPUT:
            handle_text_input(&e->text);
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        {
            if(disp != NULL) {
                int w = 0;
                int h = 0;
                SDL_GetWindowSizeInPixels(win, &w, &h);
                if(w > 0 && h > 0) display_remake(w, h);
            }
            break;
        }
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_RESTORED:
            /* Android destroys the window surface on pause; whatever is in
             * it now is stale — draw the whole frame again (LVGL's SDL
             * driver does the same on expose) */
            if(disp != NULL) lv_obj_invalidate(lv_screen_active());
            break;
        default:
            break;
    }
}

void bridge_close(void)
{
    if(font_body != NULL) lv_tiny_ttf_destroy(font_body);
    if(font_caption != NULL) lv_tiny_ttf_destroy(font_caption);
    if(font_heading != NULL) lv_tiny_ttf_destroy(font_heading);
    if(font_title != NULL) lv_tiny_ttf_destroy(font_title);
    if(font_tab != NULL) lv_tiny_ttf_destroy(font_tab);
    free(font_data);
    font_data = NULL;
    font_data_size = 0;
    if(group != NULL) lv_group_delete(group);
    lv_display_delete(disp);
    lv_deinit();
    if(win != NULL) SDL_DestroyWindow(win);
    free(draw_buf);
    draw_buf = NULL;
}

uint32_t tick_cb(void)
{
    return (uint32_t)SDL_GetTicks();
}

lv_font_t * bridge_font_body(void)
{
    return font_body;
}

lv_font_t * bridge_font_caption(void)
{
    return font_caption;
}

lv_font_t * bridge_font_heading(void)
{
    return font_heading;
}

lv_font_t * bridge_font_title(void)
{
    return font_title;
}

lv_font_t * bridge_font_tab(void)
{
    return font_tab;
}

void bridge_group_add(lv_obj_t * obj)
{
    lv_group_add_obj(group, obj);
}

void bridge_group_clear(void)
{
    if(group != NULL) lv_group_remove_all_objs(group);
}

/* HC_BARS: eight bands of known bytes shown the same way a flushed frame
 * is (window surface), to pin down the channel mapping without LVGL. Each
 * band is an eighth of the height. */
void bridge_color_bars(void)
{
    static const uint8_t bars[8][4] = {
        { 0xff, 0x00, 0x00, 0xff },   /* band 0: byte0=ff */
        { 0x00, 0xff, 0x00, 0xff },   /* band 1: byte1=ff */
        { 0x00, 0x00, 0xff, 0xff },   /* band 2: byte2=ff */
        { 0x00, 0x00, 0x00, 0xff },   /* band 3: byte3=ff only */
        { 0xff, 0xff, 0x00, 0xff },   /* bands 4-7: two bytes set */
        { 0xff, 0x00, 0xff, 0xff },
        { 0x00, 0xff, 0xff, 0xff },
        { 0xff, 0xff, 0xff, 0xff },
    };
    SDL_Surface * ws = SDL_GetWindowSurface(win);
    if(ws == NULL) return;
    int bw = ws->w;
    int bh = ws->h / 8;
    for(int row = 0; row < 8; row++) {
        SDL_Surface * s = SDL_CreateSurface(bw, bh, SDL_PIXELFORMAT_ARGB8888);
        if(s == NULL) continue;
        uint8_t * px = (uint8_t *)s->pixels;
        for(int i = 0; i < bw * bh; i++) {
            px[i * 4 + 0] = bars[row][0];
            px[i * 4 + 1] = bars[row][1];
            px[i * 4 + 2] = bars[row][2];
            px[i * 4 + 3] = bars[row][3];
        }
        SDL_Rect r = { 0, row * bh, bw, bh };
        SDL_BlitSurface(s, NULL, ws, &r);
        SDL_DestroySurface(s);
    }
    SDL_UpdateWindowSurface(win);
}

/* Registered by screens.c on every editable widget: the system keyboard
 * (IME) is shown only while a VISIBLE editable widget holds focus. On
 * Android this is what raises and lowers the soft keyboard; off-screen
 * widgets (the other tab's fields) never raise it. A CLICKED on the field
 * that already holds focus raises it too: the build-time autofocus fires
 * no FOCUSED of its own when the user taps that field. */
void bridge_input_type_set(lv_obj_t * obj, bridge_input_t type)
{
    if(obj != NULL) {
        lv_obj_set_user_data(obj, (void *)(uintptr_t)type);
    }
}

void bridge_textarea_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t * target = lv_event_get_target(e);
    bool raise = target != NULL && lv_obj_is_visible(target) &&
        (code == LV_EVENT_FOCUSED ||
         (code == LV_EVENT_CLICKED && target == lv_group_get_focused(group)));
    if(raise) {
        /* the IME cursor follows the text input area: display pixels ->
         * window coordinates (identical on Android) */
        int ww = 0;
        int wh = 0;
        SDL_GetWindowSize(win, &ww, &wh);
        if(ww > 0 && wh > 0 && display_w > 0 && display_h > 0) {
            lv_area_t a;
            lv_obj_get_coords(target, &a);
            SDL_Rect r = {
                (int)((float)a.x1 * (float)ww / (float)display_w),
                (int)((float)a.y1 * (float)wh / (float)display_h),
                (int)((float)(a.x2 - a.x1 + 1) * (float)ww / (float)display_w),
                (int)((float)(a.y2 - a.y1 + 1) * (float)wh / (float)display_h),
            };
            SDL_SetTextInputArea(win, &r, 0);
        }
        bridge_input_t input = HC_INPUT_TEXT;
        if(target != NULL) {
            uintptr_t ud = (uintptr_t)lv_obj_get_user_data(target);
            if(ud <= (uintptr_t)HC_INPUT_DECIMAL) {
                input = (bridge_input_t)ud;
            }
        }
        if(input == HC_INPUT_TEXT) {
            SDL_StartTextInput(win);
        }
        else {
            /* TYPE_CLASS_NUMBER and TYPE_NUMBER_FLAG_DECIMAL of Android's
             * InputType: a digital numpad, with a decimal separator when
             * the field takes one. On other platforms SDL maps the number
             * input type to its own hint. */
            SDL_PropertiesID props = SDL_CreateProperties();
            bool ok = props != 0;
            if(ok) {
                ok = SDL_SetNumberProperty(props,
                    SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                    SDL_TEXTINPUT_TYPE_NUMBER);
            }
            if(ok) {
                ok = SDL_SetNumberProperty(props,
                    SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER,
                    input == HC_INPUT_DECIMAL
                        ? (0x00000002 | 0x00002000) : 0x00000002);
            }
            if(ok) SDL_StartTextInputWithProperties(win, props);
            else SDL_StartTextInput(win);
            if(props != 0) SDL_DestroyProperties(props);
        }
    }
    else if(code == LV_EVENT_DEFOCUSED) {
        SDL_StopTextInput(win);
    }
}

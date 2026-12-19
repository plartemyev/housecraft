/* bridge.c — the SDL3 glue that LVGL does not ship (as of v9.6.0 its SDL
 * driver speaks SDL2 only): a window, a software-rendered display buffer
 * handed to a GLES2 renderer texture, input, a filesystem over SDL_IOStream,
 * and the DejaVu fonts with Cyrillic.
 */

#include "bridge.h"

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

/* The GLES2 renderer path: LVGL flushes every area into a persistent
 * 360x640 ARGB8888 texture, and the present lets the GPU scale it onto
 * the window (1080x1704 on the baseline device) — the full-window
 * surface update that dominated the frame time disappears. The old
 * surface-blit path stays selectable for the on-device A/B through
 * HC_RENDER=blit (a SDL_ENV.HC_RENDER meta-data entry on Android). */
static bool use_texture = true;
static SDL_Renderer * rnd;
static SDL_Texture * tex;
static uint32_t upload_ms;
static bool frame_open;

static lv_indev_t * indev_mouse;
static lv_indev_t * indev_keypad;
static lv_group_t * group;

static lv_font_t * font_body;   /* DejaVu Sans 18: Latin and Cyrillic */
static lv_font_t * font_title;  /* DejaVu Sans 24 */
static lv_font_t * font_tab;    /* DejaVu Sans 10: the nine tabs fit 360 px */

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

/* The LVGL display stays at the design's logical resolution (the mockups
 * are 360×640); the flush blits every area onto the window surface scaled
 * to the real screen, which on the baseline device is 1080×1704 — nine
 * times the pixels. */
#define HC_LOGICAL_W 360
#define HC_LOGICAL_H 640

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

    if(use_texture) {
        if(!frame_open) {
            upload_ms = 0;
            frame_open = true;
        }
        SDL_Rect r = {
            (int)area->x1, (int)area->y1,
            (int)(area->x2 - area->x1 + 1), (int)(area->y2 - area->y1 + 1),
        };
        uint32_t t0_up = (uint32_t)SDL_GetTicks();
        if(!SDL_UpdateTexture(tex, &r, px_map, (int)pitch)) {
            SDL_Log("texture update failed: %s", SDL_GetError());
        }
        upload_ms += (uint32_t)SDL_GetTicks() - t0_up;
        if(lv_display_flush_is_last(d)) {
            uint32_t t0_present = (uint32_t)SDL_GetTicks();
            SDL_RenderTexture(rnd, tex, NULL, NULL);
            SDL_RenderPresent(rnd);
            uint32_t now = (uint32_t)SDL_GetTicks();
            frame_open = false;
            if(now - t0_flush > 50) {
                SDL_Log("frame: upload=%u ms, present=%u ms",
                        upload_ms, now - t0_present);
            }
            present_account();
        }
        lv_display_flush_ready(d);
        return;
    }

    SDL_Rect src_r = {
        (int)area->x1, (int)area->y1,
        (int)(area->x2 - area->x1 + 1), (int)(area->y2 - area->y1 + 1),
    };

    /* Blit the flushed area scaled onto the window surface. LVGL's ARGB8888
     * byte layout (blue, green, red, alpha) is what SDL calls
     * SDL_PIXELFORMAT_ARGB8888 on a little-endian host; the blit converts
     * to whatever the window surface wants, with no renderer in between
     * (this VM's texture paths mangled channels). */
    SDL_Surface * src = SDL_CreateSurfaceFrom(src_r.w, src_r.h, SDL_PIXELFORMAT_ARGB8888,
                                              px_map, (int)pitch);
    if(src != NULL) {
        SDL_Surface * dst = SDL_GetWindowSurface(win);
        if(dst != NULL) {
            SDL_Rect dst_r = {
                (int)((float)src_r.x * dst->w / HC_LOGICAL_W),
                (int)((float)src_r.y * dst->h / HC_LOGICAL_H),
                (int)((float)src_r.w * dst->w / HC_LOGICAL_W) + 1,
                (int)((float)src_r.h * dst->h / HC_LOGICAL_H) + 1,
            };
            SDL_BlitSurfaceScaled(src, NULL, dst, &dst_r, SDL_SCALEMODE_LINEAR);
            if(lv_display_flush_is_last(d)) {
                uint32_t t_blit = (uint32_t)SDL_GetTicks();
                SDL_UpdateWindowSurface(win);
                uint32_t now = (uint32_t)SDL_GetTicks();
                if(now - t_blit > 200 || now - t0_flush > 200) {
                    SDL_Log("frame: blit+scale=%u ms, update=%u ms",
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
    (void)w;   /* the window size only matters for the blit scaling */
    (void)h;
    if(remake_w == HC_LOGICAL_W && remake_h == HC_LOGICAL_H) return;
    SDL_Log("display_remake %dx%d at t=%u", HC_LOGICAL_W, HC_LOGICAL_H,
            (uint32_t)SDL_GetTicks());
    uint32_t stride = lv_draw_buf_width_to_stride(HC_LOGICAL_W, LV_COLOR_FORMAT_ARGB8888);
    uint8_t *fresh = malloc(stride * (uint32_t)HC_LOGICAL_H);
    if(fresh == NULL) {
        SDL_Log("display buffer allocation failed");
        return;
    }
    remake_w = HC_LOGICAL_W;
    remake_h = HC_LOGICAL_H;
    free(draw_buf);
    draw_stride = stride;
    draw_buf = fresh;
    lv_display_set_resolution(disp, HC_LOGICAL_W, HC_LOGICAL_H);
    lv_display_set_buffers(disp, draw_buf, NULL,
                           draw_stride * (uint32_t)HC_LOGICAL_H,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    if(use_texture) {
        if(tex == NULL) {
            tex = SDL_CreateTexture(rnd, SDL_PIXELFORMAT_ARGB8888,
                                    SDL_TEXTUREACCESS_STREAMING,
                                    HC_LOGICAL_W, HC_LOGICAL_H);
            if(tex == NULL) SDL_Log("texture failed: %s", SDL_GetError());
        }
        /* probe: paint the whole target magenta once, so any later
         * magenta marks a region LVGL never flushed */
        SDL_SetRenderDrawColor(rnd, 255, 0, 255, 255);
        SDL_RenderClear(rnd);
        SDL_RenderPresent(rnd);
    }
    else {
        SDL_Surface * ws = SDL_GetWindowSurface(win);
        if(ws != NULL && SDL_LockSurface(ws)) {
            uint8_t * p = (uint8_t *)ws->pixels;
            for(size_t i = 0; i + 3 < (size_t)ws->h * (size_t)ws->pitch; i += 4) {
                p[i + 0] = 255;
                p[i + 1] = 0;
                p[i + 2] = 255;
                p[i + 3] = 255;
            }
            SDL_UnlockSurface(ws);
        }
    }
}

/* ---------------- input ---------------- */

static void mouse_read_cb(lv_indev_t * indev, lv_indev_data_t * data)
{
    (void)indev;
    float x = 0.0f;
    float y = 0.0f;
    SDL_MouseButtonFlags b = SDL_GetMouseState(&x, &y);
    /* window pixels -> logical pixels */
    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(win, &pw, &ph);
    if(pw > 0 && ph > 0) {
        x = x * (float)HC_LOGICAL_W / (float)pw;
        y = y * (float)HC_LOGICAL_H / (float)ph;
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
        case SDL_SCANCODE_ESCAPE:      key = LV_KEY_PREV;  break;
        case SDL_SCANCODE_LEFT:        key = LV_KEY_LEFT;  break;
        case SDL_SCANCODE_RIGHT:       key = LV_KEY_RIGHT; break;
        case SDL_SCANCODE_UP:          key = LV_KEY_UP;    break;
        case SDL_SCANCODE_DOWN:        key = LV_KEY_DOWN;  break;
        case SDL_SCANCODE_BACKSPACE:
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
    const char * rm = SDL_getenv("HC_RENDER");
    use_texture = (rm == NULL || SDL_strcmp(rm, "blit") != 0);
    Uint32 flags = SDL_WINDOW_RESIZABLE;
    if(use_texture) flags |= SDL_WINDOW_OPENGL;
    win = SDL_CreateWindow("housecraft", HC_WINDOW_W, HC_WINDOW_H, flags);
    if(win == NULL) {
        SDL_Log("window failed: %s", SDL_GetError());
        return false;
    }
    if(use_texture) {
        /* the point of the exercise: the GPU (GLES2 on Android) owns the
         * scale-and-present; the software renderer is the fallback where
         * no GLES2 driver exists */
        rnd = SDL_CreateRenderer(win, "opengles2");
        if(rnd == NULL) rnd = SDL_CreateRenderer(win, NULL);
        if(rnd == NULL) {
            SDL_Log("no renderer, surface blit instead: %s", SDL_GetError());
            use_texture = false;
        }
        else {
            SDL_Log("renderer: %s", SDL_GetRendererName(rnd));
        }
    }
    if(!use_texture) {
        SDL_Surface * ws = SDL_GetWindowSurface(win);
        if(ws != NULL) {
            SDL_Log("window surface: %s", SDL_GetPixelFormatName(ws->format));
        }
    }
    /* SDL3 starts with text input enabled; the keyboard belongs to the
     * focused field only (bridge_textarea_event_cb raises and lowers it). */
    SDL_StopTextInput(win);

    int w = 0;
    int h = 0;
    SDL_GetWindowSize(win, &w, &h);
    if(w < 1 || h < 1) {
        w = HC_WINDOW_W;
        h = HC_WINDOW_H;
    }

    disp = lv_display_create(HC_LOGICAL_W, HC_LOGICAL_H);
    lv_display_set_flush_cb(disp, flush_cb);
    display_remake(HC_LOGICAL_W, HC_LOGICAL_H);
    if(draw_buf == NULL) return false;

    fs_register();
    font_body = font_open(18);
    font_title = font_open(24);
    font_tab = font_open(10);
    /* DejaVu has no glyphs for LVGL's symbols (the dropdown arrow and
     * friends live in the private-use area); the built-in Montserrat
     * carries them, chained as the fallback. */
    if(font_body != NULL) font_body->fallback = &lv_font_montserrat_14;
    if(font_title != NULL) font_title->fallback = &lv_font_montserrat_14;
    if(font_tab != NULL) font_tab->fallback = &lv_font_montserrat_14;

    /* Re-init the default theme with our font: the theme carries font_normal
     * to every widget (the tab bar, labels, buttons), which a style on the
     * screen alone does not reach. */
    lv_theme_t * theme = lv_theme_default_init(disp,
        lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_RED),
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
            int32_t w = (int32_t)e->window.data1;
            int32_t h = (int32_t)e->window.data2;
            if(w > 0 && h > 0 && disp != NULL) {
                int32_t cw, ch;
                SDL_GetWindowSize(win, &cw, &ch);
                if(w != cw || h != ch) {
                    w = cw;
                    h = ch;
                }
                display_remake(w, h);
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
    if(font_title != NULL) lv_tiny_ttf_destroy(font_title);
    if(font_tab != NULL) lv_tiny_ttf_destroy(font_tab);
    free(font_data);
    font_data = NULL;
    font_data_size = 0;
    if(group != NULL) lv_group_delete(group);
    lv_display_delete(disp);
    lv_deinit();
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(rnd);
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
 * is (window surface, or the renderer texture), to pin down the channel
 * mapping without LVGL. Each band is an eighth of the height. */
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
    if(use_texture) {
        static uint8_t px[HC_LOGICAL_W * HC_LOGICAL_H * 4];
        int bh = HC_LOGICAL_H / 8;
        for(int row = 0; row < 8; row++) {
            for(int y = 0; y < bh; y++) {
                uint8_t * p = px + (size_t)((row * bh + y) * HC_LOGICAL_W) * 4;
                for(int x = 0; x < HC_LOGICAL_W; x++) {
                    p[x * 4 + 0] = bars[row][0];
                    p[x * 4 + 1] = bars[row][1];
                    p[x * 4 + 2] = bars[row][2];
                    p[x * 4 + 3] = bars[row][3];
                }
            }
        }
        SDL_Rect r = { 0, 0, HC_LOGICAL_W, HC_LOGICAL_H };
        if(SDL_UpdateTexture(tex, &r, px, HC_LOGICAL_W * 4)) {
            SDL_RenderTexture(rnd, tex, NULL, NULL);
            SDL_RenderPresent(rnd);
        }
        return;
    }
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
void bridge_textarea_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t * target = lv_event_get_target(e);
    bool raise = target != NULL && lv_obj_is_visible(target) &&
        (code == LV_EVENT_FOCUSED ||
         (code == LV_EVENT_CLICKED && target == lv_group_get_focused(group)));
    if(raise) {
        /* the IME cursor follows the text input area: window pixels */
        int pw = 0;
        int ph = 0;
        SDL_GetWindowSizeInPixels(win, &pw, &ph);
        if(pw > 0 && ph > 0) {
            lv_area_t a;
            lv_obj_get_coords(target, &a);
            SDL_Rect r = {
                (int)((float)a.x1 * (float)pw / HC_LOGICAL_W),
                (int)((float)a.y1 * (float)ph / HC_LOGICAL_H),
                (int)((float)(a.x2 - a.x1 + 1) * (float)pw / HC_LOGICAL_W),
                (int)((float)(a.y2 - a.y1 + 1) * (float)ph / HC_LOGICAL_H),
            };
            SDL_SetTextInputArea(win, &r, 0);
        }
        SDL_StartTextInput(win);
    }
    else if(code == LV_EVENT_DEFOCUSED) {
        SDL_StopTextInput(win);
    }
}

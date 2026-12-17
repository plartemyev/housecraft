/**
 * lv_conf.h — the spike's LVGL configuration.
 *
 * Only the overrides; everything else keeps the defaults of
 * third_party/lvgl/lv_conf_template.h (lv_conf_internal.h fills them in).
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* 32-bit pixels: blue, green, red, alpha bytes — in SDL this byte order is
 * called SDL_PIXELFORMAT_ARGB8888 (the name follows the packed value, which
 * little-endian memory stores reversed). */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_ARGB8888

/* The system monitor carries the perf monitor below. */
#define LV_USE_SYSMON 1

/* A decoded photograph alone is 640*480*4 bytes; the pool also holds the
 * widgets and their strings. */
#define LV_MEM_SIZE (4U * 1024U * 1024U)

/* The spike's assets: a PNG photograph and a TTF font with Cyrillic. */
#define LV_USE_LODEPNG 1
#define LV_USE_TINY_TTF 1
#define LV_TINY_TTF_FILE_SUPPORT 1

/* The FPS/CPU/frame-time overlay used for the measurements (12 §13.1). */
#define LV_USE_PERF_MONITOR 0

/* LVGL's own SDL driver stays off: as of v9.6.0 it speaks SDL2 only
 * ("lvgl doesn't support SDL3 yet", lvgl/lvgl#6957). The SDL3 glue of
 * this client is in app/src/bridge.c. */
#define LV_USE_SDL 0

#endif /*LV_CONF_H*/

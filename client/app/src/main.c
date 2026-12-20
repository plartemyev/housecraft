/* housecraft — interface spike (12 §13.1).
 *
 * The interfaces of LVGL over SDL3: the store's tabs (Stock, Entry, Basket,
 * Money, Orders, Wishes, Catalog, Sync) and the keyboard in two
 * languages. SDL3's main
 * callbacks drive the loop on the host and on Android alike; the SDL3
 * glue itself is in bridge.c.
 */

#define SDL_MAIN_USE_CALLBACKS 1

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <arpa/inet.h>
#include <SDL3/SDL_main.h>

#include "bridge.h"
#include "net.h"
#include "platform.h"
#include "screens.h"
#include "lvgl.h"

static bool bars_mode;
static bool headless; /* --hc-headless: the net thread and the store, and no window */

static const char *arg_value(int argc, char *argv[], const char *name)
{
    for(int i = 0; i + 1 < argc; i++) {
        if(SDL_strcmp(argv[i], name) == 0) return argv[i + 1];
    }
    return NULL;
}

static bool arg_flag(int argc, char *argv[], const char *name)
{
    for(int i = 0; i < argc; i++) {
        if(SDL_strcmp(argv[i], name) == 0) return true;
    }
    return false;
}

/* --hc-skip a.b.c.d[,e.f.g.h]: addresses no search ever asks — a fragile
 * device on the network, say. */
static void skips_load(const char *list)
{
    char item[64];
    size_t used = 0;
    for(const char *p = list;; p++) {
        if(*p != ',' && *p != '\0' && used + 1u < sizeof(item)) {
            item[used++] = *p;
            continue;
        }
        item[used] = '\0';
        net_skip(item);
        used = 0;
        if(*p == '\0') break;
    }
}

SDL_AppResult SDL_AppInit(void ** appstate, int argc, char * argv[])
{
    (void)appstate;

    SDL_SetAppMetadata("housecraft", "0.1.0", "org.housecraft.client");

    /* --hc-headless: no window, no interface — the net thread and the store
     * alone, for a run a script drives (SDL needs no display then) */
    headless = arg_flag(argc, argv, "--hc-headless");
    if(!headless) {
        if(!SDL_Init(SDL_INIT_VIDEO)) {
            SDL_Log("SDL_Init failed: %s", SDL_GetError());
            return SDL_APP_FAILURE;
        }

        lv_init();
        lv_tick_set_cb(tick_cb);

        if(!bridge_open()) {
            SDL_Log("bridge_open failed");
            return SDL_APP_FAILURE;
        }

        bars_mode = SDL_getenv("HC_BARS") != NULL;
        if(!bars_mode) {
            screens_build();
            bridge_keyboard_down();
        }
    }

    /* Spike 2 (12 §13.2): on the host the net thread starts here; on
     * Android the listener service starts it (NetBridge.start), before or
     * after the interface. */
    const char *skip = arg_value(argc, argv, "--hc-skip");
    if(skip != NULL) skips_load(skip);
    /* --hc-trace: the session step logs what each side holds */
    if(arg_flag(argc, argv, "--hc-trace")) (void)setenv("HC_NET_TRACE", "1", 0);
    if(arg_flag(argc, argv, "--hc-quiet")) net_quiet();
    /* --hc-wipe: the store is emptied before it opens (on Android the
     * activity hands it to NetBridge.start, before this runs) */
#ifndef __ANDROID__
    if(arg_flag(argc, argv, "--hc-wipe")) net_wipe();
    if(!bars_mode) {
        const char *dir = SDL_getenv("HC_NET_DIR");
        if(!net_start((dir != NULL && dir[0] != '\0') ? dir : "tmp/net",
                      arg_value(argc, argv, "--hc-key"))) {
            SDL_Log("net_start failed");
        }
        else {
            screens_store_ready();
        }
        net_foreground(true);
    }
#endif
    /* Pairing (12 §7.6), on every platform — on Android the activity hands the
     * switches in its "args" extra: --hc-pair-offer offers one at start, the
     * code in the log; --hc-pair-auto answers "the numbers match" on this
     * device, for a drill with nobody at a screen; --hc-pair-request
     * <a.b.c.d> with --hc-pair-code <code> asks the offering device. Before
     * the net thread runs they wait for it, after it they are posted. */
    if(arg_flag(argc, argv, "--hc-pair-auto")) net_pair_auto();
    const char *request = arg_value(argc, argv, "--hc-pair-request");
    if(request != NULL) {
        struct in_addr a;
        const char *code = arg_value(argc, argv, "--hc-pair-code");
        if(inet_pton(AF_INET, request, &a) == 1 && code != NULL) {
            net_pair_request(ntohl(a.s_addr), code);
        }
    }
    if(arg_flag(argc, argv, "--hc-pair-offer")) {
        char code[HC_PAIR_CODE_DIGITS + 1u];
        if(net_pair_offer(code)) SDL_Log("pair: the code on this screen is %s", code);
    }
    /* --hc-add <n>: a group of n notes at start (the spike's traffic) */
    const char *add = arg_value(argc, argv, "--hc-add");
    if(add != NULL) net_add_events((uint32_t)SDL_atoi(add));
    /* --hc-export <file>, --hc-import <file>: a bundle out of the store and
     * back into it (12 §13.3), under --hc-bundle-pass <passphrase>; the
     * thread takes them when it runs */
    const char *bundle_pass = arg_value(argc, argv, "--hc-bundle-pass");
    const char *bundle_out = arg_value(argc, argv, "--hc-export");
    if(bundle_out != NULL) net_bundle_export(bundle_out, bundle_pass);
    const char *bundle_in = arg_value(argc, argv, "--hc-import");
    if(bundle_in != NULL) net_bundle_import(bundle_in, bundle_pass);
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void * appstate)
{
    (void)appstate;

    if(headless) { /* the net thread does the work; this loop only waits */
        SDL_Delay(50);
        return SDL_APP_CONTINUE;
    }

    uint32_t t0 = (uint32_t)SDL_GetTicks();
    uint32_t slept = lv_timer_handler();
    uint32_t dt = (uint32_t)SDL_GetTicks() - t0;
    if(dt > 50) SDL_Log("lv_timer_handler=%u ms (slept %u)", dt, slept);
    if(bars_mode) bridge_color_bars();
    SDL_Delay(5); /* cap the idle loop; keeps the processor quiet between frames */
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void * appstate, SDL_Event * event)
{
    (void)appstate;
    if(event->type == SDL_EVENT_QUIT) {
        return SDL_APP_SUCCESS;
    }
    if(!headless) bridge_handle_event(event);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void * appstate, SDL_AppResult result)
{
    (void)appstate;
    (void)result;
    if(!headless) bridge_close();
}

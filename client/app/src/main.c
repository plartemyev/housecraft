/* housecraft — interface spike (12 §13.1).
 *
 * Three screens of LVGL over SDL3: a 5,000-row list, a form with the
 * system keyboard in two languages, and a photograph. SDL3's main
 * callbacks drive the loop on the host and on Android alike; the SDL3
 * glue itself is in bridge.c.
 */

#define SDL_MAIN_USE_CALLBACKS 1

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "bridge.h"
#include "screens.h"
#include "lvgl.h"

static bool bars_mode;

SDL_AppResult SDL_AppInit(void ** appstate, int argc, char * argv[])
{
    (void)appstate;
    (void)argc;
    (void)argv;

    SDL_SetAppMetadata("housecraft", "0.1.0", "org.housecraft.client");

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
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void * appstate)
{
    (void)appstate;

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
    bridge_handle_event(event);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void * appstate, SDL_AppResult result)
{
    (void)appstate;
    (void)result;
    bridge_close();
}

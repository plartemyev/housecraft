package org.housecraft.client;

import org.libsdl.app.SDLActivity;

/**
 * The one Java class of the spike: an SDL activity that loads libSDL3.so
 * and then libmain.so, which holds SDL_main. Everything else is C.
 */
public class HousecraftActivity extends SDLActivity {
}

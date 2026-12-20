/* screens.h — the three screens of the interface spike. */
#ifndef HC_SCREENS_H
#define HC_SCREENS_H

#include "lvgl.h"

void screens_build(void);
/* The store opened after the first build: refresh the visible page now. */
void screens_store_ready(void);
/* Android Back / Escape: go back one page; false when already at a root tab. */
bool screens_back(void);

#endif /*HC_SCREENS_H*/

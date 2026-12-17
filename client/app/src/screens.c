/* screens.c — the three screens of the interface spike (12 §13.1):
 *
 *   1. a list of five thousand rows, scrolled;
 *   2. a form with text fields, filled through the system keyboard in
 *      Russian and English, with a photograph beside it;
 *   3. the photograph on its own, full width.
 *
 * All names here are generic inventory words, nothing from private/.
 */

#include "screens.h"

#include <stdio.h>
#include <stdlib.h>

#include "bridge.h"

#define ROWS 5000U
#define PHOTO_PATH "A:photo.png"

typedef struct {
    const char * ru;
    const char * en;
} item_t;

static const item_t ITEMS[] = {
    { "Мука пшеничная",      "Wheat flour" },
    { "Сахар",               "Sugar" },
    { "Рис",                 "Rice" },
    { "Крупа гречневая",     "Buckwheat" },
    { "Масло растительное",  "Vegetable oil" },
    { "Соль",                "Salt" },
    { "Макароны",            "Pasta" },
    { "Консервы мясные",     "Canned meat" },
    { "Чай",                 "Tea" },
    { "Спички",              "Matches" },
    { "Свечи",               "Candles" },
    { "Батарейки",           "Batteries" },
    { "Гвозди 80 мм",        "Nails 80 mm" },
    { "Саморезы 3.5x35",     "Screws 3.5x35" },
    { "Верёвка",             "Rope" },
    { "Плёнка полиэтилен",   "Plastic sheet" },
    { "Моторное масло",      "Motor oil" },
    { "Фильтр масляный",     "Oil filter" },
    { "Антифриз",            "Antifreeze" },
    { "Изолента",            "Insulating tape" },
    { "Лампа накаливания",   "Incandescent lamp" },
    { "Трос буксировочный",  "Tow rope" },
    { "Домкрат",             "Jack" },
    { "Насос",               "Pump" },
};
#define ITEM_COUNT (sizeof(ITEMS) / sizeof(ITEMS[0]))

/* HC_AUTOTABS=1 cycles the three tabs forever, so screenshots of every
 * screen can be taken without touching the window. */
#define TAB_COUNT 3U
static lv_obj_t * tabs_tv;
static void tabs_timer_cb(lv_timer_t * t)
{
    (void)t;
    static uint32_t active;
    active = (active + 1U) % TAB_COUNT;
    if(tabs_tv != NULL) {
        lv_tabview_set_active(tabs_tv, (uint32_t)active, LV_ANIM_OFF);
    }
}

/* ---------------- list (virtualized) ----------------
 *
 * The spike's first attempt used lv_table with 5,000 rows: filling it
 * costs seconds (lv_table re-measures the text of every cell it is
 * given), which is a finding in itself — the real client needs a
 * virtualized list. So the list here is a scrollable container with one
 * spacer child standing for all 5,000 rows, and a pool of POOL_ROWS row
 * widgets that cover only the visible range; on every scroll event the
 * pool is reassigned to the rows in view. */

#define ROW_H 56
#define POOL_ROWS 40U   /* covers the viewport plus a margin, bounded */

typedef struct {
    lv_obj_t * row;
    lv_obj_t * ru;
    lv_obj_t * en;
    lv_obj_t * qty;
    int32_t idx;        /* which row this slot shows, -1 when free */
} pool_row_t;

static pool_row_t pool[POOL_ROWS];
static lv_obj_t * list_scroll;

static void row_labels_fill(pool_row_t * p, uint32_t r)
{
    const item_t * it = &ITEMS[r % ITEM_COUNT];
    char no[8];
    char qty[8];
    (void)snprintf(no, sizeof(no), "%u", (unsigned)(r + 1U));
    (void)snprintf(qty, sizeof(qty), "%u", (unsigned)((r * 13U) % 97U) + 1U);

    lv_label_set_text_fmt(p->ru, "%u %s", (unsigned)(r + 1U), it->ru);
    lv_label_set_text(p->en, it->en);
    lv_label_set_text(p->qty, qty);
}

static void list_refill(void)
{
    if(list_scroll == NULL) return;
    int32_t sy = lv_obj_get_scroll_y(list_scroll);
    int32_t vh = lv_obj_get_height(list_scroll);
    if(vh <= 0) return;

    int32_t need_first = sy / ROW_H - 2;
    int32_t need_last = (sy + vh - 1) / ROW_H + 2;
    if(need_first < 0) need_first = 0;
    if(need_last > (int32_t)ROWS - 1) need_last = (int32_t)ROWS - 1;

    bool kept[POOL_ROWS];
    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        kept[i] = pool[i].idx >= need_first && pool[i].idx <= need_last;
        if(!kept[i]) {
            pool[i].idx = -1;
            lv_obj_add_flag(pool[i].row, LV_OBJ_FLAG_HIDDEN);
        }
    }

    for(int32_t r = need_first; r <= need_last; r++) {
        bool shown = false;
        for(uint32_t i = 0; i < POOL_ROWS; i++) {
            if(kept[i] && pool[i].idx == r) {
                shown = true;
                break;
            }
        }
        if(shown) continue;
        for(uint32_t i = 0; i < POOL_ROWS; i++) {
            if(pool[i].idx == -1) {
                pool[i].idx = r;
                lv_obj_set_y(pool[i].row, r * ROW_H);
                row_labels_fill(&pool[i], (uint32_t)r);
                lv_obj_remove_flag(pool[i].row, LV_OBJ_FLAG_HIDDEN);
                break;
            }
        }
    }
}

static void list_on_scroll(lv_event_t * e)
{
    (void)e;
    list_refill();
}

static lv_obj_t * build_list(lv_obj_t * parent)
{
    lv_obj_t * spacer = lv_obj_create(parent);
    lv_obj_set_size(spacer, 1, ROWS * ROW_H);
    lv_obj_set_clickable(spacer, false);
    lv_obj_set_scrollable(spacer, false);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);

    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        lv_obj_t * row = lv_obj_create(parent);
        lv_obj_set_size(row, LV_PCT(100), ROW_H);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        /* Unassigned slots pile up at y=0 with their labels still holding
         * the default text; keep them invisible until a row needs them. */
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);

        pool[i].ru = lv_label_create(row);
        lv_obj_set_pos(pool[i].ru, 8, 6);
        lv_obj_set_width(pool[i].ru, 160);
        lv_label_set_long_mode(pool[i].ru, LV_LABEL_LONG_DOT);

        pool[i].en = lv_label_create(row);
        lv_obj_set_pos(pool[i].en, 172, 6);
        lv_obj_set_width(pool[i].en, 120);
        lv_label_set_long_mode(pool[i].en, LV_LABEL_LONG_DOT);

        pool[i].qty = lv_label_create(row);
        lv_obj_set_pos(pool[i].qty, 300, 6);

        pool[i].idx = -1;
        pool[i].row = row;
    }

    lv_obj_add_event_cb(parent, list_on_scroll, LV_EVENT_SCROLL, NULL);
    list_scroll = parent;
    lv_obj_update_layout(parent);
    list_refill();
    return parent;
}

/* ---------------- form ---------------- */

static void save_clicked_cb(lv_event_t * e)
{
    (void)e;
    SDL_Log("form: save pressed");
}

static lv_obj_t * add_field(lv_obj_t * parent, const char * label,
                            bool digits_only)
{
    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_text(cap, label);

    lv_obj_t * ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_width(ta, LV_PCT(100));
    if(digits_only) {
        lv_textarea_set_accepted_chars(ta, "0123456789");
        lv_textarea_set_max_length(ta, 9);
    }
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static void build_form(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(parent, 8, 0);
    lv_obj_set_style_pad_column(parent, 10, 0);

    /* the photograph beside the form */
    lv_obj_t * col_photo = lv_obj_create(parent);
    lv_obj_set_size(col_photo, 150, LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(col_photo, 0, 0);
    lv_obj_set_style_bg_opa(col_photo, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(col_photo, 0, 0);
    lv_obj_set_flex_flow(col_photo, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col_photo, 6, 0);

    lv_obj_t * img = lv_image_create(col_photo);
    lv_image_set_src(img, PHOTO_PATH);
    lv_obj_set_size(img, 150, 120);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_COVER);

    lv_obj_t * cap = lv_label_create(col_photo);
    lv_label_set_text(cap, "Фото места / Where it is");

    /* the fields */
    lv_obj_t * col_form = lv_obj_create(parent);
    lv_obj_set_size(col_form, LV_PCT(70), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(col_form, 0, 0);
    lv_obj_set_style_bg_opa(col_form, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(col_form, 0, 0);
    lv_obj_set_flex_flow(col_form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col_form, 6, 0);
    lv_obj_set_width(col_form, 180);

    add_field(col_form, "Название / Name", false);
    add_field(col_form, "Место / Where", false);
    add_field(col_form, "Количество / Count", true);

    lv_obj_t * unit = lv_dropdown_create(col_form);
    lv_dropdown_set_options(unit, "кг\nл\nшт\nm");
    lv_obj_set_width(unit, LV_PCT(100));
    lv_obj_add_event_cb(unit, bridge_textarea_event_cb, LV_EVENT_FOCUSED, NULL);
    bridge_group_add(unit);

    lv_obj_t * save = lv_button_create(col_form);
    lv_obj_set_width(save, LV_PCT(100));
    lv_obj_t * save_label = lv_label_create(save);
    lv_label_set_text(save_label, "Сохранить / Save");
    lv_obj_center(save_label);
    lv_obj_add_event_cb(save, save_clicked_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(save);
}

/* ---------------- photo ---------------- */

static void build_photo(lv_obj_t * parent)
{
    lv_obj_set_style_pad_all(parent, 8, 0);

    lv_obj_t * img = lv_image_create(parent);
    lv_image_set_src(img, PHOTO_PATH);
    lv_obj_set_width(img, LV_PCT(100));
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CONTAIN);

    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_long_mode(cap, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(cap, LV_PCT(100));
    lv_label_set_text(cap,
        "Фотография декодируется из PNG и стоит рядом с формой "
        "(вкладка «Ввод»); текст — латиница и кириллица.\n"
        "The photograph decodes from PNG and stands beside the form "
        "(the \"Entry\" tab); the text is Latin and Cyrillic.");
}

/* ---------------- assembly ---------------- */

/* HC_AUTOSCROLL=1 scrolls the list under load for three seconds, so the
 * frame-time measurement is reproducible; on the phone the finger does it. */
#define SCROLL_TICKS 60U
static lv_obj_t * list_obj;
static uint32_t scroll_ticks_left;

static void scroll_timer_cb(lv_timer_t * t)
{
    if(scroll_ticks_left == 0) {
        lv_timer_delete(t);
        return;
    }
    scroll_ticks_left--;
    lv_obj_scroll_by(list_obj, 0, -8, LV_ANIM_OFF);
}

void screens_build(void)
{
    lv_obj_t * scr = lv_screen_active();
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(scr, bridge_font_body(), 0);
    }

    lv_obj_t * tv = lv_tabview_create(scr);
    lv_obj_set_size(tv, LV_PCT(100), LV_PCT(100));
    tabs_tv = tv;

    uint32_t t0 = (uint32_t)SDL_GetTicks();
    list_obj = build_list(lv_tabview_add_tab(tv, "Склад / Stock"));
    SDL_Log("build_list %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_form(lv_tabview_add_tab(tv, "Ввод / Entry"));
    SDL_Log("build_form %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_photo(lv_tabview_add_tab(tv, "Фото / Photo"));
    SDL_Log("build_photo %u ms", (uint32_t)SDL_GetTicks() - t0);

    if(SDL_getenv("HC_AUTOSCROLL") != NULL) {
        scroll_ticks_left = SCROLL_TICKS;
        lv_timer_create(scroll_timer_cb, 50, NULL);
    }
    if(SDL_getenv("HC_AUTOTABS") != NULL) {
        lv_timer_create(tabs_timer_cb, 600, NULL);
        SDL_Log("auto tab cycle on");
    }
}

/* screens.c — the screens of the spikes (12 §13):
 *
 *   1. a list of five thousand rows, scrolled;
 *   2. a form with text fields, filled through the system keyboard in
 *      Russian and English, with a photograph beside it;
 *   3. the photograph on its own, full width;
 *   4. the synchronisation of spike 2: what the net thread does, and
 *      the commands that can be given to it.
 *
 * All names here are generic inventory words, nothing from private/.
 */

#include "screens.h"

#include <stdio.h>
#include <stdlib.h>

#include "bridge.h"
#include "net.h"
#include "platform.h"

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

/* HC_AUTOTABS=1 cycles the tabs forever, so screenshots of every screen
 * can be taken without touching the window. */
#define TAB_COUNT 4U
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

/* ---------------- sync (spike 2, 12 §13.2) ----------------
 *
 * The fourth tab shows what the net thread does and gives it commands:
 * an announcement, a knock, a search, and the spike's own events. The
 * numbers come from a snapshot the net thread keeps; the log is the tail
 * of the ring platform.c fills. */

#define SYNC_LOG_CAP 3072u

static lv_obj_t *sync_status, *sync_peers, *sync_log;

static void sync_command_cb(lv_event_t * e)
{
    /* the command rides in user_data as a small integer */
    uintptr_t cmd = (uintptr_t)(void *)lv_event_get_user_data(e);
    switch(cmd) {
        case 'a':    net_announce(); break;
        case 'k':    net_knock(); break;
        case 's':    net_search_slow(); break;
        case '1':    net_add_events(10); break;
        case '5':    net_add_events(500); break;
        default:     break;
    }
}

static lv_obj_t *sync_button(lv_obj_t * parent, const char * text, uintptr_t cmd)
{
    lv_obj_t * b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(31), 52); /* the row is shared equally, whatever the text */
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, sync_command_cb, LV_EVENT_CLICKED, (void *)cmd);
    bridge_group_add(b);
    return b;
}

static void sync_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    char text[1400];
    size_t used = (size_t)SDL_snprintf(text, sizeof(text),
        "Устройство / Device  %.12s…\n"
        "Ключ / Key  %s\n"
        "Слушатель / Listener  %s%s\n"
        "Батарея / Battery  %s\n"
        "Адреса / Addresses (%u)\n",
        st.dev, st.key_fp, st.running ? "up" : "DOWN", st.foreground ? ", in front" : "",
        st.battery_exempt ? "exempt from optimisation" : "NOT exempt", (unsigned)st.n_addr);
    for(size_t i = 0; i < st.n_addr && i < HC_NET_MAX_ADDR; i++) {
        used += (size_t)SDL_snprintf(text + used, sizeof(text) - used, "%s\n", st.addr[i]);
    }
    if(used < sizeof(text)) {
        used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
            "События / Events  %u total, %u own\n"
            "Синхронизации / Sessions  %u ok, %u failed\n"
            "Last  %s, in %u out %u, %u ms\n"
            "Knocks %u sent, %u received; announces %u; answers %u; bad %u\n"
            "Received by group %u, broadcast %u, unicast %u\n"
            "Search %s (%u asked)",
            (unsigned)st.events, (unsigned)st.own_events, st.syncs, st.sessions_failed,
            st.last_peer, st.last_in, st.last_out, st.last_ms,
            st.knocks_sent, st.knocks_rcvd, st.announces_sent, st.answers_rcvd,
            st.datagrams_bad, st.rx_mcast, st.rx_bcast, st.rx_ucast,
            st.searching ? "on" : "off", st.search_asked);
    }
    lv_label_set_text(sync_status, text);
    lv_label_set_text(sync_peers, st.peers_text);
    char log[SYNC_LOG_CAP];
    plat_log_text(log, sizeof(log));
    lv_label_set_text(sync_log, log);
}

static void build_sync(lv_obj_t * parent)
{
    lv_obj_set_style_pad_all(parent, 8, 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, 8, 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    sync_status = lv_label_create(parent);
    lv_label_set_long_mode(sync_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_status, LV_PCT(100));
    lv_obj_set_style_text_color(sync_status, lv_palette_main(LV_PALETTE_GREY), 0);

    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);
    (void)sync_button(row, "Анонс\nAnnounce", 'a');
    (void)sync_button(row, "Стук\nKnock", 'k');
    (void)sync_button(row, "Поиск\nSearch", 's');

    lv_obj_t * row2 = lv_obj_create(parent);
    lv_obj_set_size(row2, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row2, 0, 0);
    lv_obj_set_style_bg_opa(row2, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row2, 0, 0);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row2, 6, 0);
    (void)sync_button(row2, "+10\nсобытий", '1');
    (void)sync_button(row2, "+500\nсобытий", '5');

    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_text(cap, "Устройства / Peers");
    lv_obj_set_style_text_color(cap, lv_palette_main(LV_PALETTE_GREY), 0);
    sync_peers = lv_label_create(parent);
    lv_label_set_long_mode(sync_peers, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_peers, LV_PCT(100));

    lv_obj_t * cap2 = lv_label_create(parent);
    lv_label_set_text(cap2, "Журнал / Log");
    lv_obj_set_style_text_color(cap2, lv_palette_main(LV_PALETTE_GREY), 0);
    sync_log = lv_label_create(parent);
    lv_label_set_long_mode(sync_log, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_log, LV_PCT(100));

    lv_timer_create(sync_refresh_cb, 1000, NULL);
    sync_refresh_cb(NULL);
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
    t0 = (uint32_t)SDL_GetTicks();
    build_sync(lv_tabview_add_tab(tv, "Синхронизация / Sync"));
    SDL_Log("build_sync %u ms", (uint32_t)SDL_GetTicks() - t0);

    if(SDL_getenv("HC_AUTOSCROLL") != NULL) {
        scroll_ticks_left = SCROLL_TICKS;
        lv_timer_create(scroll_timer_cb, 50, NULL);
    }
    if(SDL_getenv("HC_AUTOTABS") != NULL) {
        lv_timer_create(tabs_timer_cb, 600, NULL);
        SDL_Log("auto tab cycle on");
    }
}

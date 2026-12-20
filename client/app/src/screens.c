/* screens.c — the tabs of the client (12 §13):
 *
 *   1. Stock: the live kinds from the store (hc_view.h), localized and
 *      virtualized, with the places and lots of a tapped kind below;
 *   2. Entry: count, stock in, stock out, move, unit move, lot open,
 *      purchase and transform forms whose typed kind, places, lots and
 *      units resolve through the store and whose save emits a signed event
 *      or group (hc_action.h);
 *   3. Money: account balances and the newest transactions;
 *   4. Wishes: the wish list and an add form;
 *   5. Catalog: kind suggestions while typing and merging duplicates;
 *   6. the synchronisation of spike 2: what the net thread does, and
 *      the commands that can be given to it;
 *   7. pairing.
 *
 * All names here are generic inventory words, nothing from private/.
 */

#include "screens.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge.h"
#include "net.h"
#include "platform.h"
#include "hc_i18n.h"

#define PHOTO_PATH "A:photo.png"

/* Localization (09, D55): the UI language is a preference in the state
 * directory; the catalogs live in the core and ICU4C formats the values. */
static hc_i18n ui_i18n;
static char ui_locale[16] = "en";
static lv_timer_t *ui_timers[16];
static size_t ui_n_timers;

static lv_timer_t * ui_timer(lv_timer_cb_t cb, uint32_t period, void *user)
{
    (void)user;
    if(ui_n_timers >= sizeof(ui_timers) / sizeof(ui_timers[0])) return NULL;
    lv_timer_t *t = lv_timer_create(cb, period, NULL);
    if(t != NULL) ui_timers[ui_n_timers++] = t;
    return t;
}

static void ui_timers_clear(void)
{
    for(size_t i = 0; i < ui_n_timers; i++) {
        if(ui_timers[i] != NULL) lv_timer_delete(ui_timers[i]);
        ui_timers[i] = NULL;
    }
    ui_n_timers = 0;
}

static const char *T(const char *key)
{
    return hc_i18n_tr(&ui_i18n, key);
}

static void ui_fmt(char *out, size_t cap, const char *key,
    const hc_i18n_arg *args, size_t n_args)
{
    if(out == NULL || cap == 0) return;
    if(!hc_i18n_format_key(&ui_i18n, out, cap, key, args, n_args)) {
        (void)SDL_snprintf(out, cap, "%s", key);
    }
}

static void ui_fmt_n(char *out, size_t cap, const char *key, long long n)
{
    char num[32];
    (void)SDL_snprintf(num, sizeof(num), "%lld", n);
    const hc_i18n_arg a[] = { { "n", num } };
    ui_fmt(out, cap, key, a, 1u);
}

static void ui_i18n_apply(void)
{
    const char *other = (strcmp(ui_locale, "ru") == 0) ? "en" : "ru";
    const char *locales[2] = { ui_locale, other };
    hc_i18n_init(&ui_i18n, locales, 2u);
}

static void ui_locale_load(void)
{
    char path[640], buf[16];
    const char *env = SDL_getenv("HC_LOCALE");
    (void)SDL_snprintf(ui_locale, sizeof(ui_locale), "en");
    if(env != NULL && strcmp(env, "ru") == 0) {
        (void)SDL_snprintf(ui_locale, sizeof(ui_locale), "ru");
    }
    (void)SDL_snprintf(path, sizeof(path), "%s/locale", plat_state_dir());
    FILE *f = fopen(path, "rb");
    if(f != NULL) {
        if(fgets(buf, sizeof(buf), f) != NULL) {
            buf[strcspn(buf, "\r\n")] = '\0';
            if(strcmp(buf, "ru") == 0 || strcmp(buf, "en") == 0) {
                (void)SDL_snprintf(ui_locale, sizeof(ui_locale), "%s", buf);
            }
        }
        (void)fclose(f);
    }
    ui_i18n_apply();
}

static void ui_locale_save(void)
{
    char path[640];
    (void)SDL_snprintf(path, sizeof(path), "%s/locale", plat_state_dir());
    FILE *f = fopen(path, "wb");
    if(f != NULL) {
        (void)fputs(ui_locale, f);
        (void)fputs("\n", f);
        (void)fclose(f);
    }
}

/* one list of strings as an LVGL dropdown, translated from the catalogs */
static void lang_toggle_cb(lv_event_t *e);

static void dropdown_set_keys(lv_obj_t *dd, const char *const *keys, size_t n)
{
    char buf[1024];
    size_t used = 0;
    buf[0] = '\0';
    for(size_t i = 0; i < n; i++) {
        const char *text = T(keys[i]);
        if(i > 0 && used + 1u < sizeof(buf)) buf[used++] = '\n';
        const size_t len = strlen(text);
        if(used + len + 1u >= sizeof(buf)) break;
        memcpy(buf + used, text, len);
        used += len;
        buf[used] = '\0';
    }
    lv_dropdown_set_options(dd, buf);
}

/* HC_AUTOTABS=1 cycles the tabs forever, so screenshots of every screen
 * can be taken without touching the window. */
#define TAB_COUNT 9U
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

/* ---------------- list (virtualized, from the store) ----------------
 *
 * The spike's first attempt used lv_table with 5,000 rows: filling it
 * costs seconds (lv_table re-measures the text of every cell it is
 * given), which is a finding in itself — the real client needs a
 * virtualized list. The list here is a scrollable container with one
 * spacer child standing for all rows, and a pool of POOL_ROWS row widgets
 * that cover only the visible range; on every scroll event the pool is
 * reassigned to the rows in view. Its rows are the live kinds of the
 * store (../core/src/hc_view.h), read a window at a time and refreshed
 * when the store's event count moves (14 §6: the tiny profile replaces
 * the spike's placeholder rows). */

#define ROW_H bridge_dp(56)
#define POOL_ROWS 40U   /* covers the viewport plus a margin, bounded */
#define STOCK_WINDOW 64U

typedef struct {
    lv_obj_t * row;
    lv_obj_t * name;
    lv_obj_t * qty;
    int32_t idx;        /* absolute row in the store's list, -1 when free */
} pool_row_t;

static pool_row_t pool[POOL_ROWS];
static lv_obj_t * list_scroll;
static lv_obj_t * stock_spacer;
static lv_obj_t * stock_empty;
static hc_arena stock_arena;
static const hc_view_kind * stock_rows;
static size_t stock_n, stock_total, stock_start;
static bool stock_loading;
static bool stock_seen_valid;
static uint64_t stock_seen_events;

static lv_obj_t * stock_detail;
static hc_arena detail_arena;
static const hc_view_stock_row * detail_rows;
static size_t detail_n, detail_total;
static char detail_id[64], detail_title[200], detail_unit[24];

static void stock_query_init(hc_view_query * q, size_t offset, size_t limit)
{
    memset(q, 0, sizeof(*q));
    q->langs[0] = ui_locale;
    q->langs[1] = (strcmp(ui_locale, "ru") == 0) ? "en" : "ru";
    q->n_langs = 2u;
    q->offset = offset;
    q->limit = limit;
}

static size_t text_append(size_t cap, size_t used, int n)
{
    if(n <= 0) return used;
    if((size_t)n > cap - 1u - used) return cap - 1u;
    return used + (size_t)n;
}

static void stock_pool_reset(void)
{
    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        pool[i].idx = -1;
        lv_obj_set_hidden(pool[i].row, true);
    }
}

static bool stock_load(size_t start)
{
    hc_view_query q;
    hc_arena next;
    const hc_view_kind * rows = NULL;
    size_t n = 0, total = 0;

    stock_query_init(&q, start, STOCK_WINDOW);
    (void)hc_arena_init(&next, 16u * 1024u, 512u * 1024u);
    if(!net_view_kinds(&q, &next, &rows, &n, &total)) {
        hc_arena_free(&next);
        return false;
    }
    hc_arena_free(&stock_arena);
    stock_arena = next;
    stock_rows = rows;
    stock_n = n;
    stock_total = total;
    stock_start = start;
    return true;
}

static void stock_row_fill(pool_row_t * p, size_t absolute)
{
    const hc_view_kind * k = &stock_rows[absolute - stock_start];
    char qty[96];

    if(k->on_hand < 0) {
        (void)SDL_snprintf(qty, sizeof(qty), "%lld %s  !",
            (long long)k->on_hand, k->base_unit);
    }
    else {
        (void)SDL_snprintf(qty, sizeof(qty), "%lld %s",
            (long long)k->on_hand, k->base_unit);
    }
    lv_label_set_text(p->name, k->name);
    lv_label_set_text(p->qty, qty);
}

static void list_refill(void)
{
    if(list_scroll == NULL || stock_loading) return;
    if(stock_total == 0 || stock_rows == NULL) {
        stock_pool_reset();
        return;
    }
    int32_t sy = lv_obj_get_scroll_y(list_scroll);
    int32_t vh = lv_obj_get_height(list_scroll);
    if(vh <= 0) return;

    int64_t need_first = (int64_t)sy / ROW_H - 2;
    int64_t need_last = ((int64_t)sy + vh - 1) / ROW_H + 2;
    if(need_first < 0) need_first = 0;
    if((size_t)need_last >= stock_total) need_last = (int64_t)stock_total - 1;
    if(need_first > need_last) {
        stock_pool_reset();
        return;
    }
    const bool in_window = need_first >= (int64_t)stock_start
        && (size_t)need_last < stock_start + stock_n;
    if(!in_window) {
        size_t start = (size_t)need_first;
        if(start >= 4u) start -= 4u;
        if(stock_total > STOCK_WINDOW && start > stock_total - STOCK_WINDOW) {
            start = stock_total - STOCK_WINDOW;
        }
        stock_loading = true;
        const bool ok = stock_load(start);
        stock_loading = false;
        stock_pool_reset();
        if(!ok) return;
        if(need_last >= (int64_t)(stock_start + stock_n)) {
            need_last = (int64_t)(stock_start + stock_n) - 1;
        }
        if(need_first < (int64_t)stock_start) need_first = (int64_t)stock_start;
        if(need_first > need_last) return;
    }

    bool kept[POOL_ROWS];
    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        kept[i] = pool[i].idx >= need_first && pool[i].idx <= need_last;
        if(!kept[i]) {
            pool[i].idx = -1;
            lv_obj_set_hidden(pool[i].row, true);
        }
    }
    for(int64_t r = need_first; r <= need_last; r++) {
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
                pool[i].idx = (int32_t)r;
                lv_obj_set_y(pool[i].row, (int32_t)r * ROW_H);
                stock_row_fill(&pool[i], (size_t)r);
                lv_obj_set_hidden(pool[i].row, false);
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

static size_t stock_window_for(size_t row, size_t total)
{
    if(row >= 4u) row -= 4u;
    if(total > STOCK_WINDOW && row > total - STOCK_WINDOW) {
        row = total - STOCK_WINDOW;
    }
    if(row >= total) row = 0;
    return row;
}

static void stock_reload(size_t start, bool match_scroll)
{
    stock_loading = true;
    bool ok = stock_load(start);
    stock_loading = false;
    if(ok && stock_n == 0 && stock_total > 0 && start > 0) {
        stock_loading = true;
        ok = stock_load(stock_window_for(stock_total, stock_total));
        stock_loading = false;
    }
    if(!ok) {
        stock_rows = NULL;
        stock_n = 0;
        stock_total = 0;
        stock_start = 0;
    }
    if(stock_spacer != NULL) {
        lv_obj_set_height(stock_spacer, (int32_t)(stock_total * ROW_H));
    }
    if(stock_empty != NULL) lv_obj_set_hidden(stock_empty, stock_total != 0);
    stock_pool_reset();
    if(match_scroll && ok && stock_total > 0 && list_scroll != NULL) {
        int32_t sy = lv_obj_get_scroll_y(list_scroll);
        size_t row = sy > 0 ? (size_t)sy / ROW_H : 0;
        row = stock_window_for(row, stock_total);
        if(row != stock_start) {
            stock_loading = true;
            (void)stock_load(row);
            stock_loading = false;
        }
    }
    list_refill();
}

static void detail_clear(void)
{
    hc_arena_free(&detail_arena);
    memset(&detail_arena, 0, sizeof(detail_arena));
    detail_rows = NULL;
    detail_n = 0;
    detail_total = 0;
    detail_id[0] = '\0';
    detail_title[0] = '\0';
    detail_unit[0] = '\0';
    if(stock_detail != NULL) {
        lv_label_set_text(stock_detail, T("stock.pick_kind"));
    }
}

static void detail_render(void)
{
    char text[1200];
    size_t used;

    if(stock_detail == NULL) return;
    if(detail_id[0] == '\0') {
        detail_clear();
        return;
    }
    used = text_append(sizeof(text), 0u,
        SDL_snprintf(text, sizeof(text), "%s\n", detail_title));
    if(detail_total == 0u) {
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s",
                T("stock.no_stock")));
    }
    else {
        const size_t show = detail_n < 8u ? detail_n : 8u;
        for(size_t i = 0; i < show; i++) {
            const hc_view_stock_row * r = &detail_rows[i];
            if(r->location_id[0] != '\0') {
                if(r->location_name_lang[0] != '\0') {
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            "• %s %s", r->location_code, r->location_name));
                }
                else {
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            "• %s", r->location_code));
                }
            }
            else {
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used,
                        "• (%s)", T("stock.unplaced")));
            }
            if(r->unit_id[0] != '\0') {
                if(r->unit_serial[0] != '\0') {
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            " — %s (%s)", r->unit_serial, r->unit_status));
                }
                else {
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            " — %s", r->unit_status));
                }
            }
            else {
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used,
                        " — %lld %s", (long long)r->qty, detail_unit));
                if(r->lot_batch[0] != '\0') {
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            ", %s", r->lot_batch));
                }
                if(r->lot_expires_on[0] != '\0') {
                    char ex[96];
                    const hc_i18n_arg exargs[] = { { "date", r->lot_expires_on } };
                    ui_fmt(ex, sizeof(ex), "stock.expires", exargs, 1u);
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used,
                            "%s", ex));
                }
            }
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "\n"));
        }
        if(detail_total > show) {
            char more[96];
            ui_fmt_n(more, sizeof(more), "stock.more",
                (long long)(detail_total - show));
            (void)text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "%s", more));
        }
    }
    lv_label_set_text(stock_detail, text);
}

static void detail_refresh(void)
{
    hc_view_query q;
    hc_arena next;
    const hc_view_stock_row * rows = NULL;
    size_t n = 0, total = 0;

    if(detail_id[0] == '\0') return;
    stock_query_init(&q, 0, 16);
    (void)hc_arena_init(&next, 16u * 1024u, 256u * 1024u);
    if(!net_view_stock(&q, detail_id, &next, &rows, &n, &total)) {
        hc_arena_free(&next);
        detail_rows = NULL;
        detail_n = 0;
        detail_total = 0;
    }
    else {
        hc_arena_free(&detail_arena);
        detail_arena = next;
        detail_rows = rows;
        detail_n = n;
        detail_total = total;
    }
    detail_render();
}

static void stock_row_clicked_cb(lv_event_t * e)
{
    const uintptr_t i = (uintptr_t)(void *)lv_event_get_user_data(e);
    const hc_view_kind * k;

    if(i >= POOL_ROWS) return;
    const int32_t absolute = pool[i].idx;
    if(absolute < 0 || (size_t)absolute < stock_start
        || (size_t)absolute >= stock_start + stock_n) {
        return;
    }
    k = &stock_rows[(size_t)absolute - stock_start];
    (void)SDL_snprintf(detail_id, sizeof(detail_id), "%s", k->id);
    (void)SDL_snprintf(detail_title, sizeof(detail_title), "%s", k->name);
    (void)SDL_snprintf(detail_unit, sizeof(detail_unit), "%s", k->base_unit);
    detail_refresh();
}

static void stock_timer_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;

    net_status(&st);
    if(stock_seen_valid && st.events == stock_seen_events) return;
    stock_seen_events = st.events;
    stock_seen_valid = true;
    size_t start = 0;
    if(list_scroll != NULL) {
        int32_t sy = lv_obj_get_scroll_y(list_scroll);
        if(sy > 0) {
            start = (size_t)sy / ROW_H;
            if(start >= 4u) start -= 4u;
        }
    }
    stock_reload(start, true);
    detail_refresh();
}

static lv_obj_t * build_list(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(parent, false);
    lv_obj_set_style_pad_all(parent, bridge_dp(6), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);

    lv_obj_t *lang_row = lv_obj_create(parent);
    lv_obj_set_size(lang_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(lang_row, 0, 0);
    lv_obj_set_style_bg_opa(lang_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(lang_row, 0, 0);
    lv_obj_t *lang_btn = lv_button_create(lang_row);
    lv_obj_set_size(lang_btn, LV_PCT(60), bridge_dp(36));
    char lang_text[96];
    const char *lang_name = T(strcmp(ui_locale, "ru") == 0 ? "lang.ru" : "lang.en");
    const hc_i18n_arg lang_arg[] = { { "lang", lang_name } };
    ui_fmt(lang_text, sizeof(lang_text), "lang.switch", lang_arg, 1u);
    lv_obj_t *lang_lbl = lv_label_create(lang_btn);
    lv_label_set_text(lang_lbl, lang_text);
    lv_obj_center(lang_lbl);
    lv_obj_add_event_cb(lang_btn, lang_toggle_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(lang_btn);

    stock_detail = lv_label_create(parent);
    lv_obj_set_width(stock_detail, LV_PCT(100));
    lv_label_set_long_mode(stock_detail, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(stock_detail, lv_palette_main(LV_PALETTE_TEAL), 0);
    detail_clear();

    lv_obj_t * scroll = lv_obj_create(parent);
    lv_obj_set_size(scroll, LV_PCT(100), 0);
    lv_obj_set_flex_grow(scroll, 1);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(scroll, 0, 0);
    lv_obj_set_style_pad_all(scroll, 0, 0);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_AUTO);

    stock_spacer = lv_obj_create(scroll);
    lv_obj_set_size(stock_spacer, 1, 0);
    lv_obj_set_clickable(stock_spacer, false);
    lv_obj_set_scrollable(stock_spacer, false);
    lv_obj_set_style_bg_opa(stock_spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(stock_spacer, 0, 0);

    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        lv_obj_t * row = lv_obj_create(scroll);
        lv_obj_set_size(row, LV_PCT(100), ROW_H);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_add_event_cb(row, stock_row_clicked_cb, LV_EVENT_CLICKED,
            (void *)(uintptr_t)i);
        /* Unassigned slots pile up at y=0 with their labels still holding
         * the default text; keep them invisible until a row needs them. */
        lv_obj_set_hidden(row, true);

        pool[i].name = lv_label_create(row);
        lv_obj_set_pos(pool[i].name, bridge_dp(8), bridge_dp(6));
        lv_obj_set_width(pool[i].name, bridge_dp(220));
        lv_label_set_long_mode(pool[i].name, LV_LABEL_LONG_DOT);

        pool[i].qty = lv_label_create(row);
        lv_obj_set_pos(pool[i].qty, bridge_dp(232), bridge_dp(6));
        lv_obj_set_width(pool[i].qty, bridge_dp(116));
        lv_obj_set_style_text_align(pool[i].qty, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(pool[i].qty, LV_LABEL_LONG_DOT);

        pool[i].idx = -1;
        pool[i].row = row;
    }

    stock_empty = lv_label_create(scroll);
    lv_label_set_text(stock_empty, T("stock.empty"));
    lv_obj_set_width(stock_empty, LV_PCT(100));
    lv_label_set_long_mode(stock_empty, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(stock_empty, lv_palette_main(LV_PALETTE_GREY), 0);

    lv_obj_add_event_cb(scroll, list_on_scroll, LV_EVENT_SCROLL, NULL);
    list_scroll = scroll;
    lv_obj_update_layout(parent);
    ui_timer(stock_timer_cb, 500, NULL);
    stock_timer_cb(NULL);
    return parent;
}

/* ---------------- form ---------------- */

/* The Entry tab records the events a person types: a count, a receipt, a
 * write-off or a put-away move (02 §6.1), or a one-item over-the-counter
 * purchase written as one group with its order, payment, delivery and
 * stock receipt (02 §7.2, 07 §2). The operation picks which fields matter;
 * reasons are the event schemas' enums (the manual stock.in list still
 * leaves "purchase" to the purchase flow, which has a delivery line). */
enum {
    FORM_COUNT = 0,
    FORM_IN,
    FORM_OUT,
    FORM_MOVE,
    FORM_UNIT_MOVE,
    FORM_LOT_OPEN,
    FORM_PURCHASE,
    FORM_TRANSFORM
};

static const char *const form_in_reasons[] = {
    "found", "return", "harvest", "production"
};
static const char *const form_out_reasons[] = {
    "consumed", "used", "given", "sold", "lost", "spoiled"
};

static lv_obj_t * form_op_dd, * form_kind_ta, * form_place_ta, * form_to_ta;
static lv_obj_t * form_qty_ta, * form_lot_ta, * form_reason_dd, * form_status;
static lv_obj_t * form_price_ta, * form_pay_ta, * form_expense_ta;
static lv_obj_t * form_out_kind_ta, * form_out_qty_ta, * form_out_place_ta;
static lv_obj_t * form_place_cap, * form_to_cap, * form_qty_cap, * form_lot_cap;
static lv_obj_t * form_reason_cap, * form_price_cap, * form_pay_cap, * form_expense_cap;
static lv_obj_t * form_out_kind_cap, * form_out_qty_cap, * form_out_place_cap;

static void form_set_status(const char * text)
{
    if(form_status != NULL) lv_label_set_text(form_status, text);
}

static const char * trim_copy(const char * s, char * out, size_t cap)
{
    size_t len;
    while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    len = strlen(s);
    while(len > 0 && (s[len - 1u] == ' ' || s[len - 1u] == '\t'
        || s[len - 1u] == '\n' || s[len - 1u] == '\r')) {
        len--;
    }
    if(len + 1u > cap) len = cap - 1u;
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

/* A major-unit price typed as "12.50" in a currency with exponent 2
 * becomes 1250 minor units; no sign, no trailing dot, no extra decimals. */
static bool parse_amount(const char * s, long long exponent, long long * out)
{
    char norm[32];
    size_t slen = strlen(s);
    if(slen >= sizeof(norm)) return false;
    for(size_t k = 0; k <= slen; k++) norm[k] = s[k];
    if(strchr(norm, '.') == NULL) {
        char *comma = strchr(norm, ',');
        if(comma != NULL) *comma = '.';
    }
    s = norm;
    const size_t len = strlen(s);
    long long whole = 0, frac = 0, pow10 = 1;
    size_t i = 0, frac_digits = 0;
    bool digits = false;

    if(len == 0 || len > 24 || exponent < 0 || exponent > 6) return false;
    for(; i < len && s[i] != '.'; i++) {
        if(s[i] < '0' || s[i] > '9') return false;
        const int d = s[i] - '0';
        if(whole > (LLONG_MAX - d) / 10) return false;
        whole = whole * 10 + d;
        digits = true;
    }
    if(!digits) return false;
    if(i < len && s[i] == '.') {
        i++;
        if(i == len) return false;
        for(; i < len; i++) {
            if(s[i] < '0' || s[i] > '9') return false;
            if(frac_digits >= (size_t)exponent) return false;
            frac = frac * 10 + (s[i] - '0');
            frac_digits++;
        }
    }
    while(frac_digits < (size_t)exponent) {
        frac *= 10;
        frac_digits++;
    }
    for(long long e = 0; e < exponent; e++) pow10 *= 10;
    if(whole > (LLONG_MAX - frac) / pow10) return false;
    *out = whole * pow10 + frac;
    return true;
}

static void form_apply_op(uint32_t op)
{
    const bool move = op == FORM_MOVE;
    const bool in = op == FORM_IN;
    const bool out = op == FORM_OUT;
    const bool purchase = op == FORM_PURCHASE;
    const bool unit_move = op == FORM_UNIT_MOVE;
    const bool lot_open = op == FORM_LOT_OPEN;
    const bool transform = op == FORM_TRANSFORM;

    if(purchase) {
        lv_label_set_text(form_place_cap, T("form.label.place_or_inbox"));
    }
    else if(unit_move) {
        lv_label_set_text(form_place_cap, T("form.label.to"));
    }
    else if(transform) {
        lv_label_set_text(form_place_cap, T("form.label.from"));
    }
    else {
        lv_label_set_text(form_place_cap,
            move ? T("form.label.from") : T("form.label.place_code"));
    }
    if(unit_move) {
        lv_label_set_text(form_lot_cap, T("form.label.unit"));
    }
    else if(lot_open) {
        lv_label_set_text(form_lot_cap, T("form.label.lot_required"));
    }
    else {
        lv_label_set_text(form_lot_cap, T("form.label.lot_optional"));
    }
    lv_obj_set_hidden(form_place_cap, lot_open);
    lv_obj_set_hidden(form_place_ta, lot_open);
    lv_obj_set_hidden(form_to_cap, !move);
    lv_obj_set_hidden(form_to_ta, !move);
    lv_obj_set_hidden(form_qty_cap, unit_move || lot_open);
    lv_obj_set_hidden(form_qty_ta, unit_move || lot_open);
    lv_obj_set_hidden(form_lot_cap, purchase);
    lv_obj_set_hidden(form_lot_ta, purchase);
    lv_obj_set_hidden(form_reason_cap, !(in || out));
    lv_obj_set_hidden(form_reason_dd, !(in || out));
    lv_obj_set_hidden(form_price_cap, !purchase);
    lv_obj_set_hidden(form_price_ta, !purchase);
    lv_obj_set_hidden(form_pay_cap, !purchase);
    lv_obj_set_hidden(form_pay_ta, !purchase);
    lv_obj_set_hidden(form_expense_cap, !purchase);
    lv_obj_set_hidden(form_expense_ta, !purchase);
    lv_obj_set_hidden(form_out_kind_cap, !transform);
    lv_obj_set_hidden(form_out_kind_ta, !transform);
    lv_obj_set_hidden(form_out_qty_cap, !transform);
    lv_obj_set_hidden(form_out_qty_ta, !transform);
    lv_obj_set_hidden(form_out_place_cap, !transform);
    lv_obj_set_hidden(form_out_place_ta, !transform);
    if(in) {
        static const char *const keys[] = {
            "reason.found", "reason.return", "reason.harvest", "reason.production"
        };
        dropdown_set_keys(form_reason_dd, keys, 4u);
    }
    else if(out) {
        static const char *const keys[] = {
            "reason.consumed", "reason.used", "reason.given", "reason.sold",
            "reason.lost", "reason.spoiled"
        };
        dropdown_set_keys(form_reason_dd, keys, 6u);
    }
}

static void form_op_changed_cb(lv_event_t * e)
{
    lv_obj_t * dd = lv_event_get_target(e);
    form_apply_op(lv_dropdown_get_selected(dd));
}

static bool resolve_location(const char * text, char * id, size_t cap,
    const char * not_found)
{
    if(net_view_find_location(text, id, cap)) return true;
    form_set_status(not_found);
    return false;
}

static const char * form_reason(uint32_t op)
{
    const uint32_t sel = lv_dropdown_get_selected(form_reason_dd);
    if(op == FORM_IN) {
        const uint32_t n = (uint32_t)(sizeof(form_in_reasons) / sizeof(form_in_reasons[0]));
        return form_in_reasons[sel < n ? sel : 0u];
    }
    const uint32_t n = (uint32_t)(sizeof(form_out_reasons) / sizeof(form_out_reasons[0]));
    return form_out_reasons[sel < n ? sel : 0u];
}

static void save_clicked_cb(lv_event_t * e)
{
    (void)e;
    const uint32_t op = lv_dropdown_get_selected(form_op_dd);
    const bool purchase = op == FORM_PURCHASE;
    const bool unit_move = op == FORM_UNIT_MOVE;
    const bool lot_open = op == FORM_LOT_OPEN;
    const bool transform = op == FORM_TRANSFORM;
    const bool uses_qty = !(unit_move || lot_open);
    char kind_text[128], place_text[128], to_text[128], qty_text[32];
    char lot_text[128], price_text[32], pay_text[128], expense_text[128];
    char out_kind_text[128], out_qty_text[32], out_place_text[128];
    char kind_id[64], loc_id[64], to_id[64], pay_id[64], expense_id[64];
    char out_kind_id[64], out_loc_id[64];
    char lot_id[64], date[11], err[256];
    const char * done = T("form.done.count");
    long long price_minor = 0, exponent = 0, qty = 0;
    bool ok, missing;

    (void)trim_copy(lv_textarea_get_text(form_kind_ta), kind_text, sizeof(kind_text));
    (void)trim_copy(lv_textarea_get_text(form_place_ta), place_text, sizeof(place_text));
    (void)trim_copy(lv_textarea_get_text(form_qty_ta), qty_text, sizeof(qty_text));
    (void)trim_copy(lv_textarea_get_text(form_lot_ta), lot_text, sizeof(lot_text));
    to_text[0] = '\0';
    price_text[0] = '\0';
    pay_text[0] = '\0';
    expense_text[0] = '\0';
    if(op == FORM_MOVE) {
        (void)trim_copy(lv_textarea_get_text(form_to_ta), to_text, sizeof(to_text));
    }
    if(purchase) {
        (void)trim_copy(lv_textarea_get_text(form_price_ta), price_text, sizeof(price_text));
        (void)trim_copy(lv_textarea_get_text(form_pay_ta), pay_text, sizeof(pay_text));
        (void)trim_copy(lv_textarea_get_text(form_expense_ta), expense_text,
            sizeof(expense_text));
    }
    out_kind_text[0] = '\0';
    out_qty_text[0] = '\0';
    out_place_text[0] = '\0';
    if(transform) {
        (void)trim_copy(lv_textarea_get_text(form_out_kind_ta), out_kind_text,
            sizeof(out_kind_text));
        (void)trim_copy(lv_textarea_get_text(form_out_qty_ta), out_qty_text,
            sizeof(out_qty_text));
        (void)trim_copy(lv_textarea_get_text(form_out_place_ta), out_place_text,
            sizeof(out_place_text));
    }
    missing = kind_text[0] == '\0';
    if(uses_qty && qty_text[0] == '\0') missing = true;
    if(!lot_open && !purchase && place_text[0] == '\0') missing = true;
    if(op == FORM_MOVE && to_text[0] == '\0') missing = true;
    if((unit_move || lot_open) && lot_text[0] == '\0') missing = true;
    if(purchase && (price_text[0] == '\0' || pay_text[0] == '\0'
        || expense_text[0] == '\0')) {
        missing = true;
    }
    if(transform && (out_kind_text[0] == '\0' || out_qty_text[0] == '\0')) {
        missing = true;
    }
    if(missing) {
        form_set_status(T("form.err.fill"));
        return;
    }
    if(uses_qty) {
        char * end = NULL;
        errno = 0;
        qty = strtoll(qty_text, &end, 10);
        if(errno != 0 || end == qty_text || *end != '\0' || qty < 0
            || (op != FORM_COUNT && qty == 0)) {
            form_set_status(op == FORM_COUNT
                ? T("form.err.whole_count")
                : T("form.err.positive_qty"));
            return;
        }
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, kind_text, kind_id, sizeof(kind_id))) {
        form_set_status(T("form.status.kind_not_found"));
        return;
    }
    lot_id[0] = '\0';
    if(!purchase && !unit_move && !lot_open && lot_text[0] != '\0') {
        if(!net_view_find_lot(kind_id, lot_text, lot_id, sizeof(lot_id))) {
            form_set_status(T("form.status.lot_not_found"));
            return;
        }
    }
    if(lot_open) {
        loc_id[0] = '\0';
    }
    else if(purchase && place_text[0] == '\0') {
        if(!net_view_inbox(loc_id, sizeof(loc_id))) {
            form_set_status(T("form.status.inbox_not_found"));
            return;
        }
    }
    else if(!resolve_location(place_text, loc_id, sizeof(loc_id),
        T("form.status.place_not_found"))) {
        return;
    }
    const char * lot_arg = lot_id[0] != '\0' ? lot_id : NULL;
    if(op == FORM_COUNT) {
        plat_today(date);
        ok = net_record_count(kind_id, lot_arg, loc_id, qty, date,
            err, sizeof(err));
    }
    else if(op == FORM_IN) {
        ok = net_record_stock_in(kind_id, lot_arg, loc_id, qty, form_reason(op),
            err, sizeof(err));
        done = T("form.done.stock_in");
    }
    else if(op == FORM_OUT) {
        ok = net_record_stock_out(kind_id, lot_arg, loc_id, qty, form_reason(op),
            err, sizeof(err));
        done = T("form.done.stock_out");
    }
    else if(purchase) {
        if(!net_view_find_account(&q, pay_text, pay_id, sizeof(pay_id), &exponent)) {
            form_set_status(T("form.status.paying_account_not_found"));
            return;
        }
        if(!parse_amount(price_text, exponent, &price_minor)) {
            form_set_status(T("form.status.bad_price"));
            return;
        }
        if(!net_view_find_account(&q, expense_text, expense_id,
            sizeof(expense_id), NULL)) {
            form_set_status(T("form.status.expense_account_not_found"));
            return;
        }
        plat_today(date);
        ok = net_record_purchase(kind_id, qty, price_minor, pay_id,
            expense_id, loc_id, date, err, sizeof(err));
        done = T("form.done.purchase");
    }
    else if(unit_move) {
        char unit_id[64];
        if(!net_view_find_unit(kind_id, lot_text, unit_id, sizeof(unit_id))) {
            form_set_status(T("form.status.unit_not_found"));
            return;
        }
        ok = net_record_unit_move(unit_id, loc_id, err, sizeof(err));
        done = T("form.done.unit_move");
    }
    else if(lot_open) {
        if(!net_view_find_lot(kind_id, lot_text, lot_id, sizeof(lot_id))) {
            form_set_status(T("form.status.lot_not_found"));
            return;
        }
        plat_today(date);
        ok = net_record_lot_open(lot_id, date, err, sizeof(err));
        done = T("form.done.lot_open");
    }
    else if(transform) {
        if(!net_view_find_kind(&q, out_kind_text, out_kind_id,
            sizeof(out_kind_id))) {
            form_set_status(T("form.status.output_kind_not_found"));
            return;
        }
        if(out_place_text[0] == '\0') {
            (void)SDL_snprintf(out_loc_id, sizeof(out_loc_id), "%s", loc_id);
        }
        else if(!resolve_location(out_place_text, out_loc_id, sizeof(out_loc_id),
            T("form.status.destination_not_found"))) {
            return;
        }
        char * out_end = NULL;
        errno = 0;
        const long long out_qty = strtoll(out_qty_text, &out_end, 10);
        if(errno != 0 || out_end == out_qty_text || *out_end != '\0'
            || out_qty <= 0) {
            form_set_status(T("form.err.output_qty"));
            return;
        }
        ok = net_record_transform(kind_id, lot_arg, loc_id, qty,
            out_kind_id, out_loc_id, out_qty, err, sizeof(err));
        done = T("form.done.transform");
    }
    else {
        if(!resolve_location(to_text, to_id, sizeof(to_id),
            T("form.status.destination_not_found"))) {
            return;
        }
        ok = net_record_move(kind_id, lot_arg, loc_id, to_id, qty,
            err, sizeof(err));
        done = T("form.done.move");
    }
    if(ok) {
        form_set_status(done);
    }
    else {
        char why[384];
        const hc_i18n_arg why_args[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", why_args, 1u);
        form_set_status(why);
    }
}

static lv_obj_t * add_field(lv_obj_t * parent, const char * label,
                            bool digits_only, lv_obj_t ** caption)
{
    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_text(cap, label);
    if(caption != NULL) *caption = cap;

    lv_obj_t * ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_width(ta, LV_PCT(100));
    if(digits_only) {
        lv_textarea_set_accepted_chars(ta, "0123456789");
        lv_textarea_set_max_length(ta, 9);
    }
    else {
        lv_textarea_set_max_length(ta, 120);
    }
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static lv_obj_t * add_dropdown(lv_obj_t * parent, const char * options)
{
    lv_obj_t * dd = lv_dropdown_create(parent);
    lv_obj_set_width(dd, LV_PCT(100));
    lv_dropdown_set_options(dd, options);
    /* DejaVu has no glyph for LVGL's symbol arrow; the label shows the
     * current choice and a tap opens the list. */
    lv_dropdown_set_symbol(dd, NULL);
    bridge_group_add(dd);
    return dd;
}

static void build_form(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(8), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_column(row, bridge_dp(10), 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);

    /* the photograph beside the form */
    lv_obj_t * col_photo = lv_obj_create(row);
    lv_obj_set_size(col_photo, bridge_dp(150), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(col_photo, 0, 0);
    lv_obj_set_style_bg_opa(col_photo, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(col_photo, 0, 0);
    lv_obj_set_flex_flow(col_photo, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col_photo, bridge_dp(6), 0);

    lv_obj_t * img = lv_image_create(col_photo);
    lv_image_set_src(img, PHOTO_PATH);
    lv_obj_set_size(img, bridge_dp(150), bridge_dp(120));
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_COVER);

    lv_obj_t * cap = lv_label_create(col_photo);
    lv_label_set_text(cap, T("form.label.where"));

    /* the fields */
    lv_obj_t * col_form = lv_obj_create(row);
    lv_obj_set_size(col_form, bridge_dp(180), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(col_form, 0, 0);
    lv_obj_set_style_bg_opa(col_form, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(col_form, 0, 0);
    lv_obj_set_flex_flow(col_form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col_form, bridge_dp(6), 0);

    lv_obj_t * op_cap = lv_label_create(col_form);
    lv_label_set_text(op_cap, T("form.label.operation"));
    form_op_dd = add_dropdown(col_form, T("form.op.count"));
    {
        static const char *const op_keys[] = {
            "form.op.count", "form.op.in", "form.op.out", "form.op.move",
            "form.op.unit_move", "form.op.lot_open", "form.op.purchase",
            "form.op.transform"
        };
        dropdown_set_keys(form_op_dd, op_keys, 8u);
    }
    lv_obj_add_event_cb(form_op_dd, form_op_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    form_kind_ta = add_field(col_form, T("form.label.kind"), false, NULL);
    form_place_ta = add_field(col_form, T("form.label.place_code"), false, &form_place_cap);
    form_to_ta = add_field(col_form, T("form.label.to"), false, &form_to_cap);
    form_qty_ta = add_field(col_form, T("form.label.qty"), true, &form_qty_cap);
    form_lot_ta = add_field(col_form, T("form.label.lot_optional"), false,
        &form_lot_cap);
    form_price_ta = add_field(col_form, T("form.label.unit_price"), false,
        &form_price_cap);
    form_pay_ta = add_field(col_form, T("form.label.paying_account"), false,
        &form_pay_cap);
    form_expense_ta = add_field(col_form, T("form.label.expense_account"), false,
        &form_expense_cap);
    form_out_kind_ta = add_field(col_form, T("form.label.output_kind"), false,
        &form_out_kind_cap);
    form_out_qty_ta = add_field(col_form, T("form.label.output_qty"), true,
        &form_out_qty_cap);
    form_out_place_ta = add_field(col_form,
        T("form.label.output_place"), false,
        &form_out_place_cap);

    form_reason_cap = lv_label_create(col_form);
    lv_label_set_text(form_reason_cap, T("form.label.reason"));
    form_reason_dd = add_dropdown(col_form, T("reason.found"));

    lv_obj_t * save = lv_button_create(col_form);
    lv_obj_set_width(save, LV_PCT(100));
    lv_obj_t * save_label = lv_label_create(save);
    lv_label_set_text(save_label, T("form.label.record"));
    lv_obj_center(save_label);
    lv_obj_add_event_cb(save, save_clicked_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(save);

    form_status = lv_label_create(parent);
    lv_obj_set_width(form_status, LV_PCT(100));
    lv_label_set_long_mode(form_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(form_status, lv_palette_main(LV_PALETTE_GREY), 0);
    form_set_status(T("form.status.enter_fields"));
    form_apply_op(FORM_COUNT);
}

/* ---------------- money ---------------- */

static lv_obj_t * money_lbl;
static bool money_seen_valid;
static uint64_t money_seen_events;
static lv_obj_t *fx_base_ta, *fx_quote_ta, *fx_rate_ta, *fx_status_lbl;
static lv_obj_t *tr_from_ta, *tr_to_ta, *tr_amt_ta, *tr_rate_ta, *tr_note_ta,
    *tr_status_lbl;

static void format_money(char * out, size_t cap, long long amount,
    const char *currency, long long exponent)
{
    if(!hc_i18n_format_money(&ui_i18n, out, cap, amount, currency, exponent)) {
        (void)SDL_snprintf(out, cap, "%s %lld", currency, amount);
    }
}

static void money_render(void)
{
    char text[4200];
    size_t used = 0;
    hc_arena a;
    hc_view_query q;
    const hc_view_account *ar = NULL;
    const hc_view_transaction *tr = NULL;
    const hc_view_order *orows = NULL;
    size_t an = 0, at = 0, tn = 0, tt = 0, on = 0, ot = 0;

    if(money_lbl == NULL) return;
    text[0] = '\0';
    stock_query_init(&q, 0, 24);
    {
        char today[11], m1[64], m2[64], cur[16] = "EUR";
        char line[256];
        hc_view_money_summary ov;
        hc_arena ova;
        long long exp = 2;
        plat_today(today);
        (void)hc_arena_init(&ova, 16u * 1024u, 128u * 1024u);
        if(net_view_money_overview(&q, today, &ova, &ov)) {
            (void)SDL_snprintf(cur, sizeof(cur), "%s",
                ov.preferred_currency != NULL ? ov.preferred_currency : "EUR");
            exp = ov.preferred_exponent;
            format_money(m1, sizeof(m1), ov.available_preferred_minor, cur, exp);
            const hc_i18n_arg a1[] = { { "amount", m1 }, { "currency", cur } };
            ui_fmt(line, sizeof(line), "money.available", a1, 2u);
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
            format_money(m2, sizeof(m2), ov.locked_preferred_minor, cur, exp);
            const hc_i18n_arg a2[] = { { "amount", m2 }, { "currency", cur } };
            ui_fmt(line, sizeof(line), "money.locked", a2, 2u);
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
            for(size_t bi = 0; bi < ov.n_balances && bi < HC_VIEW_CURRENCIES_MAX; bi++) {
                if(ov.balances[bi].locked_minor == 0) continue;
                char lb[64], lc[16];
                (void)SDL_snprintf(lc, sizeof(lc), "%s", ov.balances[bi].currency);
                format_money(lb, sizeof(lb), ov.balances[bi].locked_minor, lc,
                    ov.balances[bi].exponent);
                const hc_i18n_arg al[] = { { "amount", lb }, { "currency", lc } };
                ui_fmt(line, sizeof(line), "money.locked", al, 2u);
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used, "  %s\n", line));
            }
            if(ov.open_orders == 0) {
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used, "%s\n",
                        T("money.orders_none")));
            }
            else {
                char nb[32], db[32];
                (void)SDL_snprintf(nb, sizeof(nb), "%zu", ov.open_orders);
                (void)SDL_snprintf(db, sizeof(db), "%lld", ov.oldest_order_days);
                const hc_i18n_arg ao[] = { { "n", nb }, { "date", ov.oldest_order_on },
                    { "days", db } };
                ui_fmt(line, sizeof(line), "money.orders_open", ao, 3u);
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
                if(ov.flagged_orders > 0) {
                    char fb[32], fd[32];
                    (void)SDL_snprintf(fb, sizeof(fb), "%zu", ov.flagged_orders);
                    (void)SDL_snprintf(fd, sizeof(fd), "%lld", ov.flag_days);
                    const hc_i18n_arg af[] = { { "n", fb }, { "days", fd } };
                    ui_fmt(line, sizeof(line), "money.flagged", af, 2u);
                    used = text_append(sizeof(text), used,
                        SDL_snprintf(text + used, sizeof(text) - used, "  %s\n", line));
                }
            }
            if(ov.rate_on != NULL && ov.rate_on[0] != '\0') {
                const hc_i18n_arg ar2[] = { { "date", ov.rate_on } };
                ui_fmt(line, sizeof(line), "money.rate_date", ar2, 1u);
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
            }
            if(!ov.rates_complete) {
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used, "%s\n",
                        T("money.rate_missing")));
            }
        }
        hc_arena_free(&ova);
    }
    stock_query_init(&q, 0, 24);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(!net_view_accounts(&q, &a, &ar, &an, &at)) {
        lv_label_set_text(money_lbl, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    used = text_append(sizeof(text), used,
        SDL_snprintf(text + used, sizeof(text) - used, "%s\n", T("money.accounts")));
    if(at == 0) {
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used,
                "%s\n", T("money.no_accounts")));
    }
    for(size_t i = 0; i < an; i++) {
        char amt[48];
        format_money(amt, sizeof(amt), ar[i].balance_minor, ar[i].currency,
            ar[i].exponent);
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used,
                "%s: %s %s\n", ar[i].name, amt, ar[i].currency));
    }
    if(at > an) {
        char more[96];
        ui_fmt_n(more, sizeof(more), "money.more_accounts", (long long)(at - an));
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s\n", more));
    }
    hc_arena_free(&a);

    stock_query_init(&q, 0, 10);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(net_view_transactions(&q, &a, &tr, &tn, &tt)) {
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used,
                "\n%s\n", T("money.transactions")));
        if(tt == 0) {
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "%s\n", T("money.no_transactions")));
        }
        for(size_t i = 0; i < tn; i++) {
            char amt[48];
            const char * who = tr[i].payee_id[0] != '\0'
                ? tr[i].payee_name
                : (tr[i].origin[0] != '\0' ? tr[i].origin : "—");
            format_money(amt, sizeof(amt), tr[i].amount_minor, tr[i].currency,
                tr[i].exponent);
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "%s  %s  %s %s\n", tr[i].on, who, amt, tr[i].currency));
        }
        if(tt > tn) {
            char more[96];
            ui_fmt_n(more, sizeof(more), "money.more_transactions",
                (long long)(tt - tn));
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "%s", more));
        }
    }
    hc_arena_free(&a);

    stock_query_init(&q, 0, 8);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(net_view_orders(&q, &a, &orows, &on, &ot)) {
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used,
                "\n%s\n", T("money.orders")));
        if(ot == 0) {
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "%s\n", T("money.no_orders")));
        }
        for(size_t i = 0; i < on; i++) {
            char amt[48], got[48];
            const char * who = orows[i].supplier_id[0] != '\0'
                ? orows[i].supplier_name : "—";
            format_money(amt, sizeof(amt), orows[i].total_minor,
                orows[i].currency, orows[i].exponent);
            char status_key[64], status_text[64];
            (void)SDL_snprintf(status_key, sizeof(status_key), "status.%s",
                orows[i].status);
            const char *st_text = T(status_key);
            if(strcmp(st_text, status_key) == 0) {
                (void)SDL_snprintf(status_text, sizeof(status_text), "%s",
                    orows[i].status);
                st_text = status_text;
            }
            if(orows[i].received_minor != orows[i].total_minor) {
                format_money(got, sizeof(got), orows[i].received_minor,
                    orows[i].currency, orows[i].exponent);
                char got_text[96];
                const hc_i18n_arg got_arg[] = { { "amount", got } };
                ui_fmt(got_text, sizeof(got_text), "money.order_got", got_arg, 1u);
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used,
                        "%s  %s  %s  %s %s  (%s)\n",
                        orows[i].on, who, st_text, amt,
                        orows[i].currency, got_text));
            }
            else {
                used = text_append(sizeof(text), used,
                    SDL_snprintf(text + used, sizeof(text) - used,
                        "%s  %s  %s  %s %s\n", orows[i].on, who,
                        st_text, amt, orows[i].currency));
            }
        }
        if(ot > on) {
            char more[96];
            ui_fmt_n(more, sizeof(more), "money.more_orders", (long long)(ot - on));
            (void)text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used, "%s", more));
        }
    }
    hc_arena_free(&a);
    lv_label_set_text(money_lbl, text);
}

static void money_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;

    net_status(&st);
    if(money_seen_valid && st.events == money_seen_events) return;
    money_seen_events = st.events;
    money_seen_valid = true;
    money_render();
}

static void fx_set_cb(lv_event_t * e)
{
    (void)e;
    char base[16], quote[16], rate_text[32], err[256], date[11];
    long long rate_micro = 0;

    (void)trim_copy(lv_textarea_get_text(fx_base_ta), base, sizeof(base));
    (void)trim_copy(lv_textarea_get_text(fx_quote_ta), quote, sizeof(quote));
    (void)trim_copy(lv_textarea_get_text(fx_rate_ta), rate_text, sizeof(rate_text));
    if(base[0] == '\0' || quote[0] == '\0' || rate_text[0] == '\0') {
        lv_label_set_text(fx_status_lbl, T("form.err.fill"));
        return;
    }
    if(!parse_amount(rate_text, 6, &rate_micro) || rate_micro <= 0) {
        lv_label_set_text(fx_status_lbl, T("form.status.bad_price"));
        return;
    }
    plat_today(date);
    if(net_record_fx_rate(date, base, quote, rate_micro, "manual", NULL, err,
        sizeof(err))) {
        lv_label_set_text(fx_status_lbl, T("money.rate_done"));
        money_seen_valid = false;
        money_render();
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(fx_status_lbl, why);
    }
}

static void transfer_cb(lv_event_t * e)
{
    (void)e;
    char from_text[128], to_text[128], amt_text[32], rate_text[32], note[128];
    char from_id[64], to_id[64], err[256], date[11];
    long long exponent = 0, amount = 0, rate_micro = 0;

    (void)trim_copy(lv_textarea_get_text(tr_from_ta), from_text, sizeof(from_text));
    (void)trim_copy(lv_textarea_get_text(tr_to_ta), to_text, sizeof(to_text));
    (void)trim_copy(lv_textarea_get_text(tr_amt_ta), amt_text, sizeof(amt_text));
    (void)trim_copy(lv_textarea_get_text(tr_rate_ta), rate_text, sizeof(rate_text));
    (void)trim_copy(lv_textarea_get_text(tr_note_ta), note, sizeof(note));
    if(from_text[0] == '\0' || to_text[0] == '\0' || amt_text[0] == '\0') {
        lv_label_set_text(tr_status_lbl, T("form.err.fill"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, from_text, from_id, sizeof(from_id), &exponent)) {
        lv_label_set_text(tr_status_lbl, T("form.status.paying_account_not_found"));
        return;
    }
    if(!net_view_find_account(&q, to_text, to_id, sizeof(to_id), NULL)) {
        lv_label_set_text(tr_status_lbl, T("form.status.destination_not_found"));
        return;
    }
    if(!parse_amount(amt_text, exponent, &amount) || amount <= 0) {
        lv_label_set_text(tr_status_lbl, T("form.status.bad_price"));
        return;
    }
    if(rate_text[0] != '\0' && (!parse_amount(rate_text, 6, &rate_micro)
        || rate_micro <= 0)) {
        lv_label_set_text(tr_status_lbl, T("form.status.bad_price"));
        return;
    }
    plat_today(date);
    if(net_record_transfer(date, from_id, to_id, amount, rate_micro,
        note[0] != '\0' ? note : NULL, err, sizeof(err))) {
        lv_label_set_text(tr_status_lbl, T("money.transfer_done"));
        money_seen_valid = false;
        money_render();
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(tr_status_lbl, why);
    }
}

static void build_money(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);
    money_lbl = lv_label_create(parent);
    lv_obj_set_width(money_lbl, LV_PCT(100));
    lv_label_set_long_mode(money_lbl, LV_LABEL_LONG_WRAP);

    lv_obj_t *fxcap = lv_label_create(parent);
    lv_label_set_text(fxcap, T("money.fx_title"));
    lv_obj_set_style_text_color(fxcap, lv_palette_main(LV_PALETTE_TEAL), 0);
    fx_base_ta = add_field(parent, T("money.base"), false, NULL);
    fx_quote_ta = add_field(parent, T("money.quote"), false, NULL);
    fx_rate_ta = add_field(parent, T("money.rate"), false, NULL);
    lv_obj_t *fxbtn = lv_button_create(parent);
    lv_obj_set_width(fxbtn, LV_PCT(100));
    lv_obj_t *fxlbl = lv_label_create(fxbtn);
    lv_label_set_text(fxlbl, T("money.set_rate"));
    lv_obj_center(fxlbl);
    lv_obj_add_event_cb(fxbtn, fx_set_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(fxbtn);
    fx_status_lbl = lv_label_create(parent);
    lv_obj_set_width(fx_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(fx_status_lbl, LV_LABEL_LONG_WRAP);

    lv_obj_t *trcap = lv_label_create(parent);
    lv_label_set_text(trcap, T("money.transfer_title"));
    lv_obj_set_style_text_color(trcap, lv_palette_main(LV_PALETTE_TEAL), 0);
    tr_from_ta = add_field(parent, T("money.from"), false, NULL);
    tr_to_ta = add_field(parent, T("money.to"), false, NULL);
    tr_amt_ta = add_field(parent, T("money.amount"), false, NULL);
    tr_rate_ta = add_field(parent, T("money.rate_optional"), false, NULL);
    tr_note_ta = add_field(parent, T("money.note"), false, NULL);
    lv_obj_t *trbtn = lv_button_create(parent);
    lv_obj_set_width(trbtn, LV_PCT(100));
    lv_obj_t *trlbl = lv_label_create(trbtn);
    lv_label_set_text(trlbl, T("money.transfer"));
    lv_obj_center(trlbl);
    lv_obj_add_event_cb(trbtn, transfer_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(trbtn);
    tr_status_lbl = lv_label_create(parent);
    lv_obj_set_width(tr_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(tr_status_lbl, LV_LABEL_LONG_WRAP);

    ui_timer(money_refresh_cb, 500, NULL);
    money_refresh_cb(NULL);
}

/* ---------------- basket ---------------- */

static lv_obj_t *basket_pay_ta, *basket_exp_ta, *basket_place_ta, *basket_lines_ta;
static lv_obj_t *basket_status_lbl;
static lv_obj_t *wf_amount_ta, *wf_every_dd, *wf_result_lbl;

static void account_currency_by_id(const char *account_id, char out[16],
    long long *out_exp)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;

    if(out_exp != NULL) *out_exp = 2;
    if(out != NULL && 16u > 0) (void)SDL_snprintf(out, 16, "%s", "EUR");
    stock_query_init(&q, 0, 64);
    (void)hc_arena_init(&a, 16u * 1024u, 128u * 1024u);
    if(net_view_accounts(&q, &a, &rows, &n, &total)) {
        for(size_t i = 0; i < n; i++) {
            if(strcmp(rows[i].id, account_id) == 0) {
                if(out != NULL) (void)SDL_snprintf(out, 16, "%s", rows[i].currency);
                if(out_exp != NULL) *out_exp = rows[i].exponent;
                break;
            }
        }
    }
    hc_arena_free(&a);
}

static void whatif_preview_cb(lv_event_t * e)
{
    (void)e;
    char pay_text[128], amt_text[32], err[256], pay_id[64], cur[16];
    long long exponent = 0, amount = 0;

    (void)trim_copy(lv_textarea_get_text(basket_pay_ta), pay_text, sizeof(pay_text));
    (void)trim_copy(lv_textarea_get_text(wf_amount_ta), amt_text, sizeof(amt_text));
    if(pay_text[0] == '\0') {
        lv_label_set_text(wf_result_lbl, T("whatif.enter"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, pay_text, pay_id, sizeof(pay_id), &exponent)) {
        lv_label_set_text(wf_result_lbl, T("form.status.paying_account_not_found"));
        return;
    }
    account_currency_by_id(pay_id, cur, NULL);
    if(amt_text[0] != '\0') {
        if(!parse_amount(amt_text, exponent, &amount) || amount <= 0) {
            lv_label_set_text(wf_result_lbl, T("form.status.bad_price"));
            return;
        }
    }
    else {
        const char *all = lv_textarea_get_text(basket_lines_ta);
        char line[256];
        size_t used = 0;
        bool any = false;
        size_t line_no = 0;
        for(const char *p = all;; p++) {
            if(*p != '\n' && *p != '\0' && used + 1u < sizeof(line)) {
                line[used++] = *p;
                continue;
            }
            line[used] = '\0';
            used = 0;
            char *l = line;
            while(*l == ' ' || *l == '\t' || *l == '\r') l++;
            size_t ll = strlen(l);
            while(ll > 0 && (l[ll - 1u] == ' ' || l[ll - 1u] == '\t'
                || l[ll - 1u] == '\r')) l[--ll] = '\0';
            if(*l != '\0') {
                line_no++;
                char nbuf[32], msg[128];
                (void)SDL_snprintf(nbuf, sizeof(nbuf), "%zu", line_no);
                const hc_i18n_arg na[] = { { "n", nbuf } };
                char *sep1 = strchr(l, '|');
                if(sep1 == NULL) sep1 = strchr(l, ';');
                char *sep2 = sep1 != NULL ? strchr(sep1 + 1, '|') : NULL;
                if(sep2 == NULL && sep1 != NULL) sep2 = strchr(sep1 + 1, ';');
                if(sep1 == NULL || sep2 == NULL) {
                    ui_fmt(msg, sizeof(msg), "basket.line_bad", na, 1u);
                    lv_label_set_text(wf_result_lbl, msg);
                    return;
                }
                *sep1 = '\0';
                *sep2 = '\0';
                char qbuf[32], pbuf[32];
                (void)trim_copy(sep1 + 1, qbuf, sizeof(qbuf));
                (void)trim_copy(sep2 + 1, pbuf, sizeof(pbuf));
                char *end = NULL;
                errno = 0;
                long long qty = strtoll(qbuf, &end, 10);
                long long price = 0;
                if(errno != 0 || end == qbuf || *end != '\0' || qty <= 0) {
                    ui_fmt(msg, sizeof(msg), "basket.bad_qty", na, 1u);
                    lv_label_set_text(wf_result_lbl, msg);
                    return;
                }
                if(!parse_amount(pbuf, exponent, &price)) {
                    ui_fmt(msg, sizeof(msg), "basket.bad_price", na, 1u);
                    lv_label_set_text(wf_result_lbl, msg);
                    return;
                }
                amount += qty * price;
                any = true;
            }
            if(*p == '\0') break;
        }
        if(!any || amount <= 0) {
            lv_label_set_text(wf_result_lbl, T("whatif.enter"));
            return;
        }
    }
    static const int every_map[] = { 0, 2, 1, 3 }; /* once, weekly, daily, monthly */
    uint32_t sel = lv_dropdown_get_selected(wf_every_dd);
    if(sel > 3u) sel = 0;
    char date[11];
    plat_today(date);
    hc_whatif_result res;
    if(!net_whatif_preview(amount, cur, every_map[sel], date, &res, err, sizeof(err))) {
        char line[256];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(line, sizeof(line), "whatif.failed", wa, 1u);
        lv_label_set_text(wf_result_lbl, line);
        return;
    }
    char text[2600], m1[64], m2[64], m3[64], m4[64], m5[64];
    size_t used = 0;
    text[0] = '\0';
    format_money(m1, sizeof(m1), res.rows[0].extra_first_month_minor,
        res.preferred_currency, res.preferred_exponent);
    {
        char line[160];
        const hc_i18n_arg a1[] = { { "amount", m1 } };
        ui_fmt(line, sizeof(line), "whatif.first_month", a1, 1u);
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
    }
    format_money(m2, sizeof(m2), res.rows[0].extra_year_minor,
        res.preferred_currency, res.preferred_exponent);
    {
        char line[160];
        const hc_i18n_arg a2[] = { { "amount", m2 } };
        ui_fmt(line, sizeof(line), "whatif.year", a2, 1u);
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
    }
    for(size_t i = 0; i < res.n_rows; i++) {
        char mb[16], line[300];
        (void)SDL_snprintf(mb, sizeof(mb), "%d", res.rows[i].month);
        format_money(m3, sizeof(m3), res.rows[i].extra_horizon_minor,
            res.preferred_currency, res.preferred_exponent);
        format_money(m4, sizeof(m4), res.rows[i].balance_minor,
            res.preferred_currency, res.preferred_exponent);
        format_money(m5, sizeof(m5), res.rows[i].baseline_balance_minor,
            res.preferred_currency, res.preferred_exponent);
        const hc_i18n_arg ah[] = { { "months", mb }, { "amount", m3 },
            { "balance", m4 }, { "base", m5 } };
        ui_fmt(line, sizeof(line), "whatif.horizon", ah, 4u);
        used = text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s\n", line));
    }
    {
        char fl[160], mb[16], mb2[16];
        (void)SDL_snprintf(mb, sizeof(mb), "%d", res.floor_month);
        (void)SDL_snprintf(mb2, sizeof(mb2), "%d", res.baseline_floor_month);
        if(res.floor_month == 0 && res.baseline_floor_month == 0) {
            (void)SDL_snprintf(fl, sizeof(fl), "%s", T("whatif.none"));
        }
        else {
            const hc_i18n_arg af[] = { { "month", mb }, { "base", mb2 } };
            ui_fmt(fl, sizeof(fl), "whatif.floor", af, 2u);
        }
        (void)text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s", fl));
    }
    lv_label_set_text(wf_result_lbl, text);
}

static void basket_status(const char *text)
{
    if(basket_status_lbl != NULL) lv_label_set_text(basket_status_lbl, text);
}

static void basket_confirm_cb(lv_event_t * e)
{
    (void)e;
    char pay_text[128], exp_text[128], place_text[128], err[256];
    char pay_id[64], exp_id[64], inbox_id[64], date[11];
    char kind_ids[64][64];
    long long qtys[64], prices[64];
    const char *kind_ptrs[64];
    size_t n_lines = 0;
    long long exponent = 0;

    (void)trim_copy(lv_textarea_get_text(basket_pay_ta), pay_text, sizeof(pay_text));
    (void)trim_copy(lv_textarea_get_text(basket_exp_ta), exp_text, sizeof(exp_text));
    (void)trim_copy(lv_textarea_get_text(basket_place_ta), place_text, sizeof(place_text));
    if(pay_text[0] == '\0' || exp_text[0] == '\0') {
        basket_status(T("basket.enter"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, pay_text, pay_id, sizeof(pay_id), &exponent)) {
        basket_status(T("form.status.paying_account_not_found"));
        return;
    }
    if(!net_view_find_account(&q, exp_text, exp_id, sizeof(exp_id), NULL)) {
        basket_status(T("form.status.expense_account_not_found"));
        return;
    }
    if(place_text[0] == '\0') {
        if(!net_view_inbox(inbox_id, sizeof(inbox_id))) {
            basket_status(T("form.status.inbox_not_found"));
            return;
        }
    }
    else if(!net_view_find_location(place_text, inbox_id, sizeof(inbox_id))) {
        basket_status(T("form.status.place_not_found"));
        return;
    }
    const char *all = lv_textarea_get_text(basket_lines_ta);
    char line[256];
    size_t used = 0;
    long long total = 0;
    for(const char *p = all;; p++) {
        if(*p != '\n' && *p != '\0' && used + 1u < sizeof(line)) {
            line[used++] = *p;
            continue;
        }
        line[used] = '\0';
        used = 0;
        char *l = line;
        while(*l == ' ' || *l == '\t' || *l == '\r') l++;
        size_t ll = strlen(l);
        while(ll > 0 && (l[ll - 1u] == ' ' || l[ll - 1u] == '\t' || l[ll - 1u] == '\r')) {
            l[--ll] = '\0';
        }
        if(*l != '\0') {
            if(n_lines >= 64u) {
                basket_status(T("basket.too_many"));
                return;
            }
            char *sep1 = strchr(l, '|');
            if(sep1 == NULL) sep1 = strchr(l, ';');
            char *sep2 = sep1 != NULL ? strchr(sep1 + 1, '|') : NULL;
            if(sep2 == NULL && sep1 != NULL) sep2 = strchr(sep1 + 1, ';');
            char nbuf[32], kbuf[64], qbuf[32], pbuf[32];
            if(sep1 == NULL || sep2 == NULL) {
                char msg[128];
                const hc_i18n_arg a[] = { { "n", nbuf } };
                (void)SDL_snprintf(nbuf, sizeof(nbuf), "%zu", n_lines + 1u);
                ui_fmt(msg, sizeof(msg), "basket.line_bad", a, 1u);
                basket_status(msg);
                return;
            }
            *sep1 = '\0';
            *sep2 = '\0';
            (void)trim_copy(l, kbuf, sizeof(kbuf));
            (void)trim_copy(sep1 + 1, qbuf, sizeof(qbuf));
            (void)trim_copy(sep2 + 1, pbuf, sizeof(pbuf));
            (void)SDL_snprintf(nbuf, sizeof(nbuf), "%zu", n_lines + 1u);
            const hc_i18n_arg na[] = { { "n", nbuf } };
            if(kbuf[0] == '\0' || qbuf[0] == '\0' || pbuf[0] == '\0') {
                char msg[128];
                ui_fmt(msg, sizeof(msg), "basket.line_bad", na, 1u);
                basket_status(msg);
                return;
            }
            if(!net_view_find_kind(&q, kbuf, kind_ids[n_lines], sizeof(kind_ids[n_lines]))) {
                char msg[128];
                ui_fmt(msg, sizeof(msg), "basket.kind_not_found", na, 1u);
                basket_status(msg);
                return;
            }
            char *end = NULL;
            errno = 0;
            long long qty = strtoll(qbuf, &end, 10);
            if(errno != 0 || end == qbuf || *end != '\0' || qty <= 0) {
                char msg[128];
                ui_fmt(msg, sizeof(msg), "basket.bad_qty", na, 1u);
                basket_status(msg);
                return;
            }
            long long price = 0;
            if(!parse_amount(pbuf, exponent, &price)) {
                char msg[128];
                ui_fmt(msg, sizeof(msg), "basket.bad_price", na, 1u);
                basket_status(msg);
                return;
            }
            kind_ptrs[n_lines] = kind_ids[n_lines];
            qtys[n_lines] = qty;
            prices[n_lines] = price;
            total += qty * price;
            n_lines++;
        }
        if(*p == '\0') break;
    }
    if(n_lines == 0) {
        basket_status(T("basket.enter"));
        return;
    }
    plat_today(date);
    if(!net_record_basket(pay_id, exp_id, inbox_id, date, kind_ptrs, qtys,
        prices, n_lines, err, sizeof(err))) {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        basket_status(why);
        return;
    }
    char total_text[96], msg[160], currency[16] = "EUR";
    {
        hc_arena acc_a;
        const hc_view_account *acc_rows = NULL;
        size_t acc_n = 0, acc_total = 0;
        hc_view_query aq;
        stock_query_init(&aq, 0, 64);
        (void)hc_arena_init(&acc_a, 16u * 1024u, 128u * 1024u);
        if(net_view_accounts(&aq, &acc_a, &acc_rows, &acc_n, &acc_total)) {
            for(size_t i = 0; i < acc_n; i++) {
                if(strcmp(acc_rows[i].id, pay_id) == 0) {
                    (void)SDL_snprintf(currency, sizeof(currency), "%s",
                        acc_rows[i].currency);
                    break;
                }
            }
        }
        hc_arena_free(&acc_a);
    }
    format_money(total_text, sizeof(total_text), total, currency, exponent);
    const hc_i18n_arg ta[] = { { "total", total_text } };
    ui_fmt(msg, sizeof(msg), "basket.done", ta, 1u);
    basket_status(msg);
    lv_textarea_set_text(basket_lines_ta, "");
}

static lv_obj_t * add_multiline(lv_obj_t * parent, const char * label, uint32_t max)
{
    lv_obj_t *cap = lv_label_create(parent);
    lv_label_set_text(cap, label);
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, false);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_set_height(ta, bridge_dp(140));
    lv_textarea_set_max_length(ta, max);
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static void build_basket(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    basket_pay_ta = add_field(parent, T("basket.paying"), false, NULL);
    basket_exp_ta = add_field(parent, T("basket.expense"), false, NULL);
    basket_place_ta = add_field(parent, T("basket.place"), false, NULL);
    basket_lines_ta = add_multiline(parent, T("basket.lines"), 4000);
    lv_obj_t *wfcap = lv_label_create(parent);
    lv_label_set_text(wfcap, T("whatif.title"));
    lv_obj_set_style_text_color(wfcap, lv_palette_main(LV_PALETTE_TEAL), 0);
    wf_amount_ta = add_field(parent, T("whatif.amount"), false, NULL);
    lv_obj_t *wflbl = lv_label_create(parent);
    lv_label_set_text(wflbl, T("whatif.every"));
    wf_every_dd = add_dropdown(parent, T("whatif.once"));
    {
        static const char *const wf_keys[] = {
            "whatif.once", "whatif.weekly", "whatif.daily", "whatif.monthly"
        };
        dropdown_set_keys(wf_every_dd, wf_keys, 4u);
    }
    lv_obj_t *wfbtn = lv_button_create(parent);
    lv_obj_set_width(wfbtn, LV_PCT(100));
    lv_obj_t *wflb = lv_label_create(wfbtn);
    lv_label_set_text(wflb, T("whatif.preview"));
    lv_obj_center(wflb);
    lv_obj_add_event_cb(wfbtn, whatif_preview_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(wfbtn);
    wf_result_lbl = lv_label_create(parent);
    lv_obj_set_width(wf_result_lbl, LV_PCT(100));
    lv_label_set_long_mode(wf_result_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(wf_result_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_label_set_text(wf_result_lbl, T("whatif.title"));
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_width(btn, LV_PCT(100));
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, T("basket.confirm"));
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, basket_confirm_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(btn);
    basket_status_lbl = lv_label_create(parent);
    lv_obj_set_width(basket_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(basket_status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(basket_status_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    basket_status(T("basket.enter"));
}

/* ---------------- orders ---------------- */

static lv_obj_t *ord_kind_ta, *ord_qty_ta, *ord_price_ta, *ord_exp_ta, *ord_cur_ta;
static lv_obj_t *ord_id_ta, *ord_pay_ta, *ord_amount_ta, *ord_place_ta, *ord_dqty_ta;
static lv_obj_t *ord_line_ta, *ord_batch_ta, *ord_expires_ta, *ord_serial_ta;
static lv_obj_t *ord_status_lbl, *ord_list_lbl;
static bool orders_seen_valid;
static uint64_t orders_seen_events;

static void orders_status(const char *text)
{
    if(ord_status_lbl != NULL) lv_label_set_text(ord_status_lbl, text);
}

static bool resolve_order_id(const char *typed, char *out, size_t cap)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_order *rows = NULL;
    size_t n = 0, total = 0;
    bool found = false;

    stock_query_init(&q, 0, 64);
    (void)hc_arena_init(&a, 16u * 1024u, 128u * 1024u);
    if(!net_view_orders(&q, &a, &rows, &n, &total)) {
        hc_arena_free(&a);
        return false;
    }
    for(size_t i = 0; i < n && !found; i++) {
        const bool open = strcmp(rows[i].status, "open") == 0
            || strcmp(rows[i].status, "partially delivered") == 0;
        if(typed[0] == '\0') {
            if(open) {
                (void)SDL_snprintf(out, cap, "%s", rows[i].id);
                found = true;
            }
        }
        else if(strncmp(rows[i].id, typed, strlen(typed)) == 0) {
            (void)SDL_snprintf(out, cap, "%s", rows[i].id);
            found = true;
        }
    }
    hc_arena_free(&a);
    return found;
}

static void order_create_cb(lv_event_t * e)
{
    (void)e;
    char kind_text[128], qty_text[32], price_text[32], exp_text[128], cur_text[32];
    char kind_id[64], exp_id[64], oid[64], err[256], date[11];
    long long exponent = 0;

    (void)trim_copy(lv_textarea_get_text(ord_kind_ta), kind_text, sizeof(kind_text));
    (void)trim_copy(lv_textarea_get_text(ord_qty_ta), qty_text, sizeof(qty_text));
    (void)trim_copy(lv_textarea_get_text(ord_price_ta), price_text, sizeof(price_text));
    (void)trim_copy(lv_textarea_get_text(ord_exp_ta), exp_text, sizeof(exp_text));
    (void)trim_copy(lv_textarea_get_text(ord_cur_ta), cur_text, sizeof(cur_text));
    if(kind_text[0] == '\0' || qty_text[0] == '\0' || price_text[0] == '\0'
        || exp_text[0] == '\0' || cur_text[0] == '\0') {
        orders_status(T("form.err.fill"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, kind_text, kind_id, sizeof(kind_id))) {
        orders_status(T("form.status.kind_not_found"));
        return;
    }
    if(!net_view_find_account(&q, exp_text, exp_id, sizeof(exp_id), &exponent)) {
        orders_status(T("form.status.expense_account_not_found"));
        return;
    }
    char *end = NULL;
    errno = 0;
    long long qty = strtoll(qty_text, &end, 10);
    if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
        orders_status(T("form.err.positive_qty"));
        return;
    }
    long long price = 0;
    if(!parse_amount(price_text, exponent, &price)) {
        orders_status(T("form.status.bad_price"));
        return;
    }
    plat_today(date);
    if(!net_record_order_create(date, cur_text, kind_id, qty, price, exp_id,
        oid, sizeof(oid), err, sizeof(err))) {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        orders_status(why);
        return;
    }
    char msg[160];
    const hc_i18n_arg oa[] = { { "id", oid } };
    ui_fmt(msg, sizeof(msg), "orders.created", oa, 1u);
    orders_status(msg);
    orders_seen_valid = false;
}

static void order_pay_cb(lv_event_t * e)
{
    (void)e;
    char typed[80], order_id[64], pay_text[128], amount_text[32], err[256], date[11];
    char pay_id[64];
    long long exponent = 0;

    (void)trim_copy(lv_textarea_get_text(ord_id_ta), typed, sizeof(typed));
    (void)trim_copy(lv_textarea_get_text(ord_pay_ta), pay_text, sizeof(pay_text));
    (void)trim_copy(lv_textarea_get_text(ord_amount_ta), amount_text, sizeof(amount_text));
    if(!resolve_order_id(typed, order_id, sizeof(order_id))) {
        orders_status(T("orders.order_not_found"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, pay_text, pay_id, sizeof(pay_id), &exponent)) {
        orders_status(T("form.status.paying_account_not_found"));
        return;
    }
    long long amount = 0;
    if(amount_text[0] != '\0' && !parse_amount(amount_text, exponent, &amount)) {
        orders_status(T("form.status.bad_price"));
        return;
    }
    plat_today(date);
    if(!net_record_order_pay(order_id, pay_id, amount, date, err, sizeof(err))) {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        orders_status(why);
        return;
    }
    orders_status(T("orders.paid"));
    orders_seen_valid = false;
}

static void order_deliver_cb(lv_event_t * e)
{
    (void)e;
    char typed[80], order_id[64], place_text[128], qty_text[32], line_text[80];
    char batch[64], expires[32], serial[64], err[256], date[11], inbox_id[64];

    (void)trim_copy(lv_textarea_get_text(ord_id_ta), typed, sizeof(typed));
    (void)trim_copy(lv_textarea_get_text(ord_place_ta), place_text, sizeof(place_text));
    (void)trim_copy(lv_textarea_get_text(ord_dqty_ta), qty_text, sizeof(qty_text));
    (void)trim_copy(lv_textarea_get_text(ord_line_ta), line_text, sizeof(line_text));
    (void)trim_copy(lv_textarea_get_text(ord_batch_ta), batch, sizeof(batch));
    (void)trim_copy(lv_textarea_get_text(ord_expires_ta), expires, sizeof(expires));
    (void)trim_copy(lv_textarea_get_text(ord_serial_ta), serial, sizeof(serial));
    if(!resolve_order_id(typed, order_id, sizeof(order_id))) {
        orders_status(T("orders.order_not_found"));
        return;
    }
    if(place_text[0] == '\0') {
        if(!net_view_inbox(inbox_id, sizeof(inbox_id))) {
            orders_status(T("form.status.inbox_not_found"));
            return;
        }
    }
    else if(!net_view_find_location(place_text, inbox_id, sizeof(inbox_id))) {
        orders_status(T("form.status.place_not_found"));
        return;
    }
    long long qty = 0;
    if(qty_text[0] != '\0') {
        char *end = NULL;
        errno = 0;
        qty = strtoll(qty_text, &end, 10);
        if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
            orders_status(T("form.err.positive_qty"));
            return;
        }
    }
    plat_today(date);
    if(!net_record_order_deliver(order_id, date, inbox_id, qty,
        line_text[0] != '\0' ? line_text : NULL,
        batch[0] != '\0' ? batch : NULL,
        expires[0] != '\0' ? expires : NULL,
        serial[0] != '\0' ? serial : NULL, err, sizeof(err))) {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        orders_status(why);
        return;
    }
    orders_status(T("orders.delivered"));
    orders_seen_valid = false;
}

static void order_cancel_cb(lv_event_t * e)
{
    (void)e;
    char typed[80], order_id[64], err[256];

    (void)trim_copy(lv_textarea_get_text(ord_id_ta), typed, sizeof(typed));
    if(!resolve_order_id(typed, order_id, sizeof(order_id))) {
        orders_status(T("orders.order_not_found"));
        return;
    }
    if(!net_record_order_cancel(order_id, err, sizeof(err))) {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        orders_status(why);
        return;
    }
    orders_status(T("orders.cancelled"));
    orders_seen_valid = false;
}

static void orders_render(void)
{
    char text[3000];
    size_t used = 0;
    hc_arena a;
    hc_view_query q;
    const hc_view_order *rows = NULL;
    size_t n = 0, total = 0;

    if(ord_list_lbl == NULL) return;
    stock_query_init(&q, 0, 24);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(!net_view_orders(&q, &a, &rows, &n, &total)) {
        lv_label_set_text(ord_list_lbl, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    if(total == 0) {
        lv_label_set_text(ord_list_lbl, T("orders.no_orders"));
        hc_arena_free(&a);
        return;
    }
    text[0] = '\0';
    for(size_t i = 0; i < n; i++) {
        char amt[64], got[64];
        format_money(amt, sizeof(amt), rows[i].total_minor,
            rows[i].currency, rows[i].exponent);
        char skey[64], st_text[64];
        (void)SDL_snprintf(skey, sizeof(skey), "status.%s", rows[i].status);
        const char *st = T(skey);
        if(strcmp(st, skey) == 0) {
            (void)SDL_snprintf(st_text, sizeof(st_text), "%s", rows[i].status);
            st = st_text;
        }
        if(rows[i].received_minor != rows[i].total_minor) {
            format_money(got, sizeof(got), rows[i].received_minor,
                rows[i].currency, rows[i].exponent);
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "%s\n  %s  %s  %s  %s  (%s)\n", rows[i].id, rows[i].on,
                    rows[i].supplier_name, st, amt, got));
        }
        else {
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "%s\n  %s  %s  %s  %s\n", rows[i].id, rows[i].on,
                    rows[i].supplier_name, st, amt));
        }
    }
    if(total > n) {
        char more[96];
        ui_fmt_n(more, sizeof(more), "orders.more", (long long)(total - n));
        (void)text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s", more));
    }
    hc_arena_free(&a);
    lv_label_set_text(ord_list_lbl, text);
}

static void orders_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;

    net_status(&st);
    if(orders_seen_valid && st.events == orders_seen_events) return;
    orders_seen_events = st.events;
    orders_seen_valid = true;
    orders_render();
}

static lv_obj_t * order_button(lv_obj_t * parent, const char *text,
    lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), bridge_dp(44));
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(b);
    return b;
}

static void build_orders(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t *c1 = lv_label_create(parent);
    lv_label_set_text(c1, T("orders.create"));
    lv_obj_set_style_text_color(c1, lv_palette_main(LV_PALETTE_TEAL), 0);
    ord_kind_ta = add_field(parent, T("form.label.kind"), false, NULL);
    ord_qty_ta = add_field(parent, T("form.label.qty"), true, NULL);
    ord_price_ta = add_field(parent, T("form.label.unit_price"), false, NULL);
    ord_exp_ta = add_field(parent, T("form.label.expense_account"), false, NULL);
    ord_cur_ta = add_field(parent, T("orders.currency"), false, NULL);
    order_button(parent, T("orders.create"), order_create_cb);

    lv_obj_t *c2 = lv_label_create(parent);
    lv_label_set_text(c2, T("orders.list"));
    lv_obj_set_style_text_color(c2, lv_palette_main(LV_PALETTE_TEAL), 0);
    ord_id_ta = add_field(parent, T("orders.order_id"), false, NULL);
    ord_pay_ta = add_field(parent, T("basket.paying"), false, NULL);
    ord_amount_ta = add_field(parent, T("orders.amount"), false, NULL);
    order_button(parent, T("orders.pay"), order_pay_cb);
    ord_place_ta = add_field(parent, T("orders.place"), false, NULL);
    ord_dqty_ta = add_field(parent, T("orders.qty"), true, NULL);
    ord_line_ta = add_field(parent, T("orders.line"), false, NULL);
    ord_batch_ta = add_field(parent, T("orders.batch"), false, NULL);
    ord_expires_ta = add_field(parent, T("orders.expires"), false, NULL);
    ord_serial_ta = add_field(parent, T("orders.serial"), false, NULL);
    order_button(parent, T("orders.deliver"), order_deliver_cb);
    order_button(parent, T("orders.cancel"), order_cancel_cb);

    ord_status_lbl = lv_label_create(parent);
    lv_obj_set_width(ord_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(ord_status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(ord_status_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    orders_status(T("orders.list"));

    lv_obj_t *lcap = lv_label_create(parent);
    lv_label_set_text(lcap, T("orders.list"));
    lv_obj_set_style_text_color(lcap, lv_palette_main(LV_PALETTE_GREY), 0);
    ord_list_lbl = lv_label_create(parent);
    lv_obj_set_width(ord_list_lbl, LV_PCT(100));
    lv_label_set_long_mode(ord_list_lbl, LV_LABEL_LONG_WRAP);
    ui_timer(orders_refresh_cb, 500, NULL);
    orders_refresh_cb(NULL);
}

/* ---------------- wishes ---------------- */

static lv_obj_t *wish_kind_ta, *wish_qty_ta, *wish_needed_ta;
static lv_obj_t *wish_status_lbl, *wish_list_lbl;
static bool wishes_seen_valid;
static uint64_t wishes_seen_events;

static const char *wish_status_text(const char *s)
{
    char key[64];
    (void)SDL_snprintf(key, sizeof(key), "status.%s", s);
    const char *t = T(key);
    return strcmp(t, key) == 0 ? s : t;
}

static void wish_render(void)
{
    char text[1800];
    size_t used = 0;
    hc_arena a;
    hc_view_query q;
    const hc_view_wish *rows = NULL;
    size_t n = 0, total = 0;

    if(wish_list_lbl == NULL) return;
    stock_query_init(&q, 0, 40);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(!net_view_wishes(&q, &a, &rows, &n, &total)) {
        lv_label_set_text(wish_list_lbl, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    if(total == 0) {
        lv_label_set_text(wish_list_lbl, T("wishes.empty"));
        hc_arena_free(&a);
        return;
    }
    text[0] = '\0';
    for(size_t i = 0; i < n; i++) {
        const char *st = wish_status_text(rows[i].status);
        if(rows[i].needed_by[0] != '\0') {
            char by[96];
            const hc_i18n_arg by_arg[] = { { "date", rows[i].needed_by } };
            ui_fmt(by, sizeof(by), "wishes.by", by_arg, 1u);
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "[%s] %s — %lld %s\n", st, rows[i].kind_name,
                    (long long)rows[i].qty, by));
        }
        else {
            used = text_append(sizeof(text), used,
                SDL_snprintf(text + used, sizeof(text) - used,
                    "[%s] %s — %lld\n", st, rows[i].kind_name,
                    (long long)rows[i].qty));
        }
    }
    if(total > n) {
        char more[96];
        ui_fmt_n(more, sizeof(more), "wishes.more", (long long)(total - n));
        (void)text_append(sizeof(text), used,
            SDL_snprintf(text + used, sizeof(text) - used, "%s", more));
    }
    hc_arena_free(&a);
    lv_label_set_text(wish_list_lbl, text);
}

static void wishes_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;

    net_status(&st);
    if(wishes_seen_valid && st.events == wishes_seen_events) return;
    wishes_seen_events = st.events;
    wishes_seen_valid = true;
    wish_render();
}

static void wish_add_clicked_cb(lv_event_t * e)
{
    (void)e;
    char kind_text[128], qty_text[32], needed_text[32], kind_id[64], err[256];

    (void)trim_copy(lv_textarea_get_text(wish_kind_ta), kind_text, sizeof(kind_text));
    (void)trim_copy(lv_textarea_get_text(wish_qty_ta), qty_text, sizeof(qty_text));
    (void)trim_copy(lv_textarea_get_text(wish_needed_ta), needed_text,
        sizeof(needed_text));
    if(kind_text[0] == '\0' || qty_text[0] == '\0') {
        lv_label_set_text(wish_status_lbl, T("wishes.enter_required"));
        return;
    }
    char * end = NULL;
    errno = 0;
    long long qty = strtoll(qty_text, &end, 10);
    if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
        lv_label_set_text(wish_status_lbl, T("wishes.bad_qty"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, kind_text, kind_id, sizeof(kind_id))) {
        lv_label_set_text(wish_status_lbl, T("wishes.kind_not_found"));
        return;
    }
    if(net_record_wish_add(kind_id, qty,
        needed_text[0] != '\0' ? needed_text : NULL, err, sizeof(err))) {
        lv_label_set_text(wish_status_lbl, T("wishes.added"));
        lv_textarea_set_text(wish_kind_ta, "");
        lv_textarea_set_text(wish_qty_ta, "");
        lv_textarea_set_text(wish_needed_ta, "");
        wish_render();
    }
    else {
        char why[384];
        const hc_i18n_arg why_args[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", why_args, 1u);
        lv_label_set_text(wish_status_lbl, why);
    }
}

static void build_wishes(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    wish_kind_ta = add_field(parent, T("wishes.kind"), false, NULL);
    wish_qty_ta = add_field(parent, T("wishes.qty"), true, NULL);
    wish_needed_ta = add_field(parent, T("wishes.needed_by"),
        false, NULL);
    lv_obj_t * add = lv_button_create(parent);
    lv_obj_set_width(add, LV_PCT(100));
    lv_obj_t * add_label = lv_label_create(add);
    lv_label_set_text(add_label, T("wishes.add"));
    lv_obj_center(add_label);
    lv_obj_add_event_cb(add, wish_add_clicked_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(add);
    wish_status_lbl = lv_label_create(parent);
    lv_obj_set_width(wish_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(wish_status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(wish_status_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_label_set_text(wish_status_lbl, T("wishes.enter"));
    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_text(cap, T("wishes.list"));
    lv_obj_set_style_text_color(cap, lv_palette_main(LV_PALETTE_GREY), 0);
    wish_list_lbl = lv_label_create(parent);
    lv_obj_set_width(wish_list_lbl, LV_PCT(100));
    lv_label_set_long_mode(wish_list_lbl, LV_LABEL_LONG_WRAP);
    ui_timer(wishes_refresh_cb, 500, NULL);
    wishes_refresh_cb(NULL);
}

/* ---------------- catalog: suggestions and merge ---------------- */

#define CAT_SUGG_MAX 12U
#define CAT_SUGG_NAME 256U

static lv_obj_t *cat_search_ta, *cat_sugg_msg;
static lv_obj_t *cat_sugg_row[CAT_SUGG_MAX];
static lv_obj_t *cat_sugg_text[CAT_SUGG_MAX];
static char cat_sugg_names[CAT_SUGG_MAX][CAT_SUGG_NAME];
static bool cat_sugg_suppress;
static lv_obj_t *cat_survivor_ta, *cat_merged_ta, *cat_merge_lbl;
static lv_obj_t *cat_kind_name_ta, *cat_kind_unit_ta, *cat_kind_track_dd,
    *cat_kind_lbl;
static lv_obj_t *cat_loc_code_ta, *cat_loc_name_ta, *cat_loc_parent_ta,
    *cat_loc_type_dd, *cat_loc_env_dd, *cat_loc_inbox_dd, *cat_loc_lbl;
static lv_obj_t *cat_label_place_ta, *cat_label_name_dd, *cat_label_lbl;

static void catalog_suggest_clear(void)
{
    for(uint32_t i = 0; i < CAT_SUGG_MAX; i++) {
        if(cat_sugg_row[i] != NULL) lv_obj_set_hidden(cat_sugg_row[i], true);
        cat_sugg_names[i][0] = '\0';
    }
}

static void catalog_suggest_pick(lv_event_t * e)
{
    const uintptr_t i = (uintptr_t)(void *)lv_event_get_user_data(e);
    if(i >= CAT_SUGG_MAX || cat_sugg_names[i][0] == '\0') return;
    cat_sugg_suppress = true;
    lv_textarea_set_text(cat_search_ta, cat_sugg_names[i]);
    cat_sugg_suppress = false;
    catalog_suggest_clear();
    if(cat_sugg_msg != NULL) lv_obj_set_hidden(cat_sugg_msg, true);
}

static void catalog_suggest_refresh(void)
{
    if(cat_sugg_msg == NULL || cat_sugg_suppress) return;
    catalog_suggest_clear();
    char text[128];
    (void)trim_copy(lv_textarea_get_text(cat_search_ta), text, sizeof(text));
    if(text[0] == '\0') {
        lv_obj_set_hidden(cat_sugg_msg, false);
        lv_label_set_text(cat_sugg_msg, T("catalog.search"));
        return;
    }
    hc_arena a;
    hc_view_query q;
    const hc_view_kind_suggestion *rows = NULL;
    size_t n = 0, total = 0;
    stock_query_init(&q, 0, CAT_SUGG_MAX);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    if(!net_view_suggest_kinds(&q, &a, text, &rows, &n, &total) || total == 0) {
        lv_obj_set_hidden(cat_sugg_msg, false);
        lv_label_set_text(cat_sugg_msg, T("catalog.none"));
        hc_arena_free(&a);
        return;
    }
    if(n > CAT_SUGG_MAX) n = CAT_SUGG_MAX;
    for(size_t i = 0; i < n; i++) {
        (void)SDL_snprintf(cat_sugg_names[i], sizeof(cat_sugg_names[i]), "%s",
            rows[i].name != NULL ? rows[i].name : "");
        lv_label_set_text(cat_sugg_text[i], cat_sugg_names[i]);
        lv_obj_set_hidden(cat_sugg_row[i], false);
    }
    hc_arena_free(&a);
    lv_obj_set_hidden(cat_sugg_msg, true);
}

static void catalog_search_cb(lv_event_t * e)
{
    (void)e;
    catalog_suggest_refresh();
}

static void catalog_merge_cb(lv_event_t * e)
{
    (void)e;
    char surv_text[128], merged_text[600], err[256], surv_id[64];
    char merged_ids[64][64];
    const char *ptrs[64];
    size_t n = 0;

    (void)trim_copy(lv_textarea_get_text(cat_survivor_ta), surv_text,
        sizeof(surv_text));
    (void)trim_copy(lv_textarea_get_text(cat_merged_ta), merged_text,
        sizeof(merged_text));
    if(surv_text[0] == '\0' || merged_text[0] == '\0') {
        lv_label_set_text(cat_merge_lbl, T("catalog.merge_enter"));
        return;
    }
    hc_view_query q;
    stock_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, surv_text, surv_id, sizeof(surv_id))) {
        lv_label_set_text(cat_merge_lbl, T("form.status.kind_not_found"));
        return;
    }
    char part[128];
    size_t used = 0;
    for(const char *p = merged_text;; p++) {
        if(*p != ',' && *p != ';' && *p != '\n' && *p != '\0'
            && used + 1u < sizeof(part)) {
            part[used++] = *p;
            continue;
        }
        part[used] = '\0';
        used = 0;
        char trimmed[128], kid[64];
        (void)trim_copy(part, trimmed, sizeof(trimmed));
        if(trimmed[0] != '\0') {
            if(n >= 64u) {
                lv_label_set_text(cat_merge_lbl, T("catalog.merge_too_many"));
                return;
            }
            if(!net_view_find_kind(&q, trimmed, kid, sizeof(kid))) {
                char msg[256];
                const hc_i18n_arg ma[] = { { "name", trimmed } };
                ui_fmt(msg, sizeof(msg), "catalog.merge_not_found", ma, 1u);
                lv_label_set_text(cat_merge_lbl, msg);
                return;
            }
            (void)SDL_snprintf(merged_ids[n], sizeof(merged_ids[n]), "%s", kid);
            ptrs[n] = merged_ids[n];
            n++;
        }
        if(*p == '\0') break;
    }
    if(n == 0) {
        lv_label_set_text(cat_merge_lbl, T("catalog.merge_enter"));
        return;
    }
    if(net_record_kind_merge(surv_id, ptrs, n, err, sizeof(err))) {
        lv_label_set_text(cat_merge_lbl, T("catalog.merged_done"));
        lv_textarea_set_text(cat_merged_ta, "");
        catalog_suggest_refresh();
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(cat_merge_lbl, why);
    }
}

static void catalog_kind_add_cb(lv_event_t * e)
{
    (void)e;
    static const char *const track[] = { "bulk", "lot", "unit", "lot+unit" };
    char name[128], unit[16], id[64], err[256];
    uint32_t sel = lv_dropdown_get_selected(cat_kind_track_dd);

    (void)trim_copy(lv_textarea_get_text(cat_kind_name_ta), name, sizeof(name));
    (void)trim_copy(lv_textarea_get_text(cat_kind_unit_ta), unit, sizeof(unit));
    if(name[0] == '\0' || unit[0] == '\0') {
        lv_label_set_text(cat_kind_lbl, T("form.err.fill"));
        return;
    }
    if(sel > 3u) sel = 0;
    if(net_record_kind_add(unit, track[sel], name, ui_locale, id, sizeof(id),
        err, sizeof(err))) {
        char msg[160];
        const hc_i18n_arg a[] = { { "id", id } };
        ui_fmt(msg, sizeof(msg), "catalog.kind_added", a, 1u);
        lv_label_set_text(cat_kind_lbl, msg);
        lv_textarea_set_text(cat_kind_name_ta, "");
        catalog_suggest_refresh();
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(cat_kind_lbl, why);
    }
}

static void catalog_location_add_cb(lv_event_t * e)
{
    (void)e;
    static const char *const types[] = {
        "site", "building", "room", "furniture", "container", "vehicle",
        "equipment"
    };
    static const char *const envs[] = {
        "heated", "ambient", "cold", "freezer", "outdoor"
    };
    char code[32], name[128], parent[128], id[64], err[256];
    uint32_t tsel = lv_dropdown_get_selected(cat_loc_type_dd);
    uint32_t esel = lv_dropdown_get_selected(cat_loc_env_dd);
    uint32_t isel = lv_dropdown_get_selected(cat_loc_inbox_dd);

    (void)trim_copy(lv_textarea_get_text(cat_loc_code_ta), code, sizeof(code));
    (void)trim_copy(lv_textarea_get_text(cat_loc_name_ta), name, sizeof(name));
    (void)trim_copy(lv_textarea_get_text(cat_loc_parent_ta), parent,
        sizeof(parent));
    if(code[0] == '\0') {
        lv_label_set_text(cat_loc_lbl, T("form.err.fill"));
        return;
    }
    if(tsel > 6u) tsel = 0;
    if(esel > 4u) esel = 0;
    if(net_record_location_add(parent[0] != '\0' ? parent : NULL, code,
        types[tsel], envs[esel], isel == 1u,
        name[0] != '\0' ? name : NULL, ui_locale, id, sizeof(id), err,
        sizeof(err))) {
        char msg[160];
        const hc_i18n_arg a[] = { { "id", id } };
        ui_fmt(msg, sizeof(msg), "catalog.location_added", a, 1u);
        lv_label_set_text(cat_loc_lbl, msg);
        lv_textarea_set_text(cat_loc_code_ta, "");
        lv_textarea_set_text(cat_loc_name_ta, "");
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(cat_loc_lbl, why);
    }
}

static void catalog_label_cb(lv_event_t * e)
{
    (void)e;
    char place[128], path[640], err[256];

    (void)trim_copy(lv_textarea_get_text(cat_label_place_ta), place,
        sizeof(place));
    if(place[0] == '\0') {
        lv_label_set_text(cat_label_lbl, T("catalog.label_not_found"));
        return;
    }
    if(net_render_label(place, lv_dropdown_get_selected(cat_label_name_dd) == 1u,
        path, sizeof(path), err, sizeof(err))) {
        char msg[800];
        const hc_i18n_arg a[] = { { "path", path } };
        ui_fmt(msg, sizeof(msg), "catalog.label_done", a, 1u);
        lv_label_set_text(cat_label_lbl, msg);
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "form.not_recorded", wa, 1u);
        lv_label_set_text(cat_label_lbl, why);
    }
}

static lv_obj_t * catalog_section(lv_obj_t * parent, const char *key)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, T(key));
    lv_obj_set_style_text_color(l, lv_palette_main(LV_PALETTE_TEAL), 0);
    return l;
}

static lv_obj_t * catalog_button(lv_obj_t * parent, const char *key,
    lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, T(key));
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(b);
    return b;
}

static lv_obj_t * catalog_label(lv_obj_t * parent)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(l, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_label_set_text(l, "");
    return l;
}

static void build_catalog(lv_obj_t * parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_style_pad_row(parent, bridge_dp(6), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t *scap = lv_label_create(parent);
    lv_label_set_text(scap, T("catalog.search"));
    lv_obj_set_style_text_color(scap, lv_palette_main(LV_PALETTE_TEAL), 0);
    cat_search_ta = add_field(parent, T("form.label.kind"), false, NULL);
    lv_obj_add_event_cb(cat_search_ta, catalog_search_cb,
        LV_EVENT_VALUE_CHANGED, NULL);
    cat_sugg_msg = lv_label_create(parent);
    lv_obj_set_width(cat_sugg_msg, LV_PCT(100));
    lv_label_set_long_mode(cat_sugg_msg, LV_LABEL_LONG_WRAP);
    lv_label_set_text(cat_sugg_msg, T("catalog.search"));

    lv_obj_t *sugg_box = lv_obj_create(parent);
    lv_obj_set_width(sugg_box, LV_PCT(100));
    lv_obj_set_height(sugg_box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sugg_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(sugg_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sugg_box, 0, 0);
    lv_obj_set_style_pad_all(sugg_box, 0, 0);
    lv_obj_set_style_pad_row(sugg_box, bridge_dp(4), 0);
    for(uint32_t i = 0; i < CAT_SUGG_MAX; i++) {
        lv_obj_t *row = lv_button_create(sugg_box);
        lv_obj_set_size(row, LV_PCT(100), bridge_dp(40));
        lv_obj_t *lbl = lv_label_create(row);
        lv_obj_set_width(lbl, LV_PCT(92));
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_event_cb(row, catalog_suggest_pick, LV_EVENT_CLICKED,
            (void *)(uintptr_t)i);
        lv_obj_set_hidden(row, true);
        cat_sugg_row[i] = row;
        cat_sugg_text[i] = lbl;
        cat_sugg_names[i][0] = '\0';
    }

    lv_obj_t *mcap = lv_label_create(parent);
    lv_label_set_text(mcap, T("catalog.merge_title"));
    lv_obj_set_style_text_color(mcap, lv_palette_main(LV_PALETTE_TEAL), 0);
    cat_survivor_ta = add_field(parent, T("catalog.survivor"), false, NULL);
    cat_merged_ta = add_field(parent, T("catalog.merged"), false, NULL);
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_width(btn, LV_PCT(100));
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, T("catalog.merge"));
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, catalog_merge_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(btn);
    cat_merge_lbl = catalog_label(parent);
    lv_label_set_text(cat_merge_lbl, T("catalog.merge_title"));

    (void)catalog_section(parent, "catalog.new_kind");
    cat_kind_name_ta = add_field(parent, T("catalog.kind_name"), false, NULL);
    cat_kind_unit_ta = add_field(parent, T("catalog.base_unit"), false, NULL);
    lv_obj_t *ttl = lv_label_create(parent);
    lv_label_set_text(ttl, T("catalog.tracking"));
    cat_kind_track_dd = add_dropdown(parent, T("catalog.tracking_bulk"));
    {
        static const char *const tk[] = {
            "catalog.tracking_bulk", "catalog.tracking_lot",
            "catalog.tracking_unit", "catalog.tracking_both"
        };
        dropdown_set_keys(cat_kind_track_dd, tk, 4u);
    }
    (void)catalog_button(parent, "catalog.add", catalog_kind_add_cb);
    cat_kind_lbl = catalog_label(parent);

    (void)catalog_section(parent, "catalog.new_location");
    cat_loc_code_ta = add_field(parent, T("catalog.code"), false, NULL);
    cat_loc_name_ta = add_field(parent, T("catalog.name"), false, NULL);
    cat_loc_parent_ta = add_field(parent, T("catalog.parent"), false, NULL);
    lv_obj_t *tyl = lv_label_create(parent);
    lv_label_set_text(tyl, T("catalog.type"));
    cat_loc_type_dd = add_dropdown(parent, "site\nbuilding\nroom\nfurniture\ncontainer\nvehicle\nequipment");
    lv_obj_t *enl = lv_label_create(parent);
    lv_label_set_text(enl, T("catalog.env"));
    cat_loc_env_dd = add_dropdown(parent, "heated\nambient\ncold\nfreezer\noutdoor");
    lv_obj_t *inl = lv_label_create(parent);
    lv_label_set_text(inl, T("catalog.inbox"));
    cat_loc_inbox_dd = add_dropdown(parent, T("catalog.no"));
    {
        static const char *const yn[] = { "catalog.no", "catalog.yes" };
        dropdown_set_keys(cat_loc_inbox_dd, yn, 2u);
    }
    (void)catalog_button(parent, "catalog.add", catalog_location_add_cb);
    cat_loc_lbl = catalog_label(parent);

    (void)catalog_section(parent, "catalog.label_title");
    cat_label_place_ta = add_field(parent, T("catalog.label_location"), false,
        NULL);
    lv_obj_t *lpl = lv_label_create(parent);
    lv_label_set_text(lpl, T("catalog.label_include_name"));
    cat_label_name_dd = add_dropdown(parent, T("catalog.no"));
    {
        static const char *const yn[] = { "catalog.no", "catalog.yes" };
        dropdown_set_keys(cat_label_name_dd, yn, 2u);
    }
    (void)catalog_button(parent, "catalog.label_make", catalog_label_cb);
    cat_label_lbl = catalog_label(parent);
}

/* ---------------- sync (spike 2, 12 §13.2) ----------------
 *
 * The fourth tab shows what the net thread does and gives it commands:
 * an announcement, a knock, a search, and the spike's own events. The
 * numbers come from a snapshot the net thread keeps; the log is the tail
 * of the ring platform.c fills. */

#define SYNC_LOG_CAP 3072u

static lv_obj_t *sync_status, *sync_peers, *sync_log;
static lv_obj_t *aggr_btn, *aggr_lbl, *aggr_warn;
static lv_obj_t *clock_warn_lbl, *clock_row, *clock_repair_btn;
static lv_obj_t *backup_file_ta, *backup_pass_ta, *backup_status_lbl;
static lv_obj_t *backup_schedule_btn, *backup_schedule_lbl;
static lv_obj_t *conflict_lbl, *conflict_status_lbl;
static char conflict_first_id[64];
static uint64_t conflict_seen_events;
static bool conflict_seen_valid;
#define AGGR_TEXT T("sync.aggressive")
#define AGGR_CONFIRM T("sync.aggressive_confirm")

static bool clock_warning_text(const hc_net_status *st, char *out, size_t cap)
{
    size_t used = 0;
    if(cap == 0) return false;
    out[0] = '\0';
    if(st->clock_skew) {
        const bool local = st->clock_skew_ms < 0;
        const int64_t mag = local ? -st->clock_skew_ms : st->clock_skew_ms;
        const long long mins = (long long)((mag + 59999) / 60000);
        char line[160], num[32];
        (void)SDL_snprintf(num, sizeof(num), "%lld", mins);
        const hc_i18n_arg ca[] = { { "n", num } };
        ui_fmt(line, sizeof(line), local ? "sync.clock_local" : "sync.clock_peer",
            ca, 1u);
        used = text_append(cap, used, SDL_snprintf(out, cap, "%s\n", line));
    }
    if(st->future_events > 0 && used < cap - 1u) {
        char line[200], num[32];
        (void)SDL_snprintf(num, sizeof(num), "%zu", st->future_events);
        const hc_i18n_arg fa[] = { { "n", num } };
        ui_fmt(line, sizeof(line), "sync.future_events", fa, 1u);
        used = text_append(cap, used, SDL_snprintf(out + used, cap - used,
            "%s\n", line));
    }
    return used > 0;
}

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
        case 'T':    net_open_time_settings(); break;
        case 'R':    net_clock_repair(); break;
        default:     break;
    }
}

static bool aggr_armed;
static void aggressive_cb(lv_event_t * e)
{
    (void)e;
    if(!aggr_armed) {
        aggr_armed = true;
        lv_label_set_text(aggr_lbl, AGGR_CONFIRM);
        if(aggr_warn != NULL) lv_obj_set_hidden(aggr_warn, false);
        return;
    }
    aggr_armed = false;
    lv_label_set_text(aggr_lbl, AGGR_TEXT);
    if(aggr_warn != NULL) lv_obj_set_hidden(aggr_warn, true);
    net_search_aggressive();
}

static lv_obj_t *sync_button(lv_obj_t * parent, const char * text, uintptr_t cmd)
{
    lv_obj_t * b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(31), bridge_dp(52)); /* the row is shared equally, whatever the text */
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, sync_command_cb, LV_EVENT_CLICKED, (void *)cmd);
    bridge_group_add(b);
    return b;
}

static lv_obj_t * sync_textarea(lv_obj_t * parent, const char * initial,
    uint32_t max)
{
    lv_obj_t * ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_width(ta, LV_PCT(100));
    if(initial != NULL) lv_textarea_set_text(ta, initial);
    if(max > 0) lv_textarea_set_max_length(ta, max);
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static void backup_clicked_cb(lv_event_t * e)
{
    const uintptr_t which = (uintptr_t)(void *)lv_event_get_user_data(e);
    char file[200], pass[64];

    (void)trim_copy(lv_textarea_get_text(backup_file_ta), file, sizeof(file));
    (void)trim_copy(lv_textarea_get_text(backup_pass_ta), pass, sizeof(pass));
    if(file[0] == '\0') {
        lv_label_set_text(backup_status_lbl, T("sync.enter_file"));
        return;
    }
    if(pass[0] == '\0') {
        lv_label_set_text(backup_status_lbl, T("sync.enter_pass"));
        return;
    }
    if(which == 0) {
        net_bundle_export_share(file, pass);
    }
    else {
        net_bundle_import(file, pass);
    }
    lv_textarea_set_text(backup_pass_ta, "");
    lv_label_set_text(backup_status_lbl, which == 0
        ? T("sync.export_requested") : T("sync.import_requested"));
}

static void backup_schedule_refresh(void)
{
    if(backup_schedule_lbl == NULL) return;
    lv_label_set_text(backup_schedule_lbl,
        T(net_backup_schedule_enabled() ? "sync.schedule_on" : "sync.schedule_off"));
}

static void backup_schedule_cb(lv_event_t * e)
{
    (void)e;
    if(net_backup_schedule_enabled()) {
        if(net_backup_schedule_set(false, NULL)) {
            backup_schedule_refresh();
            lv_label_set_text(backup_status_lbl, T("sync.schedule_stopped"));
        }
        else {
            lv_label_set_text(backup_status_lbl, T("sync.schedule_unavailable"));
        }
        return;
    }
    char pass[64];
    (void)trim_copy(lv_textarea_get_text(backup_pass_ta), pass, sizeof(pass));
    if(pass[0] == '\0') {
        lv_label_set_text(backup_status_lbl, T("sync.enter_pass"));
        return;
    }
    if(net_backup_schedule_set(true, pass)) {
        lv_textarea_set_text(backup_pass_ta, "");
        backup_schedule_refresh();
        lv_label_set_text(backup_status_lbl, T("sync.schedule_started"));
    }
    else {
        lv_label_set_text(backup_status_lbl, T("sync.schedule_unavailable"));
    }
}

static lv_obj_t * backup_button(lv_obj_t * parent, const char * text,
    uintptr_t which)
{
    lv_obj_t * b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(48), bridge_dp(48));
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, backup_clicked_cb, LV_EVENT_CLICKED, (void *)which);
    bridge_group_add(b);
    return b;
}

static lv_obj_t * sync_row(lv_obj_t * parent)
{
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, bridge_dp(6), 0);
    return row;
}

static void sync_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    char text[1400];
    char addr_cap[96], num[32];
    (void)SDL_snprintf(num, sizeof(num), "%u", (unsigned)st.n_addr);
    const hc_i18n_arg aa[] = { { "n", num } };
    ui_fmt(addr_cap, sizeof(addr_cap), "sync.address_count", aa, 1u);
    size_t used = (size_t)SDL_snprintf(text, sizeof(text),
        "%s  %.12s…\n"
        "%s  %s\n"
        "%s  %s%s\n"
        "%s  %s\n"
        "%s (%u)\n",
        T("sync.device"), st.dev, T("sync.key"), st.key_fp,
        T("sync.listener"), st.running ? "up" : T("sync.down"),
        st.foreground ? T("sync.in_front") : "",
        T("sync.battery"),
        st.battery_exempt ? T("sync.battery_exempt") : T("sync.battery_not_exempt"),
        T("sync.addresses"), (unsigned)st.n_addr);
    for(size_t i = 0; i < st.n_addr && i < HC_NET_MAX_ADDR && used < sizeof(text); i++) {
        int n = SDL_snprintf(text + used, sizeof(text) - used, "%s\n", st.addr[i]);
        if(n < 0) break;
        used += (size_t)n;
        if(used > sizeof(text)) used = sizeof(text);
    }
    if(used < sizeof(text)) {
        char search_asked[96], asked_num[32];
        (void)SDL_snprintf(asked_num, sizeof(asked_num), "%u", st.search_asked);
        const hc_i18n_arg sa[] = { { "n", asked_num } };
        ui_fmt(search_asked, sizeof(search_asked), "sync.asked", sa, 1u);
        used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
            "%s  %u %s, %u %s\n"
            "%s  %u %s, %u %s\n"
            "Last  %s, in %u out %u, %u ms\n"
            "Knocks %u sent, %u received; announces %u; answers %u; bad %u\n"
            "Received by group %u, broadcast %u, unicast %u\n"
            "%s %s (%s)",
            T("sync.events"), (unsigned)st.events, T("sync.total"),
            (unsigned)st.own_events, T("sync.own"),
            T("sync.sessions"), st.syncs, T("sync.ok"), st.sessions_failed,
            T("sync.failed"), st.last_peer, st.last_in, st.last_out, st.last_ms,
            st.knocks_sent, st.knocks_rcvd, st.announces_sent, st.answers_rcvd,
            st.datagrams_bad, st.rx_mcast, st.rx_bcast, st.rx_ucast,
            T("sync.search"), st.searching ? T("sync.on") : T("sync.off"),
            search_asked);
    }
    lv_label_set_text(sync_status, text);
    lv_label_set_text(sync_peers, st.peers_text);
    char warn[512];
    const bool warn_on = clock_warning_text(&st, warn, sizeof(warn));
    if(clock_warn_lbl != NULL) {
        lv_label_set_text(clock_warn_lbl, warn);
        lv_obj_set_hidden(clock_warn_lbl, !warn_on);
    }
    if(clock_row != NULL) lv_obj_set_hidden(clock_row, !warn_on);
    if(clock_repair_btn != NULL) lv_obj_set_hidden(clock_repair_btn, st.future_events == 0);
    if(aggr_btn != NULL) {
        lv_obj_set_hidden(aggr_btn, !st.peer_missing);
        if(!st.peer_missing && aggr_armed) {
            aggr_armed = false;
            lv_label_set_text(aggr_lbl, AGGR_TEXT);
            if(aggr_warn != NULL) lv_obj_set_hidden(aggr_warn, true);
        }
        if(aggr_warn != NULL && !aggr_armed) lv_obj_set_hidden(aggr_warn, true);
    }
    char log[SYNC_LOG_CAP];
    plat_log_text(log, sizeof(log));
    lv_label_set_text(sync_log, log);
}

static void conflict_refresh(void)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_conflict *rows = NULL;
    size_t n = 0, total = 0;
    char text[1200];
    size_t used = 0;

    if(conflict_lbl == NULL) return;
    conflict_first_id[0] = '\0';
    memset(&q, 0, sizeof(q));
    q.limit = 16u;
    (void)hc_arena_init(&a, 16u * 1024u, 128u * 1024u);
    if(!net_view_conflicts(&q, &a, &rows, &n, &total)) {
        lv_label_set_text(conflict_lbl, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    if(total == 0) {
        lv_label_set_text(conflict_lbl, T("sync.no_conflicts"));
        hc_arena_free(&a);
        return;
    }
    (void)SDL_snprintf(conflict_first_id, sizeof(conflict_first_id), "%s",
        rows[0].id);
    char count_text[96];
    ui_fmt_n(count_text, sizeof(count_text), "sync.conflict_count", (long long)total);
    used = (size_t)SDL_snprintf(text, sizeof(text), "%s\n", count_text);
    for(size_t i = 0; i < n && used < sizeof(text); i++) {
        char line[256];
        const hc_i18n_arg ca[] = {
            { "kind", rows[i].kind }, { "id", rows[i].id },
            { "state", rows[i].state }
        };
        ui_fmt(line, sizeof(line), "sync.conflict_line", ca, 3u);
        used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
            "%s — %.120s\n", line, rows[i].detail);
    }
    hc_arena_free(&a);
    lv_label_set_text(conflict_lbl, text);
}

static void conflict_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(conflict_seen_valid && st.events == conflict_seen_events) return;
    conflict_seen_events = st.events;
    conflict_seen_valid = true;
    conflict_refresh();
}

static void conflict_choice_cb(lv_event_t * e)
{
    const char *choice = (const char *)lv_event_get_user_data(e);
    char err[256];

    if(conflict_first_id[0] == '\0' || choice == NULL) return;
    if(net_record_conflict_resolve(conflict_first_id, choice, NULL, err,
        sizeof(err))) {
        lv_label_set_text(conflict_status_lbl, T("sync.conflict_done"));
        conflict_seen_valid = false;
        conflict_refresh();
    }
    else {
        char why[384];
        const hc_i18n_arg wa[] = { { "why", err } };
        ui_fmt(why, sizeof(why), "sync.conflict_failed", wa, 1u);
        lv_label_set_text(conflict_status_lbl, why);
    }
}

static void build_sync(lv_obj_t * parent)
{
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, bridge_dp(8), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    sync_status = lv_label_create(parent);
    lv_label_set_long_mode(sync_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_status, LV_PCT(100));
    lv_obj_set_style_text_color(sync_status, lv_palette_main(LV_PALETTE_GREY), 0);

    lv_obj_t * ccap = lv_label_create(parent);
    lv_label_set_text(ccap, T("sync.conflicts"));
    lv_obj_set_style_text_color(ccap, lv_palette_main(LV_PALETTE_GREY), 0);
    conflict_lbl = lv_label_create(parent);
    lv_obj_set_width(conflict_lbl, LV_PCT(100));
    lv_label_set_long_mode(conflict_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_t * crow = sync_row(parent);
    (void)sync_button(crow, T("conflict.choice.recount"), 0);
    (void)sync_button(crow, T("conflict.choice.keep"), 0);
    (void)sync_button(crow, T("conflict.choice.wait"), 0);
    lv_obj_t * cb = lv_obj_get_child(crow, 0);
    lv_obj_add_event_cb(cb, conflict_choice_cb, LV_EVENT_CLICKED,
        (void *)"recount");
    cb = lv_obj_get_child(crow, 1);
    lv_obj_add_event_cb(cb, conflict_choice_cb, LV_EVENT_CLICKED, (void *)"keep");
    cb = lv_obj_get_child(crow, 2);
    lv_obj_add_event_cb(cb, conflict_choice_cb, LV_EVENT_CLICKED, (void *)"wait");
    conflict_status_lbl = lv_label_create(parent);
    lv_obj_set_width(conflict_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(conflict_status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(conflict_status_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_label_set_text(conflict_status_lbl, "");
    conflict_first_id[0] = '\0';
    conflict_seen_valid = false;
    ui_timer(conflict_refresh_cb, 700, NULL);

    clock_warn_lbl = lv_label_create(parent);
    lv_obj_set_width(clock_warn_lbl, LV_PCT(100));
    lv_label_set_long_mode(clock_warn_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(clock_warn_lbl, lv_palette_main(LV_PALETTE_ORANGE), 0);
    lv_obj_set_hidden(clock_warn_lbl, true);

    clock_row = lv_obj_create(parent);
    lv_obj_set_size(clock_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(clock_row, 0, 0);
    lv_obj_set_style_bg_opa(clock_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(clock_row, 0, 0);
    lv_obj_set_flex_flow(clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(clock_row, bridge_dp(6), 0);
    lv_obj_t *clock_set_btn = sync_button(clock_row, T("sync.time_settings"), 'T');
    clock_repair_btn = sync_button(clock_row, T("sync.repair"), 'R');
    lv_obj_set_width(clock_set_btn, LV_PCT(48));
    lv_obj_set_width(clock_repair_btn, LV_PCT(48));
    lv_obj_set_hidden(clock_row, true);

    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, bridge_dp(6), 0);
    (void)sync_button(row, T("sync.announce"), 'a');
    (void)sync_button(row, T("sync.knock"), 'k');
    (void)sync_button(row, T("sync.search"), 's');

    lv_obj_t * row2 = lv_obj_create(parent);
    lv_obj_set_size(row2, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(row2, 0, 0);
    lv_obj_set_style_bg_opa(row2, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(row2, 0, 0);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row2, bridge_dp(6), 0);
    (void)sync_button(row2, T("sync.more_events"), '1');
    (void)sync_button(row2, T("sync.more_events_big"), '5');
    aggr_btn = lv_button_create(row2);
    lv_obj_set_size(aggr_btn, LV_PCT(31), bridge_dp(52));
    aggr_lbl = lv_label_create(aggr_btn);
    lv_label_set_text(aggr_lbl, AGGR_TEXT);
    lv_obj_center(aggr_lbl);
    lv_obj_add_event_cb(aggr_btn, aggressive_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(aggr_btn);
    lv_obj_set_hidden(aggr_btn, true);
    aggr_warn = lv_label_create(parent);
    lv_label_set_text(aggr_warn, T("sync.aggressive_warn"));
    lv_obj_set_width(aggr_warn, LV_PCT(100));
    lv_label_set_long_mode(aggr_warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_hidden(aggr_warn, true);

    lv_obj_t * bcap = lv_label_create(parent);
    lv_label_set_text(bcap, T("sync.backup"));
    lv_obj_set_style_text_color(bcap, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_t * bf_cap = lv_label_create(parent);
    lv_label_set_text(bf_cap, T("sync.file"));
    char today[11], default_file[64];
    plat_today(today);
    (void)SDL_snprintf(default_file, sizeof(default_file), "backup-%s.hcb", today);
    backup_file_ta = sync_textarea(parent, default_file, 199);
    lv_obj_t * bp_cap = lv_label_create(parent);
    lv_label_set_text(bp_cap, T("sync.passphrase"));
    backup_pass_ta = sync_textarea(parent, NULL, 63);
    lv_textarea_set_password_mode(backup_pass_ta, true);
    lv_obj_t * brow = sync_row(parent);
    (void)backup_button(brow, T("sync.export"), 0);
    (void)backup_button(brow, T("sync.import"), 1);
    backup_schedule_btn = lv_button_create(parent);
    lv_obj_set_size(backup_schedule_btn, LV_PCT(100), bridge_dp(48));
    backup_schedule_lbl = lv_label_create(backup_schedule_btn);
    lv_obj_center(backup_schedule_lbl);
    lv_obj_add_event_cb(backup_schedule_btn, backup_schedule_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(backup_schedule_btn);
    backup_schedule_refresh();
    backup_status_lbl = lv_label_create(parent);
    lv_obj_set_width(backup_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(backup_status_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(backup_status_lbl, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_label_set_text(backup_status_lbl, T("sync.backup_note"));

    lv_obj_t * cap = lv_label_create(parent);
    lv_label_set_text(cap, T("sync.peers"));
    lv_obj_set_style_text_color(cap, lv_palette_main(LV_PALETTE_GREY), 0);
    sync_peers = lv_label_create(parent);
    lv_label_set_long_mode(sync_peers, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_peers, LV_PCT(100));

    lv_obj_t * cap2 = lv_label_create(parent);
    lv_label_set_text(cap2, T("sync.log"));
    lv_obj_set_style_text_color(cap2, lv_palette_main(LV_PALETTE_GREY), 0);
    sync_log = lv_label_create(parent);
    lv_label_set_long_mode(sync_log, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sync_log, LV_PCT(100));

    ui_timer(sync_refresh_cb, 1000, NULL);
    sync_refresh_cb(NULL);
}

/* ---------------- pairing (12 §7.6) ---------------- */

static lv_obj_t *pair_status_lbl, *pair_addr_lbl, *pair_clock_lbl;
static lv_obj_t *pair_offer_lbl, *pair_safety_lbl;
static lv_obj_t *pair_ip_ta, *pair_code_ta, *pair_match_btn, *pair_reject_btn;
static bool pair_answered;

static void pair_set_status(const char *text)
{
    if(pair_status_lbl != NULL) lv_label_set_text(pair_status_lbl, text);
}

static void pair_offer_cb(lv_event_t * e)
{
    (void)e;
    char code[HC_PAIR_CODE_DIGITS + 1u];
    if(net_pair_offer(code)) {
        char text[96];
        const hc_i18n_arg ca[] = { { "code", code } };
        ui_fmt(text, sizeof(text), "pair.code", ca, 1u);
        lv_label_set_text(pair_offer_lbl, text);
        pair_answered = false;
        pair_set_status(T("pair.offer_open"));
    }
    else {
        pair_set_status(T("pair.offer_failed"));
    }
}

static void pair_cancel_cb(lv_event_t * e)
{
    (void)e;
    net_pair_cancel();
    pair_answered = false;
    lv_label_set_text(pair_offer_lbl, T("pair.code_none"));
    lv_label_set_text(pair_safety_lbl, T("pair.safety_none"));
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);
    pair_set_status(T("pair.cancelled"));
}

static void pair_request_cb(lv_event_t * e)
{
    (void)e;
    const char *ip = lv_textarea_get_text(pair_ip_ta);
    const char *code = lv_textarea_get_text(pair_code_ta);
    struct in_addr addr;
    if(inet_pton(AF_INET, ip, &addr) != 1) {
        pair_set_status(T("pair.bad_ip"));
        return;
    }
    if(SDL_strlen(code) != HC_PAIR_CODE_DIGITS) {
        pair_set_status(T("pair.bad_code"));
        return;
    }
    net_pair_request(ntohl(addr.s_addr), code);
    pair_answered = false;
    lv_label_set_text(pair_safety_lbl, T("pair.safety_none"));
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);
    pair_set_status(T("pair.request_sent"));
}

static void pair_answer_cb(lv_event_t * e)
{
    const bool match = ((uintptr_t)(void *)lv_event_get_user_data(e)) != 0;
    pair_answered = true;
    net_pair_answer(match);
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);
    pair_set_status(match ? T("pair.matched_await") : T("pair.rejected"));
}

static void pair_refresh_cb(lv_timer_t * t)
{
    (void)t;
    hc_net_status st;
    char addrs[320];
    size_t used;

    net_status(&st);
    used = (size_t)SDL_snprintf(addrs, sizeof(addrs), "%s", T("pair.address"));
    for(size_t i = 0; i < st.n_addr && i < HC_NET_MAX_ADDR && used < sizeof(addrs); i++) {
        int n = SDL_snprintf(addrs + used, sizeof(addrs) - used, " %s", st.addr[i]);
        if(n < 0) break;
        used += (size_t)n;
        if(used > sizeof(addrs)) used = sizeof(addrs);
    }
    if(st.n_addr == 0 && used < sizeof(addrs)) {
        (void)SDL_snprintf(addrs + used, sizeof(addrs) - used, " —");
    }
    if(pair_addr_lbl != NULL) lv_label_set_text(pair_addr_lbl, addrs);
    char warn[512];
    const bool warn_on = clock_warning_text(&st, warn, sizeof(warn));
    if(pair_clock_lbl != NULL) {
        lv_label_set_text(pair_clock_lbl, warn);
        lv_obj_set_hidden(pair_clock_lbl, !warn_on);
    }

    char safety[HC_SAFETY_TEXT + 1u];
    if(net_pair_safety(safety)) {
        char text[128];
        const hc_i18n_arg sa[] = { { "safety", safety } };
        ui_fmt(text, sizeof(text), "pair.safety", sa, 1u);
        lv_label_set_text(pair_safety_lbl, text);
        lv_obj_set_hidden(pair_match_btn, pair_answered);
        lv_obj_set_hidden(pair_reject_btn, pair_answered);
    }
    else {
        lv_label_set_text(pair_safety_lbl, T("pair.safety_none"));
        lv_obj_set_hidden(pair_match_btn, true);
        lv_obj_set_hidden(pair_reject_btn, true);
    }
}

static lv_obj_t * pair_textarea(lv_obj_t * parent, const char *accepted, uint32_t max)
{
    lv_obj_t * ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_width(ta, LV_PCT(100));
    if(accepted != NULL) lv_textarea_set_accepted_chars(ta, accepted);
    if(max > 0) lv_textarea_set_max_length(ta, max);
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static lv_obj_t * pair_button(lv_obj_t * parent, const char * text,
    lv_event_cb_t cb, void *user)
{
    lv_obj_t * b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(48), bridge_dp(48));
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    bridge_group_add(b);
    return b;
}

static void build_pairing(lv_obj_t * parent)
{
    lv_obj_set_style_pad_all(parent, bridge_dp(8), 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, bridge_dp(8), 0);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_AUTO);

    pair_status_lbl = lv_label_create(parent);
    lv_obj_set_width(pair_status_lbl, LV_PCT(100));
    lv_label_set_long_mode(pair_status_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(pair_status_lbl, T("pair.title"));

    pair_addr_lbl = lv_label_create(parent);
    lv_obj_set_width(pair_addr_lbl, LV_PCT(100));
    lv_label_set_long_mode(pair_addr_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(pair_addr_lbl, T("pair.address"));

    pair_clock_lbl = lv_label_create(parent);
    lv_obj_set_width(pair_clock_lbl, LV_PCT(100));
    lv_label_set_long_mode(pair_clock_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(pair_clock_lbl, lv_palette_main(LV_PALETTE_ORANGE), 0);
    lv_obj_set_hidden(pair_clock_lbl, true);

    lv_obj_t * offer_cap = lv_label_create(parent);
    lv_label_set_text(offer_cap, T("pair.on_this"));
    lv_obj_set_style_text_color(offer_cap, lv_palette_main(LV_PALETTE_GREY), 0);
    pair_offer_lbl = lv_label_create(parent);
    lv_obj_set_width(pair_offer_lbl, LV_PCT(100));
    lv_label_set_text(pair_offer_lbl, T("pair.code_none"));
    lv_obj_t * offer_row = lv_obj_create(parent);
    lv_obj_set_size(offer_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(offer_row, 0, 0);
    lv_obj_set_style_bg_opa(offer_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(offer_row, 0, 0);
    lv_obj_set_flex_flow(offer_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(offer_row, bridge_dp(6), 0);
    (void)pair_button(offer_row, T("pair.offer"), pair_offer_cb, NULL);
    (void)pair_button(offer_row, T("pair.cancel"), pair_cancel_cb, NULL);

    lv_obj_t * req_cap = lv_label_create(parent);
    lv_label_set_text(req_cap, T("pair.join"));
    lv_obj_set_style_text_color(req_cap, lv_palette_main(LV_PALETTE_GREY), 0);
    pair_ip_ta = pair_textarea(parent, "0123456789.", 15);
    pair_code_ta = pair_textarea(parent, "0123456789", HC_PAIR_CODE_DIGITS);
    (void)pair_button(parent, T("pair.request"), pair_request_cb, NULL);

    lv_obj_t * safety_cap = lv_label_create(parent);
    lv_label_set_text(safety_cap, T("pair.compare"));
    lv_obj_set_style_text_color(safety_cap, lv_palette_main(LV_PALETTE_GREY), 0);
    pair_safety_lbl = lv_label_create(parent);
    lv_obj_set_width(pair_safety_lbl, LV_PCT(100));
    lv_label_set_long_mode(pair_safety_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(pair_safety_lbl, T("pair.safety_none"));
    lv_obj_t * answer_row = lv_obj_create(parent);
    lv_obj_set_size(answer_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(answer_row, 0, 0);
    lv_obj_set_style_bg_opa(answer_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(answer_row, 0, 0);
    lv_obj_set_flex_flow(answer_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(answer_row, bridge_dp(6), 0);
    pair_match_btn = pair_button(answer_row, T("pair.match"), pair_answer_cb,
        (void *)(uintptr_t)1);
    pair_reject_btn = pair_button(answer_row, T("pair.reject"), pair_answer_cb, NULL);
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);

    ui_timer(pair_refresh_cb, 300, NULL);
    pair_refresh_cb(NULL);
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
    lv_obj_scroll_by(list_obj, 0, -bridge_dp(8), LV_ANIM_OFF);
}

static bool ui_loaded;

static void lang_toggle_cb(lv_event_t * e)
{
    (void)e;
    (void)SDL_snprintf(ui_locale, sizeof(ui_locale), "%s",
        strcmp(ui_locale, "ru") == 0 ? "en" : "ru");
    ui_locale_save();
    ui_i18n_apply();
    ui_timers_clear();
    bridge_group_clear();
    hc_arena_free(&stock_arena);
    memset(&stock_arena, 0, sizeof(stock_arena));
    hc_arena_free(&detail_arena);
    memset(&detail_arena, 0, sizeof(detail_arena));
    stock_rows = NULL;
    stock_n = stock_total = stock_start = 0;
    stock_seen_valid = false;
    money_seen_valid = false;
    wishes_seen_valid = false;
    conflict_seen_valid = false;
    conflict_first_id[0] = '\0';
    orders_seen_valid = false;
    detail_id[0] = '\0';
    detail_title[0] = '\0';
    detail_unit[0] = '\0';
    aggr_armed = false;
    pair_answered = false;
    lv_obj_clean(lv_screen_active());
    screens_build();
}

void screens_build(void)
{
    if(!ui_loaded) {
        ui_locale_load();
        ui_loaded = true;
    }
    lv_obj_t * scr = lv_screen_active();
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(scr, bridge_font_body(), 0);
    }

    lv_obj_t * tv = lv_tabview_create(scr);
    lv_obj_set_size(tv, LV_PCT(100), LV_PCT(100));
    tabs_tv = tv;

    uint32_t t0 = (uint32_t)SDL_GetTicks();
    list_obj = build_list(lv_tabview_add_tab(tv, T("tab.stock")));
    SDL_Log("build_list %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_form(lv_tabview_add_tab(tv, T("tab.entry")));
    SDL_Log("build_form %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_basket(lv_tabview_add_tab(tv, T("tab.basket")));
    SDL_Log("build_basket %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_money(lv_tabview_add_tab(tv, T("tab.money")));
    SDL_Log("build_money %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_orders(lv_tabview_add_tab(tv, T("tab.orders")));
    SDL_Log("build_orders %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_wishes(lv_tabview_add_tab(tv, T("tab.wishes")));
    SDL_Log("build_wishes %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_catalog(lv_tabview_add_tab(tv, T("tab.catalog")));
    SDL_Log("build_catalog %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_sync(lv_tabview_add_tab(tv, T("tab.sync")));
    SDL_Log("build_sync %u ms", (uint32_t)SDL_GetTicks() - t0);
    t0 = (uint32_t)SDL_GetTicks();
    build_pairing(lv_tabview_add_tab(tv, T("tab.pairing")));
    SDL_Log("build_pairing %u ms", (uint32_t)SDL_GetTicks() - t0);

    /* nine tabs in 360 dp: a 10 dp font, no button padding and
     * clipping the label to its cell keeps every tab name readable */
    lv_obj_t * tabbar = lv_tabview_get_tab_bar(tv);
    if(tabbar != NULL) {
        lv_obj_set_style_pad_all(tabbar, 0, 0);
        lv_obj_set_style_pad_column(tabbar, 0, 0);
        if(bridge_font_tab() != NULL) {
            lv_obj_set_style_text_font(tabbar, bridge_font_tab(), 0);
        }
        for(int32_t i = 0; i < 9; i++) {
            lv_obj_t * btn = lv_tabview_get_tab_button(tv, i);
            if(btn == NULL) continue;
            lv_obj_set_style_pad_all(btn, 0, 0);
            lv_obj_set_style_pad_hor(btn, bridge_dp(1), 0);
            lv_obj_t * lbl = lv_obj_get_child(btn, 0);
            if(lbl != NULL) {
                lv_obj_set_width(lbl, LV_PCT(100));
                lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
                lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
            }
        }
    }

    /* the Android manifest carries SDL_ENV.HC_AUTOSCROLL=0, which SDL
     * turns into an environment variable whose value is "0": the switch
     * must test the value, not just presence, or every phone starts
     * scrolling its list to the bottom by itself */
    const char *autoscroll = SDL_getenv("HC_AUTOSCROLL");
    if(autoscroll != NULL && autoscroll[0] != '\0'
        && strcmp(autoscroll, "0") != 0) {
        scroll_ticks_left = SCROLL_TICKS;
        ui_timer(scroll_timer_cb, 50, NULL);
    }
    const char *autotabs = SDL_getenv("HC_AUTOTABS");
    if(autotabs != NULL && autotabs[0] != '\0' && strcmp(autotabs, "0") != 0) {
        ui_timer(tabs_timer_cb, 600, NULL);
        SDL_Log("auto tab cycle on");
    }
}

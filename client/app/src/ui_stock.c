/* ui_stock.c — the Stock destination: search-first list, item page and the
 * contextual stock operations (docs/design/ui, D67). */

#include "ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROW_H bridge_dp(70)
#define POOL_ROWS 40U
#define STOCK_WINDOW 64U
#define SEARCH_MAX 12U

typedef struct {
    lv_obj_t *row;
    lv_obj_t *name;
    lv_obj_t *sub;
    lv_obj_t *qty;
    int32_t idx;
} pool_row_t;

static pool_row_t pool[POOL_ROWS];
static lv_obj_t *list_scroll;
static lv_obj_t *stock_spacer;
static lv_obj_t *stock_empty_box;
static lv_obj_t *search_results_box;
static lv_obj_t *search_ta;
static lv_obj_t *stock_count_lbl;
static hc_arena stock_arena;
static const hc_view_kind *stock_rows;
static size_t stock_n, stock_total, stock_start;
static bool stock_loaded;
static lv_timer_t *stock_timer;
static bool stock_seen_valid;
static uint64_t stock_seen_events;

typedef struct {
    char id[64];
    char name[160];
    char unit[24];
} search_click_t;
static search_click_t search_clicks[SEARCH_MAX];
static lv_obj_t * item_qty_lbl;
static lv_obj_t * item_places_lbl;
static lv_obj_t * item_more_btn;
static lv_obj_t * item_more_lbl;
static size_t item_limit = 64;
static bool item_seen_valid;
static uint64_t item_seen_events;

static void search_refresh(void);
static void stock_search_add_cb(lv_event_t *e);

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
    const hc_view_kind *rows = NULL;
    size_t n = 0, total = 0;

    ui_query_init(&q, start, STOCK_WINDOW);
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
    stock_loaded = true;
    return true;
}

static void stock_row_fill(pool_row_t *p, size_t absolute)
{
    const hc_view_kind *k = &stock_rows[absolute - stock_start];
    char qty[96], num[64], sub[192];

    fmt_number(num, sizeof(num), (long long)k->on_hand);
    (void)SDL_snprintf(qty, sizeof(qty), "%s %s", num,
        unit_short(k->base_unit));
    if(k->places == 0) {
        (void)SDL_snprintf(sub, sizeof(sub), "%s", T("stock.no_stock"));
    }
    else if(k->place_name != NULL && k->place_name[0] != '\0') {
        const char *place = k->place_name;
        if(k->places > 1u) {
            char more[40];
            fmt_number(more, sizeof(more), (long long)(k->places - 1u));
            const hc_i18n_arg a[] = {
                { "place", place }, { "n", more }
            };
            ui_fmt(sub, sizeof(sub), "stock.place_more", a, 2u);
        }
        else {
            (void)SDL_snprintf(sub, sizeof(sub), "%s", place);
        }
    }
    else if(k->places > 1u) {
        ui_fmt_plural(sub, sizeof(sub), "stock.places", (long long)k->places);
    }
    else {
        (void)SDL_snprintf(sub, sizeof(sub), "%s", T("stock.somewhere"));
    }
    lv_label_set_text(p->name, k->name);
    lv_label_set_text(p->sub, sub);
    lv_label_set_text(p->qty, qty);
    lv_obj_set_style_text_color(p->qty,
        k->on_hand < 0 ? ui_col_err() : ui_col_text(), 0);
}

static void stock_refill(size_t start)
{
    stock_pool_reset();
    if(stock_rows == NULL) return;
    const size_t end = start + STOCK_WINDOW > stock_total
        ? stock_total : start + STOCK_WINDOW;
    uint32_t slot = 0;
    for(size_t i = start; i < end && slot < POOL_ROWS; i++) {
        pool_row_t *p = &pool[slot];
        p->idx = (int32_t)i;
        lv_obj_set_hidden(p->row, false);
        lv_obj_set_pos(p->row, 0, (int32_t)(i * (uint32_t)ROW_H));
        stock_row_fill(p, i);
        slot++;
    }
    lv_obj_set_height(stock_spacer, (int32_t)(stock_total * (size_t)ROW_H));
}

static void stock_reload(size_t start, bool match_scroll)
{
    if(start >= stock_total && stock_total > 0) start = stock_total - 1u;
    if(stock_load(start)) {
        stock_refill(start);
        if(match_scroll && list_scroll != NULL) {
            lv_obj_update_layout(list_scroll);
        }
    }
}

static void stock_row_clicked_cb(lv_event_t *e)
{
    const uintptr_t i = (uintptr_t)(void *)lv_event_get_user_data(e);
    if(i >= POOL_ROWS) return;
    const int32_t absolute = pool[i].idx;
    if(absolute < 0 || (size_t)absolute < stock_start
        || (size_t)absolute >= stock_start + stock_n) {
        return;
    }
    const hc_view_kind *k = &stock_rows[(size_t)absolute - stock_start];
    (void)SDL_snprintf(ui_stock_ctx.kind_id, sizeof(ui_stock_ctx.kind_id),
        "%s", k->id);
    (void)SDL_snprintf(ui_stock_ctx.kind_name, sizeof(ui_stock_ctx.kind_name),
        "%s", k->name);
    (void)SDL_snprintf(ui_stock_ctx.kind_unit, sizeof(ui_stock_ctx.kind_unit),
        "%s", k->base_unit);
    ui_go(PAGE_STOCK_ITEM);
}

static void list_on_scroll(lv_event_t *e)
{
    (void)e;
    if(list_scroll == NULL || stock_rows == NULL) return;
    const int32_t sy = lv_obj_get_scroll_y(list_scroll);
    if(sy < 0) return;
    const size_t first = (size_t)sy / (size_t)ROW_H;
    if(first >= stock_start && first + 8u < stock_start + stock_n) return;
    size_t start = 0;
    if((size_t)sy > (size_t)ROW_H * 4u) {
        start = (size_t)sy / (size_t)ROW_H - 4u;
    }
    if(stock_load(start)) stock_refill(start);
}

static void stock_timer_cb(lv_timer_t *t)
{
    hc_net_status st;
    net_status(&st);
    if(!stock_loaded) {
        size_t start = 0;
        if(stock_load(start)) stock_refill(start);
        if(stock_loaded && stock_timer != NULL) {
            lv_timer_set_period(stock_timer, 1000);
        }
        if(!stock_loaded) {
            (void)t;
            return;
        }
        stock_seen_events = st.events;
        stock_seen_valid = true;
    }
    if(stock_seen_valid && st.events == stock_seen_events) {
        if(stock_empty_box != NULL) {
            if(stock_total == 0) {
                lv_obj_set_hidden(stock_empty_box, false);
                if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, true);
            }
            else {
                lv_obj_set_hidden(stock_empty_box, true);
                if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, false);
            }
        }
        return;
    }
    stock_seen_events = st.events;
    stock_seen_valid = true;
    size_t start = 0;
    if(list_scroll != NULL) {
        int32_t sy = lv_obj_get_scroll_y(list_scroll);
        if(sy > 0) {
            start = (size_t)sy / (size_t)ROW_H;
            if(start >= 4u) start -= 4u;
        }
    }
    stock_reload(start, true);
    if(search_ta != NULL && lv_textarea_get_text(search_ta)[0] != '\0') {
        search_refresh();
    }
    else if(stock_empty_box != NULL) {
        if(stock_total == 0 && stock_loaded) {
            lv_obj_set_hidden(stock_empty_box, false);
            if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, true);
        }
        else {
            lv_obj_set_hidden(stock_empty_box, true);
            if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, false);
        }
    }
}

#define SCROLL_TICKS 60U
static uint32_t scroll_ticks_left;
static void stock_scroll_timer_cb(lv_timer_t *t)
{
    (void)t;
    if(scroll_ticks_left == 0 || list_scroll == NULL) return;
    scroll_ticks_left--;
    lv_obj_scroll_by(list_scroll, 0, -bridge_dp(8), LV_ANIM_OFF);
}

static void search_result_cb(lv_event_t *e)
{
    search_click_t *c = (search_click_t *)lv_event_get_user_data(e);
    if(c == NULL) return;
    (void)SDL_snprintf(ui_stock_ctx.kind_id, sizeof(ui_stock_ctx.kind_id),
        "%s", c->id);
    (void)SDL_snprintf(ui_stock_ctx.kind_name, sizeof(ui_stock_ctx.kind_name),
        "%s", c->name);
    (void)SDL_snprintf(ui_stock_ctx.kind_unit, sizeof(ui_stock_ctx.kind_unit),
        "%s", c->unit);
    ui_go(PAGE_STOCK_ITEM);
}

static bool kind_summary(const char *kind_id, long long *qty_out,
    char unit_out[24], size_t *places_out)
{
    hc_view_query q;
    hc_arena a;
    const hc_view_stock_row *rows = NULL;
    size_t n = 0, total = 0;
    long long sum = 0;
    size_t places = 0;

    if(qty_out != NULL) *qty_out = 0;
    if(places_out != NULL) *places_out = 0;
    if(unit_out != NULL) unit_out[0] = '\0';
    ui_query_init(&q, 0, 64);
    if(!hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) return false;
    bool ok = net_view_stock(&q, kind_id, &a, &rows, &n, &total);
    if(ok) {
        char seen[8][64];
        size_t seen_n = 0;
        for(size_t i = 0; i < n; i++) {
            sum += rows[i].qty;
            if(rows[i].location_id[0] != '\0') {
                bool known = false;
                for(size_t j = 0; j < seen_n; j++) {
                    if(strcmp(seen[j], rows[i].location_id) == 0) {
                        known = true;
                        break;
                    }
                }
                if(!known && seen_n < 8u) {
                    (void)SDL_snprintf(seen[seen_n++], sizeof(seen[0]), "%s",
                        rows[i].location_id);
                    places++;
                }
            }
        }
    }
    hc_arena_free(&a);
    if(qty_out != NULL) *qty_out = sum;
    if(places_out != NULL) *places_out = places;
    (void)unit_out;
    return ok;
}

static void search_refresh(void)
{
    if(search_results_box == NULL || search_ta == NULL) return;
    char text[128];
    ui_trim_copy(lv_textarea_get_text(search_ta), text, sizeof(text));
    if(text[0] == '\0') {
        lv_obj_set_hidden(search_results_box, true);
        if(stock_total == 0 && stock_loaded) {
            if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, true);
            if(stock_empty_box != NULL) lv_obj_set_hidden(stock_empty_box, false);
        }
        else {
            if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, false);
            if(stock_empty_box != NULL) lv_obj_set_hidden(stock_empty_box, true);
        }
        if(stock_count_lbl != NULL) lv_obj_set_hidden(stock_count_lbl, true);
        return;
    }
    if(stock_empty_box != NULL) lv_obj_set_hidden(stock_empty_box, true);
    if(list_scroll != NULL) lv_obj_set_hidden(list_scroll, true);
    lv_obj_set_hidden(search_results_box, false);
    lv_obj_clean(search_results_box);
    if(stock_count_lbl != NULL) lv_obj_set_hidden(stock_count_lbl, true);
    hc_arena a;
    hc_view_query q;
    const hc_view_kind_suggestion *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, SEARCH_MAX);
    (void)hc_arena_init(&a, 16u * 1024u, 256u * 1024u);
    bool ok = net_view_suggest_kinds(&q, &a, text, &rows, &n, &total);
    if(!ok || n == 0) {
        ui_caption(search_results_box, T("pick.no_kind"));
        ui_button(search_results_box, T("stock.search_add"),
            stock_search_add_cb, NULL, BTN_PRIMARY);
        hc_arena_free(&a);
        return;
    }
    if(n > SEARCH_MAX) n = SEARCH_MAX;
    for(size_t i = 0; i < n; i++) {
        (void)SDL_snprintf(search_clicks[i].id, sizeof(search_clicks[i].id),
            "%s", rows[i].id != NULL ? rows[i].id : "");
        (void)SDL_snprintf(search_clicks[i].name,
            sizeof(search_clicks[i].name), "%s",
            rows[i].name != NULL ? rows[i].name : "");
        (void)SDL_snprintf(search_clicks[i].unit,
            sizeof(search_clicks[i].unit), "%s",
            rows[i].base_unit != NULL ? rows[i].base_unit : "");
        long long qty = 0;
        size_t places = 0;
        (void)kind_summary(search_clicks[i].id, &qty, NULL, &places);
        char num[64], sub[160], qtytext[96];
        fmt_number(num, sizeof(num), qty);
        if(places == 0) (void)SDL_snprintf(sub, sizeof(sub), "%s",
            T("stock.no_stock"));
        else ui_fmt_plural(sub, sizeof(sub), "stock.places", (long long)places);
        (void)SDL_snprintf(qtytext, sizeof(qtytext), "%s %s", num,
            unit_short(search_clicks[i].unit));
        lv_obj_t *b = lv_button_create(search_results_box);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, bridge_dp(64));
        lv_obj_set_style_bg_color(b, ui_col_card(), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(b, ui_col_border(), 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_radius(b, bridge_dp(10), 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_t *nm = lv_label_create(b);
        lv_label_set_text(nm, search_clicks[i].name);
        lv_obj_set_width(nm, LV_PCT(62));
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(nm, ui_col_text(), 0);
        if(bridge_font_body() != NULL) lv_obj_set_style_text_font(nm,
            bridge_font_body(), 0);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, bridge_dp(12), bridge_dp(8));
        lv_obj_t *sb = lv_label_create(b);
        lv_label_set_text(sb, sub);
        lv_obj_set_width(sb, LV_PCT(62));
        lv_label_set_long_mode(sb, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(sb, ui_col_muted(), 0);
        if(bridge_font_caption() != NULL) lv_obj_set_style_text_font(sb,
            bridge_font_caption(), 0);
        lv_obj_align(sb, LV_ALIGN_TOP_LEFT, bridge_dp(12), bridge_dp(36));
        lv_obj_t *ql = lv_label_create(b);
        lv_label_set_text(ql, qtytext);
        lv_obj_set_width(ql, LV_PCT(30));
        lv_obj_set_style_text_align(ql, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_color(ql, ui_col_text(), 0);
        if(bridge_font_body() != NULL) lv_obj_set_style_text_font(ql,
            bridge_font_body(), 0);
        lv_obj_align(ql, LV_ALIGN_RIGHT_MID, -bridge_dp(12), 0);
        lv_obj_add_event_cb(b, search_result_cb, LV_EVENT_CLICKED,
            &search_clicks[i]);
        bridge_group_add(b);
    }
    hc_arena_free(&a);
}

static void search_changed_cb(lv_event_t *e)
{
    (void)e;
    search_refresh();
}

static void stock_search_add_cb(lv_event_t *e)
{
    (void)e;
    if(search_ta == NULL) return;
    char text[128];
    ui_trim_copy(lv_textarea_get_text(search_ta), text, sizeof(text));
    if(text[0] == '\0') return;
    if(!ui_has_accounts()) {
        ui_go(PAGE_SETUP);
        return;
    }
    shop_start_add_kind("", text, NULL);
    ui_switch_tab(TAB_SHOP);
    ui_go(PAGE_PURCHASE);
    ui_go(PAGE_PURCHASE_ADD);
}

static void stock_empty_shop_cb(lv_event_t *e)
{
    (void)e;
    shop_open_purchase();
}

static void stock_empty_setup_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_SETUP);
}

static void build_stock_root(void)
{
    lv_obj_t *body = ui_page_open(T("nav.stock"), false, false);
    /* search field at the top */
    search_ta = ui_textarea(body, "", T("stock.search_placeholder"), HC_INPUT_TEXT,
        120, false);
    lv_obj_add_event_cb(search_ta, search_changed_cb, LV_EVENT_VALUE_CHANGED,
        NULL);

    stock_count_lbl = ui_caption(body, T("stock.hint"));
    lv_obj_set_hidden(stock_count_lbl, true);

    search_results_box = lv_obj_create(body);
    lv_obj_set_width(search_results_box, LV_PCT(100));
    lv_obj_set_height(search_results_box, 0);
    lv_obj_set_flex_grow(search_results_box, 1);
    lv_obj_set_flex_flow(search_results_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(search_results_box, 0, 0);
    lv_obj_set_style_pad_row(search_results_box, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(search_results_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(search_results_box, 0, 0);
    lv_obj_set_style_shadow_width(search_results_box, 0, 0);
    lv_obj_set_scroll_dir(search_results_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(search_results_box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_hidden(search_results_box, true);

    list_scroll = lv_obj_create(body);
    lv_obj_set_width(list_scroll, LV_PCT(100));
    lv_obj_set_height(list_scroll, 0);
    lv_obj_set_flex_grow(list_scroll, 1);
    lv_obj_set_style_pad_all(list_scroll, 0, 0);
    lv_obj_set_style_bg_opa(list_scroll, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_scroll, 0, 0);
    lv_obj_set_style_shadow_width(list_scroll, 0, 0);
    lv_obj_set_scroll_dir(list_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_scroll, LV_SCROLLBAR_MODE_AUTO);

    stock_spacer = lv_obj_create(list_scroll);
    lv_obj_set_size(stock_spacer, 1, 0);
    lv_obj_set_clickable(stock_spacer, false);
    lv_obj_set_scrollable(stock_spacer, false);
    lv_obj_set_style_bg_opa(stock_spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(stock_spacer, 0, 0);
    lv_obj_set_style_shadow_width(stock_spacer, 0, 0);

    for(uint32_t i = 0; i < POOL_ROWS; i++) {
        lv_obj_t *row = lv_obj_create(list_scroll);
        lv_obj_set_size(row, LV_PCT(100), ROW_H);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_style_bg_color(row, ui_col_card(), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(row, ui_col_border(), 0);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_radius(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_add_event_cb(row, stock_row_clicked_cb, LV_EVENT_CLICKED,
            (void *)(uintptr_t)i);
        lv_obj_set_hidden(row, true);
        pool[i].name = lv_label_create(row);
        lv_obj_set_pos(pool[i].name, bridge_dp(10), bridge_dp(10));
        lv_obj_set_width(pool[i].name, bridge_dp(180));
        lv_label_set_long_mode(pool[i].name, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(pool[i].name, ui_col_text(), 0);
        if(bridge_font_body() != NULL) lv_obj_set_style_text_font(pool[i].name,
            bridge_font_body(), 0);
        pool[i].sub = lv_label_create(row);
        lv_obj_set_pos(pool[i].sub, bridge_dp(10), bridge_dp(38));
        lv_obj_set_width(pool[i].sub, bridge_dp(180));
        lv_label_set_long_mode(pool[i].sub, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(pool[i].sub, ui_col_muted(), 0);
        if(bridge_font_caption() != NULL) lv_obj_set_style_text_font(pool[i].sub,
            bridge_font_caption(), 0);
        pool[i].qty = lv_label_create(row);
        lv_obj_set_pos(pool[i].qty, bridge_dp(192), bridge_dp(20));
        lv_obj_set_width(pool[i].qty, bridge_dp(120));
        lv_obj_set_style_text_align(pool[i].qty, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(pool[i].qty, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(pool[i].qty, ui_col_text(), 0);
        if(bridge_font_body() != NULL) lv_obj_set_style_text_font(pool[i].qty,
            bridge_font_body(), 0);
        pool[i].idx = -1;
        pool[i].row = row;
    }

    stock_empty_box = ui_card(body);
    ui_heading(stock_empty_box, T("stock.empty_title"));
    if(!ui_has_accounts()) {
        ui_text(stock_empty_box, T("stock.empty_body_fresh"));
        ui_button(stock_empty_box, T("setup.open"), stock_empty_setup_cb,
            NULL, BTN_PRIMARY);
    }
    else {
        ui_text(stock_empty_box, T("stock.empty_body"));
        ui_button(stock_empty_box, T("shop.buy_now"), stock_empty_shop_cb,
            NULL, BTN_PRIMARY);
        ui_button(stock_empty_box, T("setup.open"), stock_empty_setup_cb,
            NULL, BTN_SECONDARY);
    }
    lv_obj_set_hidden(stock_empty_box, true);

    lv_obj_add_event_cb(list_scroll, list_on_scroll, LV_EVENT_SCROLL, NULL);
    stock_loaded = false;
    stock_total = 0;
    stock_seen_valid = false;
    stock_timer = ui_timer(stock_timer_cb, 250, NULL);
    stock_timer_cb(NULL);
    lv_obj_update_layout(body);
    const char *autoscroll = SDL_getenv("HC_AUTOSCROLL");
    if(autoscroll != NULL && autoscroll[0] != '\0'
        && strcmp(autoscroll, "0") != 0) {
        scroll_ticks_left = SCROLL_TICKS;
        ui_timer(stock_scroll_timer_cb, 50, NULL);
    }
}

/* ---------------- item detail ---------------- */

static const char *row_place_name(const hc_view_stock_row *r, char *buf,
    size_t cap)
{
    if(r->location_id[0] == '\0') {
        (void)SDL_snprintf(buf, cap, "(%s)", T("stock.unplaced"));
        return buf;
    }
    if(r->location_name != NULL && r->location_name[0] != '\0'
        && r->location_name_lang != NULL && r->location_name_lang[0] != '\0') {
        (void)SDL_snprintf(buf, cap, "%s", r->location_name);
    }
    else {
        (void)SDL_snprintf(buf, cap, "%s", r->location_code);
    }
    return buf;
}

static bool row_groupable(const hc_view_stock_row *r)
{
    return r->unit_id[0] == '\0' && r->lot_batch[0] == '\0'
        && r->lot_expires_on[0] == '\0' && r->location_id[0] != '\0';
}

static void item_refresh(void)
{
    if(item_qty_lbl == NULL) return;
    hc_arena a;
    hc_view_query q;
    const hc_view_stock_row *rows = NULL;
    size_t n = 0, total = 0;
    long long sum = 0;
    char text[6144], num[64];
    size_t used = 0;
    static ui_place_row_t tree[UI_PLACES_MAX];
    const size_t tree_n = ui_places_tree(tree, UI_PLACES_MAX);

    ui_query_init(&q, 0, item_limit);
    (void)hc_arena_init(&a, 64u * 1024u, 512u * 1024u);
    bool ok = net_view_stock(&q, ui_stock_ctx.kind_id, &a, &rows, &n, &total);
    text[0] = '\0';
    if(ok) {
        for(size_t i = 0; i < n; i++) sum += rows[i].qty;
    }
    fmt_number(num, sizeof(num), sum);
    char qtyline[160];
    (void)SDL_snprintf(qtyline, sizeof(qtyline), "%s %s", num,
        unit_short(ui_stock_ctx.kind_unit));
    if(sum < 0) {
        const size_t ql = strlen(qtyline);
        (void)SDL_snprintf(qtyline + ql, sizeof(qtyline) - ql, " — %s",
            T("stock.shortage"));
    }
    lv_label_set_text(item_qty_lbl, qtyline);
    lv_obj_set_style_text_color(item_qty_lbl,
        sum < 0 ? ui_col_err() : ui_col_text(), 0);

    if(!ok || total == 0) {
        (void)SDL_snprintf(text, sizeof(text), "%s", T("stock.no_stock"));
        if(item_more_btn != NULL) lv_obj_set_hidden(item_more_btn, true);
    }
    else {
        bool skip[HC_VIEW_PAGE_MAX];
        memset(skip, 0, sizeof(skip));
        size_t lines = 0;
        for(size_t i = 0; i < n && i < HC_VIEW_PAGE_MAX; i++) {
            if(skip[i]) continue;
            const hc_view_stock_row *r = &rows[i];
            bool grouped = row_groupable(r);
            long long qty = r->qty;
            if(grouped) {
                for(size_t j = i + 1u; j < n && j < HC_VIEW_PAGE_MAX; j++) {
                    if(skip[j]) continue;
                    if(!row_groupable(&rows[j])) continue;
                    if(strcmp(rows[j].location_id, r->location_id) != 0)
                        continue;
                    qty += rows[j].qty;
                    skip[j] = true;
                }
            }
            char place[420], detail[260], ex[96];
            (void)row_place_name(r, place, sizeof(place));
            if(r->location_id[0] != '\0') {
                for(size_t ti = 0; ti < tree_n; ti++) {
                    if(strcmp(tree[ti].id, r->location_id) == 0) {
                        (void)SDL_snprintf(place, sizeof(place), "%s",
                            tree[ti].path);
                        break;
                    }
                }
            }
            if(r->unit_id[0] != '\0') {
                const char *st_key = "unit.status.in_stock";
                if(strcmp(r->unit_status, "in_use") == 0) {
                    st_key = "unit.status.in_use";
                }
                else if(strcmp(r->unit_status, "lost") == 0) {
                    st_key = "unit.status.lost";
                }
                else if(strcmp(r->unit_status, "retired") == 0) {
                    st_key = "unit.status.retired";
                }
                else if(strcmp(r->unit_status, "unsorted") == 0) {
                    st_key = "unit.status.unsorted";
                }
                if(r->unit_serial[0] != '\0') {
                    (void)SDL_snprintf(detail, sizeof(detail), "%s (%s)",
                        r->unit_serial, T(st_key));
                }
                else {
                    (void)SDL_snprintf(detail, sizeof(detail), "%s", T(st_key));
                }
            }
            else {
                char qn[64];
                fmt_number(qn, sizeof(qn), qty);
                (void)SDL_snprintf(detail, sizeof(detail), "%s %s", qn,
                    unit_short(ui_stock_ctx.kind_unit));
                if(r->lot_batch[0] != '\0') {
                    char lb[220];
                    const hc_i18n_arg la[] = { { "batch", r->lot_batch } };
                    ui_fmt(lb, sizeof(lb), "stock.lot_batch", la, 1u);
                    const size_t dl = strlen(detail);
                    (void)SDL_snprintf(detail + dl, sizeof(detail) - dl,
                        ", %s", lb);
                }
                if(r->lot_expires_on[0] != '\0') {
                    fmt_date(ex, sizeof(ex), r->lot_expires_on);
                    const size_t dl = strlen(detail);
                    (void)SDL_snprintf(detail + dl, sizeof(detail) - dl,
                        ", %s %s", T("stock.until"), ex);
                }
            }
            if(lines > 0) {
                used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
                    "\n");
            }
            used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
                "%s\n      %s", place, detail);
            lines++;
        }
        if(item_more_btn != NULL) {
            if(total > n && item_limit < HC_VIEW_PAGE_MAX) {
                char more[96];
                ui_fmt_n(more, sizeof(more), "stock.show_more",
                    (long long)(total - n));
                if(item_more_lbl != NULL) lv_label_set_text(item_more_lbl, more);
                lv_obj_set_hidden(item_more_btn, false);
            }
            else {
                lv_obj_set_hidden(item_more_btn, true);
            }
        }
    }
    lv_label_set_text(item_places_lbl, text);
    hc_arena_free(&a);
    (void)used;
}

static void item_more_cb(lv_event_t *e)
{
    (void)e;
    item_limit += 64;
    if(item_limit > HC_VIEW_PAGE_MAX) item_limit = HC_VIEW_PAGE_MAX;
    item_refresh();
}

static void item_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(item_seen_valid && st.events == item_seen_events) return;
    item_seen_events = st.events;
    item_seen_valid = true;
    item_refresh();
}

static void item_op_cb(lv_event_t *e)
{
    const ui_stock_op_t op = (ui_stock_op_t)(uintptr_t)(void *)
        lv_event_get_user_data(e);
    ui_stock_ctx.op = op;
    ui_go(PAGE_STOCK_OP);
}

static void item_buy_cb(lv_event_t *e)
{
    (void)e;
    shop_start_add_kind(ui_stock_ctx.kind_id, ui_stock_ctx.kind_name, NULL);
    ui_switch_tab(TAB_SHOP);
    ui_go(PAGE_PURCHASE);
    ui_go(PAGE_PURCHASE_ADD);
}

static void build_stock_item(void)
{
    lv_obj_t *body = ui_page_open(ui_stock_ctx.kind_name, true, true);
    lv_obj_t *card = ui_card(body);
    ui_caption(card, T("stock.on_hand"));
    item_qty_lbl = ui_label(card, "", bridge_font_title(), ui_col_text(),
        true);
    item_places_lbl = ui_label(card, "", bridge_font_body(), ui_col_muted(),
        true);
    item_limit = 64;
    item_more_btn = ui_button(body, "", item_more_cb, NULL, BTN_SECONDARY);
    item_more_lbl = lv_obj_get_child(item_more_btn, 0);
    lv_obj_set_hidden(item_more_btn, true);
    ui_timer(item_timer_cb, 1000, NULL);
    item_seen_valid = false;

    lv_obj_t *row = ui_button_row(body);
    lv_obj_t *b = ui_button_pct(row, T("stock.op.count"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_COUNT, BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(row, T("stock.op.out"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_OUT, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);

    row = ui_button_row(body);
    b = ui_button_pct(row, T("stock.op.in"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_IN, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(row, T("stock.op.move"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_MOVE, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);

    ui_button(body, T("stock.buy_more"), item_buy_cb, NULL, BTN_SECONDARY);

    lv_obj_t *adv = ui_disclosure(body, T("ui.advanced"), false);
    ui_caption(adv, T("stock.adv.hint"));
    ui_button(adv, T("stock.op.lot_open"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_LOT_OPEN, BTN_SECONDARY);
    ui_button(adv, T("stock.op.unit_move"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_UNIT_MOVE, BTN_SECONDARY);
    ui_button(adv, T("stock.op.transform"), item_op_cb,
        (void *)(uintptr_t)STOCK_OP_TRANSFORM, BTN_SECONDARY);

    item_timer_cb(NULL);
}

/* ---------------- stock operation page ---------------- */

static lv_obj_t *op_place_ta, *op_from_ta, *op_to_ta, *op_qty_ta;
static lv_obj_t *op_lot_dd, *op_reason_dd, *op_unit_dd;
static lv_obj_t *op_out_kind_ta, *op_out_qty_ta, *op_out_place_ta;
static lv_obj_t *op_out_qty_cap;
static lv_obj_t *op_status;
static char op_lot_ids[16][64];
static char op_lot_labels[16][192];
static size_t op_lot_n;
static char op_unit_ids[16][64];
static char op_unit_labels[16][192];
static size_t op_unit_n;
static char op_stock_summary[600];

typedef struct {
    ui_stock_op_t op;
    char kind_id[64];
    char lot_id[64];
    char loc_id[64];
    char to_id[64];
    char unit_id[64];
    char out_kind_id[64];
    char out_loc_id[64];
    char reason[24];
    long long qty;
    long long out_qty;
} stock_op_pending_t;
static stock_op_pending_t op_pending;

static const char *const op_in_keys[] = {
    "reason.found", "reason.return", "reason.harvest", "reason.production"
};
static const char *const op_in_codes[] = {
    "found", "return", "harvest", "production"
};
static const char *const op_out_keys[] = {
    "reason.consumed", "reason.used", "reason.given", "reason.sold",
    "reason.lost", "reason.spoiled"
};
static const char *const op_out_codes[] = {
    "consumed", "used", "given", "sold", "lost", "spoiled"
};

static long long op_available_at(const char *loc_id, const char *lot_id)
{
    if(loc_id == NULL || loc_id[0] == '\0') return 0;
    hc_arena a;
    hc_view_query q;
    const hc_view_stock_row *rows = NULL;
    size_t n = 0, total = 0;
    long long sum = 0;
    ui_query_init(&q, 0, HC_VIEW_PAGE_MAX);
    if(!hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) return 0;
    if(net_view_stock(&q, ui_stock_ctx.kind_id, &a, &rows, &n, &total)) {
        for(size_t i = 0; i < n; i++) {
            if(rows[i].unit_id[0] != '\0') continue;
            if(strcmp(rows[i].location_id, loc_id) != 0) continue;
            if(lot_id != NULL && lot_id[0] != '\0'
                && strcmp(rows[i].lot_id, lot_id) != 0) continue;
            sum += rows[i].qty;
        }
    }
    hc_arena_free(&a);
    return sum;
}

static void op_execute_pending(void)
{
    char err[256], why[UI_STATUS_LEN], date[11], msg[UI_STATUS_LEN];
    bool ok = false;
    plat_today(date);
    switch(op_pending.op) {
        case STOCK_OP_COUNT:
            ok = net_record_count(op_pending.kind_id,
                op_pending.lot_id[0] ? op_pending.lot_id : NULL,
                op_pending.loc_id, op_pending.qty, date, err, sizeof(err));
            break;
        case STOCK_OP_IN:
            ok = net_record_stock_in(op_pending.kind_id,
                op_pending.lot_id[0] ? op_pending.lot_id : NULL,
                op_pending.loc_id, op_pending.qty, op_pending.reason,
                err, sizeof(err));
            break;
        case STOCK_OP_OUT:
            ok = net_record_stock_out(op_pending.kind_id,
                op_pending.lot_id[0] ? op_pending.lot_id : NULL,
                op_pending.loc_id, op_pending.qty, op_pending.reason,
                err, sizeof(err));
            break;
        case STOCK_OP_MOVE:
            ok = net_record_move(op_pending.kind_id,
                op_pending.lot_id[0] ? op_pending.lot_id : NULL,
                op_pending.loc_id, op_pending.to_id, op_pending.qty,
                err, sizeof(err));
            break;
        case STOCK_OP_LOT_OPEN:
            ok = net_record_lot_open(op_pending.lot_id, date, err,
                sizeof(err));
            break;
        case STOCK_OP_UNIT_MOVE:
            ok = net_record_unit_move(op_pending.unit_id, op_pending.loc_id,
                err, sizeof(err));
            break;
        case STOCK_OP_TRANSFORM:
            ok = net_record_transform(op_pending.kind_id,
                op_pending.lot_id[0] ? op_pending.lot_id : NULL,
                op_pending.loc_id, op_pending.qty, op_pending.out_kind_id,
                op_pending.out_loc_id, op_pending.out_qty, err, sizeof(err));
            break;
        default:
            break;
    }
    if(ok) {
        (void)SDL_snprintf(msg, sizeof(msg), "%s", T("op.done"));
        ui_flash(msg);
        (void)ui_back();
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(op_status, why, 2);
    }
}

static void op_confirm_out_cb(void *data)
{
    (void)data;
    op_execute_pending();
}

static void op_save_cb(lv_event_t *e)
{
    (void)e;
    char place[128], to[128], qtytext[32], out_kind_text[128];
    char out_qty_text[32], out_place_text[128], out_loc_id[64];
    long long qty = 0, out_qty = 0;
    const ui_stock_op_t op = ui_stock_ctx.op;
    ui_field_error(op_place_ta, false);
    ui_field_error(op_from_ta, false);
    ui_field_error(op_to_ta, false);
    ui_field_error(op_qty_ta, false);
    ui_field_error(op_lot_dd, false);
    ui_field_error(op_unit_dd, false);
    ui_field_error(op_out_kind_ta, false);
    ui_field_error(op_out_qty_ta, false);
    ui_field_error(op_out_place_ta, false);

    memset(&op_pending, 0, sizeof(op_pending));
    op_pending.op = op;
    (void)SDL_snprintf(op_pending.kind_id, sizeof(op_pending.kind_id), "%s",
        ui_stock_ctx.kind_id);

    if(op_lot_dd != NULL && op_lot_n > 0) {
        uint32_t sel = ui_select_get_selected(op_lot_dd);
        if(sel > 0 && sel <= op_lot_n) {
            (void)SDL_snprintf(op_pending.lot_id,
                sizeof(op_pending.lot_id), "%s", op_lot_ids[sel - 1u]);
        }
    }
    if(op == STOCK_OP_LOT_OPEN) {
        if(op_pending.lot_id[0] == '\0') {
            ui_field_error(op_lot_dd, true);
            ui_status_set(op_status, T("op.need_lot"), 2);
            return;
        }
    }
    if(op == STOCK_OP_UNIT_MOVE) {
        if(op_unit_dd == NULL || op_unit_n == 0) {
            ui_field_error(op_unit_dd, true);
            ui_status_set(op_status, T("op.need_unit"), 2);
            return;
        }
        uint32_t sel = ui_select_get_selected(op_unit_dd);
        if(sel < op_unit_n) {
            (void)SDL_snprintf(op_pending.unit_id,
                sizeof(op_pending.unit_id), "%s", op_unit_ids[sel]);
        }
        if(op_pending.unit_id[0] == '\0') {
            ui_field_error(op_unit_dd, true);
            ui_status_set(op_status, T("op.need_unit"), 2);
            return;
        }
    }
    if(op == STOCK_OP_MOVE) {
        ui_trim_copy(ui_picker_text(op_from_ta), place, sizeof(place));
        ui_trim_copy(ui_picker_text(op_to_ta), to, sizeof(to));
        const bool from_ok = place[0] != '\0'
            && net_view_find_location(place, op_pending.loc_id,
                sizeof(op_pending.loc_id));
        const bool to_ok = to[0] != '\0'
            && net_view_find_location(to, op_pending.to_id,
                sizeof(op_pending.to_id));
        if(!from_ok) ui_field_error(op_from_ta, true);
        if(!to_ok) ui_field_error(op_to_ta, true);
        if(!from_ok || !to_ok) {
            ui_status_set(op_status, T("op.bad_place"), 2);
            return;
        }
    }
    else if(op == STOCK_OP_LOT_OPEN) {
        /* no place */
    }
    else if(op == STOCK_OP_TRANSFORM) {
        ui_trim_copy(ui_picker_text(op_place_ta), place, sizeof(place));
        if(!net_view_find_location(place, op_pending.loc_id,
            sizeof(op_pending.loc_id))) {
            ui_field_error(op_place_ta, true);
            ui_status_set(op_status, T("op.bad_place"), 2);
            return;
        }
        ui_trim_copy(ui_picker_text(op_out_kind_ta), out_kind_text,
            sizeof(out_kind_text));
        hc_view_query vq;
        ui_query_init(&vq, 0, 1);
        if(!net_view_find_kind(&vq, out_kind_text, op_pending.out_kind_id,
            sizeof(op_pending.out_kind_id))) {
            ui_field_error(op_out_kind_ta, true);
            ui_status_set(op_status, T("op.bad_kind"), 2);
            return;
        }
        ui_trim_copy(ui_picker_text(op_out_place_ta), out_place_text,
            sizeof(out_place_text));
        if(out_place_text[0] != '\0') {
            if(!net_view_find_location(out_place_text, out_loc_id,
                sizeof(out_loc_id))) {
                ui_field_error(op_out_place_ta, true);
                ui_status_set(op_status, T("op.bad_place"), 2);
                return;
            }
        }
        else {
            (void)SDL_snprintf(out_loc_id, sizeof(out_loc_id), "%s",
                op_pending.loc_id);
        }
        (void)SDL_snprintf(op_pending.out_loc_id,
            sizeof(op_pending.out_loc_id), "%s", out_loc_id);
        ui_trim_copy(lv_textarea_get_text(op_out_qty_ta), out_qty_text,
            sizeof(out_qty_text));
        char *end = NULL;
        errno = 0;
        out_qty = strtoll(out_qty_text, &end, 10);
        if(errno != 0 || end == out_qty_text || *end != '\0' || out_qty <= 0) {
            ui_field_error(op_out_qty_ta, true);
            ui_status_set(op_status, T("form.err.output_qty"), 2);
            return;
        }
        op_pending.out_qty = out_qty;
    }
    else if(op != STOCK_OP_LOT_OPEN) {
        if(op_place_ta != NULL) {
            ui_trim_copy(ui_picker_text(op_place_ta), place,
                sizeof(place));
            if(!net_view_find_location(place, op_pending.loc_id,
                sizeof(op_pending.loc_id))) {
                ui_field_error(op_place_ta, true);
                ui_status_set(op_status, T("op.bad_place"), 2);
                return;
            }
        }
    }
    if(op == STOCK_OP_COUNT || op == STOCK_OP_IN || op == STOCK_OP_OUT
        || op == STOCK_OP_MOVE || op == STOCK_OP_TRANSFORM) {
        ui_trim_copy(lv_textarea_get_text(op_qty_ta), qtytext,
            sizeof(qtytext));
        char *end = NULL;
        errno = 0;
        qty = strtoll(qtytext, &end, 10);
        if(errno != 0 || end == qtytext || *end != '\0' || qty < 0
            || (op != STOCK_OP_COUNT && qty == 0)) {
            ui_field_error(op_qty_ta, true);
            ui_status_set(op_status,
                op == STOCK_OP_COUNT ? T("form.err.whole_count")
                    : T("form.err.positive_qty"), 2);
            return;
        }
        op_pending.qty = qty;
    }
    if(op == STOCK_OP_IN || op == STOCK_OP_OUT) {
        uint32_t sel = ui_select_get_selected(op_reason_dd);
        const char *const *codes = op == STOCK_OP_IN ? op_in_codes
            : op_out_codes;
        const size_t maxn = op == STOCK_OP_IN ? 4u : 6u;
        if(sel >= maxn) sel = 0;
        (void)SDL_snprintf(op_pending.reason, sizeof(op_pending.reason), "%s",
            codes[sel]);
    }
    if(op == STOCK_OP_OUT) {
        char qtext[64], message[420];
        const char *unit = unit_short(ui_stock_ctx.kind_unit);
        fmt_number(qtext, sizeof(qtext), qty);
        long long have = op_available_at(op_pending.loc_id,
            op_pending.lot_id);
        if(qty > have) {
            char have_txt[40], left_txt[40];
            fmt_number(have_txt, sizeof(have_txt), have);
            fmt_number(left_txt, sizeof(left_txt), have - qty);
            const hc_i18n_arg a[] = {
                { "kind", ui_stock_ctx.kind_name }, { "qty", qtext },
                { "unit", unit }, { "have", have_txt }, { "left", left_txt }
            };
            ui_fmt(message, sizeof(message), "op.out_confirm_exceed", a, 5u);
        }
        else {
            const hc_i18n_arg a[] = {
                { "kind", ui_stock_ctx.kind_name }, { "qty", qtext },
                { "unit", unit }
            };
            ui_fmt(message, sizeof(message), "op.out_confirm", a, 3u);
        }
        ui_confirm_open(T("op.out_confirm_title"), message,
            T("op.out_confirm_button"), true, op_confirm_out_cb, NULL);
        return;
    }
    op_execute_pending();
}

static void first_place_for_kind(char out[128], size_t cap)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_stock_row *rows = NULL;
    size_t n = 0, total = 0;
    if(cap > 0) out[0] = '\0';
    ui_query_init(&q, 0, 32);
    if(!hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) return;
    if(net_view_stock(&q, ui_stock_ctx.kind_id, &a, &rows, &n, &total)) {
        for(size_t i = 0; i < n; i++) {
            if(rows[i].location_id[0] == '\0') continue;
            if(rows[i].location_name != NULL
                && rows[i].location_name[0] != '\0'
                && rows[i].location_name_lang != NULL
                && rows[i].location_name_lang[0] != '\0') {
                (void)SDL_snprintf(out, cap, "%s", rows[i].location_name);
            }
            else {
                (void)SDL_snprintf(out, cap, "%s", rows[i].location_code);
            }
            break;
        }
    }
    hc_arena_free(&a);
}

static const char *unit_status_key(const char *status)
{
    if(strcmp(status, "in_use") == 0) return "unit.status.in_use";
    if(strcmp(status, "lost") == 0) return "unit.status.lost";
    if(strcmp(status, "retired") == 0) return "unit.status.retired";
    if(strcmp(status, "unsorted") == 0) return "unit.status.unsorted";
    return "unit.status.in_stock";
}

static void op_load_lots_and_units(void)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_stock_row *rows = NULL;
    size_t n = 0, total = 0;
    op_lot_n = 0;
    op_unit_n = 0;
    op_stock_summary[0] = '\0';
    const char *unit = unit_short(ui_stock_ctx.kind_unit);
    ui_query_init(&q, 0, HC_VIEW_PAGE_MAX);
    if(!hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) return;
    char loc_ids[8][64], loc_names[8][160];
    long long loc_qty[8];
    size_t n_loc = 0;
    if(net_view_stock(&q, ui_stock_ctx.kind_id, &a, &rows, &n, &total)) {
        long long all = 0;
        for(size_t i = 0; i < n; i++) {
            const hc_view_stock_row *r = &rows[i];
            all += r->qty;
            if(r->location_id[0] != '\0') {
                size_t li = n_loc;
                for(size_t k = 0; k < n_loc; k++) {
                    if(strcmp(loc_ids[k], r->location_id) == 0) {
                        li = k;
                        break;
                    }
                }
                if(li == n_loc && n_loc < 8u) {
                    (void)SDL_snprintf(loc_ids[li], sizeof(loc_ids[li]), "%s",
                        r->location_id);
                    if(r->location_name != NULL && r->location_name[0] != '\0'
                        && r->location_name_lang != NULL
                        && r->location_name_lang[0] != '\0') {
                        (void)SDL_snprintf(loc_names[li],
                            sizeof(loc_names[li]), "%s", r->location_name);
                    }
                    else {
                        (void)SDL_snprintf(loc_names[li],
                            sizeof(loc_names[li]), "%s", r->location_code);
                    }
                    loc_qty[li] = 0;
                    n_loc++;
                }
                if(li < n_loc) loc_qty[li] += r->qty;
            }
            if(r->lot_id[0] != '\0' && op_lot_n < 16u) {
                bool dup = false;
                for(size_t j = 0; j < op_lot_n; j++) {
                    if(strcmp(op_lot_ids[j], r->lot_id) == 0) dup = true;
                }
                if(!dup) {
                    (void)SDL_snprintf(op_lot_ids[op_lot_n],
                        sizeof(op_lot_ids[0]), "%s", r->lot_id);
                    char label[192], ex[96];
                    if(r->lot_batch[0] != '\0') {
                        (void)SDL_snprintf(label, sizeof(label), "%s",
                            r->lot_batch);
                    }
                    else {
                        (void)SDL_snprintf(label, sizeof(label), "%s",
                            T("lot.unnamed"));
                    }
                    if(r->lot_expires_on[0] != '\0') {
                        fmt_date(ex, sizeof(ex), r->lot_expires_on);
                        const size_t ll = strlen(label);
                        (void)SDL_snprintf(label + ll, sizeof(label) - ll,
                            ", %s %s", T("stock.until"), ex);
                    }
                    bool dup_label = true;
                    size_t suffix = 2;
                    while(dup_label) {
                        dup_label = false;
                        for(size_t j = 0; j < op_lot_n; j++) {
                            if(strcmp(op_lot_labels[j], label) == 0) {
                                dup_label = true;
                                break;
                            }
                        }
                        if(dup_label) {
                            char base[160];
                            (void)SDL_snprintf(base, sizeof(base), "%s",
                                label);
                            size_t bl = 0;
                            while(base[bl] != '\0' && base[bl] != ',') bl++;
                            base[bl] = '\0';
                            (void)SDL_snprintf(label, sizeof(label), "%s (%zu)",
                                base, suffix++);
                        }
                    }
                    (void)SDL_snprintf(op_lot_labels[op_lot_n],
                        sizeof(op_lot_labels[0]), "%s", label);
                    op_lot_n++;
                }
            }
            if(r->unit_id[0] != '\0' && op_unit_n < 16u) {
                (void)SDL_snprintf(op_unit_ids[op_unit_n],
                    sizeof(op_unit_ids[0]), "%s", r->unit_id);
                char label[192], idbuf[96];
                if(r->unit_serial[0] != '\0') {
                    (void)SDL_snprintf(idbuf, sizeof(idbuf), "%s",
                        r->unit_serial);
                }
                else {
                    (void)SDL_snprintf(idbuf, sizeof(idbuf), "%s %zu",
                        T("unit.item"), op_unit_n + 1u);
                }
                (void)SDL_snprintf(label, sizeof(label), "%s — %s%s%s",
                    idbuf, T(unit_status_key(r->unit_status)),
                    r->location_code[0] != '\0' ? " (" : "",
                    r->location_code[0] != '\0' ? r->location_code : "");
                if(r->location_code[0] != '\0') {
                    const size_t ll = strlen(label);
                    (void)SDL_snprintf(label + ll, sizeof(label) - ll, ")");
                }
                (void)SDL_snprintf(op_unit_labels[op_unit_n],
                    sizeof(op_unit_labels[0]), "%s", label);
                op_unit_n++;
            }
        }
        char total_txt[64], prefix[240];
        fmt_number(total_txt, sizeof(total_txt), all);
        const hc_i18n_arg ha[] = {
            { "qty", total_txt }, { "unit", unit }
        };
        ui_fmt(prefix, sizeof(prefix), "op.on_hand", ha, 2u);
        size_t used = (size_t)SDL_snprintf(op_stock_summary,
            sizeof(op_stock_summary), "%s", prefix);
        for(size_t k = 0; k < n_loc && k < 6u; k++) {
            char qs[64];
            fmt_number(qs, sizeof(qs), loc_qty[k]);
            if(used + 4u < sizeof(op_stock_summary)) {
                used += (size_t)SDL_snprintf(op_stock_summary + used,
                    sizeof(op_stock_summary) - used, "%s%s: %s %s",
                    k == 0 ? " — " : " · ", loc_names[k], qs, unit);
            }
        }
    }
    hc_arena_free(&a);
}

static lv_obj_t * op_add_lot_dropdown(lv_obj_t *body)
{
    char options[4096];
    size_t used = 0;
    used += (size_t)SDL_snprintf(options, sizeof(options), "%s",
        T("lot.none"));
    for(size_t i = 0; i < op_lot_n && i < 16u; i++) {
        used += (size_t)SDL_snprintf(options + used, sizeof(options) - used,
            "\n%s", op_lot_labels[i]);
    }
    lv_obj_t *dd = ui_dropdown_options(body, T("form.label.lot_optional"),
        options, 0);
    return dd;
}

static void op_out_qty_labels_update(void)
{
    if(op_out_qty_cap == NULL) return;
    char unit[24];
    hc_view_query q;
    char id[64];
    ui_query_init(&q, 0, 1);
    if(op_out_kind_ta != NULL
        && net_view_find_kind_unit(&q,
            ui_picker_text(op_out_kind_ta), id, sizeof(id),
            unit, sizeof(unit))) {
        ui_label_suffix(op_out_qty_cap, T("form.label.output_qty"),
            unit_short(unit));
    }
    else {
        lv_label_set_text(op_out_qty_cap, T("form.label.output_qty"));
    }
}

static void op_out_kind_cb(lv_event_t *e)
{
    (void)e;
    op_out_qty_labels_update();
}

static void build_stock_op(void)
{
    static const char *const titles[] = {
        "op.title.count", "op.title.in", "op.title.out", "op.title.move",
        "op.title.lot_open", "op.title.unit_move", "op.title.transform"
    };
    const ui_stock_op_t op = ui_stock_ctx.op;
    lv_obj_t *body = ui_page_open(T(titles[op]), true, true);
    op_place_ta = op_from_ta = op_to_ta = op_qty_ta = NULL;
    op_lot_dd = op_reason_dd = op_unit_dd = NULL;
    op_out_kind_ta = op_out_qty_ta = op_out_place_ta = NULL;
    op_status = NULL;
    op_load_lots_and_units();

    lv_obj_t *card = ui_card(body);
    ui_caption(card, T("op.kind"));
    ui_heading(card, ui_stock_ctx.kind_name);
    if(op_stock_summary[0] != '\0') ui_caption(card, op_stock_summary);

    char place0[128];
    first_place_for_kind(place0, sizeof(place0));
    if(op == STOCK_OP_LOT_OPEN) {
        ui_caption(body, T("op.lot_choose"));
        if(op_lot_n == 0) {
            ui_caption(body, T("op.no_lots"));
            return;
        }
        op_lot_dd = op_add_lot_dropdown(body);
        op_status = ui_status_label(body);
        ui_page_footer(T("op.save"), op_save_cb, NULL, BTN_PRIMARY);
        return;
    }
    if(op == STOCK_OP_UNIT_MOVE) {
        ui_caption(body, T("op.unit_choose"));
        if(op_unit_n == 0) {
            ui_caption(body, T("op.no_units"));
            return;
        }
        char options[4096];
        size_t used = 0;
        options[0] = '\0';
        for(size_t i = 0; i < op_unit_n; i++) {
            used += (size_t)SDL_snprintf(options + used,
                sizeof(options) - used, "%s%s", i > 0 ? "\n" : "",
                op_unit_labels[i]);
        }
        op_unit_dd = ui_dropdown_options(body, NULL, options, 0);
        ui_select_set_title(op_unit_dd, T("op.unit_choose"));
        op_to_ta = ui_picker(body, T("form.label.to"), PICK_LOCATION, "");
        op_place_ta = op_to_ta;
        op_status = ui_status_label(body);
        ui_page_footer(T("op.save"), op_save_cb, NULL, BTN_PRIMARY);
        return;
    }
    if(op == STOCK_OP_MOVE) {
        op_from_ta = ui_picker(body, T("form.label.from"), PICK_LOCATION,
            place0);
        op_to_ta = ui_picker(body, T("form.label.to"), PICK_LOCATION, "");
    }
    else if(op == STOCK_OP_TRANSFORM) {
        op_place_ta = ui_picker(body, T("form.label.from"), PICK_LOCATION,
            place0);
    }
    else if(op == STOCK_OP_COUNT || op == STOCK_OP_IN || op == STOCK_OP_OUT) {
        op_place_ta = ui_picker(body, T("op.place"), PICK_LOCATION, place0);
    }
    if(op == STOCK_OP_COUNT || op == STOCK_OP_IN || op == STOCK_OP_OUT
        || op == STOCK_OP_MOVE || op == STOCK_OP_TRANSFORM) {
        lv_obj_t *cap = ui_caption(body, "");
        ui_label_suffix(cap, op == STOCK_OP_COUNT ? T("op.qty_actual")
            : T("op.qty"), unit_short(ui_stock_ctx.kind_unit));
        op_qty_ta = ui_textarea(body, "", T("op.qty_placeholder"), HC_INPUT_INT, 12,
            false);
    }
    if(op_lot_n > 0 && op != STOCK_OP_LOT_OPEN) {
        op_lot_dd = op_add_lot_dropdown(body);
    }
    if(op == STOCK_OP_IN || op == STOCK_OP_OUT) {
        if(op == STOCK_OP_IN) {
            op_reason_dd = ui_dropdown_keys(body, T("form.label.reason"),
                op_in_keys, 4, 0);
        }
        else {
            op_reason_dd = ui_dropdown_keys(body, T("form.label.reason"),
                op_out_keys, 6, 0);
        }
    }
    if(op == STOCK_OP_TRANSFORM) {
        ui_heading(body, T("op.transform.output"));
        op_out_kind_ta = ui_picker(body, T("form.label.output_kind"),
            PICK_KIND, "");
        lv_obj_add_event_cb(op_out_kind_ta, op_out_kind_cb,
            LV_EVENT_VALUE_CHANGED, NULL);
        op_out_qty_cap = ui_caption(body, "");
        op_out_qty_labels_update();
        op_out_qty_ta = ui_textarea(body, "", T("op.qty_placeholder"), HC_INPUT_INT,
            12, false);
        op_out_place_ta = ui_picker(body, T("form.label.output_place"),
            PICK_LOCATION, place0);
    }
    op_status = ui_status_label(body);
    ui_page_footer(T("op.save"), op_save_cb, NULL, BTN_PRIMARY);
}

/* ---------------- page dispatch ---------------- */

void stock_show(ui_page_t page)
{
    if(page == PAGE_STOCK) build_stock_root();
    else if(page == PAGE_STOCK_ITEM) build_stock_item();
    else build_stock_op();
}

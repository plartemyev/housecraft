/* ui_shop.c — the Shopping destination: the wish list, the purchase draft
 * (a real cart), orders in transit and their pay / deliver / cancel actions. */

#include "ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINES 64U

typedef struct {
    char kind_id[64];
    char kind_name[160];
    char kind_unit[24];
    long long qty;
    char price_text[32];
} pline_t;

static pline_t plines[MAX_LINES];
static size_t plines_n;
static char pur_pay[UI_TEXT_MAX];
static char pur_exp[UI_TEXT_MAX];
static char pur_place[UI_TEXT_MAX];
static char pur_wish_id[64];

static char add_kind_id[64];
static char add_kind_name[160];
static char add_wish_id[64];
static char add_kind_text[160];
static char add_qty_text[16] = "1";
static int deliver_sel = -1;

static const char *wish_status_key(const char *status)
{
    if(strcmp(status, "wanted") == 0) return "wish.status.wanted";
    if(strcmp(status, "ordered") == 0) return "wish.status.ordered";
    if(strcmp(status, "received") == 0) return "wish.status.received";
    if(strcmp(status, "cancelled") == 0) return "wish.status.cancelled";
    return NULL;
}

static const char *order_status_key(const char *status)
{
    if(strcmp(status, "open") == 0) return "order.status.open";
    if(strcmp(status, "partially delivered") == 0)
        return "order.status.partial";
    if(strcmp(status, "delivered") == 0) return "order.status.delivered";
    if(strcmp(status, "cancelled") == 0) return "order.status.cancelled";
    if(strcmp(status, "refunded") == 0) return "order.status.refunded";
    return NULL;
}

static void order_status_text(const char *status, char *out, size_t cap)
{
    const char *key = order_status_key(status);
    (void)SDL_snprintf(out, cap, "%s", key != NULL ? T(key) : status);
}

static void wish_status_text(const char *status, char *out, size_t cap)
{
    const char *key = wish_status_key(status);
    (void)SDL_snprintf(out, cap, "%s", key != NULL ? T(key) : status);
}

static bool account_by_name(const char *text, char id[64],
    long long *exp_out, char currency[16])
{
    hc_view_query q;
    if(id != NULL) id[0] = '\0';
    if(currency != NULL) currency[0] = '\0';
    if(exp_out != NULL) *exp_out = 2;
    char idbuf[64];
    char *idp = id != NULL ? id : idbuf;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, text, idp, 64, exp_out)) return false;
    if(currency != NULL) {
        hc_arena a;
        hc_view_query qa;
        const hc_view_account *rows = NULL;
        size_t n = 0, total = 0;
        ui_query_init(&qa, 0, 64);
        if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
            if(net_view_accounts(&qa, &a, &rows, &n, &total)) {
                for(size_t i = 0; i < n; i++) {
                    if(strcmp(rows[i].id, idp) == 0) {
                        (void)SDL_snprintf(currency, 16, "%s",
                            rows[i].currency);
                        break;
                    }
                }
            }
            hc_arena_free(&a);
        }
    }
    return true;
}

static void minor_to_major_text(long long minor, long long exp, char *out,
    size_t cap)
{
    const bool neg = minor < 0;
    unsigned long long mag = neg
        ? (unsigned long long)(-(minor + 1)) + 1u : (unsigned long long)minor;
    unsigned long long p = 1;
    for(long long i = 0; i < exp && i < 9; i++) p *= 10u;
    if(exp <= 0) {
        (void)SDL_snprintf(out, cap, "%s%llu", neg ? "-" : "", mag);
        return;
    }
    const char sep = strcmp(ui_locale, "ru") == 0 ? ',' : '.';
    (void)SDL_snprintf(out, cap, "%s%llu%c%0*llu", neg ? "-" : "",
        mag / p, sep, (int)exp, mag % p);
}

static bool kind_unit_from_text(const char *text, char unit[24])
{
    if(text == NULL || text[0] == '\0') return false;
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    char id[64];
    return net_view_find_kind_unit(&q, text, id, sizeof(id), unit, 24);
}

static void format_price_text(char *out, size_t cap, const char *raw,
    const char *currency, long long *exponent)
{
    long long minor = 0;
    if(currency != NULL && currency[0] != '\0' && exponent != NULL
        && ui_parse_amount(raw, *exponent, &minor)) {
        fmt_money(out, cap, minor, currency, *exponent);
        return;
    }
    (void)SDL_snprintf(out, cap, "%s", raw != NULL ? raw : "");
}

static lv_obj_t * row_button(lv_obj_t *parent, const char *text,
    lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(b, bridge_dp(56), 0);
    lv_obj_set_style_bg_color(b, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(b, ui_col_border(), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_radius(b, bridge_dp(10), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, bridge_dp(12), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text != NULL ? text : "");
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(l, ui_col_text(), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(l, bridge_font_body(), 0);
    }
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    if(cb != NULL) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    bridge_group_add(b);
    return b;
}

/* ---------------- shopping root ---------------- */

static lv_obj_t * wish_dyn;
static lv_obj_t * order_dyn;
static lv_obj_t * order_hist_dyn;
static bool shop_seen_valid;
static uint64_t shop_seen_events;
static char wish_click_ids[12][64];
static char order_click_ids[12][64];

static void wish_row_cb(lv_event_t *e)
{
    char *id = (char *)lv_event_get_user_data(e);
    if(id == NULL || id[0] == '\0') return;
    (void)SDL_snprintf(ui_wish_id, sizeof(ui_wish_id), "%s", id);
    ui_go(PAGE_WISH_ITEM);
}

static void order_row_cb(lv_event_t *e)
{
    char *id = (char *)lv_event_get_user_data(e);
    if(id == NULL || id[0] == '\0') return;
    (void)SDL_snprintf(ui_order_id, sizeof(ui_order_id), "%s", id);
    ui_go(PAGE_ORDER_DETAIL);
}

static void shop_fill_wishes(void)
{
    if(wish_dyn == NULL) return;
    lv_obj_clean(wish_dyn);
    hc_arena a;
    hc_view_query q;
    const hc_view_wish *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, 32);
    if(!hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) return;
    if(!net_view_wishes(&q, &a, &rows, &n, &total)) {
        ui_caption(wish_dyn, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    size_t shown = 0;
    for(size_t i = 0; i < n && shown < 12; i++) {
        if(strcmp(rows[i].status, "received") == 0
            || strcmp(rows[i].status, "cancelled") == 0) continue;
        char st[64], qty[40], line[320];
        wish_status_text(rows[i].status, st, sizeof(st));
        fmt_number(qty, sizeof(qty), rows[i].qty);
        const char *unit = unit_short(rows[i].base_unit);
        if(rows[i].needed_by[0] != '\0') {
            char dtext[64], by[128];
            fmt_date(dtext, sizeof(dtext), rows[i].needed_by);
            const hc_i18n_arg da[] = { { "date", dtext } };
            ui_fmt(by, sizeof(by), "wish.by_short", da, 1u);
            (void)SDL_snprintf(line, sizeof(line), "%s — %s %s\n%s · %s",
                rows[i].kind_name, qty, unit, st, by);
        }
        else {
            (void)SDL_snprintf(line, sizeof(line), "%s — %s %s\n%s",
                rows[i].kind_name, qty, unit, st);
        }
        (void)SDL_snprintf(wish_click_ids[shown],
            sizeof(wish_click_ids[shown]), "%s", rows[i].id);
        row_button(wish_dyn, line, wish_row_cb, wish_click_ids[shown]);
        shown++;
    }
    if(shown == 0) ui_caption(wish_dyn, T("shop.wishes_empty"));
    hc_arena_free(&a);
}

static void shop_fill_orders(void)
{
    if(order_dyn == NULL) return;
    lv_obj_clean(order_dyn);
    if(order_hist_dyn != NULL) lv_obj_clean(order_hist_dyn);
    hc_arena a;
    hc_view_query q;
    const hc_view_order *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, 32);
    if(!hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) return;
    if(!net_view_orders(&q, &a, &rows, &n, &total)) {
        ui_caption(order_dyn, T("money.no_data"));
        hc_arena_free(&a);
        return;
    }
    size_t active = 0, hist = 0;
    for(size_t i = 0; i < n; i++) {
        const bool open = strcmp(rows[i].status, "open") == 0
            || strcmp(rows[i].status, "partially delivered") == 0;
        if(open && active >= 12) continue;
        if(!open && hist >= 8) continue;
        char what[240] = "";
        {
            hc_view_query lq;
            hc_arena la;
            const hc_view_order_line *lines = NULL;
            size_t ln = 0, lt = 0;
            ui_query_init(&lq, 0, 2);
            if(hc_arena_init(&la, 8u * 1024u, 128u * 1024u)) {
                if(net_view_order_lines(&lq, rows[i].id, &la, &lines, &ln,
                    &lt) && ln > 0) {
                    char qnum[32];
                    fmt_number(qnum, sizeof(qnum), lines[0].qty);
                    const char *unit = unit_short(lines[0].base_unit);
                    if(rows[i].lines > 1u) {
                        char more[32];
                        fmt_number(more, sizeof(more),
                            (long long)(rows[i].lines - 1u));
                        const hc_i18n_arg wa2[] = {
                            { "kind", lines[0].kind_name },
                            { "qty", qnum }, { "unit", unit },
                            { "n", more }
                        };
                        ui_fmt(what, sizeof(what), "order.what_more", wa2,
                            4u);
                    }
                    else {
                        (void)SDL_snprintf(what, sizeof(what), "%s × %s %s",
                            lines[0].kind_name, qnum, unit);
                    }
                }
                hc_arena_free(&la);
            }
        }
        char st[80], amt[80], dt[64], line[420];
        order_status_text(rows[i].status, st, sizeof(st));
        fmt_money(amt, sizeof(amt), rows[i].total_minor, rows[i].currency,
            rows[i].exponent);
        fmt_date(dt, sizeof(dt), rows[i].on);
        if(rows[i].supplier_name[0] != '\0') {
            (void)SDL_snprintf(line, sizeof(line), "%s\n%s · %s · %s · %s",
                what[0] ? what : T("order.default_what"), dt,
                rows[i].supplier_name, st, amt);
        }
        else {
            (void)SDL_snprintf(line, sizeof(line), "%s\n%s · %s · %s",
                what[0] ? what : T("order.default_what"), dt, st, amt);
        }
        if(open) {
            (void)SDL_snprintf(order_click_ids[active],
                sizeof(order_click_ids[active]), "%s", rows[i].id);
            row_button(order_dyn, line, order_row_cb,
                order_click_ids[active]);
            active++;
        }
        else if(order_hist_dyn != NULL) {
            ui_caption(order_hist_dyn, line);
            hist++;
        }
    }
    if(active == 0) ui_caption(order_dyn, T("order.none_active"));
    if(hist == 0 && order_hist_dyn != NULL) {
        ui_caption(order_hist_dyn, T("order.none_history"));
    }
    hc_arena_free(&a);
}

static void shop_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(shop_seen_valid && st.events == shop_seen_events) return;
    shop_seen_events = st.events;
    shop_seen_valid = true;
    shop_fill_wishes();
    shop_fill_orders();
}

static void shop_buy_now_cb(lv_event_t *e)
{
    (void)e;
    if(plines_n == 0) {
        pur_wish_id[0] = '\0';
        pur_pay[0] = '\0';
        pur_exp[0] = '\0';
        pur_place[0] = '\0';
    }
    ui_go(PAGE_PURCHASE);
}

static void shop_wish_add_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_WISH_ADD);
}

static void shop_order_new_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_ORDER_NEW);
}

static void shop_setup_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_SETUP);
}

static bool accounts_empty(void)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;
    bool empty = false;
    ui_query_init(&q, 0, 1);
    if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
        if(net_view_accounts(&q, &a, &rows, &n, &total) && total == 0) {
            empty = true;
        }
        hc_arena_free(&a);
    }
    return empty;
}

static void build_shop_root(void)
{
    lv_obj_t *body = ui_page_open(T("nav.shop"), false, true);
    if(accounts_empty()) {
        lv_obj_t *c = ui_card(body);
        ui_heading(c, T("setup.card_title"));
        ui_text(c, T("setup.card_body"));
        ui_button(c, T("setup.open"), shop_setup_cb, NULL, BTN_PRIMARY);
        return;
    }
    char buy_label[96];
    if(plines_n > 0) {
        ui_fmt_plural(buy_label, sizeof(buy_label), "shop.continue_buy",
            (long long)plines_n);
    }
    else {
        (void)SDL_snprintf(buy_label, sizeof(buy_label), "%s",
            T("shop.buy_now"));
    }
    ui_button(body, buy_label, shop_buy_now_cb, NULL, BTN_PRIMARY);

    lv_obj_t *wcard = ui_card(body);
    ui_heading(wcard, T("shop.wishes_title"));
    wish_dyn = lv_obj_create(wcard);
    lv_obj_set_width(wish_dyn, LV_PCT(100));
    lv_obj_set_height(wish_dyn, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wish_dyn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wish_dyn, 0, 0);
    lv_obj_set_style_pad_row(wish_dyn, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(wish_dyn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wish_dyn, 0, 0);
    lv_obj_set_style_shadow_width(wish_dyn, 0, 0);
    lv_obj_set_scrollable(wish_dyn, false);
    ui_button(wcard, T("wish.add_button"), shop_wish_add_cb, NULL,
        BTN_SECONDARY);

    lv_obj_t *ocard = ui_card(body);
    ui_heading(ocard, T("order.in_transit"));
    order_dyn = lv_obj_create(ocard);
    lv_obj_set_width(order_dyn, LV_PCT(100));
    lv_obj_set_height(order_dyn, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(order_dyn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(order_dyn, 0, 0);
    lv_obj_set_style_pad_row(order_dyn, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(order_dyn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(order_dyn, 0, 0);
    lv_obj_set_style_shadow_width(order_dyn, 0, 0);
    lv_obj_set_scrollable(order_dyn, false);
    ui_button(ocard, T("order.new"), shop_order_new_cb, NULL, BTN_SECONDARY);

    lv_obj_t *hist = ui_disclosure(body, T("order.history"), false);
    order_hist_dyn = lv_obj_create(hist);
    lv_obj_set_width(order_hist_dyn, LV_PCT(100));
    lv_obj_set_height(order_hist_dyn, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(order_hist_dyn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(order_hist_dyn, 0, 0);
    lv_obj_set_style_pad_row(order_hist_dyn, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(order_hist_dyn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(order_hist_dyn, 0, 0);
    lv_obj_set_style_shadow_width(order_hist_dyn, 0, 0);
    lv_obj_set_scrollable(order_hist_dyn, false);

    shop_seen_valid = false;
    ui_timer(shop_timer_cb, 1000, NULL);
    shop_timer_cb(NULL);
}

/* ---------------- purchase draft ---------------- */

static void purchase_reset_fields(void)
{
    char pay[UI_TEXT_MAX], exp[UI_TEXT_MAX], place[UI_TEXT_MAX];
    account_default_names(pay, exp, place);
    if(pur_pay[0] == '\0') (void)SDL_snprintf(pur_pay, sizeof(pur_pay), "%s", pay);
    if(pur_exp[0] == '\0') (void)SDL_snprintf(pur_exp, sizeof(pur_exp), "%s", exp);
    if(pur_place[0] == '\0') (void)SDL_snprintf(pur_place, sizeof(pur_place),
        "%s", place);
}

void shop_purchase_state_reset(void)
{
    plines_n = 0;
    pur_wish_id[0] = '\0';
    pur_pay[0] = '\0';
    pur_exp[0] = '\0';
    pur_place[0] = '\0';
    add_kind_id[0] = '\0';
    add_kind_name[0] = '\0';
    add_wish_id[0] = '\0';
    add_kind_text[0] = '\0';
}

void shop_open_purchase(void)
{
    if(plines_n == 0) {
        pur_wish_id[0] = '\0';
        pur_pay[0] = '\0';
        pur_exp[0] = '\0';
        pur_place[0] = '\0';
    }
    ui_go(PAGE_PURCHASE);
}

void shop_start_add_kind(const char *kind_id, const char *kind_name,
    const char *wish_id)
{
    (void)SDL_snprintf(add_kind_id, sizeof(add_kind_id), "%s",
        kind_id != NULL ? kind_id : "");
    (void)SDL_snprintf(add_kind_name, sizeof(add_kind_name), "%s",
        kind_name != NULL ? kind_name : "");
    (void)SDL_snprintf(add_kind_text, sizeof(add_kind_text), "%s",
        kind_name != NULL ? kind_name : "");
    (void)SDL_snprintf(add_qty_text, sizeof(add_qty_text), "1");
    (void)SDL_snprintf(add_wish_id, sizeof(add_wish_id), "%s",
        wish_id != NULL ? wish_id : "");
    if(wish_id != NULL && wish_id[0] != '\0') {
        (void)SDL_snprintf(pur_wish_id, sizeof(pur_wish_id), "%s", wish_id);
    }
}

void shop_start_add_line(const char *kind_name, long long qty)
{
    (void)SDL_snprintf(add_kind_text, sizeof(add_kind_text), "%s",
        kind_name != NULL ? kind_name : "");
    fmt_number(add_qty_text, sizeof(add_qty_text), qty);
}

static void pline_remove_cb(lv_event_t *e)
{
    const size_t idx = (size_t)(uintptr_t)(void *)lv_event_get_user_data(e);
    if(idx >= plines_n) return;
    for(size_t i = idx + 1u; i < plines_n; i++) {
        plines[i - 1u] = plines[i];
    }
    plines_n--;
    ui_rebuild_page();
}

static void purchase_clear_cb(void *data)
{
    (void)data;
    plines_n = 0;
    pur_wish_id[0] = '\0';
    ui_rebuild_page();
}

static void purchase_clear_ask_cb(lv_event_t *e)
{
    (void)e;
    ui_confirm_open(T("purchase.clear_title"), T("purchase.clear_msg"),
        T("purchase.clear_button"), true, purchase_clear_cb, NULL);
}

static void purchase_add_line_cb(lv_event_t *e)
{
    (void)e;
    add_kind_text[0] = '\0';
    add_kind_id[0] = '\0';
    ui_go(PAGE_PURCHASE_ADD);
}

static void purchase_check_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_PURCHASE_REVIEW);
}

static bool purchase_summary(long long *total_out, char currency[16],
    long long *exp_out)
{
    char pay_id[64];
    long long exp = 2;
    char cur[16];
    if(total_out != NULL) *total_out = 0;
    if(currency != NULL) currency[0] = '\0';
    if(!account_by_name(pur_pay, pay_id, &exp, cur)) return false;
    if(exp_out != NULL) *exp_out = exp;
    if(currency != NULL) (void)SDL_snprintf(currency, 16, "%s", cur);
    long long total = 0;
    for(size_t i = 0; i < plines_n; i++) {
        long long price = 0;
        if(!ui_parse_amount(plines[i].price_text, exp, &price)) return false;
        total += plines[i].qty * price;
    }
    if(total_out != NULL) *total_out = total;
    return true;
}

static lv_obj_t * pur_paste_ta, * pur_paste_status;

static lv_obj_t * multiline_textarea(lv_obj_t *parent, const char *placeholder,
    uint32_t max_len)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, false);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_set_height(ta, bridge_dp(130));
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_max_length(ta, max_len);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(ta, bridge_font_body(), 0);
    }
    lv_obj_set_style_text_color(ta, ui_col_text(), 0);
    lv_obj_set_style_bg_color(ta, ui_col_card(), 0);
    lv_obj_set_style_border_color(ta, ui_col_border(), 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_radius(ta, bridge_dp(8), 0);
    lv_obj_set_style_pad_all(ta, bridge_dp(8), 0);
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static void purchase_paste_cb(lv_event_t *e)
{
    (void)e;
    const char *all = lv_textarea_get_text(pur_paste_ta);
    char line[256], pay_id[64];
    long long exp = 2;
    size_t used = 0, parsed = 0, line_no = 0;
    static pline_t tmp[MAX_LINES];
    if(!account_by_name(pur_pay, pay_id, &exp, NULL)) exp = 2;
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
            if(parsed >= MAX_LINES) {
                ui_status_set(pur_paste_status, T("basket.too_many"), 2);
                return;
            }
            char *sep1 = strchr(l, '|');
            if(sep1 == NULL) sep1 = strchr(l, ';');
            char *sep2 = sep1 != NULL ? strchr(sep1 + 1, '|') : NULL;
            if(sep2 == NULL && sep1 != NULL) sep2 = strchr(sep1 + 1, ';');
            char nbuf[24], msg[200];
            (void)SDL_snprintf(nbuf, sizeof(nbuf), "%zu", line_no);
            const hc_i18n_arg na[] = { { "n", nbuf } };
            if(sep1 == NULL || sep2 == NULL) {
                ui_fmt(msg, sizeof(msg), "purchase.paste_line_error", na, 1u);
                ui_status_set(pur_paste_status, msg, 2);
                return;
            }
            *sep1 = '\0';
            *sep2 = '\0';
            char kbuf[160], qbuf[32], pbuf[32], kind_id[64];
            ui_trim_copy(l, kbuf, sizeof(kbuf));
            ui_trim_copy(sep1 + 1, qbuf, sizeof(qbuf));
            ui_trim_copy(sep2 + 1, pbuf, sizeof(pbuf));
            hc_view_query q;
            ui_query_init(&q, 0, 1);
            long long qty = 0, price = 0;
            char *end = NULL;
            char kind_unit[24];
            if(kbuf[0] == '\0' || qbuf[0] == '\0' || pbuf[0] == '\0'
                || !net_view_find_kind_unit(&q, kbuf, kind_id,
                    sizeof(kind_id), kind_unit, sizeof(kind_unit))) {
                ui_fmt(msg, sizeof(msg), "purchase.paste_line_error", na, 1u);
                ui_status_set(pur_paste_status, msg, 2);
                return;
            }
            errno = 0;
            qty = strtoll(qbuf, &end, 10);
            if(errno != 0 || end == qbuf || *end != '\0' || qty <= 0
                || !ui_parse_amount(pbuf, exp, &price) || price <= 0) {
                ui_fmt(msg, sizeof(msg), "purchase.paste_line_error", na, 1u);
                ui_status_set(pur_paste_status, msg, 2);
                return;
            }
            pline_t *nl = &tmp[parsed++];
            memset(nl, 0, sizeof(*nl));
            (void)SDL_snprintf(nl->kind_id, sizeof(nl->kind_id), "%s", kind_id);
            (void)SDL_snprintf(nl->kind_name, sizeof(nl->kind_name), "%s",
                kbuf);
            (void)SDL_snprintf(nl->kind_unit, sizeof(nl->kind_unit), "%s",
                kind_unit);
            nl->qty = qty;
            (void)SDL_snprintf(nl->price_text, sizeof(nl->price_text), "%s",
                pbuf);
        }
        if(*p == '\0') break;
    }
    if(parsed == 0) {
        ui_status_set(pur_paste_status, T("purchase.paste_line_error"), 2);
        return;
    }
    for(size_t i = 0; i < parsed && plines_n < MAX_LINES; i++) {
        plines[plines_n++] = tmp[i];
    }
    char done[160], num[24];
    fmt_number(num, sizeof(num), (long long)parsed);
    const hc_i18n_arg da[] = { { "n", num } };
    ui_fmt(done, sizeof(done), "purchase.paste_done", da, 1u);
    ui_flash(done);
    ui_rebuild_page();
}

static void format_cart_line(char *out, size_t cap, const pline_t *l,
    const char *cur, long long exp, bool stacked)
{
    char qnum[40], price[96];
    fmt_number(qnum, sizeof(qnum), l->qty);
    format_price_text(price, sizeof(price), l->price_text, cur, &exp);
    const char *unit = unit_short(l->kind_unit);
    if(stacked) {
        if(unit[0] != '\0') {
            (void)SDL_snprintf(out, cap, "%s — %s %s\n%s", l->kind_name,
                qnum, unit, price);
        }
        else {
            (void)SDL_snprintf(out, cap, "%s — %s\n%s", l->kind_name, qnum,
                price);
        }
        return;
    }
    if(unit[0] != '\0') {
        (void)SDL_snprintf(out, cap, "%s — %s %s × %s", l->kind_name, qnum,
            unit, price);
    }
    else {
        (void)SDL_snprintf(out, cap, "%s — %s × %s", l->kind_name, qnum,
            price);
    }
}

static void build_purchase(void)
{
    lv_obj_t *body = ui_page_open(T("purchase.title"), true, true);
    if(accounts_empty()) {
        lv_obj_t *c = ui_card(body);
        ui_text(c, T("setup.card_body"));
        ui_button(c, T("setup.open"), shop_setup_cb, NULL, BTN_PRIMARY);
        return;
    }
    purchase_reset_fields();
    lv_obj_t *where = ui_card(body);
    ui_heading(where, T("purchase.where"));
    (void)ui_picker_options(where, T("basket.paying"), PICK_ACCOUNT, pur_pay,
        pur_pay, sizeof(pur_pay));
    (void)ui_picker_options(where, T("basket.expense"), PICK_EXPENSE, pur_exp,
        pur_exp, sizeof(pur_exp));
    (void)ui_picker_options(where, T("basket.place"), PICK_LOCATION,
        pur_place, pur_place, sizeof(pur_place));

    long long sum_total = 0, exp = 2;
    char cur[16] = "";
    bool have_sum = plines_n > 0 && purchase_summary(&sum_total, cur, &exp);
    lv_obj_t *cart = ui_card(body);
    ui_heading(cart, T("purchase.cart"));
    if(plines_n == 0) {
        ui_caption(cart, T("purchase.empty_hint"));
    }
    for(size_t i = 0; i < plines_n; i++) {
        char line[320];
        format_cart_line(line, sizeof(line), &plines[i],
            have_sum ? cur : NULL, exp, true);
        lv_obj_t *row = ui_row(cart);
        lv_obj_t *lbl = ui_text(row, line);
        lv_obj_set_flex_grow(lbl, 1);
        (void)ui_button_pct(row, T("ui.remove"), pline_remove_cb,
            (void *)(uintptr_t)i, BTN_QUIET, 32);
    }
    if(have_sum) {
        char total_txt[96], line[160];
        fmt_money(total_txt, sizeof(total_txt), sum_total, cur, exp);
        const hc_i18n_arg a[] = { { "total", total_txt } };
        ui_fmt(line, sizeof(line), "purchase.total", a, 1u);
        ui_heading(cart, line);
    }

    lv_obj_t *paste = ui_disclosure(body, T("purchase.paste_title"), false);
    ui_caption(paste, T("purchase.paste_hint"));
    pur_paste_ta = multiline_textarea(paste, T("purchase.paste_hint"), 4000);
    ui_button(paste, T("purchase.paste_add"), purchase_paste_cb, NULL,
        BTN_SECONDARY);
    pur_paste_status = ui_status_label(paste);

    if(plines_n > 0) {
        ui_button(body, T("purchase.add_line"), purchase_add_line_cb, NULL,
            BTN_SECONDARY);
        ui_button(body, T("purchase.clear"), purchase_clear_ask_cb, NULL,
            BTN_QUIET);
        ui_page_footer(T("purchase.check"), purchase_check_cb, NULL,
            BTN_PRIMARY);
    }
    else {
        ui_page_footer(T("purchase.add_line"), purchase_add_line_cb, NULL,
            BTN_PRIMARY);
    }
}

/* The add-line page keeps its own pointers in statics for its callback. */
static lv_obj_t *pal_kind_ta, *pal_qty_ta, *pal_price_ta, *pal_status;
static lv_obj_t *pal_qty_cap, *pal_price_cap;

static void purchase_add_labels_update(void)
{
    if(pal_qty_cap != NULL) {
        char unit[24];
        if(pal_kind_ta != NULL
            && kind_unit_from_text(ui_picker_text(pal_kind_ta), unit)) {
            ui_label_suffix(pal_qty_cap, T("form.label.qty"), unit_short(unit));
        }
        else {
            lv_label_set_text(pal_qty_cap, T("form.label.qty"));
        }
    }
    if(pal_price_cap != NULL) {
        char cur[16] = "";
        long long exp = 2;
        (void)account_by_name(pur_pay, NULL, &exp, cur);
        ui_label_suffix(pal_price_cap, T("form.label.unit_price"), cur);
    }
}

static void purchase_add_labels_cb(lv_event_t *e)
{
    (void)e;
    purchase_add_labels_update();
}

static void purchase_add_real_cb(lv_event_t *e)
{
    (void)e;
    char kind_text[160], qty_text[32], price_text[32], kind_id[64];
    long long pay_exp = 2;
    char pay_cur[16];
    long long exp = 2, qty = 0, price = 0;
    ui_trim_copy(ui_picker_text(pal_kind_ta), kind_text,
        sizeof(kind_text));
    ui_trim_copy(lv_textarea_get_text(pal_qty_ta), qty_text, sizeof(qty_text));
    ui_trim_copy(lv_textarea_get_text(pal_price_ta), price_text,
        sizeof(price_text));
    ui_field_error(pal_kind_ta, false);
    ui_field_error(pal_qty_ta, false);
    ui_field_error(pal_price_ta, false);
    if(kind_text[0] == '\0') {
        ui_field_error(pal_kind_ta, true);
        ui_status_set(pal_status, T("form.err.fill"), 2);
        return;
    }
    if(qty_text[0] == '\0') {
        ui_field_error(pal_qty_ta, true);
        ui_status_set(pal_status, T("form.err.fill"), 2);
        return;
    }
    if(price_text[0] == '\0') {
        ui_field_error(pal_price_ta, true);
        ui_status_set(pal_status, T("form.err.fill"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    char kind_unit[24];
    if(!net_view_find_kind_unit(&q, kind_text, kind_id, sizeof(kind_id),
        kind_unit, sizeof(kind_unit))) {
        ui_field_error(pal_kind_ta, true);
        ui_status_set(pal_status, T("form.status.kind_not_found"), 2);
        return;
    }
    char *end = NULL;
    errno = 0;
    qty = strtoll(qty_text, &end, 10);
    if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
        ui_field_error(pal_qty_ta, true);
        ui_status_set(pal_status, T("form.err.positive_qty"), 2);
        return;
    }
    (void)pay_exp;
    (void)pay_cur;
    if(!account_by_name(pur_pay, NULL, &exp, NULL)) exp = 2;
    if(!ui_parse_amount(price_text, exp, &price) || price <= 0) {
        ui_field_error(pal_price_ta, true);
        ui_status_set(pal_status, T("form.status.bad_price"), 2);
        return;
    }
    if(plines_n >= MAX_LINES) {
        ui_status_set(pal_status, T("basket.too_many"), 2);
        return;
    }
    pline_t *l = &plines[plines_n++];
    memset(l, 0, sizeof(*l));
    (void)SDL_snprintf(l->kind_id, sizeof(l->kind_id), "%s", kind_id);
    (void)SDL_snprintf(l->kind_name, sizeof(l->kind_name), "%s", kind_text);
    (void)SDL_snprintf(l->kind_unit, sizeof(l->kind_unit), "%s", kind_unit);
    l->qty = qty;
    (void)SDL_snprintf(l->price_text, sizeof(l->price_text), "%s",
        price_text);
    add_kind_text[0] = '\0';
    add_kind_id[0] = '\0';
    (void)SDL_snprintf(add_qty_text, sizeof(add_qty_text), "1");
    ui_back();
}

static void build_purchase_add(void)
{
    lv_obj_t *body = ui_page_open(T("purchase.add_title"), true, true);
    ui_caption(body, T("purchase.add_hint"));
    pal_kind_ta = ui_picker(body, T("form.label.kind"), PICK_KIND,
        add_kind_text);
    lv_obj_add_event_cb(pal_kind_ta, purchase_add_labels_cb,
        LV_EVENT_VALUE_CHANGED, NULL);
    pal_qty_cap = ui_caption(body, "");
    pal_qty_ta = ui_textarea(body, add_qty_text, T("op.qty_placeholder"),
        HC_INPUT_INT, 9, false);
    pal_price_cap = ui_caption(body, "");
    pal_price_ta = ui_textarea(body, "", NULL, HC_INPUT_DECIMAL, 16, false);
    purchase_add_labels_update();
    ui_button(body, T("purchase.add_button"), purchase_add_real_cb, NULL,
        BTN_PRIMARY);
    pal_status = ui_status_label(body);
    if(add_kind_text[0] != '\0') ui_picker_refresh_all();
}

static bool purchase_resolve(char pay_id[64], char exp_id[64],
    char inbox_id[64], char currency[16], long long *exp_out,
    long long prices[64], long long *total_out)
{
    char err[256];
    (void)err;
    if(!account_by_name(pur_pay, pay_id, exp_out, currency)) return false;
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, pur_exp, exp_id, 64, NULL))
        return false;
    if(pur_place[0] == '\0') {
        if(!net_view_inbox(inbox_id, 64)) return false;
    }
    else if(!net_view_find_location(pur_place, inbox_id, 64)) {
        return false;
    }
    long long total = 0;
    for(size_t i = 0; i < plines_n; i++) {
        long long price = 0;
        if(!ui_parse_amount(plines[i].price_text, *exp_out, &price)) {
            return false;
        }
        prices[i] = price;
        total += plines[i].qty * price;
    }
    if(total_out != NULL) *total_out = total;
    return true;
}

static void purchase_whatif_cb(lv_event_t *e)
{
    (void)e;
    char pay_id[64], exp_id[64], inbox_id[64], cur[16], amt[40];
    long long exp = 2, prices[64], total = 0;
    if(!purchase_resolve(pay_id, exp_id, inbox_id, cur, &exp, prices,
        &total)) {
        return;
    }
    minor_to_major_text(total, exp, amt, sizeof(amt));
    whatif_set_context(amt, pur_pay);
    ui_go(PAGE_WHATIF);
}

static void purchase_confirm_cb(lv_event_t *e)
{
    (void)e;
    char pay_id[64], exp_id[64], inbox_id[64], cur[16], err[256], date[11];
    char why[UI_STATUS_LEN], total_txt[96];
    long long exp = 2, prices[64], total = 0;
    const char *kinds[64];
    long long qtys[64];
    if(plines_n == 0) return;
    if(!purchase_resolve(pay_id, exp_id, inbox_id, cur, &exp, prices,
        &total)) {
        ui_flash_err(T("purchase.resolve_failed"));
        ui_rebuild_page();
        return;
    }
    for(size_t i = 0; i < plines_n; i++) {
        kinds[i] = plines[i].kind_id;
        qtys[i] = plines[i].qty;
    }
    plat_today(date);
    if(!net_record_basket(pay_id, exp_id, inbox_id, date, kinds, qtys,
        prices, plines_n, err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_flash_err(why);
        ui_rebuild_page();
        return;
    }
    if(pur_wish_id[0] != '\0') {
        char werr[128];
        (void)net_record_wish_status(pur_wish_id, "received", werr,
            sizeof(werr));
    }
    (void)SDL_snprintf(ui_pref_paying, sizeof(ui_pref_paying), "%s", pur_pay);
    (void)SDL_snprintf(ui_pref_expense, sizeof(ui_pref_expense), "%s",
        pur_exp);
    (void)SDL_snprintf(ui_pref_place, sizeof(ui_pref_place), "%s", pur_place);
    ui_prefs_save();
    fmt_money(total_txt, sizeof(total_txt), total, cur, exp);
    const hc_i18n_arg a[] = { { "total", total_txt } };
    char msg[220];
    ui_fmt(msg, sizeof(msg), "basket.done", a, 1u);
    plines_n = 0;
    pur_wish_id[0] = '\0';
    add_kind_text[0] = '\0';
    ui_flash(msg);
    ui_switch_tab(TAB_SHOP);
}

static void build_purchase_review(void)
{
    lv_obj_t *body = ui_page_open(T("purchase.review_title"), true, true);
    char pay_id[64], exp_id[64], inbox_id[64], cur[16], total_txt[96];
    long long exp = 2, prices[64], total = 0;
    lv_obj_t *summary = ui_card(body);
    ui_heading(summary, T("purchase.review_heading"));
    if(plines_n == 0) {
        ui_caption(summary, T("purchase.empty_hint"));
        return;
    }
    if(!purchase_resolve(pay_id, exp_id, inbox_id, cur, &exp, prices,
        &total)) {
        (void)ui_label(summary, T("purchase.resolve_failed"),
            bridge_font_caption(), ui_col_err(), true);
        return;
    }
    for(size_t i = 0; i < plines_n; i++) {
        char line[320];
        format_cart_line(line, sizeof(line), &plines[i], cur, exp, false);
        ui_text(summary, line);
    }
    fmt_money(total_txt, sizeof(total_txt), total, cur, exp);
    {
        char line[200];
        const hc_i18n_arg a[] = { { "total", total_txt } };
        ui_fmt(line, sizeof(line), "purchase.total", a, 1u);
        ui_heading(summary, line);
    }
    ui_caption(summary, T("purchase.pay_caption"));
    ui_text(summary, pur_pay);
    ui_caption(summary, T("purchase.expense_caption"));
    ui_text(summary, pur_exp);
    ui_caption(summary, T("purchase.place_caption"));
    ui_text(summary, pur_place[0] != '\0' ? pur_place
        : T("setup.inbox_default"));

    ui_button(body, T("whatif.open"), purchase_whatif_cb, NULL,
        BTN_SECONDARY);
    ui_button(body, T("purchase.confirm"), purchase_confirm_cb, NULL,
        BTN_PRIMARY);
    (void)build_purchase;
}

/* ---------------- wish list item ---------------- */

static void wish_buy_cb(lv_event_t *e)
{
    (void)e;
    /* look up the wish again */
    hc_arena a;
    hc_view_query q;
    const hc_view_wish *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, 64);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        if(net_view_wishes(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(strcmp(rows[i].id, ui_wish_id) == 0) {
                    char kname[160];
                    (void)SDL_snprintf(kname, sizeof(kname), "%s",
                        rows[i].kind_name);
                    shop_start_add_kind(rows[i].kind_id, kname, rows[i].id);
                    shop_start_add_line(kname, rows[i].qty);
                    hc_arena_free(&a);
                    ui_switch_tab(TAB_SHOP);
                    ui_go(PAGE_PURCHASE);
                    ui_go(PAGE_PURCHASE_ADD);
                    return;
                }
            }
        }
        hc_arena_free(&a);
    }
}

static void wish_set_status_cb(lv_event_t *e)
{
    const char *status = (const char *)lv_event_get_user_data(e);
    char err[256];
    if(net_record_wish_status(ui_wish_id, status, err, sizeof(err))) {
        ui_flash(T("wish.updated"));
        ui_back();
    }
    else {
        ui_flash_err(err);
        ui_rebuild_page();
    }
}

static void wish_cancel_confirm_cb(void *data)
{
    (void)data;
    char err[256];
    if(net_record_wish_status(ui_wish_id, "cancelled", err, sizeof(err))) {
        ui_flash(T("wish.updated"));
        ui_back();
    }
    else {
        ui_flash_err(err);
        ui_rebuild_page();
    }
}

static void wish_cancel_cb(lv_event_t *e)
{
    (void)e;
    ui_confirm_open(T("wish.cancel_title"), T("wish.cancel_msg"),
        T("wish.cancel_button"), true, wish_cancel_confirm_cb, NULL);
}

static void build_wish_item(void)
{
    lv_obj_t *body = ui_page_open(T("wish.item_title"), true, true);
    hc_arena a;
    hc_view_query q;
    const hc_view_wish *rows = NULL;
    size_t n = 0, total = 0;
    bool found = false;
    char wname[160] = "", wstatus[32] = "", wneeded[16] = "";
    long long wqty = 0;
    ui_query_init(&q, 0, 64);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        if(net_view_wishes(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(strcmp(rows[i].id, ui_wish_id) == 0) {
                    (void)SDL_snprintf(wname, sizeof(wname), "%s",
                        rows[i].kind_name);
                    (void)SDL_snprintf(wstatus, sizeof(wstatus), "%s",
                        rows[i].status);
                    (void)SDL_snprintf(wneeded, sizeof(wneeded), "%s",
                        rows[i].needed_by);
                    wqty = rows[i].qty;
                    found = true;
                    break;
                }
            }
        }
        hc_arena_free(&a);
    }
    if(!found) {
        ui_caption(body, T("wish.not_found"));
        return;
    }
    char st[64], qty[40], unit[32] = "", line[300];
    wish_status_text(wstatus, st, sizeof(st));
    fmt_number(qty, sizeof(qty), wqty);
    const char *base_unit = "";
    {
        hc_arena wa;
        hc_view_query wq;
        const hc_view_wish *wrows = NULL;
        size_t wn = 0, wtotal = 0;
        ui_query_init(&wq, 0, 64);
        if(hc_arena_init(&wa, 16u * 1024u, 256u * 1024u)) {
            if(net_view_wishes(&wq, &wa, &wrows, &wn, &wtotal)) {
                for(size_t i = 0; i < wn; i++) {
                    if(strcmp(wrows[i].id, ui_wish_id) == 0) {
                        base_unit = wrows[i].base_unit;
                        break;
                    }
                }
                if(base_unit != NULL && base_unit[0] != '\0') {
                    (void)SDL_snprintf(unit, sizeof(unit), "%s",
                        unit_short(base_unit));
                }
            }
            hc_arena_free(&wa);
        }
    }
    const hc_i18n_arg qa[] = { { "qty", qty }, { "unit", unit } };
    ui_fmt(line, sizeof(line), "wish.qty_unit", qa, 2u);
    {
        const size_t ll = strlen(line);
        (void)SDL_snprintf(line + ll, sizeof(line) - ll, " · %s", st);
    }
    lv_obj_t *card = ui_card(body);
    ui_heading(card, wname);
    ui_text(card, line);
    if(wneeded[0] != '\0') {
        char dtext[64], nline[160];
        fmt_date(dtext, sizeof(dtext), wneeded);
        const hc_i18n_arg na[] = { { "date", dtext } };
        ui_fmt(nline, sizeof(nline), "wish.needed_line", na, 1u);
        ui_text(card, nline);
    }
    const bool open = strcmp(wstatus, "wanted") == 0
        || strcmp(wstatus, "ordered") == 0;
    if(open) {
        ui_button(body, T("wish.buy"), wish_buy_cb, NULL, BTN_PRIMARY);
        if(strcmp(wstatus, "wanted") == 0) {
            ui_button(body, T("wish.mark_ordered"), wish_set_status_cb,
                (void *)"ordered", BTN_SECONDARY);
        }
        ui_button(body, T("wish.mark_received"), wish_set_status_cb,
            (void *)"received", BTN_SECONDARY);
        ui_button(body, T("wish.cancel_button"), wish_cancel_cb, NULL,
            BTN_QUIET);
    }
}

/* ---------------- wish add ---------------- */

static lv_obj_t *wa_kind_ta, *wa_qty_ta, *wa_status, *wa_qty_cap;
static ui_date_picker_t *wa_date;

static void wish_add_labels_update(void)
{
    if(wa_qty_cap == NULL) return;
    char unit[24];
    if(wa_kind_ta != NULL
        && kind_unit_from_text(ui_picker_text(wa_kind_ta), unit)) {
        ui_label_suffix(wa_qty_cap, T("form.label.qty"), unit_short(unit));
    }
    else {
        lv_label_set_text(wa_qty_cap, T("form.label.qty"));
    }
}

static void wish_add_labels_cb(lv_event_t *e)
{
    (void)e;
    wish_add_labels_update();
}

static void wish_add_submit_cb(lv_event_t *e)
{
    (void)e;
    char kind_text[160], qty_text[32], kind_id[64], err[256], date[11];
    long long qty = 0;
    ui_trim_copy(ui_picker_text(wa_kind_ta), kind_text,
        sizeof(kind_text));
    ui_trim_copy(lv_textarea_get_text(wa_qty_ta), qty_text, sizeof(qty_text));
    ui_field_error(wa_kind_ta, false);
    ui_field_error(wa_qty_ta, false);
    if(kind_text[0] == '\0' || qty_text[0] == '\0') {
        if(kind_text[0] == '\0') ui_field_error(wa_kind_ta, true);
        if(qty_text[0] == '\0') ui_field_error(wa_qty_ta, true);
        ui_status_set(wa_status, T("wishes.enter_required"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, kind_text, kind_id, sizeof(kind_id))) {
        ui_field_error(wa_kind_ta, true);
        ui_status_set(wa_status, T("form.status.kind_not_found"), 2);
        return;
    }
    char *end = NULL;
    errno = 0;
    qty = strtoll(qty_text, &end, 10);
    if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
        ui_field_error(wa_qty_ta, true);
        ui_status_set(wa_status, T("wishes.bad_qty"), 2);
        return;
    }
    date[0] = '\0';
    (void)ui_date_get(wa_date, date);
    if(net_record_wish_add(kind_id, qty, date[0] != '\0' ? date : NULL, err,
        sizeof(err))) {
        ui_flash(T("wishes.added"));
        ui_back();
    }
    else {
        char why[UI_STATUS_LEN];
        ui_err_text(err, why, sizeof(why));
        ui_status_set(wa_status, why, 2);
    }
}

static void build_wish_add(void)
{
    lv_obj_t *body = ui_page_open(T("wish.add_title"), true, true);
    wa_kind_ta = ui_picker(body, T("form.label.kind"), PICK_KIND, "");
    lv_obj_add_event_cb(wa_kind_ta, wish_add_labels_cb,
        LV_EVENT_VALUE_CHANGED, NULL);
    wa_qty_cap = ui_caption(body, "");
    wa_qty_ta = ui_textarea(body, "1", T("op.qty_placeholder"), HC_INPUT_INT, 9,
        false);
    wish_add_labels_update();
    wa_date = ui_date_picker(body, T("wishes.needed_by_optional"), true, NULL);
    ui_button(body, T("wish.add_button"), wish_add_submit_cb, NULL,
        BTN_PRIMARY);
    wa_status = ui_status_label(body);
}

/* ---------------- new order ---------------- */

static lv_obj_t *on_kind_ta, *on_qty_ta, *on_price_ta, *on_exp_ta, *on_cur_ta;
static lv_obj_t *on_status, *on_qty_cap, *on_price_cap;

static void order_new_labels_update(void)
{
    if(on_qty_cap != NULL) {
        char unit[24];
        if(on_kind_ta != NULL
            && kind_unit_from_text(ui_picker_text(on_kind_ta), unit)) {
            ui_label_suffix(on_qty_cap, T("form.label.qty"), unit_short(unit));
        }
        else {
            lv_label_set_text(on_qty_cap, T("form.label.qty"));
        }
    }
    if(on_price_cap != NULL) {
        char cur[16] = "";
        if(on_cur_ta != NULL) {
            ui_trim_copy(ui_picker_text(on_cur_ta), cur, sizeof(cur));
            for(size_t i = 0; cur[i] != '\0'; i++) {
                if(cur[i] >= 'a' && cur[i] <= 'z') cur[i] = (char)(cur[i] - 'a' + 'A');
            }
        }
        ui_label_suffix(on_price_cap, T("form.label.unit_price"), cur);
    }
}

static void order_new_labels_cb(lv_event_t *e)
{
    (void)e;
    order_new_labels_update();
}

static void order_new_submit_cb(lv_event_t *e)
{
    (void)e;
    char kind_text[160], qty_text[32], price_text[32], exp_text[128];
    char cur[16] = "", kind_id[64], exp_id[64], oid[64], err[256], why[UI_STATUS_LEN];
    char date[11];
    long long qty = 0, price = 0;
    ui_trim_copy(ui_picker_text(on_kind_ta), kind_text,
        sizeof(kind_text));
    ui_trim_copy(lv_textarea_get_text(on_qty_ta), qty_text, sizeof(qty_text));
    ui_trim_copy(lv_textarea_get_text(on_price_ta), price_text,
        sizeof(price_text));
    ui_trim_copy(ui_picker_text(on_exp_ta), exp_text, sizeof(exp_text));
    char cur_in[32];
    ui_trim_copy(ui_picker_text(on_cur_ta), cur_in, sizeof(cur_in));
    for(size_t i = 0; cur_in[i] != '\0' && i + 1u < sizeof(cur); i++) {
        char c = cur_in[i];
        if(c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        cur[i] = c;
        cur[i + 1u] = '\0';
    }
    if(cur_in[0] == '\0') cur[0] = '\0';
    ui_field_error(on_kind_ta, false);
    ui_field_error(on_qty_ta, false);
    ui_field_error(on_price_ta, false);
    ui_field_error(on_exp_ta, false);
    if(kind_text[0] == '\0' || qty_text[0] == '\0' || price_text[0] == '\0'
        || exp_text[0] == '\0' || cur[0] == '\0') {
        if(kind_text[0] == '\0') ui_field_error(on_kind_ta, true);
        if(qty_text[0] == '\0') ui_field_error(on_qty_ta, true);
        if(price_text[0] == '\0') ui_field_error(on_price_ta, true);
        if(exp_text[0] == '\0') ui_field_error(on_exp_ta, true);
        ui_status_set(on_status, T("form.err.fill"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, kind_text, kind_id, sizeof(kind_id))) {
        ui_field_error(on_kind_ta, true);
        ui_status_set(on_status, T("form.status.kind_not_found"), 2);
        return;
    }
    long long exp = 2;
    if(!net_view_find_account(&q, exp_text, exp_id, sizeof(exp_id), &exp)) {
        ui_field_error(on_exp_ta, true);
        ui_status_set(on_status, T("form.status.expense_account_not_found"),
            2);
        return;
    }
    char *end = NULL;
    errno = 0;
    qty = strtoll(qty_text, &end, 10);
    if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
        ui_field_error(on_qty_ta, true);
        ui_status_set(on_status, T("form.err.positive_qty"), 2);
        return;
    }
    if(!ui_parse_amount(price_text, exp, &price) || price <= 0) {
        ui_field_error(on_price_ta, true);
        ui_status_set(on_status, T("form.status.bad_price"), 2);
        return;
    }
    plat_today(date);
    if(!net_record_order_create(date, cur, kind_id, qty, price, exp_id, oid,
        sizeof(oid), err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(on_status, why, 2);
        return;
    }
    (void)SDL_snprintf(ui_order_id, sizeof(ui_order_id), "%s", oid);
    ui_flash(T("order.created"));
    ui_switch_tab(TAB_SHOP);
    ui_go(PAGE_ORDER_DETAIL);
}

static void build_order_new(void)
{
    lv_obj_t *body = ui_page_open(T("order.new"), true, true);
    on_kind_ta = ui_picker(body, T("form.label.kind"), PICK_KIND, "");
    lv_obj_add_event_cb(on_kind_ta, order_new_labels_cb,
        LV_EVENT_VALUE_CHANGED, NULL);
    on_qty_cap = ui_caption(body, "");
    on_qty_ta = ui_textarea(body, "1", T("op.qty_placeholder"), HC_INPUT_INT, 9,
        false);
    on_price_cap = ui_caption(body, "");
    on_price_ta = ui_textarea(body, "", NULL, HC_INPUT_DECIMAL, 16, false);
    char dpay[UI_TEXT_MAX], dexp[UI_TEXT_MAX], dplace[UI_TEXT_MAX];
    if(pur_pay[0] != '\0') {
        (void)SDL_snprintf(dpay, sizeof(dpay), "%s", pur_pay);
        (void)SDL_snprintf(dexp, sizeof(dexp), "%s", pur_exp);
        (void)SDL_snprintf(dplace, sizeof(dplace), "%s", pur_place);
    }
    else {
        account_default_names(dpay, dexp, dplace);
    }
    on_exp_ta = ui_picker(body, T("form.label.expense_account"),
        PICK_EXPENSE, dexp);
    char cur[16] = "";
    if(dexp[0] != '\0') {
        char aid[64];
        long long aexp = 2;
        (void)account_by_name(dexp, aid, &aexp, cur);
    }
    if(cur[0] == '\0') {
        (void)SDL_snprintf(cur, sizeof(cur), "%s",
            strcmp(ui_locale, "ru") == 0 ? "RUB" : "USD");
    }
    on_cur_ta = ui_picker(body, T("orders.currency"), PICK_CURRENCY, cur);
    lv_obj_add_event_cb(on_cur_ta, order_new_labels_cb,
        LV_EVENT_VALUE_CHANGED, NULL);
    order_new_labels_update();
    ui_button(body, T("orders.create"), order_new_submit_cb, NULL,
        BTN_PRIMARY);
    on_status = ui_status_label(body);
}

/* ---------------- order detail ---------------- */

static lv_obj_t *od_info, *od_lines, *od_actions;
static bool od_seen_valid;
static uint64_t od_seen_events;

static void order_detail_refresh(void)
{
    if(od_info == NULL) return;
    hc_arena a;
    hc_view_query q;
    const hc_view_order *rows = NULL;
    size_t n = 0, total = 0;
    bool found = false;
    char ostatus[40] = "", ocur[16] = "", odate[16] = "", osupplier[160] = "";
    long long ototal = 0, oexp = 2;
    ui_query_init(&q, 0, 64);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        if(net_view_orders(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(strcmp(rows[i].id, ui_order_id) == 0) {
                    (void)SDL_snprintf(ostatus, sizeof(ostatus), "%s",
                        rows[i].status);
                    (void)SDL_snprintf(ocur, sizeof(ocur), "%s",
                        rows[i].currency);
                    (void)SDL_snprintf(odate, sizeof(odate), "%s",
                        rows[i].on);
                    (void)SDL_snprintf(osupplier, sizeof(osupplier), "%s",
                        rows[i].supplier_name);
                    ototal = rows[i].total_minor;
                    oexp = rows[i].exponent;
                    found = true;
                    break;
                }
            }
        }
        hc_arena_free(&a);
    }
    lv_obj_clean(od_info);
    if(!found) {
        ui_caption(od_info, T("order.not_found"));
        lv_label_set_text(od_lines, "");
        if(od_actions != NULL) lv_obj_set_hidden(od_actions, true);
        return;
    }
    char st[80], amt[80], dt[64];
    order_status_text(ostatus, st, sizeof(st));
    fmt_money(amt, sizeof(amt), ototal, ocur, oexp);
    fmt_date(dt, sizeof(dt), odate);
    ui_caption(od_info, dt);
    ui_heading(od_info, st);
    (void)ui_label(od_info, amt, bridge_font_title(), ui_col_text(), true);
    if(osupplier[0] != '\0') ui_caption(od_info, osupplier);

    char lines_text[3200];
    size_t used = 0;
    lines_text[0] = '\0';
    ui_query_init(&q, 0, 32);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        const hc_view_order_line *lr = NULL;
        size_t ln = 0, lt = 0;
        if(net_view_order_lines(&q, ui_order_id, &a, &lr, &ln, &lt)) {
            for(size_t i = 0; i < ln; i++) {
                char qo[40], qr[40], lp[80], line[420];
                fmt_number(qo, sizeof(qo), lr[i].qty);
                fmt_number(qr, sizeof(qr), lr[i].received_qty);
                fmt_money(lp, sizeof(lp),
                    lr[i].qty * lr[i].unit_price_minor, lr[i].currency,
                    lr[i].exponent);
                const char *unit = unit_short(lr[i].base_unit);
                const hc_i18n_arg la[] = {
                    { "kind", lr[i].kind_name }, { "qty", qo },
                    { "unit", unit }, { "received", T("order.received") },
                    { "got", qr }, { "amount", lp }
                };
                ui_fmt(line, sizeof(line), "order.line", la, 6u);
                used += (size_t)SDL_snprintf(lines_text + used,
                    sizeof(lines_text) - used, "%s%s", i > 0 ? "\n" : "",
                    line);
            }
        }
        hc_arena_free(&a);
    }
    lv_label_set_text(od_lines, lines_text);
    if(od_actions != NULL) {
        const bool open = strcmp(ostatus, "open") == 0
            || strcmp(ostatus, "partially delivered") == 0;
        if(open) lv_obj_set_hidden(od_actions, false);
        else lv_obj_set_hidden(od_actions, true);
    }
}

static void od_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(od_seen_valid && st.events == od_seen_events) return;
    od_seen_events = st.events;
    od_seen_valid = true;
    order_detail_refresh();
}

static void od_pay_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_ORDER_PAY);
}

static void od_deliver_cb(lv_event_t *e)
{
    (void)e;
    deliver_sel = -1;
    ui_go(PAGE_ORDER_DELIVER);
}

static void od_cancel_confirm_cb(void *data)
{
    (void)data;
    char err[256], why[UI_STATUS_LEN];
    if(net_record_order_cancel(ui_order_id, err, sizeof(err))) {
        ui_flash(T("order.cancelled"));
        ui_switch_tab(TAB_SHOP);
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_flash_err(why);
        ui_rebuild_page();
    }
}

static void od_cancel_cb(lv_event_t *e)
{
    (void)e;
    ui_confirm_open(T("order.cancel_title"), T("order.cancel_msg"),
        T("order.cancel_button"), true, od_cancel_confirm_cb, NULL);
}

static void build_order_detail(void)
{
    lv_obj_t *body = ui_page_open(T("order.detail_title"), true, true);
    lv_obj_t *icard = ui_card(body);
    ui_caption(icard, T("order.detail_info"));
    od_info = lv_obj_create(icard);
    lv_obj_set_width(od_info, LV_PCT(100));
    lv_obj_set_height(od_info, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(od_info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(od_info, 0, 0);
    lv_obj_set_style_pad_row(od_info, bridge_dp(4), 0);
    lv_obj_set_style_bg_opa(od_info, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(od_info, 0, 0);
    lv_obj_set_style_shadow_width(od_info, 0, 0);
    lv_obj_set_scrollable(od_info, false);
    od_lines = ui_text(ui_card(body), "");
    od_actions = lv_obj_create(body);
    lv_obj_set_width(od_actions, LV_PCT(100));
    lv_obj_set_height(od_actions, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(od_actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(od_actions, 0, 0);
    lv_obj_set_style_pad_row(od_actions, bridge_dp(10), 0);
    lv_obj_set_style_bg_opa(od_actions, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(od_actions, 0, 0);
    lv_obj_set_style_shadow_width(od_actions, 0, 0);
    lv_obj_set_scrollable(od_actions, false);
    lv_obj_t *row = ui_button_row(od_actions);
    lv_obj_t *b = ui_button_pct(row, T("orders.pay"), od_pay_cb, NULL,
        BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(row, T("order.deliver_short"), od_deliver_cb, NULL,
        BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    ui_button(od_actions, T("order.cancel_button"), od_cancel_cb, NULL,
        BTN_DANGER);
    od_seen_valid = false;
    ui_timer(od_timer_cb, 1000, NULL);
    order_detail_refresh();
}

/* ---------------- order pay ---------------- */

static lv_obj_t *opay_acct_ta, *opay_amount_ta, *opay_status;

static bool order_total_for(const char *order_id, long long *total_out,
    char currency[16], long long *exp_out)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_order *rows = NULL;
    size_t n = 0, total = 0;
    bool found = false;
    ui_query_init(&q, 0, 64);
    if(!hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) return false;
    if(net_view_orders(&q, &a, &rows, &n, &total)) {
        for(size_t i = 0; i < n; i++) {
            if(strcmp(rows[i].id, order_id) == 0) {
                if(total_out != NULL) *total_out = rows[i].total_minor;
                if(currency != NULL) (void)SDL_snprintf(currency, 16, "%s",
                    rows[i].currency);
                if(exp_out != NULL) *exp_out = rows[i].exponent;
                found = true;
                break;
            }
        }
    }
    hc_arena_free(&a);
    return found;
}

static void order_pay_submit_cb(lv_event_t *e)
{
    (void)e;
    char acct[128], amount_text[32], acct_id[64], err[256], why[UI_STATUS_LEN];
    char date[11];
    long long exp = 2, amount = 0;
    ui_field_error(opay_acct_ta, false);
    ui_field_error(opay_amount_ta, false);
    ui_trim_copy(ui_picker_text(opay_acct_ta), acct, sizeof(acct));
    ui_trim_copy(lv_textarea_get_text(opay_amount_ta), amount_text,
        sizeof(amount_text));
    if(acct[0] == '\0') {
        ui_field_error(opay_acct_ta, true);
        ui_status_set(opay_status, T("form.err.fill"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, acct, acct_id, sizeof(acct_id), &exp)) {
        ui_field_error(opay_acct_ta, true);
        ui_status_set(opay_status, T("form.status.paying_account_not_found"),
            2);
        return;
    }
    if(amount_text[0] != '\0') {
        if(!ui_parse_amount(amount_text, exp, &amount) || amount <= 0) {
            ui_field_error(opay_amount_ta, true);
            ui_status_set(opay_status, T("form.status.bad_price"), 2);
            return;
        }
    }
    plat_today(date);
    if(!net_record_order_pay(ui_order_id, acct_id, amount, date, err,
        sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(opay_status, why, 2);
        return;
    }
    ui_flash(T("orders.paid"));
    ui_back();
}

static void build_order_pay(void)
{
    lv_obj_t *body = ui_page_open(T("order.pay_title"), true, true);
    char dpay[UI_TEXT_MAX], dexp[UI_TEXT_MAX], dpl[UI_TEXT_MAX];
    if(pur_pay[0] != '\0') (void)SDL_snprintf(dpay, sizeof(dpay), "%s", pur_pay);
    else account_default_names(dpay, dexp, dpl);
    opay_acct_ta = ui_picker(body, T("money.from"), PICK_ACCOUNT, dpay);
    long long ototal = 0, oexp = 2;
    char ocur[16] = "";
    if(order_total_for(ui_order_id, &ototal, ocur, &oexp)) {
        char amt[96], line[200];
        fmt_money(amt, sizeof(amt), ototal, ocur, oexp);
        const hc_i18n_arg oa[] = { { "amount", amt } };
        ui_fmt(line, sizeof(line), "order.pay_total", oa, 1u);
        ui_text(body, line);
    }
    ui_caption(body, T("order.pay_full_hint"));
    lv_obj_t *adv = ui_disclosure(body, T("order.other_amount"), false);
    lv_obj_t *acap = ui_caption(adv, "");
    ui_label_suffix(acap, T("money.amount"), ocur);
    opay_amount_ta = ui_textarea(adv, "", NULL, HC_INPUT_DECIMAL, 16, false);
    ui_button(body, T("orders.pay"), order_pay_submit_cb, NULL, BTN_PRIMARY);
    opay_status = ui_status_label(body);
}

/* ---------------- order deliver ---------------- */

#define DELIVER_MAX 32
typedef struct {
    char id[64];
    char name[160];
    char unit[24];
    long long qty;
    long long received;
} deliver_line_t;
static deliver_line_t deliver_lines[DELIVER_MAX];
static size_t deliver_n;
static lv_obj_t *odl_place_ta, *odl_qty_ta, *odl_batch_ta, *odl_serial_ta;
static lv_obj_t *odl_status;
static ui_date_picker_t *odl_expires;

static void deliver_sel_cb(lv_event_t *e)
{
    const intptr_t v = (intptr_t)(void *)lv_event_get_user_data(e);
    deliver_sel = (int)(v - 1);
    ui_rebuild_page();
}

static void order_deliver_load_lines(void)
{
    deliver_n = 0;
    hc_arena a;
    hc_view_query q;
    const hc_view_order_line *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, DELIVER_MAX);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        if(net_view_order_lines(&q, ui_order_id, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n && deliver_n < DELIVER_MAX; i++) {
                deliver_line_t *d = &deliver_lines[deliver_n++];
                memset(d, 0, sizeof(*d));
                (void)SDL_snprintf(d->id, sizeof(d->id), "%s", rows[i].id);
                (void)SDL_snprintf(d->name, sizeof(d->name), "%s",
                    rows[i].kind_name);
                (void)SDL_snprintf(d->unit, sizeof(d->unit), "%s",
                    unit_short(rows[i].base_unit));
                d->qty = rows[i].qty;
                d->received = rows[i].received_qty;
            }
        }
        hc_arena_free(&a);
    }
    if(deliver_sel >= (int)deliver_n) deliver_sel = -1;
}

static void order_deliver_submit_cb(lv_event_t *e)
{
    (void)e;
    char place[128], inbox_id[64], qty_text[32], batch[64], serial[64];
    char expires[11], err[256], why[UI_STATUS_LEN], date[11];
    long long qty = 0;
    ui_field_error(odl_place_ta, false);
    ui_field_error(odl_qty_ta, false);
    ui_trim_copy(ui_picker_text(odl_place_ta), place, sizeof(place));
    if(place[0] == '\0') {
        if(!net_view_inbox(inbox_id, sizeof(inbox_id))) {
            ui_field_error(odl_place_ta, true);
            ui_status_set(odl_status, T("form.status.inbox_not_found"), 2);
            return;
        }
    }
    else if(!net_view_find_location(place, inbox_id, sizeof(inbox_id))) {
        ui_field_error(odl_place_ta, true);
        ui_status_set(odl_status, T("form.status.place_not_found"), 2);
        return;
    }
    if(deliver_sel >= 0) {
        ui_trim_copy(lv_textarea_get_text(odl_qty_ta), qty_text,
            sizeof(qty_text));
        if(qty_text[0] != '\0') {
            char *end = NULL;
            errno = 0;
            qty = strtoll(qty_text, &end, 10);
            if(errno != 0 || end == qty_text || *end != '\0' || qty <= 0) {
                ui_field_error(odl_qty_ta, true);
                ui_status_set(odl_status, T("form.err.positive_qty"), 2);
                return;
            }
        }
    }
    ui_trim_copy(lv_textarea_get_text(odl_batch_ta), batch, sizeof(batch));
    ui_trim_copy(lv_textarea_get_text(odl_serial_ta), serial, sizeof(serial));
    expires[0] = '\0';
    (void)ui_date_get(odl_expires, expires);
    const char *line_id = deliver_sel >= 0 ? deliver_lines[deliver_sel].id
        : NULL;
    plat_today(date);
    if(!net_record_order_deliver(ui_order_id, date, inbox_id, qty, line_id,
        batch[0] ? batch : NULL, expires[0] ? expires : NULL,
        serial[0] ? serial : NULL, err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(odl_status, why, 2);
        return;
    }
    ui_flash(T("orders.delivered"));
    ui_back();
}

static void build_order_deliver(void)
{
    lv_obj_t *body = ui_page_open(T("order.deliver_title"), true, true);
    order_deliver_load_lines();
    if(deliver_n == 0) {
        ui_caption(body, T("order.not_found"));
        return;
    }
    ui_heading(body, T("order.deliver_choose"));
    {
        char label[128];
        (void)SDL_snprintf(label, sizeof(label), "%s %s",
            deliver_sel == -1 ? "●" : "○", T("order.deliver_all"));
        ui_button(body, label, deliver_sel_cb, (void *)(intptr_t)0,
            deliver_sel == -1 ? BTN_PRIMARY : BTN_SECONDARY);
    }
    for(size_t i = 0; i < deliver_n; i++) {
        char qo[40], qr[40], line[360], label[400];
        fmt_number(qo, sizeof(qo), deliver_lines[i].qty);
        fmt_number(qr, sizeof(qr),
            deliver_lines[i].qty - deliver_lines[i].received);
        const hc_i18n_arg la[] = {
            { "kind", deliver_lines[i].name }, { "left", T("order.left") },
            { "left_qty", qr }, { "unit", deliver_lines[i].unit },
            { "ordered", T("order.ordered") }, { "ordered_qty", qo }
        };
        ui_fmt(line, sizeof(line), "order.deliver_line", la, 6u);
        (void)SDL_snprintf(label, sizeof(label), "%s %s",
            deliver_sel == (int)i ? "●" : "○", line);
        ui_button(body, label, deliver_sel_cb,
            (void *)(intptr_t)(i + 1u),
            deliver_sel == (int)i ? BTN_PRIMARY : BTN_SECONDARY);
    }
    char dplace[UI_TEXT_MAX], dpay[UI_TEXT_MAX], dexp[UI_TEXT_MAX];
    account_default_names(dpay, dexp, dplace);
    odl_place_ta = ui_picker(body, T("order.place_choose"), PICK_LOCATION,
        dplace);
    if(deliver_sel >= 0) {
        lv_obj_t *qcap = ui_caption(body, "");
        ui_label_suffix(qcap, T("order.qty_partial"),
            deliver_lines[deliver_sel].unit);
        odl_qty_ta = ui_textarea(body, "", T("order.qty_all_hint"), HC_INPUT_INT, 12,
            false);
    }
    else {
        odl_qty_ta = NULL;
    }
    lv_obj_t *adv = ui_disclosure(body, T("ui.advanced"), false);
    odl_batch_ta = ui_field(adv, T("orders.batch"), "", HC_INPUT_TEXT, 60);
    odl_expires = ui_date_picker(adv, T("orders.expires"), true, NULL);
    odl_serial_ta = ui_field(adv, T("orders.serial"), "", HC_INPUT_TEXT, 60);
    ui_button(body, T("order.deliver_save"), order_deliver_submit_cb, NULL,
        BTN_PRIMARY);
    odl_status = ui_status_label(body);
}

void shop_show(ui_page_t page)
{
    if(page == PAGE_SHOP) build_shop_root();
    else if(page == PAGE_PURCHASE) build_purchase();
    else if(page == PAGE_PURCHASE_ADD) build_purchase_add();
    else if(page == PAGE_PURCHASE_REVIEW) build_purchase_review();
    else if(page == PAGE_WISH_ADD) build_wish_add();
    else if(page == PAGE_WISH_ITEM) build_wish_item();
    else if(page == PAGE_ORDER_NEW) build_order_new();
    else if(page == PAGE_ORDER_DETAIL) build_order_detail();
    else if(page == PAGE_ORDER_PAY) build_order_pay();
    else build_order_deliver();
}

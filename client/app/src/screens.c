/* screens.c — the shell, router and shared widgets of the client.
 *
 * The interface is arranged around four household tasks (D67): Stock,
 * Shopping, Money and More. Every screen is built lazily when it is shown;
 * detail pages sit on a small stack above a tab root, and Android Back (or
 * the header arrow) leaves them (docs/design/ui). Widgets, colours and
 * spacing live here so every screen speaks the same visual language.
 */

#include "screens.h"
#include "ui.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STACK_MAX 16U
#define SELECTS_MAX 64U
#define SELECT_OPT_MAX 40U
#define SELECT_OPT_LEN 96U
#define DATE_PICKERS_MAX 8U
#define DISCLOSURES_MAX 16U
#define MODAL_ITEMS_MAX 64U
#define MODAL_ITEM_TEXT 160U
#define MODAL_SUB_TEXT 240U

hc_i18n ui_i18n;
char ui_locale[16] = "en";
ui_stock_ctx_t ui_stock_ctx;
char ui_order_id[64];
char ui_wish_id[64];
char ui_new_kind_name[128];
char ui_pref_paying[UI_TEXT_MAX];
char ui_pref_expense[UI_TEXT_MAX];
char ui_pref_place[UI_TEXT_MAX];

static lv_obj_t * page_area;
static lv_obj_t * nav_btn[TAB_COUNT];
static lv_obj_t * nav_lbl[TAB_COUNT];
static lv_obj_t * page_body;

static ui_page_t stack[STACK_MAX];
static size_t depth;
static bool ui_loaded;
static lv_obj_t *page_root;
static lv_obj_t *page_status[16];
static size_t n_page_status;

static bool modal_is_open(void);
static void modal_close_select(void);
static void modal_close_top(void);

static lv_timer_t * ui_timers[24];
static size_t ui_n_timers;

static char flash_msg[UI_TEXT_MAX];
static int flash_kind; /* 0 none, 1 ok, 2 error */

/* ---------------- colours ---------------- */

lv_color_t ui_col_bg(void) { return lv_color_hex(0xF4F2EC); }
lv_color_t ui_col_card(void) { return lv_color_hex(0xFFFFFF); }
lv_color_t ui_col_text(void) { return lv_color_hex(0x1E2724); }
lv_color_t ui_col_muted(void) { return lv_color_hex(0x5D6863); }
lv_color_t ui_col_accent(void) { return lv_color_hex(0x0E6256); }
lv_color_t ui_col_accent_soft(void) { return lv_color_hex(0xDCEBE7); }
lv_color_t ui_col_border(void) { return lv_color_hex(0xD9D5CC); }
lv_color_t ui_col_warn(void) { return lv_color_hex(0x8A4B05); }
lv_color_t ui_col_warn_bg(void) { return lv_color_hex(0xFFF0D8); }
lv_color_t ui_col_err(void) { return lv_color_hex(0x9B2525); }
lv_color_t ui_col_err_bg(void) { return lv_color_hex(0xF9E2E2); }
lv_color_t ui_col_ok(void) { return lv_color_hex(0x1D6337); }
lv_color_t ui_col_ok_bg(void) { return lv_color_hex(0xE0F0E4); }

/* ---------------- localization and formatting ---------------- */

const char *T(const char *key)
{
    return hc_i18n_tr(&ui_i18n, key);
}

void ui_fmt(char *out, size_t cap, const char *key, const hc_i18n_arg *args,
    size_t n_args)
{
    if(out == NULL || cap == 0) return;
    if(!hc_i18n_format_key(&ui_i18n, out, cap, key, args, n_args)) {
        (void)SDL_snprintf(out, cap, "%s", key);
    }
}

void ui_fmt_n(char *out, size_t cap, const char *key, long long n)
{
    char num[40];
    fmt_number(num, sizeof(num), n);
    const hc_i18n_arg a[] = { { "n", num } };
    ui_fmt(out, cap, key, a, 1u);
}

void ui_fmt_plural(char *out, size_t cap, const char *key, long long count)
{
    char num[40];
    fmt_number(num, sizeof(num), count);
    const hc_i18n_arg a[] = { { "n", num } };
    const char *text = hc_i18n_trn(&ui_i18n, key, count);
    if(!hc_i18n_format_text(out, cap, text, a, 1u)) {
        (void)SDL_snprintf(out, cap, "%s", key);
    }
}

void ui_err_text(const char *err, char *out, size_t cap)
{
    const hc_i18n_arg a[] = { { "why", err != NULL ? err : "" } };
    ui_fmt(out, cap, "form.not_recorded", a, 1u);
}

void fmt_money(char *out, size_t cap, long long amount_minor,
    const char *currency, long long exponent)
{
    if(!hc_i18n_format_money(&ui_i18n, out, cap, amount_minor, currency,
        exponent)) {
        (void)SDL_snprintf(out, cap, "%s", currency);
    }
}

void fmt_date(char *out, size_t cap, const char *iso_date)
{
    if(iso_date == NULL || iso_date[0] == '\0') {
        if(cap > 0) out[0] = '\0';
        return;
    }
    if(!hc_i18n_format_date(&ui_i18n, out, cap, iso_date)) {
        (void)SDL_snprintf(out, cap, "%s", iso_date);
    }
}

void fmt_number(char *out, size_t cap, long long value)
{
    if(!hc_i18n_format_number(&ui_i18n, out, cap, value)) {
        (void)SDL_snprintf(out, cap, "%lld", value);
    }
}

const char *unit_short(const char *base_unit)
{
    if(base_unit == NULL) return "";
    if(strcmp(base_unit, "g") == 0) return T("unit.short.g");
    if(strcmp(base_unit, "kg") == 0) return T("unit.short.kg");
    if(strcmp(base_unit, "ml") == 0) return T("unit.short.ml");
    if(strcmp(base_unit, "l") == 0) return T("unit.short.l");
    if(strcmp(base_unit, "pc") == 0) return T("unit.short.pc");
    return base_unit;
}

void ui_label_suffix(lv_obj_t *label, const char *text, const char *suffix)
{
    char buf[240];
    if(label == NULL) return;
    if(suffix != NULL && suffix[0] != '\0') {
        (void)SDL_snprintf(buf, sizeof(buf), "%s (%s)",
            text != NULL ? text : "", suffix);
    }
    else {
        (void)SDL_snprintf(buf, sizeof(buf), "%s", text != NULL ? text : "");
    }
    lv_label_set_text(label, buf);
}

bool ui_has_accounts(void)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;
    bool any = false;
    ui_query_init(&q, 0, 1);
    if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
        if(net_view_accounts(&q, &a, &rows, &n, &total) && total > 0) any = true;
        hc_arena_free(&a);
    }
    return any;
}

void ui_query_init(hc_view_query *q, size_t offset, size_t limit)
{
    memset(q, 0, sizeof(*q));
    q->langs[0] = ui_locale;
    q->langs[1] = (strcmp(ui_locale, "ru") == 0) ? "en" : "ru";
    q->n_langs = 2u;
    q->offset = offset;
    q->limit = limit;
}

static void i18n_apply(void)
{
    const char *other = (strcmp(ui_locale, "ru") == 0) ? "en" : "ru";
    const char *locales[2] = { ui_locale, other };
    hc_i18n_init(&ui_i18n, locales, 2u);
}

static void locale_load(void)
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
    i18n_apply();
}

static void locale_save(void)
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

void ui_toggle_locale(void)
{
    (void)SDL_snprintf(ui_locale, sizeof(ui_locale), "%s",
        strcmp(ui_locale, "ru") == 0 ? "en" : "ru");
    locale_save();
    i18n_apply();
    ui_rebuild_page();
}

static void prefs_load_one(const char *line, const char *key, char *out,
    size_t cap)
{
    const size_t n = strlen(key);
    if(strncmp(line, key, n) == 0 && line[n] == '=') {
        (void)SDL_snprintf(out, cap, "%s", line + n + 1u);
    }
}

static void prefs_load(void)
{
    char path[640], line[320];
    (void)SDL_snprintf(path, sizeof(path), "%s/ui_prefs", plat_state_dir());
    FILE *f = fopen(path, "rb");
    if(f == NULL) return;
    while(fgets(line, sizeof(line), f) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        prefs_load_one(line, "paying", ui_pref_paying, sizeof(ui_pref_paying));
        prefs_load_one(line, "expense", ui_pref_expense,
            sizeof(ui_pref_expense));
        prefs_load_one(line, "place", ui_pref_place, sizeof(ui_pref_place));
    }
    (void)fclose(f);
}

void ui_prefs_save(void)
{
    char path[640];
    (void)SDL_snprintf(path, sizeof(path), "%s/ui_prefs", plat_state_dir());
    FILE *f = fopen(path, "wb");
    if(f == NULL) return;
    (void)fprintf(f, "paying=%s\nexpense=%s\nplace=%s\n", ui_pref_paying,
        ui_pref_expense, ui_pref_place);
    (void)fclose(f);
}

const char *ui_trim_copy(const char *s, char *out, size_t cap)
{
    size_t len;
    if(cap == 0) return out;
    if(s == NULL) s = "";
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

bool ui_parse_amount(const char *s, long long exponent, long long *out)
{
    char norm[32];
    size_t slen = strlen(s);
    if(slen >= sizeof(norm) || exponent < 0 || exponent > 6) return false;
    memcpy(norm, s, slen + 1u);
    if(strchr(norm, '.') == NULL) {
        char *comma = strchr(norm, ',');
        if(comma != NULL) *comma = '.';
    }
    const size_t len = strlen(norm);
    long long whole = 0, frac = 0, pow10 = 1;
    size_t i = 0, frac_digits = 0;
    bool digits = false;
    if(len == 0 || len > 24) return false;
    for(; i < len && norm[i] != '.'; i++) {
        if(norm[i] < '0' || norm[i] > '9') return false;
        const int d = norm[i] - '0';
        if(whole > (LLONG_MAX - d) / 10) return false;
        whole = whole * 10 + d;
        digits = true;
    }
    if(!digits) return false;
    if(i < len && norm[i] == '.') {
        i++;
        if(i == len) return false;
        for(; i < len; i++) {
            if(norm[i] < '0' || norm[i] > '9') return false;
            if(frac_digits >= (size_t)exponent) return false;
            frac = frac * 10 + (norm[i] - '0');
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

/* ---------------- timers, flash and navigation ---------------- */

lv_timer_t *ui_timer(lv_timer_cb_t cb, uint32_t period, void *user)
{
    (void)user;
    if(ui_n_timers >= sizeof(ui_timers) / sizeof(ui_timers[0])) return NULL;
    lv_timer_t *t = lv_timer_create(cb, period, NULL);
    if(t != NULL) ui_timers[ui_n_timers++] = t;
    return t;
}

static void timers_clear(void)
{
    for(size_t i = 0; i < ui_n_timers; i++) {
        if(ui_timers[i] != NULL) lv_timer_delete(ui_timers[i]);
        ui_timers[i] = NULL;
    }
    ui_n_timers = 0;
}

void ui_flash(const char *text)
{
    (void)SDL_snprintf(flash_msg, sizeof(flash_msg), "%s",
        text != NULL ? text : "");
    flash_kind = 1;
}

void ui_flash_err(const char *text)
{
    (void)SDL_snprintf(flash_msg, sizeof(flash_msg), "%s",
        text != NULL ? text : "");
    flash_kind = 2;
}

static ui_tab_t tab_of_page(ui_page_t page)
{
    switch(page) {
        case PAGE_STOCK:
        case PAGE_STOCK_ITEM:
        case PAGE_STOCK_OP:
            return TAB_STOCK;
        case PAGE_SHOP:
        case PAGE_PURCHASE:
        case PAGE_PURCHASE_ADD:
        case PAGE_PURCHASE_REVIEW:
        case PAGE_WISH_ADD:
        case PAGE_WISH_ITEM:
        case PAGE_ORDER_NEW:
        case PAGE_ORDER_DETAIL:
        case PAGE_ORDER_PAY:
        case PAGE_ORDER_DELIVER:
            return TAB_SHOP;
        case PAGE_MONEY:
        case PAGE_FX:
        case PAGE_TRANSFER:
        case PAGE_WHATIF:
            return TAB_MONEY;
        default:
            return TAB_MORE;
    }
}

static const ui_page_t tab_root[TAB_COUNT] = {
    PAGE_STOCK, PAGE_SHOP, PAGE_MONEY, PAGE_MORE
};

static void nav_update(void)
{
    const ui_tab_t active = tab_of_page(stack[depth - 1u]);
    static const char *const keys[TAB_COUNT] = {
        "nav.stock", "nav.shop", "nav.money", "nav.more"
    };
    for(size_t i = 0; i < TAB_COUNT; i++) {
        lv_label_set_text(nav_lbl[i], T(keys[i]));
        const bool on = (active == (ui_tab_t)i);
        lv_obj_set_style_text_color(nav_lbl[i],
            on ? ui_col_accent() : ui_col_muted(), 0);
        lv_obj_set_style_bg_color(nav_btn[i],
            on ? ui_col_accent_soft() : ui_col_card(), 0);
    }
}

static void build_current_page(void)
{
    const ui_page_t page = stack[depth - 1u];
    timers_clear();
    ui_modal_close();
    switch(page) {
        case PAGE_STOCK:
        case PAGE_STOCK_ITEM:
        case PAGE_STOCK_OP:
            stock_show(page);
            break;
        case PAGE_SHOP:
        case PAGE_PURCHASE:
        case PAGE_PURCHASE_ADD:
        case PAGE_PURCHASE_REVIEW:
        case PAGE_WISH_ADD:
        case PAGE_WISH_ITEM:
        case PAGE_ORDER_NEW:
        case PAGE_ORDER_DETAIL:
        case PAGE_ORDER_PAY:
        case PAGE_ORDER_DELIVER:
            shop_show(page);
            break;
        case PAGE_MONEY:
        case PAGE_FX:
        case PAGE_TRANSFER:
        case PAGE_WHATIF:
            money_show(page);
            break;
        default:
            more_show(page);
            break;
    }
    /* Re-add the persistent bottom destinations after the page's group
     * clear, and lower the system keyboard after a page change. */
    for(size_t i = 0; i < TAB_COUNT; i++) {
        if(nav_btn[i] != NULL) bridge_group_add(nav_btn[i]);
    }
    nav_update();
    bridge_keyboard_down();
}

void ui_rebuild_page(void)
{
    build_current_page();
}

void ui_go(ui_page_t page)
{
    if(depth >= STACK_MAX) return;
    if(stack[depth - 1u] == page) {
        build_current_page();
        return;
    }
    stack[depth++] = page;
    build_current_page();
}

void ui_replace(ui_page_t page)
{
    stack[depth - 1u] = page;
    build_current_page();
}

bool ui_back(void)
{
    if(depth <= 1u) return false;
    depth--;
    build_current_page();
    return true;
}

void ui_switch_tab(ui_tab_t tab)
{
    if(tab >= TAB_COUNT) return;
    stack[0] = tab_root[tab];
    depth = 1u;
    build_current_page();
}

void ui_pop_to(ui_page_t page)
{
    for(size_t i = depth; i > 0; i--) {
        if(stack[i - 1u] == page) {
            depth = i;
            build_current_page();
            return;
        }
    }
    build_current_page();
}

bool screens_back(void)
{
    if(modal_is_open()) {
        modal_close_top();
        return true;
    }
    return ui_back();
}

void screens_store_ready(void)
{
    if(ui_loaded) ui_rebuild_page();
}

/* ---------------- shared widgets ---------------- */

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, lv_font_t *font,
    lv_color_t color, bool wrap)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text != NULL ? text : "");
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, wrap ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    if(font != NULL) lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

lv_obj_t *ui_text(lv_obj_t *parent, const char *text)
{
    return ui_label(parent, text, bridge_font_body(), ui_col_text(), true);
}

lv_obj_t *ui_caption(lv_obj_t *parent, const char *text)
{
    return ui_label(parent, text, bridge_font_caption(), ui_col_muted(), true);
}

lv_obj_t *ui_heading(lv_obj_t *parent, const char *text)
{
    return ui_label(parent, text, bridge_font_heading(), ui_col_text(), true);
}

lv_obj_t *ui_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c, bridge_dp(14), 0);
    lv_obj_set_style_pad_row(c, bridge_dp(8), 0);
    lv_obj_set_style_bg_color(c, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, ui_col_border(), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, bridge_dp(12), 0);
    lv_obj_set_style_shadow_width(c, 0, 0);
    lv_obj_set_scrollable(c, false);
    return c;
}

lv_obj_t *ui_row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(r, 0, 0);
    lv_obj_set_style_pad_column(r, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_shadow_width(r, 0, 0);
    lv_obj_set_scrollable(r, false);
    return r;
}

static void field_style_apply(lv_obj_t *obj);

lv_obj_t *ui_status_label(lv_obj_t *parent)
{
    lv_obj_t *l = ui_label(parent, "", bridge_font_caption(), ui_col_muted(),
        true);
    if(n_page_status < sizeof(page_status) / sizeof(page_status[0])) {
        page_status[n_page_status++] = l;
    }
    return l;
}

void ui_field_error(lv_obj_t *obj, bool bad)
{
    if(obj == NULL) return;
    if(bad) lv_obj_add_state(obj, LV_STATE_USER_1);
    else lv_obj_clear_state(obj, LV_STATE_USER_1);
    field_style_apply(obj);
}

void ui_status_set(lv_obj_t *label, const char *text, int kind)
{
    if(label == NULL) return;
    lv_label_set_text(label, text != NULL ? text : "");
    lv_obj_set_user_data(label, (void *)(uintptr_t)(kind + 1));
    const lv_color_t col = kind == 2 ? ui_col_err()
        : (kind == 1 ? ui_col_ok() : (kind == 3 ? ui_col_warn()
            : ui_col_muted()));
    lv_obj_set_style_text_color(label, col, 0);
}

static void button_style(lv_obj_t *btn, lv_obj_t *lbl, ui_btn_style_t style)
{
    lv_obj_set_style_radius(btn, bridge_dp(10), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_pad_hor(btn, bridge_dp(12), 0);
    lv_obj_set_style_pad_ver(btn, bridge_dp(12), 0);
    lv_obj_set_style_min_height(btn, bridge_dp(48), 0);
    lv_obj_t *l = lbl != NULL ? lbl : lv_obj_get_child(btn, 0);
    if(l != NULL) {
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        if(bridge_font_body() != NULL) {
            lv_obj_set_style_text_font(l, bridge_font_body(), 0);
        }
    }
    if(style == BTN_PRIMARY) {
        lv_obj_set_style_bg_color(btn, ui_col_accent(), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(btn, ui_col_accent(), 0);
        if(l != NULL) lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
    }
    else if(style == BTN_DANGER) {
        lv_obj_set_style_bg_color(btn, ui_col_err_bg(), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(btn, ui_col_err(), 0);
        if(l != NULL) lv_obj_set_style_text_color(l, ui_col_err(), 0);
    }
    else if(style == BTN_QUIET) {
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        if(l != NULL) lv_obj_set_style_text_color(l, ui_col_accent(), 0);
    }
    else {
        lv_obj_set_style_bg_color(btn, ui_col_card(), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(btn, ui_col_accent(), 0);
        if(l != NULL) lv_obj_set_style_text_color(l, ui_col_accent(), 0);
    }
}

lv_obj_t *ui_button_pct(lv_obj_t *parent, const char *text, lv_event_cb_t cb,
    void *user, ui_btn_style_t style, int32_t width_pct)
{
    lv_obj_t *b = lv_button_create(parent);
    const int32_t pct = width_pct > 0 ? width_pct : 100;
    lv_obj_set_width(b, LV_PCT(pct));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text != NULL ? text : "");
    lv_obj_center(l);
    button_style(b, l, style);
    if(cb != NULL) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    bridge_group_add(b);
    return b;
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb,
    void *user, ui_btn_style_t style)
{
    return ui_button_pct(parent, text, cb, user, style, 0);
}

lv_obj_t *ui_button_row(lv_obj_t *parent)
{
    return ui_row(parent);
}

static void field_style_apply(lv_obj_t *obj)
{
    if(obj == NULL) return;
    const bool bad = lv_obj_has_state(obj, LV_STATE_USER_1);
    const bool focused = lv_obj_has_state(obj, LV_STATE_FOCUSED);
    if(bad) {
        lv_obj_set_style_border_color(obj, ui_col_err(), 0);
        lv_obj_set_style_border_width(obj, 2, 0);
    }
    else if(focused) {
        lv_obj_set_style_border_color(obj, ui_col_accent(), 0);
        lv_obj_set_style_border_width(obj, 2, 0);
    }
    else {
        lv_obj_set_style_border_color(obj, ui_col_border(), 0);
        lv_obj_set_style_border_width(obj, 1, 0);
    }
}

static void field_edit_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_VALUE_CHANGED) {
        if(lv_obj_has_state(obj, LV_STATE_USER_1)) {
            lv_obj_clear_state(obj, LV_STATE_USER_1);
        }
        for(size_t i = 0; i < n_page_status; i++) {
            lv_obj_t *sl = page_status[i];
            if((uintptr_t)lv_obj_get_user_data(sl)
                == (uintptr_t)(2 + 1)) {
                lv_label_set_text(sl, "");
                lv_obj_set_user_data(sl, NULL);
            }
        }
    }
    if(code == LV_EVENT_VALUE_CHANGED || code == LV_EVENT_FOCUSED
        || code == LV_EVENT_DEFOCUSED) {
        field_style_apply(obj);
    }
}

lv_obj_t *ui_textarea(lv_obj_t *parent, const char *initial,
    const char *placeholder, bridge_input_t input, uint32_t max_len,
    bool password)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_set_height(ta, bridge_dp(48));
    if(initial != NULL) lv_textarea_set_text(ta, initial);
    if(placeholder != NULL) lv_textarea_set_placeholder_text(ta, placeholder);
    if(input == HC_INPUT_INT) {
        lv_textarea_set_accepted_chars(ta, "0123456789");
        if(max_len == 0 || max_len > 16u) max_len = 16u;
    }
    else if(input == HC_INPUT_DECIMAL) {
        lv_textarea_set_accepted_chars(ta, "0123456789.,");
        if(max_len == 0 || max_len > 16u) max_len = 16u;
    }
    if(max_len > 0) lv_textarea_set_max_length(ta, max_len);
    if(password) lv_textarea_set_password_mode(ta, true);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(ta, bridge_font_body(), 0);
    }
    lv_obj_set_style_text_color(ta, ui_col_text(), 0);
    lv_obj_set_style_text_color(ta, ui_col_muted(),
        LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_opa(ta, LV_OPA_COVER, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(ta, ui_col_card(), 0);
    lv_obj_set_style_border_color(ta, ui_col_border(), 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_radius(ta, bridge_dp(8), 0);
    lv_obj_set_style_pad_hor(ta, bridge_dp(10), 0);
    lv_obj_set_style_pad_ver(ta, bridge_dp(8), 0);
    lv_obj_set_style_outline_width(ta, 0, 0);
    bridge_input_type_set(ta, input);
    lv_obj_add_event_cb(ta, bridge_textarea_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(ta, field_edit_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(ta);
    return ta;
}

static void sync_text_cb(lv_event_t *e)
{
    char *dst = (char *)lv_event_get_user_data(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if(dst == NULL || ta == NULL) return;
    (void)SDL_snprintf(dst, UI_TEXT_MAX, "%s", lv_textarea_get_text(ta));
}

lv_obj_t *ui_field_sync(lv_obj_t *parent, const char *caption,
    const char *initial, bridge_input_t input, uint32_t max_len, char *dst,
    size_t dst_cap)
{
    (void)dst_cap;
    ui_caption(parent, caption);
    lv_obj_t *ta = ui_textarea(parent, initial, NULL, input, max_len, false);
    if(dst != NULL) {
        lv_obj_add_event_cb(ta, sync_text_cb, LV_EVENT_VALUE_CHANGED, dst);
        (void)SDL_snprintf(dst, UI_TEXT_MAX, "%s", initial != NULL ? initial : "");
    }
    return ta;
}

lv_obj_t *ui_field(lv_obj_t *parent, const char *caption, const char *initial,
    bridge_input_t input, uint32_t max_len)
{
    ui_caption(parent, caption);
    return ui_textarea(parent, initial, NULL, input, max_len, false);
}

/* ---------------- places tree and environment labels ---------------- */

const char *ui_env_label(const char *env)
{
    if(env == NULL || env[0] == '\0') return "";
    if(strcmp(env, "heated") == 0) return T("loc.env.heated");
    if(strcmp(env, "ambient") == 0) return T("loc.env.ambient");
    if(strcmp(env, "cold") == 0) return T("loc.env.cold");
    if(strcmp(env, "freezer") == 0) return T("loc.env.freezer");
    if(strcmp(env, "outdoor") == 0) return T("loc.env.outdoor");
    return env;
}

const char *ui_type_label(const char *type)
{
    if(type == NULL || type[0] == '\0') return "";
    if(strcmp(type, "site") == 0) return T("loc.type.site");
    if(strcmp(type, "building") == 0) return T("loc.type.building");
    if(strcmp(type, "room") == 0) return T("loc.type.room");
    if(strcmp(type, "furniture") == 0) return T("loc.type.furniture");
    if(strcmp(type, "container") == 0) return T("loc.type.container");
    if(strcmp(type, "vehicle") == 0) return T("loc.type.vehicle");
    if(strcmp(type, "equipment") == 0) return T("loc.type.equipment");
    return type;
}

size_t ui_places_tree(ui_place_row_t *out, size_t cap)
{
    if(out == NULL || cap == 0) return 0;
    if(cap > UI_PLACES_MAX) cap = UI_PLACES_MAX;
    hc_arena a;
    hc_view_query q;
    const hc_view_location *rows = NULL;
    size_t n = 0, total = 0;
    if(!hc_arena_init(&a, 32u * 1024u, 512u * 1024u)) return 0;
    ui_query_init(&q, 0, UI_PLACES_MAX);
    bool ok = net_view_locations(&q, &a, &rows, &n, &total);
    if(!ok || rows == NULL || n == 0) {
        hc_arena_free(&a);
        return 0;
    }
    if(n > cap) n = cap;
    static ui_place_row_t raw[UI_PLACES_MAX];
    static int parent[UI_PLACES_MAX];
    static int depth[UI_PLACES_MAX];
    static int first_child[UI_PLACES_MAX];
    static int next_sibling[UI_PLACES_MAX];
    static int last_child[UI_PLACES_MAX];
    static int stack[UI_PLACES_MAX];
    static bool seen[UI_PLACES_MAX];
    memset(raw, 0, n * sizeof(raw[0]));
    for(size_t i = 0; i < n; i++) {
        const hc_view_location *r = &rows[i];
        const char *nm = (r->name != NULL && r->name[0] != '\0'
            && r->name_lang != NULL && r->name_lang[0] != '\0')
            ? r->name : "";
        (void)SDL_snprintf(raw[i].id, sizeof(raw[i].id), "%s",
            r->id != NULL ? r->id : "");
        (void)SDL_snprintf(raw[i].code, sizeof(raw[i].code), "%s",
            r->code != NULL ? r->code : "");
        (void)SDL_snprintf(raw[i].name, sizeof(raw[i].name), "%s",
            nm[0] != '\0' ? nm : raw[i].code);
        (void)SDL_snprintf(raw[i].parent, sizeof(raw[i].parent), "%s",
            r->parent_id != NULL ? r->parent_id : "");
        (void)SDL_snprintf(raw[i].type, sizeof(raw[i].type), "%s",
            r->type != NULL ? r->type : "");
        (void)SDL_snprintf(raw[i].env, sizeof(raw[i].env), "%s",
            r->environment != NULL ? r->environment : "");
        parent[i] = -1;
        depth[i] = 0;
        first_child[i] = last_child[i] = next_sibling[i] = -1;
        seen[i] = false;
    }
    hc_arena_free(&a);
    for(size_t i = 0; i < n; i++) {
        if(raw[i].parent[0] == '\0') continue;
        for(size_t j = 0; j < n; j++) {
            if(j != i && strcmp(raw[j].id, raw[i].parent) == 0) {
                parent[i] = (int)j;
                break;
            }
        }
    }
    for(size_t i = 0; i < n; i++) {
        int cur = (int)i;
        int d = 0;
        char eff[24] = "";
        for(int guard = 0; guard < 64 && cur >= 0; guard++) {
            if(eff[0] == '\0' && raw[cur].env[0] != '\0') {
                (void)SDL_snprintf(eff, sizeof(eff), "%s", raw[cur].env);
            }
            if(parent[cur] < 0) break;
            d++;
            cur = parent[cur];
            if(cur == (int)i) {
                d = 0;
                break;
            }
        }
        depth[i] = d;
        (void)SDL_snprintf(raw[i].eff_env, sizeof(raw[i].eff_env), "%s", eff);
        int chain[64];
        int cn = 0;
        cur = (int)i;
        for(int guard = 0; guard < 64 && cur >= 0; guard++) {
            chain[cn++] = cur;
            if(parent[cur] < 0 || parent[cur] == (int)i) break;
            cur = parent[cur];
        }
        size_t used = 0;
        raw[i].path[0] = '\0';
        for(int k = cn - 1; k >= 0 && used + 1u < sizeof(raw[i].path); k--) {
            used += (size_t)SDL_snprintf(raw[i].path + used,
                sizeof(raw[i].path) - used, "%s%s", k == cn - 1 ? "" : " / ",
                raw[chain[k]].name);
        }
    }
    for(size_t i = 0; i < n; i++) {
        const int p = parent[i];
        if(p < 0) continue;
        if(first_child[p] < 0) first_child[p] = (int)i;
        else next_sibling[last_child[p]] = (int)i;
        last_child[p] = (int)i;
    }
    size_t stack_n = 0;
    for(size_t k = n; k > 0; k--) {
        const int i = (int)(k - 1u);
        if(parent[i] < 0 && stack_n < UI_PLACES_MAX) stack[stack_n++] = i;
    }
    size_t out_n = 0;
    while(stack_n > 0 && out_n < cap) {
        const int idx = stack[--stack_n];
        if(idx < 0 || (size_t)idx >= n || seen[idx]) continue;
        seen[idx] = true;
        out[out_n] = raw[idx];
        out[out_n].depth = depth[idx];
        out_n++;
        int kids[UI_PLACES_MAX];
        size_t kn = 0;
        for(int c = first_child[idx]; c >= 0 && kn < UI_PLACES_MAX;
            c = next_sibling[c]) {
            kids[kn++] = c;
        }
        for(size_t k = kn; k > 0; k--) {
            if(stack_n < UI_PLACES_MAX) stack[stack_n++] = kids[k - 1u];
        }
    }
    for(size_t i = 0; i < n && out_n < cap; i++) {
        if(!seen[i]) {
            out[out_n] = raw[i];
            out[out_n].depth = 0;
            out_n++;
        }
    }
    return out_n;
}

/* ---------------- dropdown selects and autocomplete pickers ---------------- */

typedef struct {
    lv_obj_t *btn;
    lv_obj_t *lbl;
    char title[160];
    bool is_picker;
    ui_pick_kind_t kind;
    char text[160];
    char *dst;
    size_t dst_cap;
    uint32_t selected;
    size_t n;
    char opts[SELECT_OPT_MAX][SELECT_OPT_LEN];
} ui_select_t;

static ui_select_t selects[SELECTS_MAX];
static size_t n_selects;

static lv_obj_t * modal_select_overlay;
static lv_obj_t * modal_select_list;
static lv_obj_t * modal_select_search;
static ui_select_t * modal_select_sel;
static char modal_search_text[128];
static int modal_row_idx[MODAL_ITEMS_MAX];
static char modal_item_names[MODAL_ITEMS_MAX][MODAL_ITEM_TEXT];
static char modal_item_subs[MODAL_ITEMS_MAX][MODAL_SUB_TEXT];
static int modal_item_n;
static ui_place_row_t modal_places[UI_PLACES_MAX];

static void select_update_label(ui_select_t *s);
static void open_picker_modal(ui_select_t *s);
static void open_select_modal(ui_select_t *s);
static void modal_rebuild_list(void);
static void open_new_kind_modal(const char *initial, ui_select_t *p);

static ui_select_t * select_of(lv_obj_t *obj)
{
    if(obj == NULL) return NULL;
    for(size_t i = 0; i < n_selects; i++) {
        if(selects[i].btn == obj) return &selects[i];
    }
    return NULL;
}

static void select_update_label(ui_select_t *s)
{
    if(s == NULL || s->lbl == NULL) return;
    if(s->is_picker) {
        if(s->text[0] != '\0') {
            lv_label_set_text(s->lbl, s->text);
            lv_obj_set_style_text_color(s->lbl, ui_col_text(), 0);
        }
        else {
            lv_label_set_text(s->lbl, T("pick.choose_placeholder"));
            lv_obj_set_style_text_color(s->lbl, ui_col_muted(), 0);
        }
    }
    else if(s->selected < s->n) {
        lv_label_set_text(s->lbl, s->opts[s->selected]);
        lv_obj_set_style_text_color(s->lbl, ui_col_text(), 0);
    }
    else {
        lv_label_set_text(s->lbl, "");
        lv_obj_set_style_text_color(s->lbl, ui_col_text(), 0);
    }
}

static void select_click_cb(lv_event_t *e)
{
    ui_select_t *s = (ui_select_t *)lv_event_get_user_data(e);
    if(s == NULL || s->btn == NULL) return;
    if(s->is_picker) open_picker_modal(s);
    else open_select_modal(s);
}

static ui_select_t * select_new(lv_obj_t *parent, const char *title,
    bool is_picker)
{
    if(n_selects >= SELECTS_MAX) return NULL;
    ui_select_t *s = &selects[n_selects++];
    memset(s, 0, sizeof(*s));
    s->is_picker = is_picker;
    (void)SDL_snprintf(s->title, sizeof(s->title), "%s",
        title != NULL ? title : "");
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(b, bridge_dp(48), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(b, bridge_dp(10), 0);
    lv_obj_set_style_pad_ver(b, bridge_dp(10), 0);
    lv_obj_set_style_pad_column(b, bridge_dp(8), 0);
    lv_obj_set_style_bg_color(b, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(b, ui_col_border(), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_radius(b, bridge_dp(8), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_height(l, LV_SIZE_CONTENT);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(l, bridge_font_body(), 0);
    }
    lv_obj_t *arrow = lv_label_create(b);
    lv_label_set_text(arrow, LV_SYMBOL_DOWN);
    lv_obj_set_style_text_color(arrow, ui_col_muted(), 0);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(arrow, bridge_font_body(), 0);
    }
    s->btn = b;
    s->lbl = l;
    lv_obj_add_event_cb(b, select_click_cb, LV_EVENT_CLICKED, s);
    lv_obj_add_event_cb(b, field_edit_cb, LV_EVENT_ALL, NULL);
    bridge_group_add(b);
    return s;
}

static void select_set_options_joined(ui_select_t *s, const char *options,
    uint32_t selected)
{
    if(s == NULL) return;
    s->n = 0;
    if(options != NULL) {
        const char *p = options;
        while(*p != '\0' && s->n < SELECT_OPT_MAX) {
            const char *nl = strchr(p, '\n');
            size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            if(len >= SELECT_OPT_LEN) len = SELECT_OPT_LEN - 1u;
            memcpy(s->opts[s->n], p, len);
            s->opts[s->n][len] = '\0';
            s->n++;
            if(nl == NULL) break;
            p = nl + 1;
        }
    }
    s->selected = selected < s->n ? selected : 0u;
    select_update_label(s);
}

lv_obj_t *ui_dropdown_keys(lv_obj_t *parent, const char *caption,
    const char *const *keys, size_t n, uint32_t selected)
{
    if(caption != NULL) ui_caption(parent, caption);
    ui_select_t *s = select_new(parent,
        caption != NULL ? caption : T("pick.choose_title"), false);
    if(s == NULL) return NULL;
    for(size_t i = 0; i < n && s->n < SELECT_OPT_MAX; i++) {
        (void)SDL_snprintf(s->opts[s->n], sizeof(s->opts[s->n]), "%s",
            T(keys[i]));
        s->n++;
    }
    s->selected = selected < s->n ? selected : 0u;
    select_update_label(s);
    return s->btn;
}

lv_obj_t *ui_dropdown_options(lv_obj_t *parent, const char *caption,
    const char *options, uint32_t selected)
{
    if(caption != NULL) ui_caption(parent, caption);
    ui_select_t *s = select_new(parent,
        caption != NULL ? caption : T("pick.choose_title"), false);
    if(s == NULL) return NULL;
    select_set_options_joined(s, options, selected);
    return s->btn;
}

uint32_t ui_select_get_selected(lv_obj_t *obj)
{
    ui_select_t *s = select_of(obj);
    return s != NULL ? s->selected : 0u;
}

void ui_select_set_selected(lv_obj_t *obj, uint32_t selected)
{
    ui_select_t *s = select_of(obj);
    if(s == NULL) return;
    s->selected = selected < s->n ? selected : 0u;
    select_update_label(s);
}

void ui_select_set_options(lv_obj_t *obj, const char *options,
    uint32_t selected)
{
    select_set_options_joined(select_of(obj), options, selected);
}

void ui_select_set_title(lv_obj_t *obj, const char *title)
{
    ui_select_t *s = select_of(obj);
    if(s != NULL) {
        (void)SDL_snprintf(s->title, sizeof(s->title), "%s",
            title != NULL ? title : "");
    }
}

const char *ui_picker_text(lv_obj_t *obj)
{
    ui_select_t *s = select_of(obj);
    return (s != NULL && s->is_picker) ? s->text : "";
}

void ui_picker_set_text(lv_obj_t *obj, const char *text)
{
    ui_select_t *s = select_of(obj);
    if(s == NULL || !s->is_picker) return;
    (void)SDL_snprintf(s->text, sizeof(s->text), "%s", text != NULL ? text : "");
    if(s->dst != NULL && s->dst_cap > 0) {
        const size_t cap = s->dst_cap < UI_TEXT_MAX ? s->dst_cap : UI_TEXT_MAX;
        (void)SDL_snprintf(s->dst, cap, "%s", s->text);
    }
    select_update_label(s);
    if(s->btn != NULL) {
        lv_obj_clear_state(s->btn, LV_STATE_USER_1);
        field_style_apply(s->btn);
        lv_obj_send_event(s->btn, LV_EVENT_VALUE_CHANGED, NULL);
    }
}

void ui_picker_refresh_all(void)
{
    for(size_t i = 0; i < n_selects; i++) select_update_label(&selects[i]);
}

lv_obj_t *ui_picker_options(lv_obj_t *parent, const char *caption,
    ui_pick_kind_t kind, const char *initial, char *dst, size_t dst_cap)
{
    if(caption != NULL) ui_caption(parent, caption);
    ui_select_t *s = select_new(parent,
        caption != NULL ? caption : T("pick.choose_title"), true);
    if(s == NULL) return NULL;
    s->kind = kind;
    s->dst = dst;
    s->dst_cap = dst_cap;
    (void)SDL_snprintf(s->text, sizeof(s->text), "%s",
        initial != NULL ? initial : "");
    if(dst != NULL && dst_cap > 0) {
        const size_t cap = dst_cap < UI_TEXT_MAX ? dst_cap : UI_TEXT_MAX;
        (void)SDL_snprintf(dst, cap, "%s", s->text);
    }
    select_update_label(s);
    return s->btn;
}

lv_obj_t *ui_picker(lv_obj_t *parent, const char *caption, ui_pick_kind_t kind,
    const char *initial)
{
    return ui_picker_options(parent, caption, kind, initial, NULL, 0);
}

/* ---------------- modal select and picker lists ---------------- */

static void modal_sheet_cancel_cb(lv_event_t *e)
{
    (void)e;
    ui_modal_close();
}

static void modal_row_click_cb(lv_event_t *e)
{
    const int idx = *(const int *)lv_event_get_user_data(e);
    ui_select_t *s = modal_select_sel;
    if(s == NULL || s->btn == NULL || idx < 0 || idx >= modal_item_n) return;
    if(s->is_picker) {
        char value[MODAL_ITEM_TEXT];
        (void)SDL_snprintf(value, sizeof(value), "%s", modal_item_names[idx]);
        modal_close_select();
        ui_picker_set_text(s->btn, value);
        lv_group_focus_obj(s->btn);
    }
    else {
        modal_close_select();
        s->selected = (uint32_t)idx;
        select_update_label(s);
        lv_obj_clear_state(s->btn, LV_STATE_USER_1);
        field_style_apply(s->btn);
        lv_obj_send_event(s->btn, LV_EVENT_VALUE_CHANGED, NULL);
        lv_group_focus_obj(s->btn);
    }
}

static void modal_new_kind_cb(lv_event_t *e)
{
    (void)e;
    ui_select_t *p = modal_select_sel;
    char initial[128];
    (void)SDL_snprintf(initial, sizeof(initial), "%s", modal_search_text);
    open_new_kind_modal(initial, p);
}

static void modal_search_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);
    if(ta == NULL) return;
    ui_trim_copy(lv_textarea_get_text(ta), modal_search_text,
        sizeof(modal_search_text));
    modal_rebuild_list();
}

static void modal_add_candidate(const char *main_text, const char *sub_text,
    const char *value, bool selected, int depth)
{
    if(modal_item_n >= (int)MODAL_ITEMS_MAX || modal_select_list == NULL) return;
    const int idx = modal_item_n++;
    (void)SDL_snprintf(modal_item_names[idx], sizeof(modal_item_names[idx]),
        "%s", value != NULL ? value : (main_text != NULL ? main_text : ""));
    (void)SDL_snprintf(modal_item_subs[idx], sizeof(modal_item_subs[idx]),
        "%s", sub_text != NULL ? sub_text : "");
    modal_row_idx[idx] = idx;
    lv_obj_t *row = lv_button_create(modal_select_list);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, bridge_dp(48), 0);
    lv_obj_set_style_bg_color(row,
        selected ? ui_col_accent_soft() : ui_col_card(), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_radius(row, bridge_dp(8), 0);
    lv_obj_set_style_pad_hor(row, bridge_dp(10), 0);
    lv_obj_set_style_pad_ver(row, bridge_dp(8), 0);
    lv_obj_set_style_pad_left(row, bridge_dp(10 + (depth > 0 ? depth : 0) * 16), 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, bridge_dp(8), 0);
    lv_obj_t *left = lv_obj_create(row);
    lv_obj_set_width(left, 0);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(left, 0, 0);
    lv_obj_set_style_pad_row(left, bridge_dp(2), 0);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(left, 0, 0);
    lv_obj_set_style_shadow_width(left, 0, 0);
    lv_obj_set_scrollable(left, false);
    lv_obj_set_clickable(left, false);
    ui_label(left, main_text != NULL ? main_text : "", bridge_font_body(),
        ui_col_text(), true);
    if(sub_text != NULL && sub_text[0] != '\0') {
        ui_caption(left, sub_text);
    }
    if(selected) {
        lv_obj_t *mark = lv_label_create(row);
        lv_label_set_text(mark, LV_SYMBOL_OK);
        lv_obj_set_style_text_color(mark, ui_col_accent(), 0);
        if(bridge_font_body() != NULL) {
            lv_obj_set_style_text_font(mark, bridge_font_body(), 0);
        }
    }
    lv_obj_add_event_cb(row, modal_row_click_cb, LV_EVENT_CLICKED,
        &modal_row_idx[idx]);
    bridge_group_add(row);
}

static void modal_add_new_kind(const char *query)
{
    if(modal_select_list == NULL) return;
    char msg[256];
    const hc_i18n_arg a[] = { { "name", query != NULL ? query : "" } };
    ui_fmt(msg, sizeof(msg), "pick.new_kind", a, 1u);
    lv_obj_t *b = lv_button_create(modal_select_list);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(b, bridge_dp(48), 0);
    lv_obj_set_style_bg_color(b, ui_col_accent(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_radius(b, bridge_dp(8), 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, msg);
    lv_obj_set_width(l, LV_PCT(94));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(l, bridge_font_body(), 0);
    }
    lv_obj_add_event_cb(b, modal_new_kind_cb, LV_EVENT_CLICKED, NULL);
    bridge_group_add(b);
}

static int place_name_count(const ui_place_row_t *rows, size_t n,
    const char *name)
{
    int count = 0;
    for(size_t i = 0; i < n; i++) {
        if(strcmp(rows[i].name, name) == 0) count++;
    }
    return count;
}

static void modal_rebuild_list(void)
{
    if(modal_select_list == NULL || modal_select_sel == NULL) return;
    lv_obj_clean(modal_select_list);
    modal_item_n = 0;
    ui_select_t *s = modal_select_sel;
    if(!s->is_picker) {
        for(size_t i = 0; i < s->n; i++) {
            modal_add_candidate(s->opts[i], NULL, s->opts[i],
                i == s->selected, 0);
        }
        return;
    }
    char text[128], qfold[256];
    ui_trim_copy(modal_search_text, text, sizeof(text));
    if(text[0] != '\0') {
        if(!hc_i18n_fold(&ui_i18n, text, qfold, sizeof(qfold))) {
            (void)SDL_snprintf(qfold, sizeof(qfold), "%s", text);
        }
    }
    else qfold[0] = '\0';
    hc_arena a;
    hc_view_query q;
    if(!hc_arena_init(&a, 32u * 1024u, 512u * 1024u)) return;
    if(s->kind == PICK_KIND) {
        ui_query_init(&q, 0, MODAL_ITEMS_MAX);
        if(text[0] == '\0') {
            const hc_view_kind *rows = NULL;
            size_t n = 0, total = 0;
            if(net_view_kinds(&q, &a, &rows, &n, &total)) {
                for(size_t i = 0; i < n; i++) {
                    const char *nm = rows[i].name != NULL ? rows[i].name : "";
                    modal_add_candidate(nm, NULL, nm,
                        strcmp(s->text, nm) == 0, 0);
                }
            }
        }
        else {
            const hc_view_kind_suggestion *rows = NULL;
            size_t n = 0, total = 0;
            if(net_view_suggest_kinds(&q, &a, text, &rows, &n, &total)) {
                for(size_t i = 0; i < n; i++) {
                    const char *nm = rows[i].name != NULL ? rows[i].name : "";
                    modal_add_candidate(nm, NULL, nm,
                        strcmp(s->text, nm) == 0, 0);
                }
            }
            if(n == 0) {
                ui_caption(modal_select_list, T("pick.no_kind"));
                modal_add_new_kind(text);
            }
        }
    }
    else if(s->kind == PICK_LOCATION) {
        const size_t pn = ui_places_tree(modal_places, UI_PLACES_MAX);
        size_t shown = 0;
        for(size_t i = 0; i < pn; i++) {
            const ui_place_row_t *p = &modal_places[i];
            if(text[0] != '\0') {
                char hay[640], fold[1280];
                (void)SDL_snprintf(hay, sizeof(hay), "%s %s %s", p->code,
                    p->name, p->path);
                if(!hc_i18n_fold(&ui_i18n, hay, fold, sizeof(fold))) {
                    (void)SDL_snprintf(fold, sizeof(fold), "%s", hay);
                }
                if(strstr(fold, qfold) == NULL) continue;
            }
            const bool duplicate = place_name_count(modal_places, pn, p->name) > 1;
            const char *value = duplicate ? p->code : p->name;
            const bool selected = strcmp(s->text, p->name) == 0
                || strcmp(s->text, p->code) == 0;
            char sub[MODAL_SUB_TEXT];
            if(text[0] != '\0') {
                (void)SDL_snprintf(sub, sizeof(sub), "%s", p->path);
            }
            else {
                char envtext[160] = "";
                if(p->env[0] != '\0') {
                    (void)SDL_snprintf(envtext, sizeof(envtext), "%s",
                        ui_env_label(p->env));
                }
                else if(p->eff_env[0] != '\0') {
                    const hc_i18n_arg ea[] = {
                        { "env", ui_env_label(p->eff_env) }
                    };
                    ui_fmt(envtext, sizeof(envtext),
                        "catalog.env_inherited_value", ea, 1u);
                }
                if(envtext[0] != '\0') {
                    (void)SDL_snprintf(sub, sizeof(sub), "%s · %s", p->code,
                        envtext);
                }
                else {
                    (void)SDL_snprintf(sub, sizeof(sub), "%s", p->code);
                }
            }
            modal_add_candidate(p->name, sub, value, selected,
                text[0] == '\0' ? p->depth : 0);
            shown++;
        }
        if(shown == 0) ui_caption(modal_select_list, T("pick.no_location"));
    }
    else if(s->kind == PICK_CURRENCY) {
        const hc_view_currency *rows = NULL;
        size_t n = 0, total = 0;
        if(net_view_currencies(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                char fold[640];
                if(!hc_i18n_fold(&ui_i18n, rows[i].code, fold, sizeof(fold))) {
                    (void)SDL_snprintf(fold, sizeof(fold), "%s", rows[i].code);
                }
                if(qfold[0] != '\0' && strstr(fold, qfold) == NULL) continue;
                modal_add_candidate(rows[i].code, NULL, rows[i].code,
                    strcmp(s->text, rows[i].code) == 0, 0);
            }
        }
        if(modal_item_n == 0) {
            ui_caption(modal_select_list, T("pick.no_currency"));
        }
    }
    else {
        const hc_view_account *rows = NULL;
        size_t n = 0, total = 0;
        const bool want_expense = s->kind == PICK_EXPENSE;
        if(net_view_accounts(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                const bool is_expense = strcmp(rows[i].type, "expense") == 0;
                const bool is_paying = strcmp(rows[i].type, "asset") == 0
                    || strcmp(rows[i].type, "liability") == 0;
                if(want_expense ? !is_expense : !is_paying) continue;
                char fold[640];
                if(!hc_i18n_fold(&ui_i18n, rows[i].name, fold, sizeof(fold))) {
                    (void)SDL_snprintf(fold, sizeof(fold), "%s", rows[i].name);
                }
                if(qfold[0] != '\0' && strstr(fold, qfold) == NULL) continue;
                modal_add_candidate(rows[i].name, rows[i].currency,
                    rows[i].name, strcmp(s->text, rows[i].name) == 0, 0);
            }
        }
        if(modal_item_n == 0) {
            ui_caption(modal_select_list, T("pick.no_account"));
        }
    }
    hc_arena_free(&a);
}

static lv_obj_t * modal_sheet_open(const char *title, bool with_search)
{
    modal_close_select();
    lv_obj_t *overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_40, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, bridge_dp(14), 0);
    lv_obj_set_flex_flow(overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(overlay, false);
    lv_obj_t *card = ui_card(overlay);
    lv_obj_set_width(card, LV_PCT(100));
    ui_heading(card, title != NULL && title[0] != '\0'
        ? title : T("pick.choose_title"));
    if(with_search) {
        modal_select_search = ui_textarea(card, "",
            T("pick.search_placeholder"), HC_INPUT_TEXT, 120, false);
        lv_obj_add_event_cb(modal_select_search, modal_search_cb,
            LV_EVENT_VALUE_CHANGED, NULL);
    }
    else {
        modal_select_search = NULL;
    }
    modal_select_list = lv_obj_create(card);
    lv_obj_set_width(modal_select_list, LV_PCT(100));
    lv_obj_set_height(modal_select_list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(modal_select_list, bridge_dp(360), 0);
    lv_obj_set_flex_flow(modal_select_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(modal_select_list, 0, 0);
    lv_obj_set_style_pad_row(modal_select_list, bridge_dp(4), 0);
    lv_obj_set_style_bg_opa(modal_select_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(modal_select_list, 0, 0);
    lv_obj_set_style_shadow_width(modal_select_list, 0, 0);
    lv_obj_set_scroll_dir(modal_select_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(modal_select_list, LV_SCROLLBAR_MODE_AUTO);
    ui_button(card, T("ui.cancel"), modal_sheet_cancel_cb, NULL, BTN_SECONDARY);
    modal_select_overlay = overlay;
    return card;
}

static void open_select_modal(ui_select_t *s)
{
    if(s == NULL || s->btn == NULL) return;
    modal_sheet_open(s->title, false);
    modal_select_sel = s;
    modal_search_text[0] = '\0';
    modal_rebuild_list();
}

static void open_picker_modal(ui_select_t *s)
{
    if(s == NULL || s->btn == NULL) return;
    modal_sheet_open(s->title, true);
    modal_select_sel = s;
    modal_search_text[0] = '\0';
    modal_rebuild_list();
}

/* ---------------- modal: confirm and new kind ---------------- */

static lv_obj_t * modal_overlay;
static void (*modal_cb)(void *);
static void * modal_data;
static lv_obj_t * kind_modal;
static lv_obj_t * km_name, * km_unit, * km_track, * km_status;
static ui_select_t * km_picker;
static size_t kind_select_mark;

static bool modal_is_open(void)
{
    return modal_overlay != NULL || kind_modal != NULL
        || modal_select_overlay != NULL;
}

static void modal_close_select(void)
{
    const bool had_modal = modal_overlay != NULL
        || modal_select_overlay != NULL;
    if(modal_overlay != NULL) {
        lv_obj_delete(modal_overlay);
        modal_overlay = NULL;
    }
    if(modal_select_overlay != NULL) {
        lv_obj_delete(modal_select_overlay);
        modal_select_overlay = NULL;
    }
    modal_select_list = NULL;
    modal_select_search = NULL;
    modal_select_sel = NULL;
    modal_search_text[0] = '\0';
    modal_item_n = 0;
    modal_cb = NULL;
    modal_data = NULL;
    if(had_modal) bridge_keyboard_down();
}

static void modal_close_top(void)
{
    if(modal_select_overlay != NULL) {
        modal_close_select();
        return;
    }
    ui_modal_close();
}

void ui_modal_close(void)
{
    const bool had_kind_modal = kind_modal != NULL;
    modal_close_select();
    if(kind_modal != NULL) {
        lv_obj_delete(kind_modal);
        kind_modal = NULL;
        n_selects = kind_select_mark;
    }
    if(km_status != NULL) {
        for(size_t i = 0; i < n_page_status; i++) {
            if(page_status[i] == km_status) {
                page_status[i] = page_status[--n_page_status];
                break;
            }
        }
        km_status = NULL;
    }
    if(had_kind_modal) bridge_keyboard_down();
}

static lv_obj_t * modal_card(const char *title, lv_obj_t **overlay_out)
{
    lv_obj_t *overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_40, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, bridge_dp(16), 0);
    lv_obj_set_scrollable(overlay, false);
    lv_obj_t *card = ui_card(overlay);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_bg_color(card, ui_col_card(), 0);
    lv_obj_update_layout(overlay);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    ui_heading(card, title);
    *overlay_out = overlay;
    return card;
}

static void confirm_yes_cb(lv_event_t *e)
{
    (void)e;
    void (*cb)(void *) = modal_cb;
    void *data = modal_data;
    ui_modal_close();
    if(cb != NULL) cb(data);
}

static void modal_cancel_cb(lv_event_t *e)
{
    (void)e;
    ui_modal_close();
}

void ui_confirm_open(const char *title, const char *message,
    const char *confirm_text, bool danger, void (*cb)(void *data), void *data)
{
    ui_modal_close();
    modal_cb = cb;
    modal_data = data;
    lv_obj_t *overlay = NULL;
    lv_obj_t *card = modal_card(title, &overlay);
    modal_overlay = overlay;
    ui_text(card, message);
    lv_obj_t *row = ui_button_row(card);
    lv_obj_t *cancel = ui_button_pct(row, T("ui.cancel"), modal_cancel_cb,
        NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(cancel, 1);
    lv_obj_t *yes = ui_button_pct(row, confirm_text, confirm_yes_cb, NULL,
        danger ? BTN_DANGER : BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(yes, 1);
}

static void km_add_cb(lv_event_t *e)
{
    (void)e;
    char name[128], id[64], err[256];
    static const char *const unit_codes[] = { "g", "kg", "ml", "l", "pc" };
    static const char *const track_codes[] = {
        "bulk", "lot", "unit", "lot+unit"
    };
    ui_trim_copy(lv_textarea_get_text(km_name), name, sizeof(name));
    if(name[0] == '\0') {
        ui_status_set(km_status, T("form.err.fill"), 2);
        return;
    }
    uint32_t usel = ui_select_get_selected(km_unit);
    uint32_t tsel = ui_select_get_selected(km_track);
    if(usel > 4u) usel = 0;
    if(tsel > 3u) tsel = 0;
    if(net_record_kind_add(unit_codes[usel], track_codes[tsel], name,
        ui_locale, id, sizeof(id), err, sizeof(err))) {
        ui_select_t *p = km_picker;
        ui_modal_close();
        if(p != NULL && p->btn != NULL) {
            ui_picker_set_text(p->btn, name);
            lv_group_focus_obj(p->btn);
        }
    }
    else {
        char why[UI_STATUS_LEN];
        ui_err_text(err, why, sizeof(why));
        ui_status_set(km_status, why, 2);
    }
}

static void open_new_kind_modal(const char *initial, ui_select_t *p)
{
    ui_modal_close();
    kind_select_mark = n_selects;
    km_picker = p;
    lv_obj_t *overlay = NULL;
    lv_obj_t *card = modal_card(T("kind.new.title"), &overlay);
    kind_modal = overlay;
    km_name = ui_field(card, T("kind.new.name"), initial, HC_INPUT_TEXT, 120);
    static const char *const units[] = {
        "unit.g", "unit.kg", "unit.ml", "unit.l", "unit.pc"
    };
    static const char *const tracks[] = {
        "track.bulk", "track.lot", "track.unit", "track.both"
    };
    km_unit = ui_dropdown_keys(card, T("kind.new.unit"), units, 5, 4);
    km_track = ui_dropdown_keys(card, T("kind.new.track"), tracks, 4, 0);
    lv_obj_t *row = ui_button_row(card);
    lv_obj_t *cancel = ui_button_pct(row, T("ui.cancel"), modal_cancel_cb,
        NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(cancel, 1);
    lv_obj_t *add = ui_button_pct(row, T("kind.new.add_short"), km_add_cb, NULL,
        BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(add, 1);
    km_status = ui_status_label(card);
}

/* ---------------- date picker ---------------- */

static ui_date_picker_t date_pickers[DATE_PICKERS_MAX];
static size_t n_date_pickers;

static void date_mode_cb(lv_event_t *e)
{
    ui_date_picker_t *p = (ui_date_picker_t *)lv_event_get_user_data(e);
    if(p == NULL || p->mode == NULL) return;
    const bool on = ui_select_get_selected(p->mode) == 1u;
    if(on) lv_obj_set_hidden(p->row, false);
    else lv_obj_set_hidden(p->row, true);
}

static bool date_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int date_days_in_month(int y, int mon)
{
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if(mon < 1 || mon > 12) return 31;
    return (mon == 2 && date_leap(y)) ? 29 : days[mon - 1];
}

static void date_days_sync(ui_date_picker_t *p)
{
    if(p == NULL || p->day == NULL || p->month == NULL || p->year == NULL) return;
    const int mon = (int)ui_select_get_selected(p->month) + 1;
    const int year = p->year0 + (int)ui_select_get_selected(p->year);
    const int days = date_days_in_month(year, mon);
    char opts[128];
    size_t used = 0;
    opts[0] = '\0';
    for(int i = 1; i <= days; i++) {
        used += (size_t)SDL_snprintf(opts + used, sizeof(opts) - used, "%s%d",
            i > 1 ? "\n" : "", i);
    }
    uint32_t sel = ui_select_get_selected(p->day);
    if((int)sel >= days) sel = (uint32_t)(days - 1);
    ui_select_set_options(p->day, opts, sel);
}

static void date_days_cb(lv_event_t *e)
{
    ui_date_picker_t *p = (ui_date_picker_t *)lv_event_get_user_data(e);
    date_days_sync(p);
}

ui_date_picker_t *ui_date_picker(lv_obj_t *parent, const char *caption,
    bool optional, const char *initial_iso)
{
    if(n_date_pickers >= DATE_PICKERS_MAX) return NULL;
    ui_date_picker_t *p = &date_pickers[n_date_pickers++];
    memset(p, 0, sizeof(*p));
    p->optional = optional;
    char today[11];
    plat_today(today);
    int y = 0, mo = 0, d = 0;
    if(sscanf(today, "%4d-%2d-%2d", &y, &mo, &d) != 3) {
        y = 2026; mo = 1; d = 1;
    }
    const int today_year = y;
    int iy = y, imo = mo, id = d;
    if(initial_iso != NULL && strlen(initial_iso) == 10u) {
        (void)sscanf(initial_iso, "%4d-%2d-%2d", &iy, &imo, &id);
    }
    if(caption != NULL) ui_caption(parent, caption);
    if(optional) {
        static const char *const modes[] = { "date.none", "date.set" };
        p->mode = ui_dropdown_keys(parent, NULL, modes, 2,
            (initial_iso != NULL && initial_iso[0] != '\0') ? 1u : 0u);
        ui_select_set_title(p->mode, T("date.set"));
        lv_obj_add_event_cb(p->mode, date_mode_cb, LV_EVENT_VALUE_CHANGED, p);
    }
    p->row = ui_row(parent);
    p->box = p->row;
    char days[128];
    size_t used = 0;
    for(int i = 1; i <= 31; i++) {
        used += (size_t)SDL_snprintf(days + used, sizeof(days) - used, "%s%d",
            i > 1 ? "\n" : "", i);
    }
    p->day = ui_dropdown_options(p->row, NULL, days,
        (uint32_t)((id >= 1 && id <= 31) ? id - 1 : 0));
    ui_select_set_title(p->day, T("date.day"));
    lv_obj_set_width(p->day, LV_PCT(28));

    static const char *const months[] = {
        "month.1", "month.2", "month.3", "month.4", "month.5", "month.6",
        "month.7", "month.8", "month.9", "month.10", "month.11", "month.12"
    };
    char mopts[512];
    size_t mu = 0;
    mopts[0] = '\0';
    for(size_t i = 0; i < 12; i++) {
        const char *text = T(months[i]);
        mu += (size_t)SDL_snprintf(mopts + mu, sizeof(mopts) - mu, "%s%s",
            i > 0 ? "\n" : "", text);
    }
    p->month = ui_dropdown_options(p->row, NULL, mopts,
        (uint32_t)((imo >= 1 && imo <= 12) ? imo - 1 : 0));
    ui_select_set_title(p->month, T("date.month"));
    lv_obj_set_width(p->month, LV_PCT(40));

    p->year0 = today_year;
    char years[128];
    used = 0;
    for(int i = 0; i < 9; i++) {
        used += (size_t)SDL_snprintf(years + used, sizeof(years) - used, "%s%d",
            i > 0 ? "\n" : "", today_year + i);
    }
    int ysel = iy - today_year;
    if(ysel < 0) ysel = 0;
    if(ysel > 8) ysel = 8;
    p->year = ui_dropdown_options(p->row, NULL, years, (uint32_t)ysel);
    ui_select_set_title(p->year, T("date.year"));
    lv_obj_set_width(p->year, LV_PCT(28));
    lv_obj_add_event_cb(p->month, date_days_cb, LV_EVENT_VALUE_CHANGED, p);
    lv_obj_add_event_cb(p->year, date_days_cb, LV_EVENT_VALUE_CHANGED, p);
    date_days_sync(p);
    ui_select_set_selected(p->day,
        (uint32_t)((id >= 1 && id <= date_days_in_month(iy, imo)) ? id - 1 : 0));
    if(optional && ui_select_get_selected(p->mode) == 0u) {
        lv_obj_set_hidden(p->row, true);
    }
    return p;
}

bool ui_date_get(ui_date_picker_t *pick, char out[11])
{
    if(pick == NULL) return false;
    if(pick->optional && ui_select_get_selected(pick->mode) == 0u) {
        out[0] = '\0';
        return true;
    }
    const int day = (int)ui_select_get_selected(pick->day) + 1;
    const int mon = (int)ui_select_get_selected(pick->month) + 1;
    const int year = pick->year0 + (int)ui_select_get_selected(pick->year);
    (void)SDL_snprintf(out, 11, "%04d-%02d-%02d", year, mon, day);
    return true;
}

/* ---------------- collapsible sections ---------------- */

typedef struct {
    lv_obj_t *content;
    lv_obj_t *title_lbl;
    char title[160];
    bool open;
} ui_disclosure_t;

static ui_disclosure_t disclosures[DISCLOSURES_MAX];
static size_t n_disclosures;

static void disclosure_update(ui_disclosure_t *d)
{
    char text[200];
    (void)SDL_snprintf(text, sizeof(text), "%s   %s", d->title,
        d->open ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT);
    lv_label_set_text(d->title_lbl, text);
    if(d->open) lv_obj_set_hidden(d->content, false);
    else lv_obj_set_hidden(d->content, true);
}

static void disclosure_cb(lv_event_t *e)
{
    ui_disclosure_t *d = (ui_disclosure_t *)lv_event_get_user_data(e);
    if(d == NULL) return;
    d->open = !d->open;
    disclosure_update(d);
}

lv_obj_t *ui_disclosure(lv_obj_t *parent, const char *title, bool open)
{
    if(n_disclosures >= DISCLOSURES_MAX) {
        lv_obj_t *c = ui_card(parent);
        ui_heading(c, title);
        return c;
    }
    ui_disclosure_t *d = &disclosures[n_disclosures++];
    memset(d, 0, sizeof(*d));
    (void)SDL_snprintf(d->title, sizeof(d->title), "%s", title);
    d->open = open;
    lv_obj_t *wrap = lv_obj_create(parent);
    lv_obj_set_width(wrap, LV_PCT(100));
    lv_obj_set_height(wrap, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wrap, 0, 0);
    lv_obj_set_style_pad_row(wrap, bridge_dp(6), 0);
    lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wrap, 0, 0);
    lv_obj_set_style_shadow_width(wrap, 0, 0);
    lv_obj_set_scrollable(wrap, false);
    lv_obj_t *hdr = lv_button_create(wrap);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(hdr, bridge_dp(48), 0);
    lv_obj_set_style_bg_color(hdr, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(hdr, ui_col_border(), 0);
    lv_obj_set_style_border_width(hdr, 1, 0);
    lv_obj_set_style_radius(hdr, bridge_dp(10), 0);
    lv_obj_set_style_shadow_width(hdr, 0, 0);
    lv_obj_set_style_pad_hor(hdr, bridge_dp(12), 0);
    lv_obj_set_style_pad_ver(hdr, bridge_dp(10), 0);
    lv_obj_t *lbl = lv_label_create(hdr);
    lv_label_set_text(lbl, "");
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(lbl, ui_col_accent(), 0);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(lbl, bridge_font_body(), 0);
    }
    lv_obj_add_event_cb(hdr, disclosure_cb, LV_EVENT_CLICKED, d);
    bridge_group_add(hdr);
    d->title_lbl = lbl;
    d->content = lv_obj_create(wrap);
    lv_obj_set_width(d->content, LV_PCT(100));
    lv_obj_set_height(d->content, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(d->content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(d->content, bridge_dp(12), 0);
    lv_obj_set_style_pad_row(d->content, bridge_dp(8), 0);
    lv_obj_set_style_bg_color(d->content, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(d->content, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(d->content, ui_col_border(), 0);
    lv_obj_set_style_border_width(d->content, 1, 0);
    lv_obj_set_style_radius(d->content, bridge_dp(10), 0);
    lv_obj_set_style_shadow_width(d->content, 0, 0);
    lv_obj_set_scrollable(d->content, false);
    disclosure_update(d);
    return d->content;
}

void ui_disclosure_close_all(void)
{
    for(size_t i = 0; i < n_disclosures; i++) {
        disclosures[i].open = false;
        disclosure_update(&disclosures[i]);
    }
}

/* ---------------- page shell ---------------- */

void ui_back_button_cb(lv_event_t *e);

lv_obj_t *ui_page_body(void)
{
    return page_body;
}

lv_obj_t *ui_page_open(const char *title, bool show_back, bool scrollable)
{
    timers_clear();
    ui_modal_close();
    n_selects = 0;
    n_date_pickers = 0;
    n_disclosures = 0;
    n_page_status = 0;
    lv_obj_clean(page_area);
    bridge_group_clear();

    lv_obj_t *root = lv_obj_create(page_area);
    page_root = root;
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_shadow_width(root, 0, 0);
    lv_obj_set_scrollable(root, false);

    lv_obj_t *header = lv_obj_create(root);
    lv_obj_set_size(header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(header, bridge_dp(16), 0);
    lv_obj_set_style_pad_top(header, bridge_dp(10), 0);
    lv_obj_set_style_pad_bottom(header, bridge_dp(4), 0);
    lv_obj_set_style_pad_column(header, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(header, 0, 0);
    lv_obj_set_style_shadow_width(header, 0, 0);
    lv_obj_set_scrollable(header, false);
    /* Keep keyboard/group focus on a 1x1 anchor in the fixed header when a
     * page is built: otherwise the first widget in the scroll body (often
     * near its bottom) is auto-focused and scrolls the new page there. */
    {
        lv_obj_t *anchor = lv_obj_create(header);
        lv_obj_set_size(anchor, 1, 1);
        lv_obj_set_ignore_layout(anchor, true);
        lv_obj_set_style_bg_opa(anchor, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(anchor, 0, 0);
        lv_obj_set_style_pad_all(anchor, 0, 0);
        lv_obj_set_style_shadow_width(anchor, 0, 0);
        lv_obj_set_scrollable(anchor, false);
        bridge_group_add(anchor);
    }
    if(show_back) {
        lv_obj_t *back = lv_button_create(header);
        lv_obj_set_size(back, bridge_dp(48), bridge_dp(48));
        lv_obj_set_style_bg_color(back, ui_col_card(), 0);
        lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(back, ui_col_border(), 0);
        lv_obj_set_style_border_width(back, 1, 0);
        lv_obj_set_style_radius(back, bridge_dp(10), 0);
        lv_obj_set_style_shadow_width(back, 0, 0);
        lv_obj_t *bl = lv_label_create(back);
        lv_label_set_text(bl, LV_SYMBOL_LEFT);
        lv_obj_center(bl);
        lv_obj_set_style_text_color(bl, ui_col_accent(), 0);
        lv_obj_add_event_cb(back, ui_back_button_cb, LV_EVENT_CLICKED, NULL);
        bridge_group_add(back);
    }
    lv_obj_t *tl = lv_label_create(header);
    lv_label_set_text(tl, title != NULL ? title : "");
    lv_obj_set_flex_grow(tl, 1);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    if(bridge_font_title() != NULL) {
        lv_obj_set_style_text_font(tl, bridge_font_title(), 0);
    }
    lv_obj_set_style_text_color(tl, ui_col_text(), 0);

    page_body = lv_obj_create(root);
    lv_obj_set_width(page_body, LV_PCT(100));
    lv_obj_set_height(page_body, 0);
    lv_obj_set_flex_grow(page_body, 1);
    lv_obj_set_flex_flow(page_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(page_body, bridge_dp(16), 0);
    lv_obj_set_style_pad_top(page_body, bridge_dp(8), 0);
    lv_obj_set_style_pad_bottom(page_body, bridge_dp(16), 0);
    lv_obj_set_style_pad_row(page_body, bridge_dp(12), 0);
    lv_obj_set_style_bg_opa(page_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(page_body, 0, 0);
    lv_obj_set_style_shadow_width(page_body, 0, 0);
    if(scrollable) {
        lv_obj_set_scroll_dir(page_body, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(page_body, LV_SCROLLBAR_MODE_AUTO);
    }
    else {
        lv_obj_set_scrollable(page_body, false);
    }
    if(flash_msg[0] != '\0') {
        lv_obj_t *banner = lv_obj_create(page_body);
        lv_obj_set_width(banner, LV_PCT(100));
        lv_obj_set_height(banner, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(banner, bridge_dp(12), 0);
        lv_obj_set_style_pad_ver(banner, bridge_dp(10), 0);
        lv_obj_set_style_border_width(banner, 0, 0);
        lv_obj_set_style_radius(banner, bridge_dp(10), 0);
        lv_obj_set_style_shadow_width(banner, 0, 0);
        lv_obj_set_scrollable(banner, false);
        lv_obj_set_style_bg_color(banner,
            flash_kind == 2 ? ui_col_err_bg() : ui_col_ok_bg(), 0);
        lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0);
        lv_obj_t *fl = lv_label_create(banner);
        lv_label_set_text(fl, flash_msg);
        lv_obj_set_width(fl, LV_PCT(100));
        lv_label_set_long_mode(fl, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_color(fl,
            flash_kind == 2 ? ui_col_err() : ui_col_ok(), 0);
        if(bridge_font_body() != NULL) {
            lv_obj_set_style_text_font(fl, bridge_font_body(), 0);
        }
        flash_msg[0] = '\0';
        flash_kind = 0;
    }
    return page_body;
}

void ui_back_button_cb(lv_event_t *e)
{
    (void)e;
    (void)ui_back();
}

/* ---------------- page footer and menu cards ---------------- */

void ui_page_footer(const char *text, lv_event_cb_t cb, void *user,
    ui_btn_style_t style)
{
    if(page_root == NULL) return;
    lv_obj_t *foot = lv_obj_create(page_root);
    lv_obj_set_width(foot, LV_PCT(100));
    lv_obj_set_height(foot, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(foot, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(foot, bridge_dp(16), 0);
    lv_obj_set_style_pad_top(foot, bridge_dp(8), 0);
    lv_obj_set_style_pad_bottom(foot, bridge_dp(10), 0);
    lv_obj_set_style_bg_color(foot, ui_col_bg(), 0);
    lv_obj_set_style_bg_opa(foot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(foot, ui_col_border(), 0);
    lv_obj_set_style_border_side(foot, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(foot, 1, 0);
    lv_obj_set_style_radius(foot, 0, 0);
    lv_obj_set_style_shadow_width(foot, 0, 0);
    lv_obj_set_scrollable(foot, false);
    ui_button(foot, text, cb, user, style);
}

lv_obj_t *ui_pair_row(lv_obj_t *parent, const char *title,
    const char *subtitle, const char *value)
{
    lv_obj_t *row = ui_row(parent);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_t *left = lv_obj_create(row);
    lv_obj_set_width(left, 0);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(left, 0, 0);
    lv_obj_set_style_pad_row(left, bridge_dp(2), 0);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(left, 0, 0);
    lv_obj_set_style_shadow_width(left, 0, 0);
    lv_obj_set_scrollable(left, false);
    lv_obj_t *tl = lv_label_create(left);
    lv_label_set_text(tl, title != NULL ? title : "");
    lv_obj_set_width(tl, LV_PCT(100));
    lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
    if(bridge_font_body() != NULL)
        lv_obj_set_style_text_font(tl, bridge_font_body(), 0);
    lv_obj_set_style_text_color(tl, ui_col_text(), 0);
    if(subtitle != NULL && subtitle[0] != '\0') {
        lv_obj_t *sl = lv_label_create(left);
        lv_label_set_text(sl, subtitle);
        lv_obj_set_width(sl, LV_PCT(100));
        lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
        if(bridge_font_caption() != NULL)
            lv_obj_set_style_text_font(sl, bridge_font_caption(), 0);
        lv_obj_set_style_text_color(sl, ui_col_muted(), 0);
    }
    lv_obj_t *vl = lv_label_create(row);
    lv_label_set_text(vl, value != NULL ? value : "");
    lv_label_set_long_mode(vl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
    if(bridge_font_body() != NULL)
        lv_obj_set_style_text_font(vl, bridge_font_body(), 0);
    lv_obj_set_style_text_color(vl, ui_col_text(), 0);
    return row;
}

lv_obj_t *ui_menu_card(lv_obj_t *parent, const char *title, const char *summary,
    lv_event_cb_t cb, void *user, lv_obj_t **summary_out)
{
    lv_obj_t *card = ui_card(parent);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(card, bridge_dp(10), 0);
    lv_obj_set_style_pad_ver(card, bridge_dp(12), 0);
    lv_obj_set_style_min_height(card, bridge_dp(64), 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0xF9F8F4),
        LV_STATE_PRESSED);
    lv_obj_t *left = lv_obj_create(card);
    lv_obj_set_width(left, 0);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(left, 0, 0);
    lv_obj_set_style_pad_row(left, bridge_dp(2), 0);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(left, 0, 0);
    lv_obj_set_style_shadow_width(left, 0, 0);
    lv_obj_set_scrollable(left, false);
    lv_obj_set_clickable(left, false);
    lv_obj_t *tl = lv_label_create(left);
    lv_label_set_text(tl, title != NULL ? title : "");
    lv_obj_set_width(tl, LV_PCT(100));
    lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
    if(bridge_font_heading() != NULL)
        lv_obj_set_style_text_font(tl, bridge_font_heading(), 0);
    lv_obj_set_style_text_color(tl, ui_col_text(), 0);
    lv_obj_t *sl = lv_label_create(left);
    lv_label_set_text(sl, summary != NULL ? summary : "");
    lv_obj_set_width(sl, LV_PCT(100));
    lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
    if(bridge_font_caption() != NULL)
        lv_obj_set_style_text_font(sl, bridge_font_caption(), 0);
    lv_obj_set_style_text_color(sl, ui_col_muted(), 0);
    lv_obj_t *arrow = lv_label_create(card);
    lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
    if(bridge_font_body() != NULL)
        lv_obj_set_style_text_font(arrow, bridge_font_body(), 0);
    lv_obj_set_style_text_color(arrow, ui_col_accent(), 0);
    lv_obj_set_clickable(card, true);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, user);
    bridge_group_add(card);
    if(summary_out != NULL) *summary_out = sl;
    return card;
}

/* ---------------- account defaults ---------------- */

void account_default_names(char paying[UI_TEXT_MAX],
    char expense[UI_TEXT_MAX], char place[UI_TEXT_MAX])
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *ar = NULL;
    const hc_view_location *lr = NULL;
    size_t n = 0, total = 0;

    if(paying != NULL) {
        (void)SDL_snprintf(paying, UI_TEXT_MAX, "%s", ui_pref_paying);
    }
    if(expense != NULL) {
        (void)SDL_snprintf(expense, UI_TEXT_MAX, "%s", ui_pref_expense);
    }
    if(place != NULL) {
        (void)SDL_snprintf(place, UI_TEXT_MAX, "%s", ui_pref_place);
    }
    ui_query_init(&q, 0, 64);
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        if(net_view_accounts(&q, &a, &ar, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(paying != NULL && paying[0] == '\0'
                    && strcmp(ar[i].type, "asset") == 0) {
                    (void)SDL_snprintf(paying, UI_TEXT_MAX, "%s", ar[i].name);
                }
                if(expense != NULL && expense[0] == '\0'
                    && strcmp(ar[i].type, "expense") == 0) {
                    (void)SDL_snprintf(expense, UI_TEXT_MAX, "%s", ar[i].name);
                }
            }
        }
        hc_arena_free(&a);
    }
    if(hc_arena_init(&a, 16u * 1024u, 256u * 1024u)) {
        n = 0; total = 0;
        if(net_view_locations(&q, &a, &lr, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(place != NULL && place[0] == '\0' && lr[i].is_inbox) {
                    const char *nm = (lr[i].name != NULL && lr[i].name[0] != '\0'
                        && lr[i].name_lang != NULL && lr[i].name_lang[0] != '\0')
                        ? lr[i].name : lr[i].code;
                    (void)SDL_snprintf(place, UI_TEXT_MAX, "%s", nm);
                }
            }
        }
        hc_arena_free(&a);
    }
}

/* ---------------- the shell ---------------- */

static void nav_click_cb(lv_event_t *e)
{
    const ui_tab_t tab = (ui_tab_t)(uintptr_t)(void *)lv_event_get_user_data(e);
    ui_switch_tab(tab);
}

static void autotabs_cb(lv_timer_t *t)
{
    (void)t;
    static uint32_t active;
    active = (active + 1u) % (uint32_t)TAB_COUNT;
    ui_switch_tab((ui_tab_t)active);
}

static void build_nav(lv_obj_t *scr)
{
    lv_obj_t *nav = lv_obj_create(scr);
    lv_obj_set_width(nav, LV_PCT(100));
    lv_obj_set_height(nav, bridge_dp(64));
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(nav, bridge_dp(4), 0);
    lv_obj_set_style_pad_column(nav, bridge_dp(4), 0);
    lv_obj_set_style_bg_color(nav, ui_col_card(), 0);
    lv_obj_set_style_bg_opa(nav, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(nav, ui_col_border(), 0);
    lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(nav, 1, 0);
    lv_obj_set_style_radius(nav, 0, 0);
    lv_obj_set_style_shadow_width(nav, 0, 0);
    lv_obj_set_scrollable(nav, false);
    for(size_t i = 0; i < TAB_COUNT; i++) {
        lv_obj_t *b = lv_button_create(nav);
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_height(b, LV_PCT(100));
        lv_obj_set_style_radius(b, bridge_dp(10), 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, "");
        lv_obj_center(l);
        if(bridge_font_tab() != NULL) {
            lv_obj_set_style_text_font(l, bridge_font_tab(), 0);
        }
        lv_obj_add_event_cb(b, nav_click_cb, LV_EVENT_CLICKED,
            (void *)(uintptr_t)i);
        nav_btn[i] = b;
        nav_lbl[i] = l;
    }
}

void screens_build(void)
{
    if(!ui_loaded) {
        locale_load();
        prefs_load();
        ui_loaded = true;
    }
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, ui_col_bg(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(scr, ui_col_text(), 0);
    if(bridge_font_body() != NULL) {
        lv_obj_set_style_text_font(scr, bridge_font_body(), 0);
    }
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_pad_row(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_clean(scr);

    page_area = lv_obj_create(scr);
    lv_obj_set_width(page_area, LV_PCT(100));
    lv_obj_set_height(page_area, 0);
    lv_obj_set_flex_grow(page_area, 1);
    lv_obj_set_style_pad_all(page_area, 0, 0);
    lv_obj_set_style_bg_opa(page_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(page_area, 0, 0);
    lv_obj_set_style_shadow_width(page_area, 0, 0);
    lv_obj_set_scrollable(page_area, false);

    build_nav(scr);
    depth = 0;
    stack[depth++] = PAGE_STOCK;
    build_current_page();
    const char *autotabs = SDL_getenv("HC_AUTOTABS");
    if(autotabs != NULL && autotabs[0] != '\0'
        && strcmp(autotabs, "0") != 0) {
        (void)lv_timer_create(autotabs_cb, 600, NULL);
        SDL_Log("auto tab cycle on");
    }
}

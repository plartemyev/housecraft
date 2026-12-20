/* ui.h — the redesigned native client: a four-tab shell, detail pages and
 * the shared widget vocabulary (docs/design/ui, D67). */
#ifndef HC_UI_H
#define HC_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"
#include "hc_i18n.h"
#include "lvgl.h"
#include "net.h"
#include "platform.h"

#define UI_TEXT_MAX 200u
#define UI_STATUS_LEN 384u

typedef enum {
    TAB_STOCK = 0,
    TAB_SHOP,
    TAB_MONEY,
    TAB_MORE,
    TAB_COUNT
} ui_tab_t;

typedef enum {
    PAGE_STOCK = 0,
    PAGE_STOCK_ITEM,
    PAGE_STOCK_OP,
    PAGE_SHOP,
    PAGE_PURCHASE,
    PAGE_PURCHASE_ADD,
    PAGE_PURCHASE_REVIEW,
    PAGE_WISH_ADD,
    PAGE_WISH_ITEM,
    PAGE_ORDER_NEW,
    PAGE_ORDER_DETAIL,
    PAGE_ORDER_PAY,
    PAGE_ORDER_DELIVER,
    PAGE_MONEY,
    PAGE_FX,
    PAGE_TRANSFER,
    PAGE_WHATIF,
    PAGE_MORE,
    PAGE_SETUP,
    PAGE_ACCOUNTS,
    PAGE_CATALOG,
    PAGE_DEVICES,
    PAGE_PAIR,
    PAGE_BACKUP,
    PAGE_CONFLICTS,
    PAGE_COUNT
} ui_page_t;

typedef enum {
    BTN_PRIMARY = 0,
    BTN_SECONDARY,
    BTN_DANGER,
    BTN_QUIET
} ui_btn_style_t;

typedef enum {
    PICK_KIND = 0,
    PICK_LOCATION,
    PICK_ACCOUNT,
    PICK_EXPENSE,
    PICK_CURRENCY
} ui_pick_kind_t;

#define UI_PLACES_MAX 256U

/* One place in tree order (depth 0 for roots), with its own environment and
 * the environment inherited from the enclosing places when it has none. */
typedef struct {
    char id[64];
    char code[64];
    char name[160];
    char parent[64];
    char type[24];
    char env[24];
    char eff_env[24];
    char path[400];
    int depth;
} ui_place_row_t;

typedef enum {
    STOCK_OP_COUNT = 0,
    STOCK_OP_IN,
    STOCK_OP_OUT,
    STOCK_OP_MOVE,
    STOCK_OP_LOT_OPEN,
    STOCK_OP_UNIT_MOVE,
    STOCK_OP_TRANSFORM
} ui_stock_op_t;

typedef struct {
    char kind_id[64];
    char kind_name[160];
    char kind_unit[24];
    ui_stock_op_t op;
} ui_stock_ctx_t;

typedef struct {
    bool optional;
    lv_obj_t * box;
    lv_obj_t * mode;
    lv_obj_t * row;
    lv_obj_t * day;
    lv_obj_t * month;
    lv_obj_t * year;
    int year0;
} ui_date_picker_t;

/* Shared state and navigation (screens.c). */
extern hc_i18n ui_i18n;
extern char ui_locale[16];
extern ui_stock_ctx_t ui_stock_ctx;
extern char ui_order_id[64];
extern char ui_wish_id[64];
extern char ui_new_kind_name[128];
extern char ui_pref_paying[UI_TEXT_MAX];
extern char ui_pref_expense[UI_TEXT_MAX];
extern char ui_pref_place[UI_TEXT_MAX];
void ui_prefs_save(void);

const char *T(const char *key);
void ui_fmt(char *out, size_t cap, const char *key, const hc_i18n_arg *args,
    size_t n_args);
void ui_fmt_n(char *out, size_t cap, const char *key, long long n);
void ui_fmt_plural(char *out, size_t cap, const char *key, long long count);
void ui_err_text(const char *err, char *out, size_t cap);
bool ui_parse_amount(const char *s, long long exponent, long long *out);
const char *ui_trim_copy(const char *s, char *out, size_t cap);
void fmt_money(char *out, size_t cap, long long amount_minor,
    const char *currency, long long exponent);
void fmt_date(char *out, size_t cap, const char *iso_date);
void fmt_number(char *out, size_t cap, long long value);
const char *unit_short(const char *base_unit);
void ui_query_init(hc_view_query *q, size_t offset, size_t limit);
void ui_toggle_locale(void);

void ui_label_suffix(lv_obj_t *label, const char *text, const char *suffix);
bool ui_has_accounts(void);
void ui_flash(const char *text);
void ui_flash_err(const char *text);
void ui_go(ui_page_t page);
void ui_replace(ui_page_t page);
bool ui_back(void);
void ui_switch_tab(ui_tab_t tab);
void ui_rebuild_page(void);
void ui_pop_to(ui_page_t page);

/* Shared widget helpers (screens.c). */
lv_obj_t *ui_page_open(const char *title, bool show_back, bool scrollable);
lv_obj_t *ui_page_body(void);
void ui_page_footer(const char *text, lv_event_cb_t cb, void *user,
    ui_btn_style_t style);
lv_obj_t *ui_menu_card(lv_obj_t *parent, const char *title, const char *summary,
    lv_event_cb_t cb, void *user, lv_obj_t **summary_out);
lv_obj_t *ui_pair_row(lv_obj_t *parent, const char *title,
    const char *subtitle, const char *value);
lv_obj_t *ui_card(lv_obj_t *parent);
lv_obj_t *ui_row(lv_obj_t *parent);
lv_obj_t *ui_label(lv_obj_t *parent, const char *text, lv_font_t *font,
    lv_color_t color, bool wrap);
lv_obj_t *ui_text(lv_obj_t *parent, const char *text);
lv_obj_t *ui_caption(lv_obj_t *parent, const char *text);
lv_obj_t *ui_heading(lv_obj_t *parent, const char *text);
lv_obj_t *ui_status_label(lv_obj_t *parent);
void ui_status_set(lv_obj_t *label, const char *text, int kind);
void ui_field_error(lv_obj_t *obj, bool bad);
lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb,
    void *user, ui_btn_style_t style);
lv_obj_t *ui_button_pct(lv_obj_t *parent, const char *text, lv_event_cb_t cb,
    void *user, ui_btn_style_t style, int32_t width_pct);
lv_obj_t *ui_button_row(lv_obj_t *parent);

lv_obj_t *ui_textarea(lv_obj_t *parent, const char *initial,
    const char *placeholder, bridge_input_t input, uint32_t max_len,
    bool password);
lv_obj_t *ui_field(lv_obj_t *parent, const char *caption, const char *initial,
    bridge_input_t input, uint32_t max_len);
lv_obj_t *ui_field_sync(lv_obj_t *parent, const char *caption,
    const char *initial, bridge_input_t input, uint32_t max_len, char *dst,
    size_t dst_cap);
lv_obj_t *ui_dropdown_keys(lv_obj_t *parent, const char *caption,
    const char *const *keys, size_t n, uint32_t selected);
lv_obj_t *ui_dropdown_options(lv_obj_t *parent, const char *caption,
    const char *options, uint32_t selected);
uint32_t ui_select_get_selected(lv_obj_t *obj);
void ui_select_set_selected(lv_obj_t *obj, uint32_t selected);
void ui_select_set_options(lv_obj_t *obj, const char *options,
    uint32_t selected);
void ui_select_set_title(lv_obj_t *obj, const char *title);

lv_obj_t *ui_picker(lv_obj_t *parent, const char *caption,
    ui_pick_kind_t kind, const char *initial);
lv_obj_t *ui_picker_options(lv_obj_t *parent, const char *caption,
    ui_pick_kind_t kind, const char *initial, char *dst, size_t dst_cap);
void ui_picker_refresh_all(void);
const char *ui_picker_text(lv_obj_t *obj);
void ui_picker_set_text(lv_obj_t *obj, const char *text);

size_t ui_places_tree(ui_place_row_t *out, size_t cap);
const char *ui_env_label(const char *env);
const char *ui_type_label(const char *type);

ui_date_picker_t *ui_date_picker(lv_obj_t *parent, const char *caption,
    bool optional, const char *initial_iso);
bool ui_date_get(ui_date_picker_t *pick, char out[11]);

lv_obj_t *ui_disclosure(lv_obj_t *parent, const char *title, bool open);
void ui_disclosure_close_all(void);

void ui_confirm_open(const char *title, const char *message,
    const char *confirm_text, bool danger, void (*cb)(void *data), void *data);
void ui_modal_close(void);

lv_timer_t *ui_timer(lv_timer_cb_t cb, uint32_t period, void *user);

lv_color_t ui_col_bg(void);
lv_color_t ui_col_card(void);
lv_color_t ui_col_text(void);
lv_color_t ui_col_muted(void);
lv_color_t ui_col_accent(void);
lv_color_t ui_col_accent_soft(void);
lv_color_t ui_col_border(void);
lv_color_t ui_col_warn(void);
lv_color_t ui_col_warn_bg(void);
lv_color_t ui_col_err(void);
lv_color_t ui_col_err_bg(void);
lv_color_t ui_col_ok(void);
lv_color_t ui_col_ok_bg(void);

void account_default_names(char paying[UI_TEXT_MAX], char expense[UI_TEXT_MAX],
    char place[UI_TEXT_MAX]);

void shop_open_purchase(void);
void shop_start_add_kind(const char *kind_id, const char *kind_name,
    const char *wish_id);
void shop_start_add_line(const char *kind_name, long long qty);
void whatif_set_context(const char *amount_text, const char *account_name);

/* Page builders per area. */
void stock_show(ui_page_t page);
void shop_show(ui_page_t page);
void money_show(ui_page_t page);
void more_show(ui_page_t page);

#endif /* HC_UI_H */

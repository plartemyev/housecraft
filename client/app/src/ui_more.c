/* ui_more.c — the More destination: settings, catalog maintenance, the
 * household's devices, backups and conflict decisions (docs/design/ui, D67). */

#include "ui.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool has_accounts(void)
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

static void clock_warning_text(const hc_net_status *st, char *out, size_t cap)
{
    size_t used = 0;
    if(cap == 0) return;
    out[0] = '\0';
    if(st->clock_skew) {
        const bool local = st->clock_skew_ms < 0;
        const int64_t mag = local ? -st->clock_skew_ms : st->clock_skew_ms;
        const long long mins = (long long)((mag + 59999) / 60000);
        char line[180], num[32];
        (void)SDL_snprintf(num, sizeof(num), "%lld", mins);
        const hc_i18n_arg ca[] = { { "n", num } };
        ui_fmt(line, sizeof(line), local ? "sync.clock_local" : "sync.clock_peer",
            ca, 1u);
        used += (size_t)SDL_snprintf(out, cap, "%s\n", line);
    }
    if(st->future_events > 0 && used < cap - 1u) {
        char line[220], num[32];
        (void)SDL_snprintf(num, sizeof(num), "%zu", st->future_events);
        const hc_i18n_arg fa[] = { { "n", num } };
        ui_fmt(line, sizeof(line), "sync.future_events", fa, 1u);
        (void)SDL_snprintf(out + used, cap - used, "%s", line);
    }
}

static size_t conflicts_total(void)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_conflict *rows = NULL;
    size_t n = 0, total = 0;
    memset(&q, 0, sizeof(q));
    q.limit = 1;
    if(hc_arena_init(&a, 8u * 1024u, 64u * 1024u)) {
        if(net_view_conflicts(&q, &a, &rows, &n, &total)) {
            hc_arena_free(&a);
            return total;
        }
        hc_arena_free(&a);
    }
    return 0;
}

/* ---------------- More root ---------------- */

static lv_obj_t * more_clock_lbl;
static lv_obj_t * more_clock_row;
static lv_obj_t * more_conflict_lbl;
static lv_obj_t * more_conflict_btn;
static lv_obj_t * more_dev_lbl;

static void more_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    char warn[512];
    clock_warning_text(&st, warn, sizeof(warn));
    if(more_clock_lbl != NULL) {
        lv_label_set_text(more_clock_lbl, warn);
        if(warn[0] != '\0') lv_obj_set_hidden(more_clock_lbl, false);
        else lv_obj_set_hidden(more_clock_lbl, true);
    }
    if(more_clock_row != NULL) {
        if(warn[0] != '\0') lv_obj_set_hidden(more_clock_row, false);
        else lv_obj_set_hidden(more_clock_row, true);
    }
    const size_t ct = conflicts_total();
    if(more_conflict_lbl != NULL) {
        if(ct > 0) {
            char text[160];
            ui_fmt_n(text, sizeof(text), "sync.conflict_count", (long long)ct);
            lv_label_set_text(more_conflict_lbl, text);
            lv_obj_set_hidden(more_conflict_lbl, false);
        }
        else {
            lv_obj_set_hidden(more_conflict_lbl, true);
        }
    }
    if(more_conflict_btn != NULL) {
        if(ct > 0) lv_obj_set_hidden(more_conflict_btn, false);
        else lv_obj_set_hidden(more_conflict_btn, true);
    }
    if(more_dev_lbl != NULL) {
        char text[160];
        if(!st.running) {
            (void)SDL_snprintf(text, sizeof(text), "%s",
                T("device.status.off"));
        }
        else if(st.peers > 0) {
            ui_fmt_plural(text, sizeof(text), "device.status.peers",
                (long long)st.peers);
        }
        else {
            (void)SDL_snprintf(text, sizeof(text), "%s",
                T("device.status.alone"));
        }
        lv_label_set_text(more_dev_lbl, text);
    }
}

static void more_devices_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_DEVICES);
}

static void more_catalog_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_CATALOG);
}

static void more_accounts_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_ACCOUNTS);
}

static void more_setup_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_SETUP);
}

static void more_conflicts_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_CONFLICTS);
}

static void more_time_cb(lv_event_t *e)
{
    (void)e;
    net_open_time_settings();
}

static void more_repair_cb(lv_event_t *e)
{
    (void)e;
    net_clock_repair();
}

static void more_lang_cb(lv_event_t *e)
{
    (void)e;
    ui_toggle_locale();
}

/* ---------------- setup ---------------- */

static lv_obj_t * su_cur_ta, * su_cash_ta, * su_exp_ta, * su_status;

static void setup_start_cb(lv_event_t *e)
{
    (void)e;
    char cur[16], cash[128], expn[128], err[256], id[64], why[UI_STATUS_LEN];
    ui_trim_copy(lv_textarea_get_text(su_cur_ta), cur, sizeof(cur));
    for(size_t i = 0; cur[i] != '\0'; i++) {
        if(cur[i] >= 'a' && cur[i] <= 'z') cur[i] = (char)(cur[i] - 'a' + 'A');
    }
    ui_trim_copy(lv_textarea_get_text(su_cash_ta), cash, sizeof(cash));
    ui_trim_copy(lv_textarea_get_text(su_exp_ta), expn, sizeof(expn));
    ui_field_error(su_cur_ta, false);
    ui_field_error(su_cash_ta, false);
    ui_field_error(su_exp_ta, false);
    if(cur[0] == '\0' || cash[0] == '\0' || expn[0] == '\0') {
        if(cur[0] == '\0') ui_field_error(su_cur_ta, true);
        if(cash[0] == '\0') ui_field_error(su_cash_ta, true);
        if(expn[0] == '\0') ui_field_error(su_exp_ta, true);
        ui_status_set(su_status, T("form.err.fill"), 2);
        return;
    }
    if(!net_record_measure_unit_add("g", "mass", 1, err, sizeof(err))
        || !net_record_measure_unit_add("kg", "mass", 1000, err, sizeof(err))
        || !net_record_measure_unit_add("ml", "volume", 1, err, sizeof(err))
        || !net_record_measure_unit_add("l", "volume", 1000, err, sizeof(err))
        || !net_record_measure_unit_add("pc", "piece", 1, err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(su_status, why, 2);
        return;
    }
    if(!net_record_currency_add(cur, 2, true, err, sizeof(err))) {
        ui_field_error(su_cur_ta, true);
        ui_err_text(err, why, sizeof(why));
        ui_status_set(su_status, why, 2);
        return;
    }
    if(!net_record_account_add(cash, "asset", cur, ui_locale, id, sizeof(id),
        err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(su_status, why, 2);
        return;
    }
    if(!net_record_account_add(expn, "expense", cur, ui_locale, id,
        sizeof(id), err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(su_status, why, 2);
        return;
    }
    bool inbox_ok = false;
    for(int n = 1; n <= 9 && !inbox_ok; n++) {
        char code[16];
        (void)SDL_snprintf(code, sizeof(code), "INBOX%d", n);
        inbox_ok = net_record_location_add(NULL, code, "room", "ambient", true,
            T("setup.inbox_default"), ui_locale, id, sizeof(id), err,
            sizeof(err));
    }
    if(!inbox_ok) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(su_status, why, 2);
        return;
    }
    (void)SDL_snprintf(ui_pref_paying, sizeof(ui_pref_paying), "%s", cash);
    (void)SDL_snprintf(ui_pref_expense, sizeof(ui_pref_expense), "%s", expn);
    (void)SDL_snprintf(ui_pref_place, sizeof(ui_pref_place), "%s",
        T("setup.inbox_default"));
    ui_prefs_save();
    ui_flash(T("setup.done"));
    ui_switch_tab(TAB_STOCK);
}

static void build_setup(void)
{
    lv_obj_t *body = ui_page_open(T("setup.title"), true, true);
    if(has_accounts()) {
        lv_obj_t *c = ui_card(body);
        ui_text(c, T("setup.already"));
        ui_button(c, T("accounts.open"), more_accounts_cb, NULL,
            BTN_SECONDARY);
        ui_button(c, T("catalog.open"), more_catalog_cb, NULL,
            BTN_SECONDARY);
        return;
    }
    ui_caption(body, T("setup.intro"));
    su_cur_ta = ui_field(body, T("setup.currency"), T("setup.currency_default"),
        HC_INPUT_TEXT, 8);
    su_cash_ta = ui_field(body, T("setup.cash"), T("setup.cash_default"),
        HC_INPUT_TEXT, 120);
    su_exp_ta = ui_field(body, T("setup.expense"), T("setup.expense_default"),
        HC_INPUT_TEXT, 120);
    ui_button(body, T("setup.start"), setup_start_cb, NULL, BTN_PRIMARY);
    su_status = ui_status_label(body);
}

/* ---------------- accounts ---------------- */

static lv_obj_t * acct_list;
static lv_obj_t * an_name_ta, * an_type_dd, * an_cur_ta, * an_status;
static size_t acct_limit = 48;

static void accounts_refresh(void);

static void accounts_more_cb(lv_event_t *e)
{
    (void)e;
    acct_limit += 48;
    if(acct_limit > 256) acct_limit = 256;
    accounts_refresh();
}

static void accounts_refresh(void)
{
    if(acct_list == NULL) return;
    lv_obj_clean(acct_list);
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;
    ui_query_init(&q, 0, 256);
    if(!hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) return;
    if(net_view_accounts(&q, &a, &rows, &n, &total)) {
        size_t shown = 0, others = 0;
        bool heading_assets = false, heading_exp = false;
        for(size_t i = 0; i < n; i++) {
            const bool is_expense = strcmp(rows[i].type, "expense") == 0;
            const bool is_asset = strcmp(rows[i].type, "asset") == 0
                || strcmp(rows[i].type, "liability") == 0;
            if(!is_expense && !is_asset) continue;
            if(shown >= acct_limit) {
                others++;
                continue;
            }
            if(is_expense && !heading_exp) {
                if(shown > 0) ui_caption(acct_list, " ");
                ui_heading(acct_list, T("accounts.expenses"));
                heading_exp = true;
            }
            if(is_asset && !heading_assets) {
                ui_heading(acct_list, T("money.accounts"));
                heading_assets = true;
            }
            char amt[80];
            fmt_money(amt, sizeof(amt), rows[i].balance_minor,
                rows[i].currency, rows[i].exponent);
            (void)ui_pair_row(acct_list, rows[i].name, NULL, amt);
            shown++;
        }
        if(shown == 0) ui_caption(acct_list, T("money.no_accounts"));
        if(others > 0) {
            char more[96];
            ui_fmt_n(more, sizeof(more), "stock.show_more",
                (long long)others);
            ui_button(acct_list, more, accounts_more_cb, NULL, BTN_SECONDARY);
        }
    }
    hc_arena_free(&a);
}

static char *first_account_currency(char out[16], size_t cap)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;
    out[0] = '\0';
    ui_query_init(&q, 0, 8);
    if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
        if(net_view_accounts(&q, &a, &rows, &n, &total) && n > 0) {
            (void)SDL_snprintf(out, cap, "%s", rows[0].currency);
        }
        hc_arena_free(&a);
    }
    return out;
}

static void account_add_cb(lv_event_t *e)
{
    (void)e;
    char name[128], cur[16], err[256], id[64], why[UI_STATUS_LEN];
    ui_trim_copy(lv_textarea_get_text(an_name_ta), name, sizeof(name));
    ui_trim_copy(ui_picker_text(an_cur_ta), cur, sizeof(cur));
    for(size_t i = 0; cur[i] != '\0'; i++) {
        if(cur[i] >= 'a' && cur[i] <= 'z') cur[i] = (char)(cur[i] - 'a' + 'A');
    }
    ui_field_error(an_name_ta, false);
    ui_field_error(an_cur_ta, false);
    if(name[0] == '\0' || cur[0] == '\0') {
        if(name[0] == '\0') ui_field_error(an_name_ta, true);
        if(cur[0] == '\0') ui_field_error(an_cur_ta, true);
        ui_status_set(an_status, T("form.err.fill"), 2);
        return;
    }
    const uint32_t tsel = ui_select_get_selected(an_type_dd);
    const char *type = tsel == 1u ? "expense" : "asset";
    if(!net_record_currency_add(cur, 2, false, err, sizeof(err))) {
        ui_field_error(an_cur_ta, true);
        ui_err_text(err, why, sizeof(why));
        ui_status_set(an_status, why, 2);
        return;
    }
    if(!net_record_account_add(name, type, cur, ui_locale, id, sizeof(id),
        err, sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(an_status, err[0] ? why : T("form.err.fill"), 2);
        return;
    }
    ui_flash(T("account.added"));
    ui_rebuild_page();
}

static void build_accounts(void)
{
    lv_obj_t *body = ui_page_open(T("accounts.title"), true, true);
    lv_obj_t *card = ui_card(body);
    acct_list = lv_obj_create(card);
    lv_obj_set_width(acct_list, LV_PCT(100));
    lv_obj_set_height(acct_list, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(acct_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(acct_list, 0, 0);
    lv_obj_set_style_pad_row(acct_list, bridge_dp(6), 0);
    lv_obj_set_style_bg_opa(acct_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(acct_list, 0, 0);
    lv_obj_set_style_shadow_width(acct_list, 0, 0);
    lv_obj_set_scrollable(acct_list, false);
    accounts_refresh();

    lv_obj_t *add = ui_card(body);
    ui_heading(add, T("account.add_title"));
    an_name_ta = ui_field(add, T("account.name"), "", HC_INPUT_TEXT, 120);
    static const char *const types[] = {
        "account.type.asset", "account.type.expense"
    };
    an_type_dd = ui_dropdown_keys(add, T("account.type"), types, 2, 0);
    char cur[16];
    if(first_account_currency(cur, sizeof(cur))[0] == '\0') {
        (void)SDL_snprintf(cur, sizeof(cur), "%s",
            strcmp(ui_locale, "ru") == 0 ? "RUB" : "USD");
    }
    an_cur_ta = ui_picker(add, T("account.currency"), PICK_CURRENCY, cur);
    ui_button(add, T("account.add_button"), account_add_cb, NULL,
        BTN_PRIMARY);
    an_status = ui_status_label(add);
}

/* ---------------- catalog ---------------- */

static lv_obj_t * cat_loc_list;
static lv_obj_t * ck_name, * ck_unit, * ck_track, * ck_status;
static lv_obj_t * cl_name, * cl_parent, * cl_type, * cl_env, * cl_purpose;
static lv_obj_t * cl_code, * cl_status;
static lv_obj_t * cm_survivor, * cm_picker, * cm_selected_lbl, * cm_status;
static char cm_ids[64][64];
static char cm_names[64][160];
static size_t cm_n;
static lv_obj_t * clabel_place, * clabel_name, * clabel_status;

static lv_obj_t * cl_env_wrap;
static lv_obj_t * cl_env_hint;
static lv_obj_t * cl_move_place, * cl_move_to, * cl_move_status;
static void catalog_locations_refresh(void);

static void catalog_locations_refresh(void)
{
    if(cat_loc_list == NULL) return;
    lv_obj_clean(cat_loc_list);
    static ui_place_row_t places[UI_PLACES_MAX];
    const size_t n = ui_places_tree(places, UI_PLACES_MAX);
    if(n == 0) {
        ui_caption(cat_loc_list, T("catalog.no_locations"));
        return;
    }
    for(size_t i = 0; i < n; i++) {
        const ui_place_row_t *p = &places[i];
        lv_obj_t *row = lv_obj_create(cat_loc_list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_pad_left(row, bridge_dp(p->depth * 16), 0);
        lv_obj_set_style_pad_row(row, bridge_dp(2), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_clickable(row, false);
        ui_text(row, p->name);
        char envtext[160] = "";
        if(p->env[0] != '\0') {
            (void)SDL_snprintf(envtext, sizeof(envtext), "%s",
                ui_env_label(p->env));
        }
        else if(p->eff_env[0] != '\0') {
            const hc_i18n_arg ea[] = { { "env", ui_env_label(p->eff_env) } };
            ui_fmt(envtext, sizeof(envtext), "catalog.env_inherited_value",
                ea, 1u);
        }
        char sub[320];
        if(envtext[0] != '\0') {
            (void)SDL_snprintf(sub, sizeof(sub), "%s · %s", p->code, envtext);
        }
        else {
            (void)SDL_snprintf(sub, sizeof(sub), "%s", p->code);
        }
        ui_caption(row, sub);
    }
}

static void kind_add_cb(lv_event_t *e)
{
    (void)e;
    static const char *const units[] = { "g", "kg", "ml", "l", "pc" };
    static const char *const tracks[] = {
        "bulk", "lot", "unit", "lot+unit"
    };
    char name[128], id[64], err[256];
    ui_trim_copy(lv_textarea_get_text(ck_name), name, sizeof(name));
    if(name[0] == '\0') {
        ui_status_set(ck_status, T("form.err.fill"), 2);
        return;
    }
    uint32_t usel = ui_select_get_selected(ck_unit);
    uint32_t tsel = ui_select_get_selected(ck_track);
    if(usel > 4u) usel = 0;
    if(tsel > 3u) tsel = 0;
    if(net_record_kind_add(units[usel], tracks[tsel], name, ui_locale, id,
        sizeof(id), err, sizeof(err))) {
        char msg[200];
        const hc_i18n_arg a[] = { { "name", name } };
        ui_fmt(msg, sizeof(msg), "catalog.kind_added_plain", a, 1u);
        ui_flash(msg);
        ui_rebuild_page();
    }
    else {
        char why[UI_STATUS_LEN];
        ui_err_text(err, why, sizeof(why));
        ui_status_set(ck_status, why, 2);
    }
}

static void next_location_code(char out[16], size_t cap)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_location *rows = NULL;
    size_t n = 0, total = 0;
    size_t next = 1;
    ui_query_init(&q, 0, 1);
    if(hc_arena_init(&a, 8u * 1024u, 64u * 1024u)) {
        if(net_view_locations(&q, &a, &rows, &n, &total)) {
            next = total + 1u;
        }
        hc_arena_free(&a);
    }
    for(size_t tries = 0; tries < 900u; tries++) {
        (void)SDL_snprintf(out, cap, "M%03zu", next + tries);
        char id[64];
        if(!net_view_find_location(out, id, sizeof(id))) return;
    }
    (void)SDL_snprintf(out, cap, "M%03zu", next);
}

static const char *const loc_type_codes[] = {
    "site", "building", "room", "furniture", "container", "vehicle",
    "equipment"
};
static const char *const loc_env_general_codes[] = {
    NULL, "heated", "ambient", "cold", "freezer", "outdoor"
};
static const char *const loc_env_container_codes[] = { NULL, "cold", "freezer" };

static void location_env_join(char *out, size_t cap, const char *const *keys,
    size_t n)
{
    size_t used = 0;
    if(cap == 0) return;
    out[0] = '\0';
    for(size_t i = 0; i < n; i++) {
        const char *text = T(keys[i]);
        used += (size_t)SDL_snprintf(out + used, cap - used, "%s%s",
            i > 0 ? "\n" : "", text);
        if(used + 1u >= cap) break;
    }
}

static void location_env_apply(void)
{
    if(cl_type == NULL || cl_env == NULL) return;
    uint32_t t = ui_select_get_selected(cl_type);
    if(t > 6u) t = 0;
    const char *type = loc_type_codes[t];
    if(strcmp(type, "furniture") == 0 || strcmp(type, "equipment") == 0) {
        if(cl_env_wrap != NULL) lv_obj_set_hidden(cl_env_wrap, true);
        if(cl_env_hint != NULL) {
            lv_label_set_text(cl_env_hint, T("catalog.env_inherited_hint"));
            lv_obj_set_hidden(cl_env_hint, false);
        }
        return;
    }
    if(cl_env_wrap != NULL) lv_obj_set_hidden(cl_env_wrap, false);
    if(strcmp(type, "container") == 0) {
        static const char *const keys[] = {
            "loc.env.inherit", "loc.env.cold", "loc.env.freezer"
        };
        char opts[512];
        location_env_join(opts, sizeof(opts), keys, 3);
        ui_select_set_options(cl_env, opts, 0);
        if(cl_env_hint != NULL) {
            lv_label_set_text(cl_env_hint, T("catalog.env_container_hint"));
            lv_obj_set_hidden(cl_env_hint, false);
        }
    }
    else {
        static const char *const keys[] = {
            "loc.env.inherit", "loc.env.heated", "loc.env.ambient",
            "loc.env.cold", "loc.env.freezer", "loc.env.outdoor"
        };
        char opts[640];
        location_env_join(opts, sizeof(opts), keys, 6);
        ui_select_set_options(cl_env, opts, 2);
        if(cl_env_hint != NULL) lv_obj_set_hidden(cl_env_hint, true);
    }
}

static void location_type_cb(lv_event_t *e)
{
    (void)e;
    location_env_apply();
}

static void location_add_cb(lv_event_t *e)
{
    (void)e;
    char name[128], parent[128], parent_id[64], code[32], id[64], err[256];
    ui_trim_copy(lv_textarea_get_text(cl_name), name, sizeof(name));
    ui_trim_copy(ui_picker_text(cl_parent), parent, sizeof(parent));
    ui_trim_copy(lv_textarea_get_text(cl_code), code, sizeof(code));
    if(parent[0] != '\0') {
        if(!net_view_find_location(parent, parent_id, sizeof(parent_id))) {
            ui_status_set(cl_status, T("form.status.place_not_found"), 2);
            return;
        }
    }
    if(code[0] == '\0') next_location_code(code, sizeof(code));
    uint32_t tsel = ui_select_get_selected(cl_type);
    bool inbox = ui_select_get_selected(cl_purpose) == 1u;
    if(tsel > 6u) tsel = 0;
    const char *type = loc_type_codes[tsel];
    const char *env = NULL;
    if(strcmp(type, "furniture") != 0 && strcmp(type, "equipment") != 0) {
        uint32_t esel = ui_select_get_selected(cl_env);
        if(strcmp(type, "container") == 0) {
            if(esel < 3u) env = loc_env_container_codes[esel];
        }
        else if(esel < 6u) {
            env = loc_env_general_codes[esel];
        }
    }
    if(net_record_location_add(parent[0] ? parent_id : NULL, code,
        type, env, inbox, name[0] ? name : NULL, ui_locale, id,
        sizeof(id), err, sizeof(err))) {
        ui_flash(T("catalog.loc_added_plain"));
        ui_rebuild_page();
    }
    else {
        char why[UI_STATUS_LEN];
        ui_err_text(err, why, sizeof(why));
        ui_status_set(cl_status, why, 2);
    }
}

static void location_move_cb(lv_event_t *e)
{
    (void)e;
    char from[128], to[128], from_id[64], to_id[64], err[256];
    ui_trim_copy(ui_picker_text(cl_move_place), from, sizeof(from));
    ui_trim_copy(ui_picker_text(cl_move_to), to, sizeof(to));
    if(from[0] == '\0' || to[0] == '\0'
        || !net_view_find_location(from, from_id, sizeof(from_id))
        || !net_view_find_location(to, to_id, sizeof(to_id))) {
        ui_status_set(cl_move_status, T("catalog.move_enter"), 2);
        return;
    }
    if(net_record_location_move(from_id, to_id, err, sizeof(err))) {
        ui_flash(T("catalog.moved"));
        ui_rebuild_page();
    }
    else {
        char why[UI_STATUS_LEN];
        ui_err_text(err, why, sizeof(why));
        ui_status_set(cl_move_status, why, 2);
    }
}

static void merge_add_cb(lv_event_t *e)
{
    (void)e;
    char text[128], id[64];
    ui_trim_copy(ui_picker_text(cm_picker), text, sizeof(text));
    if(text[0] == '\0') return;
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_kind(&q, text, id, sizeof(id))) {
        ui_status_set(cm_status, T("form.status.kind_not_found"), 2);
        return;
    }
    for(size_t i = 0; i < cm_n; i++) {
        if(strcmp(cm_ids[i], id) == 0) return;
    }
    if(cm_n >= 64u) {
        ui_status_set(cm_status, T("catalog.merge_too_many"), 2);
        return;
    }
    (void)SDL_snprintf(cm_ids[cm_n], sizeof(cm_ids[cm_n]), "%s", id);
    (void)SDL_snprintf(cm_names[cm_n], sizeof(cm_names[cm_n]), "%s", text);
    cm_n++;
    char joined[1600];
    size_t used = 0;
    joined[0] = '\0';
    for(size_t i = 0; i < cm_n; i++) {
        used += (size_t)SDL_snprintf(joined + used, sizeof(joined) - used,
            "%s%s", i > 0 ? ", " : "", cm_names[i]);
    }
    lv_label_set_text(cm_selected_lbl, joined);
    ui_picker_set_text(cm_picker, "");
}

static char cm_survivor_id[64];

static void merge_confirm_cb(void *data)
{
    (void)data;
    char err[256], why[UI_STATUS_LEN];
    const char *ptrs[64];
    for(size_t i = 0; i < cm_n; i++) ptrs[i] = cm_ids[i];
    if(net_record_kind_merge(cm_survivor_id, ptrs, cm_n, err, sizeof(err))) {
        ui_flash(T("catalog.merged"));
        cm_n = 0;
        ui_rebuild_page();
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_flash_err(why);
        cm_n = 0;
        ui_rebuild_page();
    }
}

static void merge_go_cb(lv_event_t *e)
{
    (void)e;
    char surv_text[128], message[400];
    ui_trim_copy(ui_picker_text(cm_survivor), surv_text,
        sizeof(surv_text));
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(surv_text[0] == '\0' || cm_n == 0
        || !net_view_find_kind(&q, surv_text, cm_survivor_id,
            sizeof(cm_survivor_id))) {
        ui_status_set(cm_status, T("catalog.merge_enter"), 2);
        return;
    }
    for(size_t i = 0; i < cm_n; i++) {
        if(strcmp(cm_ids[i], cm_survivor_id) == 0) {
            ui_status_set(cm_status, T("catalog.merge_self"), 2);
            return;
        }
    }
    const hc_i18n_arg a[] = {
        { "survivor", surv_text }, { "n", "" }
    };
    char count[16];
    fmt_number(count, sizeof(count), (long long)cm_n);
    const hc_i18n_arg a2[] = { { "survivor", surv_text }, { "n", count } };
    (void)a;
    ui_fmt(message, sizeof(message), "catalog.merge_confirm", a2, 2u);
    ui_confirm_open(T("catalog.merge"), message, T("catalog.merge"), true,
        merge_confirm_cb, NULL);
}

static void label_make_cb(lv_event_t *e)
{
    (void)e;
    char place[128], path[640], err[256], why[UI_STATUS_LEN];
    ui_trim_copy(ui_picker_text(clabel_place), place, sizeof(place));
    if(place[0] == '\0') {
        ui_status_set(clabel_status, T("catalog.label_not_found"), 2);
        return;
    }
    bool include = ui_select_get_selected(clabel_name) == 1u;
    if(!net_render_label(place, include, path, sizeof(path), err,
        sizeof(err))) {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(clabel_status, why, 2);
        return;
    }
    ui_status_set(clabel_status, T("catalog.label_done_plain"), 1);
    plat_share_file(path);
}

static void build_catalog(void)
{
    lv_obj_t *body = ui_page_open(T("catalog.title"), true, true);
    ui_caption(body, T("catalog.page_hint"));
    cm_n = 0;
    cm_ids[0][0] = '\0';

    lv_obj_t *dk = ui_disclosure(body, T("catalog.add_kind"), false);
    ck_name = ui_field(dk, T("kind.new.name"), "", HC_INPUT_TEXT, 120);
    static const char *const units[] = {
        "unit.g", "unit.kg", "unit.ml", "unit.l", "unit.pc"
    };
    static const char *const tracks[] = {
        "track.bulk", "track.lot", "track.unit", "track.both"
    };
    ck_unit = ui_dropdown_keys(dk, T("kind.new.unit"), units, 5, 4);
    ck_track = ui_dropdown_keys(dk, T("kind.new.track"), tracks, 4, 0);
    ui_button(dk, T("kind.new.add"), kind_add_cb, NULL, BTN_PRIMARY);
    ck_status = ui_status_label(dk);

    lv_obj_t *dl = ui_disclosure(body, T("catalog.add_location"), false);
    cl_name = ui_field(dl, T("location.name"), "", HC_INPUT_TEXT, 120);
    cl_parent = ui_picker(dl, T("location.parent"), PICK_LOCATION, "");
    static const char *const ltypes[] = {
        "loc.type.site", "loc.type.building", "loc.type.room",
        "loc.type.furniture", "loc.type.container", "loc.type.vehicle",
        "loc.type.equipment"
    };
    static const char *const envs[] = {
        "loc.env.inherit", "loc.env.heated", "loc.env.ambient",
        "loc.env.cold", "loc.env.freezer", "loc.env.outdoor"
    };
    static const char *const purposes[] = {
        "loc.purpose.normal", "loc.purpose.inbox"
    };
    cl_type = ui_dropdown_keys(dl, T("catalog.type"), ltypes, 7, 2);
    lv_obj_add_event_cb(cl_type, location_type_cb, LV_EVENT_VALUE_CHANGED,
        NULL);
    cl_env_wrap = lv_obj_create(dl);
    lv_obj_set_width(cl_env_wrap, LV_PCT(100));
    lv_obj_set_height(cl_env_wrap, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cl_env_wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(cl_env_wrap, 0, 0);
    lv_obj_set_style_pad_row(cl_env_wrap, bridge_dp(8), 0);
    lv_obj_set_style_bg_opa(cl_env_wrap, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(cl_env_wrap, 0, 0);
    lv_obj_set_style_shadow_width(cl_env_wrap, 0, 0);
    lv_obj_set_scrollable(cl_env_wrap, false);
    lv_obj_set_clickable(cl_env_wrap, false);
    cl_env = ui_dropdown_keys(cl_env_wrap, T("catalog.env"), envs, 6, 2);
    cl_env_hint = ui_caption(dl, "");
    lv_obj_set_hidden(cl_env_hint, true);
    location_env_apply();
    cl_purpose = ui_dropdown_keys(dl, T("catalog.purpose"), purposes, 2, 0);
    cl_code = ui_field(dl, T("location.code_optional"), "", HC_INPUT_TEXT, 16);
    ui_caption(dl, T("location.auto_code_hint"));
    ui_button(dl, T("catalog.add_location"), location_add_cb, NULL,
        BTN_PRIMARY);
    cl_status = ui_status_label(dl);

    lv_obj_t *dmv = ui_disclosure(body, T("catalog.move_title"), false);
    ui_caption(dmv, T("catalog.move_hint"));
    cl_move_place = ui_picker(dmv, T("catalog.move_place"), PICK_LOCATION, "");
    cl_move_to = ui_picker(dmv, T("catalog.move_to"), PICK_LOCATION, "");
    ui_button(dmv, T("catalog.move_button"), location_move_cb, NULL,
        BTN_PRIMARY);
    cl_move_status = ui_status_label(dmv);

    lv_obj_t *dm = ui_disclosure(body, T("catalog.merge"), false);
    ui_caption(dm, T("catalog.merge_hint"));
    cm_survivor = ui_picker(dm, T("catalog.survivor"), PICK_KIND, "");
    cm_picker = ui_picker(dm, T("catalog.merge_pick"), PICK_KIND, "");
    ui_button(dm, T("catalog.merge_add"), merge_add_cb, NULL, BTN_SECONDARY);
    ui_caption(dm, T("catalog.merge_selected"));
    cm_selected_lbl = ui_text(dm, "");
    ui_button(dm, T("catalog.merge_go"), merge_go_cb, NULL, BTN_PRIMARY);
    cm_status = ui_status_label(dm);

    lv_obj_t *dlb = ui_disclosure(body, T("catalog.label_title"), false);
    clabel_place = ui_picker(dlb, T("catalog.label_location"), PICK_LOCATION,
        "");
    static const char *const yn[] = { "catalog.no", "catalog.yes" };
    clabel_name = ui_dropdown_keys(dlb, T("catalog.label_include_name"), yn,
        2, 1);
    ui_button(dlb, T("catalog.label_make"), label_make_cb, NULL, BTN_PRIMARY);
    clabel_status = ui_status_label(dlb);

    lv_obj_t *lcard = ui_card(body);
    ui_heading(lcard, T("catalog.locations_title"));
    cat_loc_list = lv_obj_create(lcard);
    lv_obj_set_width(cat_loc_list, LV_PCT(100));
    lv_obj_set_height(cat_loc_list, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cat_loc_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(cat_loc_list, 0, 0);
    lv_obj_set_style_pad_row(cat_loc_list, bridge_dp(6), 0);
    lv_obj_set_style_bg_opa(cat_loc_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(cat_loc_list, 0, 0);
    lv_obj_set_style_shadow_width(cat_loc_list, 0, 0);
    lv_obj_set_scrollable(cat_loc_list, false);
    catalog_locations_refresh();
}

/* ---------------- devices ---------------- */

static lv_obj_t *dev_status_lbl, * dev_clock_lbl, * dev_diag_lbl;
static lv_obj_t *dev_clock_row, * dev_clock_hint, * dev_repair_btn;
static lv_obj_t *dev_peers_main, * dev_log_lbl, * dev_aggr_btn, * dev_aggr_lbl;
static lv_obj_t *dev_aggr_warn, * dev_aggr_help;
static bool dev_aggr_armed;

static void dev_pair_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_PAIR);
}

static void dev_backup_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_BACKUP);
}

static void dev_conflicts_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_CONFLICTS);
}

static void dev_time_cb(lv_event_t *e)
{
    (void)e;
    net_open_time_settings();
}

static void dev_repair_cb(lv_event_t *e)
{
    (void)e;
    net_clock_repair();
}

static void dev_check_cb(lv_event_t *e)
{
    (void)e;
    net_announce();
    net_knock();
    net_search_slow();
}

static void dev_aggr_cb(lv_event_t *e)
{
    (void)e;
    if(!dev_aggr_armed) {
        dev_aggr_armed = true;
        if(dev_aggr_lbl != NULL) lv_label_set_text(dev_aggr_lbl,
            T("sync.aggressive_confirm"));
        if(dev_aggr_warn != NULL) lv_obj_set_hidden(dev_aggr_warn, false);
        return;
    }
    dev_aggr_armed = false;
    if(dev_aggr_lbl != NULL) lv_label_set_text(dev_aggr_lbl,
        T("sync.aggressive"));
    if(dev_aggr_warn != NULL) lv_obj_set_hidden(dev_aggr_warn, true);
    net_search_aggressive();
}

static void dev_lab_cb(lv_event_t *e)
{
    const uintptr_t n = (uintptr_t)(void *)lv_event_get_user_data(e);
    net_add_events((uint32_t)n);
}

static void peer_when_text(uint64_t last_ms, char *out, size_t cap)
{
    if(last_ms == 0) {
        (void)SDL_snprintf(out, cap, "%s", T("device.peer_never"));
        return;
    }
    uint64_t now = plat_unix_ms();
    uint64_t secs = now > last_ms ? (now - last_ms) / 1000u : 0;
    if(secs < 5u) {
        (void)SDL_snprintf(out, cap, "%s", T("device.peer_just_now"));
        return;
    }
    if(secs < 120u) {
        ui_fmt_plural(out, cap, "device.peer_secs", (long long)secs);
        return;
    }
    if(secs < 7200u) {
        ui_fmt_plural(out, cap, "device.peer_mins", (long long)(secs / 60u));
        return;
    }
    if(secs < 172800u) {
        ui_fmt_plural(out, cap, "device.peer_hours",
            (long long)(secs / 3600u));
        return;
    }
    ui_fmt_plural(out, cap, "device.peer_days", (long long)(secs / 86400u));
}

static void devices_peers_refresh(const hc_net_status *st)
{
    if(dev_peers_main == NULL) return;
    if(st->n_peer_list == 0) {
        lv_obj_set_hidden(dev_peers_main, true);
        return;
    }
    char text[1200];
    size_t used = (size_t)SDL_snprintf(text, sizeof(text), "%s",
        T("device.peers_title"));
    for(size_t i = 0; i < st->n_peer_list; i++) {
        char when[120], line[240];
        peer_when_text(st->peer_last_ms[i], when, sizeof(when));
        const hc_i18n_arg a[] = {
            { "id", st->peer_short[i] }, { "when", when }
        };
        ui_fmt(line, sizeof(line), "device.peer_line", a, 2u);
        if(used + strlen(line) + 2u >= sizeof(text)) break;
        used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
            "\n%s", line);
    }
    lv_label_set_text(dev_peers_main, text);
    lv_obj_set_hidden(dev_peers_main, false);
}

static void devices_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(dev_status_lbl != NULL) {
        char text[300];
        if(!st.running) {
            (void)SDL_snprintf(text, sizeof(text), "%s",
                T("device.status.off"));
        }
        else if(st.peers > 0) {
            char line[160];
            ui_fmt_plural(line, sizeof(line), "device.status.peers",
                (long long)st.peers);
            (void)SDL_snprintf(text, sizeof(text), "%s\n%s", line,
                st.foreground ? T("device.listening_front")
                    : T("device.listening_back"));
        }
        else {
            (void)SDL_snprintf(text, sizeof(text), "%s\n%s",
                T("device.status.alone"), T("device.alone_hint"));
        }
        lv_label_set_text(dev_status_lbl, text);
    }
    char warn[512];
    clock_warning_text(&st, warn, sizeof(warn));
    const bool clock_on = warn[0] != '\0';
    if(dev_clock_lbl != NULL) {
        lv_label_set_text(dev_clock_lbl, warn);
        lv_obj_set_hidden(dev_clock_lbl, !clock_on);
    }
    if(dev_clock_row != NULL) lv_obj_set_hidden(dev_clock_row, !clock_on);
    if(dev_clock_hint != NULL) lv_obj_set_hidden(dev_clock_hint, !clock_on);
    if(dev_repair_btn != NULL) {
        lv_obj_set_hidden(dev_repair_btn, st.future_events == 0);
    }
    if(dev_aggr_btn != NULL) {
        if(st.peer_missing) lv_obj_set_hidden(dev_aggr_btn, false);
        else lv_obj_set_hidden(dev_aggr_btn, true);
    }
    if(dev_aggr_help != NULL) {
        if(st.peer_missing) lv_obj_set_hidden(dev_aggr_help, false);
        else lv_obj_set_hidden(dev_aggr_help, true);
    }
    if(!st.peer_missing && dev_aggr_armed) {
        dev_aggr_armed = false;
        if(dev_aggr_lbl != NULL) lv_label_set_text(dev_aggr_lbl,
            T("sync.aggressive"));
        if(dev_aggr_warn != NULL) lv_obj_set_hidden(dev_aggr_warn, true);
    }
    if(dev_diag_lbl != NULL) {
        char text[1600];
        char addr[96], num[40];
        fmt_number(num, sizeof(num), (long long)st.n_addr);
        const hc_i18n_arg aa[] = { { "n", num } };
        ui_fmt(addr, sizeof(addr), "sync.address_count", aa, 1u);
        size_t used = (size_t)SDL_snprintf(text, sizeof(text),
            "%s  %.12s…\n%s  %s\n%s  %s\n%s  %s\n%s\n"
            "%s  %llu (%llu %s)\n%s  %u / %u\n%s  %s %u",
            T("sync.device"), st.dev, T("sync.key"), st.key_fp,
            T("sync.listener"), st.running ? T("diag.up") : T("sync.down"),
            T("sync.battery"), st.battery_exempt
                ? T("sync.battery_exempt") : T("sync.battery_not_exempt"),
            addr,
            T("sync.events"), (unsigned long long)st.events,
            (unsigned long long)st.own_events, T("sync.own"),
            T("sync.sessions"), st.syncs, st.sessions_failed,
            T("sync.search"), st.searching ? T("sync.on") : T("sync.off"),
            st.search_asked);
        for(size_t i = 0; i < st.n_addr && i < HC_NET_MAX_ADDR
            && used + 45u < sizeof(text); i++) {
            used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
                "%s%s", i == 0 ? "\n" : " ", st.addr[i]);
        }
        lv_label_set_text(dev_diag_lbl, text);
    }
    devices_peers_refresh(&st);
    if(dev_log_lbl != NULL) {
        char log[3072];
        (void)plat_log_text(log, sizeof(log));
        lv_label_set_text(dev_log_lbl, log);
    }
}

static void build_devices(void)
{
    lv_obj_t *body = ui_page_open(T("device.title"), true, true);
    lv_obj_t *dcard = ui_card(body);
    dev_status_lbl = ui_text(dcard, "");
    dev_peers_main = ui_caption(dcard, "");
    lv_obj_set_hidden(dev_peers_main, true);
    dev_clock_lbl = ui_label(body, "", bridge_font_body(), ui_col_warn(), true);
    lv_obj_set_style_bg_color(dev_clock_lbl, ui_col_warn_bg(), 0);
    lv_obj_set_style_bg_opa(dev_clock_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(dev_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_style_radius(dev_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_hidden(dev_clock_lbl, true);
    dev_clock_row = ui_button_row(body);
    lv_obj_t *b = ui_button_pct(dev_clock_row, T("sync.time_settings"),
        dev_time_cb, NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    dev_repair_btn = ui_button_pct(dev_clock_row, T("sync.repair"),
        dev_repair_cb, NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(dev_repair_btn, 1);
    dev_clock_hint = ui_caption(body, T("device.clock_hint"));
    lv_obj_set_hidden(dev_clock_row, true);
    lv_obj_set_hidden(dev_clock_hint, true);

    ui_button(body, T("pair.title"), dev_pair_cb, NULL, BTN_PRIMARY);
    ui_button(body, T("backup.title"), dev_backup_cb, NULL, BTN_SECONDARY);

    ui_button(body, T("conflict.open"), dev_conflicts_cb, NULL,
        BTN_SECONDARY);

    lv_obj_t *nf = ui_disclosure(body, T("device.not_finding"), false);
    ui_caption(nf, T("device.not_finding_hint"));
    ui_button(nf, T("device.check_now"), dev_check_cb, NULL, BTN_SECONDARY);
    dev_aggr_help = ui_caption(nf, T("device.aggressive_warning"));
    dev_aggr_btn = ui_button(nf, T("device.aggressive"), dev_aggr_cb, NULL,
        BTN_DANGER);
    dev_aggr_lbl = lv_obj_get_child(dev_aggr_btn, 0);
    dev_aggr_warn = ui_label(nf, T("sync.aggressive_warn"),
        bridge_font_caption(), ui_col_warn(), true);
    lv_obj_set_hidden(dev_aggr_warn, true);

    lv_obj_t *dg = ui_disclosure(body, T("diag.title"), false);
    ui_caption(dg, T("diag.hint"));
    dev_diag_lbl = ui_caption(dg, "");
    ui_caption(dg, T("diag.lab_hint"));
    lv_obj_t *lrow = ui_button_row(dg);
    b = ui_button_pct(lrow, T("sync.more_events"), dev_lab_cb,
        (void *)(uintptr_t)10, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(lrow, T("sync.more_events_big"), dev_lab_cb,
        (void *)(uintptr_t)500, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    ui_caption(dg, T("sync.log"));
    dev_log_lbl = ui_caption(dg, "");

    dev_aggr_armed = false;
    ui_timer(devices_timer_cb, 1000, NULL);
    devices_timer_cb(NULL);
}

/* ---------------- pairing ---------------- */

static lv_obj_t *pair_status_lbl, * pair_offer_lbl, * pair_addr_lbl;
static lv_obj_t *pair_safety_lbl, * pair_clock_lbl;
static lv_obj_t *pair_ip_ta, * pair_code_ta, * pair_match_btn, * pair_reject_btn;
static lv_obj_t *pair_cancel_btn;
static bool pair_answered;

static void pair_set_status(const char *text)
{
    if(pair_status_lbl != NULL) ui_status_set(pair_status_lbl, text, 0);
}

static void pair_offer_cb(lv_event_t *e)
{
    (void)e;
    char code[HC_PAIR_CODE_DIGITS + 1u], text[128];
    if(net_pair_offer(code)) {
        const hc_i18n_arg ca[] = { { "code", code } };
        ui_fmt(text, sizeof(text), "pair.code_big", ca, 1u);
        lv_label_set_text(pair_offer_lbl, text);
        if(pair_cancel_btn != NULL) lv_obj_set_hidden(pair_cancel_btn, false);
        pair_answered = false;
        pair_set_status(T("pair.offer_open"));
    }
    else {
        pair_set_status(T("pair.offer_failed"));
    }
}

static void pair_cancel_cb(lv_event_t *e)
{
    (void)e;
    net_pair_cancel();
    pair_answered = false;
    if(pair_offer_lbl != NULL) lv_label_set_text(pair_offer_lbl,
        T("pair.code_none"));
    if(pair_safety_lbl != NULL) lv_label_set_text(pair_safety_lbl,
        T("pair.safety_none"));
    if(pair_match_btn != NULL) lv_obj_set_hidden(pair_match_btn, true);
    if(pair_reject_btn != NULL) lv_obj_set_hidden(pair_reject_btn, true);
    if(pair_cancel_btn != NULL) lv_obj_set_hidden(pair_cancel_btn, true);
    pair_set_status(T("pair.cancelled"));
}

static void pair_request_cb(lv_event_t *e)
{
    (void)e;
    char ip[32], code[16];
    struct in_addr addr;
    ui_trim_copy(lv_textarea_get_text(pair_ip_ta), ip, sizeof(ip));
    ui_trim_copy(lv_textarea_get_text(pair_code_ta), code, sizeof(code));
    if(inet_pton(AF_INET, ip, &addr) != 1) {
        pair_set_status(T("pair.bad_ip"));
        return;
    }
    if(strlen(code) != HC_PAIR_CODE_DIGITS) {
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

static void pair_answer_cb(lv_event_t *e)
{
    const bool match = ((uintptr_t)(void *)lv_event_get_user_data(e)) != 0;
    pair_answered = true;
    net_pair_answer(match);
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);
    pair_set_status(match ? T("pair.matched_await") : T("pair.rejected"));
}

static void pair_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(pair_addr_lbl != NULL) {
        char text[320];
        size_t used = (size_t)SDL_snprintf(text, sizeof(text), "%s",
            T("pair.address"));
        if(st.n_addr == 0) {
            used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
                " —");
        }
        for(size_t i = 0; i < st.n_addr && i < HC_NET_MAX_ADDR
            && used + 42u < sizeof(text); i++) {
            used += (size_t)SDL_snprintf(text + used, sizeof(text) - used,
                "\n%s", st.addr[i]);
        }
        lv_label_set_text(pair_addr_lbl, text);
    }
    char warn[512];
    clock_warning_text(&st, warn, sizeof(warn));
    if(pair_clock_lbl != NULL) {
        lv_label_set_text(pair_clock_lbl, warn);
        if(warn[0] != '\0') lv_obj_set_hidden(pair_clock_lbl, false);
        else lv_obj_set_hidden(pair_clock_lbl, true);
    }
    char safety[HC_SAFETY_TEXT + 1u];
    if(pair_safety_lbl != NULL) {
        if(net_pair_safety(safety)) {
            char text[256];
            const hc_i18n_arg sa[] = { { "safety", safety } };
            ui_fmt(text, sizeof(text), "pair.safety", sa, 1u);
            lv_label_set_text(pair_safety_lbl, text);
            if(!pair_answered) {
                if(pair_match_btn != NULL) lv_obj_set_hidden(pair_match_btn, false);
                if(pair_reject_btn != NULL) lv_obj_set_hidden(
                    pair_reject_btn, false);
            }
        }
        else {
            lv_label_set_text(pair_safety_lbl, T("pair.safety_none"));
            if(pair_match_btn != NULL) lv_obj_set_hidden(pair_match_btn, true);
            if(pair_reject_btn != NULL) lv_obj_set_hidden(pair_reject_btn, true);
        }
    }
}

static void build_pair(void)
{
    lv_obj_t *body = ui_page_open(T("pair.title"), true, true);
    ui_caption(body, T("pair.hint"));
    pair_status_lbl = ui_status_label(body);
    pair_set_status("");
    pair_clock_lbl = ui_label(body, "", bridge_font_body(), ui_col_warn(),
        true);
    lv_obj_set_style_bg_color(pair_clock_lbl, ui_col_warn_bg(), 0);
    lv_obj_set_style_bg_opa(pair_clock_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(pair_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_style_radius(pair_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_hidden(pair_clock_lbl, true);

    lv_obj_t *oc = ui_card(body);
    ui_heading(oc, T("pair.offer_title"));
    ui_caption(oc, T("pair.offer_hint"));
    pair_addr_lbl = ui_text(oc, T("pair.address"));
    pair_offer_lbl = ui_label(oc, T("pair.code_none"), bridge_font_title(),
        ui_col_accent(), true);
    lv_obj_t *orow = ui_button_row(oc);
    lv_obj_t *b = ui_button_pct(orow, T("pair.offer_button"), pair_offer_cb,
        NULL, BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(b, 1);
    pair_cancel_btn = ui_button_pct(orow, T("pair.cancel"), pair_cancel_cb,
        NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(pair_cancel_btn, 1);
    lv_obj_set_hidden(pair_cancel_btn, true);

    lv_obj_t *jc = ui_card(body);
    ui_heading(jc, T("pair.join_title"));
    ui_caption(jc, T("pair.join_hint"));
    ui_caption(jc, T("pair.ip_field"));
    pair_ip_ta = ui_textarea(jc, "", T("pair.ip_placeholder"), HC_INPUT_TEXT, 15,
        false);
    lv_textarea_set_accepted_chars(pair_ip_ta, "0123456789.");
    ui_caption(jc, T("pair.code_field"));
    pair_code_ta = ui_textarea(jc, "", T("pair.code_placeholder"),
        HC_INPUT_INT, HC_PAIR_CODE_DIGITS, false);
    lv_textarea_set_accepted_chars(pair_code_ta, "0123456789");
    ui_button(jc, T("pair.request_button"), pair_request_cb, NULL,
        BTN_PRIMARY);

    lv_obj_t *sc = ui_card(body);
    ui_heading(sc, T("pair.compare"));
    ui_caption(sc, T("pair.compare_hint"));
    pair_safety_lbl = ui_label(sc, T("pair.safety_none"), bridge_font_heading(),
        ui_col_text(), true);
    lv_obj_t *arow = ui_button_row(sc);
    pair_match_btn = ui_button_pct(arow, T("pair.match"), pair_answer_cb,
        (void *)(uintptr_t)1, BTN_PRIMARY, 48);
    lv_obj_set_flex_grow(pair_match_btn, 1);
    pair_reject_btn = ui_button_pct(arow, T("pair.reject"), pair_answer_cb,
        NULL, BTN_DANGER, 48);
    lv_obj_set_flex_grow(pair_reject_btn, 1);
    lv_obj_set_hidden(pair_match_btn, true);
    lv_obj_set_hidden(pair_reject_btn, true);

    pair_answered = false;
    ui_timer(pair_timer_cb, 300, NULL);
    pair_timer_cb(NULL);
}

/* ---------------- backup ---------------- */

static lv_obj_t *bp_pass_ta, * bp_restore_pass, * bp_file_ta;
static lv_obj_t *bp_save_status, * bp_daily_status, * bp_restore_status;
static lv_obj_t *bp_sched_btn, * bp_sched_lbl;
static char bp_confirm_file[1100], bp_confirm_pass[64];
static char bp_picked_file[1100];
static char bp_picked_name[200];
static char bp_pick_raw[1024];
static SDL_AtomicInt bp_pick_state; /* 0 idle, 1 waiting, 2 chosen, 3 cancelled, 4 failed */

static void backup_status_set(lv_obj_t *label, const char *text, int kind)
{
    if(label != NULL) ui_status_set(label, text, kind);
}

static void backup_export_cb(lv_event_t *e)
{
    (void)e;
    char file[128], pass[64], today[11], msg[UI_STATUS_LEN];
    plat_today(today);
    (void)SDL_snprintf(file, sizeof(file), "backup-%s.hcb", today);
    ui_trim_copy(lv_textarea_get_text(bp_pass_ta), pass, sizeof(pass));
    if(pass[0] == '\0') {
        backup_status_set(bp_save_status, T("sync.enter_pass"), 2);
        return;
    }
    net_bundle_export_share(file, pass);
    (void)SDL_snprintf(msg, sizeof(msg), "%s", T("backup.save_started"));
    backup_status_set(bp_save_status, msg, 1);
}

static void backup_restore_confirm_cb(void *data)
{
    (void)data;
    net_bundle_import(bp_confirm_file, bp_confirm_pass);
    backup_status_set(bp_restore_status, T("backup.restore_started"), 1);
}

static void backup_restore_cb(lv_event_t *e)
{
    (void)e;
    char pass[64], file[200], today[11];
    ui_trim_copy(lv_textarea_get_text(bp_restore_pass), pass, sizeof(pass));
    if(pass[0] == '\0') {
        backup_status_set(bp_restore_status, T("sync.enter_pass"), 2);
        return;
    }
    if(bp_picked_file[0] != '\0') {
        (void)SDL_snprintf(file, sizeof(file), "%s", bp_picked_file);
    }
    else {
        plat_today(today);
        (void)SDL_snprintf(file, sizeof(file), "backup-%s.hcb", today);
        if(bp_file_ta != NULL) {
            char typed[200];
            ui_trim_copy(lv_textarea_get_text(bp_file_ta), typed,
                sizeof(typed));
            if(typed[0] != '\0') {
                (void)SDL_snprintf(file, sizeof(file), "%s", typed);
            }
        }
    }
    if(strlen(file) >= 1024u) {
        backup_status_set(bp_restore_status, T("backup.pick_failed"), 2);
        return;
    }
    (void)SDL_snprintf(bp_confirm_file, sizeof(bp_confirm_file), "%s", file);
    (void)SDL_snprintf(bp_confirm_pass, sizeof(bp_confirm_pass), "%s", pass);
    ui_confirm_open(T("backup.restore_title"), T("backup.restore_confirm"),
        T("backup.restore_button"), false, backup_restore_confirm_cb, NULL);
}

static void backup_sched_refresh(void)
{
    if(bp_sched_lbl == NULL) return;
    lv_label_set_text(bp_sched_lbl,
        T(net_backup_schedule_enabled() ? "sync.schedule_on"
            : "sync.schedule_off"));
}

static void backup_sched_cb(lv_event_t *e)
{
    (void)e;
    if(net_backup_schedule_enabled()) {
        if(net_backup_schedule_set(false, NULL)) {
            backup_sched_refresh();
            backup_status_set(bp_daily_status, T("sync.schedule_stopped"), 0);
        }
        else backup_status_set(bp_daily_status,
            T("sync.schedule_unavailable"), 2);
        return;
    }
    char pass[64];
    ui_trim_copy(lv_textarea_get_text(bp_pass_ta), pass, sizeof(pass));
    if(pass[0] == '\0') {
        backup_status_set(bp_daily_status, T("sync.enter_pass"), 2);
        return;
    }
    if(net_backup_schedule_set(true, pass)) {
        backup_sched_refresh();
        backup_status_set(bp_daily_status, T("sync.schedule_started"), 1);
    }
    else backup_status_set(bp_daily_status,
        T("sync.schedule_unavailable"), 2);
}

static void SDLCALL backup_pick_cb(void *userdata, const char *const *filelist,
    int filter)
{
    (void)userdata;
    (void)filter;
    if(filelist == NULL) {
        SDL_SetAtomicInt(&bp_pick_state, 4);
    }
    else if(filelist[0] == NULL) {
        SDL_SetAtomicInt(&bp_pick_state, 3);
    }
    else {
        (void)SDL_snprintf(bp_pick_raw, sizeof(bp_pick_raw), "%s",
            filelist[0]);
        SDL_SetAtomicInt(&bp_pick_state, 2);
    }
}

static bool backup_copy_picked(const char *src, char *dst, size_t cap)
{
    SDL_IOStream *in = SDL_IOFromFile(src, "rb");
    if(in == NULL) return false;
    const char *dir = plat_state_dir();
    if(dir == NULL || dir[0] == '\0') {
        (void)SDL_CloseIO(in);
        return false;
    }
    char path[1100];
    (void)SDL_snprintf(path, sizeof(path), "%s/restore-selected.hcb", dir);
    FILE *out = fopen(path, "wb");
    if(out == NULL) {
        (void)SDL_CloseIO(in);
        return false;
    }
    unsigned char buf[16384];
    bool ok = true;
    for(;;) {
        size_t got = SDL_ReadIO(in, buf, sizeof(buf));
        if(got == 0) break;
        if(fwrite(buf, 1, got, out) != got) {
            ok = false;
            break;
        }
    }
    (void)SDL_CloseIO(in);
    if(fclose(out) != 0) ok = false;
    if(!ok) {
        (void)remove(path);
        return false;
    }
    (void)SDL_snprintf(dst, cap, "%s", path);
    return true;
}

static void backup_pick_name_from_raw(const char *raw, char *out, size_t cap)
{
    const char *name = raw;
    for(const char *p = raw; *p != '\0'; p++) {
        if(*p == '/' || *p == ':') name = p + 1;
    }
    if(name[0] == '\0') name = "backup.hcb";
    (void)SDL_snprintf(out, cap, "%s", name);
}

static void backup_pick_timer_cb(lv_timer_t *t)
{
    (void)t;
    int state = SDL_GetAtomicInt(&bp_pick_state);
    if(state == 0 || state == 1) return;
    SDL_SetAtomicInt(&bp_pick_state, 0);
    if(state == 3) {
        backup_status_set(bp_restore_status, T("backup.pick_cancelled"), 0);
        return;
    }
    if(state != 2) {
        backup_status_set(bp_restore_status, T("backup.pick_failed"), 2);
        return;
    }
    char local[1100];
    if(!backup_copy_picked(bp_pick_raw, local, sizeof(local))) {
        backup_status_set(bp_restore_status, T("backup.pick_failed"), 2);
        return;
    }
    (void)SDL_snprintf(bp_picked_file, sizeof(bp_picked_file), "%s", local);
    backup_pick_name_from_raw(bp_pick_raw, bp_picked_name,
        sizeof(bp_picked_name));
    char msg[300];
    const hc_i18n_arg a[] = { { "name", bp_picked_name } };
    ui_fmt(msg, sizeof(msg), "backup.file_selected", a, 1u);
    backup_status_set(bp_restore_status, msg, 1);
}

static void backup_choose_cb(lv_event_t *e)
{
    (void)e;
    if(SDL_GetAtomicInt(&bp_pick_state) == 1) return;
    bp_pick_raw[0] = '\0';
    SDL_SetAtomicInt(&bp_pick_state, 1);
    SDL_ShowOpenFileDialog(backup_pick_cb, NULL, NULL, NULL, 0, NULL, false);
    backup_status_set(bp_restore_status, T("backup.pick_pending"), 0);
}

static void build_backup(void)
{
    lv_obj_t *body = ui_page_open(T("backup.title"), true, true);
    bp_picked_file[0] = '\0';
    bp_picked_name[0] = '\0';
    SDL_SetAtomicInt(&bp_pick_state, 0);
    ui_caption(body, T("backup.hint"));
    ui_caption(body, T("backup.note"));
    lv_obj_t *save = ui_card(body);
    ui_heading(save, T("backup.save_title"));
    ui_caption(save, T("backup.save_hint"));
    ui_caption(save, T("sync.passphrase"));
    bp_pass_ta = ui_textarea(save, "", T("backup.pass_placeholder"), HC_INPUT_TEXT,
        63, true);
    ui_button(save, T("backup.save_button"), backup_export_cb, NULL,
        BTN_PRIMARY);
    bp_save_status = ui_status_label(save);

    lv_obj_t *daily = ui_card(body);
    ui_heading(daily, T("backup.daily_title"));
    ui_caption(daily, T("backup.daily_hint"));
    bp_sched_btn = ui_button(daily, "", backup_sched_cb, NULL, BTN_SECONDARY);
    bp_sched_lbl = lv_obj_get_child(bp_sched_btn, 0);
    backup_sched_refresh();
    bp_daily_status = ui_status_label(daily);

    lv_obj_t *restore = ui_card(body);
    ui_heading(restore, T("backup.restore_title"));
    ui_caption(restore, T("backup.restore_hint"));
    ui_button(restore, T("backup.choose_file"), backup_choose_cb, NULL,
        BTN_SECONDARY);
    bp_restore_status = ui_status_label(restore);
    ui_caption(restore, T("sync.passphrase"));
    bp_restore_pass = ui_textarea(restore, "", T("backup.pass_placeholder"),
        HC_INPUT_TEXT, 63, true);
    lv_obj_t *adv = ui_disclosure(restore, T("ui.advanced"), false);
    char today[11], file[64];
    plat_today(today);
    (void)SDL_snprintf(file, sizeof(file), "backup-%s.hcb", today);
    bp_file_ta = ui_field(adv, T("backup.file"), file, HC_INPUT_TEXT, 199);
    ui_button(restore, T("backup.restore_button"), backup_restore_cb, NULL,
        BTN_SECONDARY);
    ui_timer(backup_pick_timer_cb, 200, NULL);
}

/* ---------------- conflicts ---------------- */

static char conflict_cur_id[64];

static bool json_str_field(const char *json, const char *key, char *out,
    size_t cap)
{
    char pat[80];
    (void)SDL_snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = json != NULL ? strstr(json, pat) : NULL;
    if(p == NULL) return false;
    p += strlen(pat);
    size_t i = 0;
    while(*p != '\0' && *p != '"' && i + 1u < cap) {
        if(*p == '\\' && p[1] != '\0') p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static long long json_num_field(const char *json, const char *key)
{
    char pat[80];
    (void)SDL_snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = json != NULL ? strstr(json, pat) : NULL;
    if(p == NULL) return -1;
    return strtoll(p + strlen(pat), NULL, 10);
}

static void conflict_choice_cb(lv_event_t *e)
{
    const char *choice = (const char *)lv_event_get_user_data(e);
    char err[256], why[UI_STATUS_LEN];
    if(conflict_cur_id[0] == '\0' || choice == NULL) return;
    if(net_record_conflict_resolve(conflict_cur_id, choice, NULL, err,
        sizeof(err))) {
        ui_flash(T("conflict.done"));
        ui_rebuild_page();
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_flash_err(why);
        ui_rebuild_page();
    }
}

static void build_conflicts(void)
{
    lv_obj_t *body = ui_page_open(T("conflict.title"), true, true);
    conflict_cur_id[0] = '\0';
    hc_arena a;
    hc_view_query q;
    const hc_view_conflict *rows = NULL;
    size_t n = 0, total = 0;
    memset(&q, 0, sizeof(q));
    q.limit = 1;
    char kind[64] = "", detail[1200] = "";
    if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
        if(net_view_conflicts(&q, &a, &rows, &n, &total) && total > 0) {
            (void)SDL_snprintf(conflict_cur_id, sizeof(conflict_cur_id), "%s",
                rows[0].id);
            (void)SDL_snprintf(kind, sizeof(kind), "%s", rows[0].kind);
            (void)SDL_snprintf(detail, sizeof(detail), "%s",
                rows[0].detail != NULL ? rows[0].detail : "");
        }
        hc_arena_free(&a);
    }
    if(conflict_cur_id[0] == '\0') {
        lv_obj_t *c = ui_card(body);
        ui_text(c, T("sync.no_conflicts"));
        return;
    }
    char what[600];
    if(strcmp(kind, "sequence_collision") == 0) {
        const long long seq = json_num_field(detail, "seq");
        char seqbuf[32];
        if(seq >= 0) fmt_number(seqbuf, sizeof(seqbuf), seq);
        else seqbuf[0] = '\0';
        char local_type[64], incoming_type[64];
        (void)json_str_field(detail, "local_type", local_type,
            sizeof(local_type));
        (void)json_str_field(detail, "incoming_type", incoming_type,
            sizeof(incoming_type));
        const hc_i18n_arg ca[] = {
            { "seq", seqbuf },
            { "local", T("conflict.type.local") },
            { "incoming", T("conflict.type.foreign") }
        };
        ui_fmt(what, sizeof(what), "conflict.sequence_body", ca, 3u);
        (void)local_type;
        (void)incoming_type;
    }
    else {
        (void)SDL_snprintf(what, sizeof(what), "%s", T("conflict.generic_body"));
    }
    lv_obj_t *sum = ui_card(body);
    ui_heading(sum, T("conflict.what_happened"));
    ui_text(sum, what);

    lv_obj_t *rec = ui_card(body);
    ui_caption(rec, T("conflict.recommended"));
    ui_heading(rec, T("conflict.keep_title"));
    ui_caption(rec, T("conflict.keep_preview"));
    ui_button(rec, T("conflict.keep_button"), conflict_choice_cb,
        (void *)"keep", BTN_PRIMARY);

    lv_obj_t *alt = ui_card(body);
    ui_caption(alt, T("conflict.alternative"));
    ui_heading(alt, T("conflict.recount_title"));
    ui_caption(alt, T("conflict.recount_preview"));
    ui_button(alt, T("conflict.recount_button"), conflict_choice_cb,
        (void *)"recount", BTN_SECONDARY);

    lv_obj_t *later = ui_card(body);
    ui_text(later, T("conflict.wait_title"));
    ui_caption(later, T("conflict.wait_preview"));
    ui_button(later, T("conflict.wait_button"), conflict_choice_cb,
        (void *)"wait", BTN_QUIET);
}

/* ---------------- locale root fix ---------------- */

static void build_more_root(void)
{
    lv_obj_t *body = ui_page_open(T("nav.more"), false, true);
    if(!has_accounts()) {
        lv_obj_t *c = ui_card(body);
        ui_heading(c, T("setup.card_title"));
        ui_text(c, T("setup.card_body"));
        ui_button(c, T("setup.open"), more_setup_cb, NULL, BTN_PRIMARY);
    }
    more_clock_lbl = ui_label(body, "", bridge_font_body(), ui_col_warn(),
        true);
    lv_obj_set_style_bg_color(more_clock_lbl, ui_col_warn_bg(), 0);
    lv_obj_set_style_bg_opa(more_clock_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(more_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_style_radius(more_clock_lbl, bridge_dp(10), 0);
    lv_obj_set_hidden(more_clock_lbl, true);
    more_clock_row = ui_button_row(body);
    lv_obj_t *b = ui_button_pct(more_clock_row, T("sync.time_settings"),
        more_time_cb, NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(more_clock_row, T("sync.repair"), more_repair_cb, NULL,
        BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_hidden(more_clock_row, true);

    more_conflict_lbl = ui_label(body, "", bridge_font_body(), ui_col_warn(),
        true);
    lv_obj_set_style_bg_color(more_conflict_lbl, ui_col_warn_bg(), 0);
    lv_obj_set_style_bg_opa(more_conflict_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(more_conflict_lbl, bridge_dp(10), 0);
    lv_obj_set_style_radius(more_conflict_lbl, bridge_dp(10), 0);
    lv_obj_set_hidden(more_conflict_lbl, true);
    more_conflict_btn = ui_button(body, T("conflict.decide"),
        more_conflicts_cb, NULL, BTN_PRIMARY);
    lv_obj_set_hidden(more_conflict_btn, true);

    (void)ui_menu_card(body, T("device.title"), T("device.status.alone"),
        more_devices_cb, NULL, &more_dev_lbl);
    (void)ui_menu_card(body, T("catalog.title"), T("catalog.summary"),
        more_catalog_cb, NULL, NULL);
    (void)ui_menu_card(body, T("accounts.title"), T("accounts.summary"),
        more_accounts_cb, NULL, NULL);
    char lang_line[160], lang_name[64];
    (void)SDL_snprintf(lang_name, sizeof(lang_name), "%s",
        T(strcmp(ui_locale, "ru") == 0 ? "lang.ru" : "lang.en"));
    const hc_i18n_arg la[] = { { "lang", lang_name } };
    ui_fmt(lang_line, sizeof(lang_line), "lang.current", la, 1u);
    (void)ui_menu_card(body, T("lang.setting_title"), lang_line,
        more_lang_cb, NULL, NULL);

    ui_timer(more_timer_cb, 1000, NULL);
    more_timer_cb(NULL);
}

void more_show(ui_page_t page)
{
    if(page == PAGE_MORE) build_more_root();
    else if(page == PAGE_SETUP) build_setup();
    else if(page == PAGE_ACCOUNTS) build_accounts();
    else if(page == PAGE_CATALOG) build_catalog();
    else if(page == PAGE_DEVICES) build_devices();
    else if(page == PAGE_PAIR) build_pair();
    else if(page == PAGE_BACKUP) build_backup();
    else build_conflicts();
}

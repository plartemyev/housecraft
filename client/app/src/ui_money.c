/* ui_money.c — the Money destination: a readable overview, with exchange
 * rate, transfer and the what-if preview behind secondary pages. */

#include "ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t * money_dyn;
static bool money_seen_valid;
static uint64_t money_seen_events;

static char wf_amount[32];
static char wf_account[UI_TEXT_MAX];
static size_t money_accounts_limit = 24;
static size_t money_tx_limit = 10;

static void money_refresh_dyn(void);
static void money_fx_cb(lv_event_t *e);

void whatif_set_context(const char *amount_text, const char *account_name)
{
    char amt[32], acct[UI_TEXT_MAX];
    (void)SDL_snprintf(amt, sizeof(amt), "%s",
        amount_text != NULL ? amount_text : "");
    (void)SDL_snprintf(acct, sizeof(acct), "%s",
        account_name != NULL ? account_name : "");
    (void)SDL_snprintf(wf_amount, sizeof(wf_amount), "%s", amt);
    (void)SDL_snprintf(wf_account, sizeof(wf_account), "%s", acct);
}

static void money_more_accounts_cb(lv_event_t *e)
{
    (void)e;
    money_accounts_limit += 24;
    if(money_accounts_limit > 256) money_accounts_limit = 256;
    money_refresh_dyn();
}

static void money_more_tx_cb(lv_event_t *e)
{
    (void)e;
    money_tx_limit += 10;
    if(money_tx_limit > 256) money_tx_limit = 256;
    money_refresh_dyn();
}

static const char *tx_origin_text(const hc_view_transaction *t, char *buf,
    size_t cap)
{
    if(t->payee_id != NULL && t->payee_id[0] != '\0'
        && t->payee_name != NULL && t->payee_name[0] != '\0') {
        return t->payee_name;
    }
    const char *key = "tx.origin.other";
    if(t->origin != NULL) {
        if(strcmp(t->origin, "order") == 0) key = "tx.origin.order";
        else if(strcmp(t->origin, "delivery") == 0) key = "tx.origin.delivery";
        else if(strcmp(t->origin, "transfer") == 0) key = "tx.origin.transfer";
    }
    (void)SDL_snprintf(buf, cap, "%s", T(key));
    return buf;
}

static void money_refresh_dyn(void)
{
    if(money_dyn == NULL) return;
    lv_obj_clean(money_dyn);
    hc_arena a;
    hc_view_query q;
    const hc_view_account *ar = NULL;
    const hc_view_transaction *tr = NULL;
    size_t an = 0, at = 0, tn = 0, tt = 0;
    char today[11];
    plat_today(today);

    ui_query_init(&q, 0, 24);
    hc_arena ova;
    hc_view_money_summary ov;
    memset(&ov, 0, sizeof(ov));
    bool have_ov = false;
    if(hc_arena_init(&ova, 16u * 1024u, 128u * 1024u)) {
        have_ov = net_view_money_overview(&q, today, &ova, &ov);
    }
    if(!have_ov) {
        lv_obj_t *c = ui_card(money_dyn);
        ui_text(c, T("money.empty_loading"));
        hc_arena_free(&ova);
    }
    else {
        const char *cur = ov.preferred_currency != NULL
            ? ov.preferred_currency : "";
        char m1[80], m2[80];
        fmt_money(m1, sizeof(m1), ov.available_preferred_minor, cur,
            ov.preferred_exponent);
        fmt_money(m2, sizeof(m2), ov.locked_preferred_minor, cur,
            ov.preferred_exponent);
        lv_obj_t *c = ui_card(money_dyn);
        ui_caption(c, T("money.available_label"));
        (void)ui_label(c, m1, bridge_font_title(), ui_col_text(), true);
        lv_obj_t *c2 = ui_card(money_dyn);
        ui_caption(c2, T("money.locked_label"));
        ui_label(c2, m2, bridge_font_heading(), ui_col_text(), true);
        ui_caption(c2, T("money.locked_explain"));
        for(size_t bi = 0; bi < ov.n_balances && bi < HC_VIEW_CURRENCIES_MAX;
            bi++) {
            if(ov.balances[bi].locked_minor == 0) continue;
            if(strcmp(ov.balances[bi].currency, cur) == 0) continue;
            char lb[80], line[160];
            fmt_money(lb, sizeof(lb), ov.balances[bi].locked_minor,
                ov.balances[bi].currency, ov.balances[bi].exponent);
            const hc_i18n_arg la[] = { { "amount", lb } };
            ui_fmt(line, sizeof(line), "money.locked_other", la, 1u);
            ui_caption(c2, line);
        }
        if(ov.open_orders > 0) {
            char line[240], oldest[240], dtext[80], days[32], num[32];
            fmt_date(dtext, sizeof(dtext), ov.oldest_order_on);
            fmt_number(days, sizeof(days), ov.oldest_order_days);
            fmt_number(num, sizeof(num), (long long)ov.open_orders);
            const hc_i18n_arg oa[] = { { "n", num } };
            ui_fmt(line, sizeof(line), "money.open_orders", oa, 1u);
            ui_caption(money_dyn, line);
            const hc_i18n_arg ob[] = { { "date", dtext }, { "days", days } };
            ui_fmt(oldest, sizeof(oldest), "money.open_orders_oldest", ob, 2u);
            ui_caption(money_dyn, oldest);
            if(ov.flagged_orders > 0) {
                char flag[160], nbuf[40];
                fmt_number(nbuf, sizeof(nbuf), (long long)ov.flagged_orders);
                const hc_i18n_arg fa[] = { { "n", nbuf }, { "days", days } };
                ui_fmt(flag, sizeof(flag),
                    ov.flagged_orders == 1 ? "money.flagged.one"
                        : "money.flagged.other", fa, 2u);
                (void)ui_label(money_dyn, flag, bridge_font_caption(),
                    ui_col_warn(), true);
            }
        }
        else {
            ui_caption(money_dyn, T("money.no_open_orders"));
        }
        if(ov.rate_on != NULL && ov.rate_on[0] != '\0') {
            char rd[64], line[160];
            fmt_date(rd, sizeof(rd), ov.rate_on);
            const hc_i18n_arg ra[] = { { "date", rd } };
            ui_fmt(line, sizeof(line), "money.rate_date", ra, 1u);
            ui_caption(money_dyn, line);
        }
        if(!ov.rates_complete) {
            (void)ui_label(money_dyn, T("money.rate_missing"),
                bridge_font_caption(), ui_col_warn(), true);
            ui_button(money_dyn, T("money.set_rate"), money_fx_cb, NULL,
                BTN_SECONDARY);
        }
        hc_arena_free(&ova);
    }

    ui_query_init(&q, 0, 256);
    if(hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) {
        if(net_view_accounts(&q, &a, &ar, &an, &at)) {
            lv_obj_t *c = ui_card(money_dyn);
            ui_heading(c, T("money.accounts"));
            if(at == 0) {
                ui_caption(c, T("money.no_accounts"));
            }
            size_t shown = 0, asset_total = 0;
            for(size_t i = 0; i < an; i++) {
                const bool shown_type = strcmp(ar[i].type, "asset") == 0
                    || strcmp(ar[i].type, "liability") == 0;
                if(!shown_type) continue;
                asset_total++;
                if(shown >= money_accounts_limit) continue;
                char amt[80];
                fmt_money(amt, sizeof(amt), ar[i].balance_minor,
                    ar[i].currency, ar[i].exponent);
                (void)ui_pair_row(c, ar[i].name, NULL, amt);
                shown++;
            }
            if(shown == 0) ui_caption(c, T("money.no_accounts"));
            if(asset_total > shown) {
                char more[96];
                ui_fmt_n(more, sizeof(more), "money.more_accounts",
                    (long long)(asset_total - shown));
                ui_button(c, more, money_more_accounts_cb, NULL,
                    BTN_SECONDARY);
            }
        }
        hc_arena_free(&a);
    }

    ui_query_init(&q, 0, 256);
    if(hc_arena_init(&a, 64u * 1024u, 512u * 1024u)) {
        if(net_view_transactions(&q, &a, &tr, &tn, &tt)) {
            lv_obj_t *c = ui_card(money_dyn);
            ui_heading(c, T("money.transactions"));
            if(tt == 0) ui_caption(c, T("money.no_transactions"));
            size_t shown = 0;
            for(size_t i = 0; i < tn && shown < money_tx_limit; i++) {
                char amt[80], dtext[64], who[160];
                fmt_money(amt, sizeof(amt), tr[i].amount_minor,
                    tr[i].currency, tr[i].exponent);
                fmt_date(dtext, sizeof(dtext), tr[i].on);
                (void)tx_origin_text(&tr[i], who, sizeof(who));
                (void)ui_pair_row(c, who, dtext, amt);
                shown++;
            }
            if(tt > shown) {
                char more[96];
                ui_fmt_n(more, sizeof(more), "money.more_transactions",
                    (long long)(tt - shown));
                ui_button(c, more, money_more_tx_cb, NULL, BTN_SECONDARY);
            }
        }
        hc_arena_free(&a);
    }
}

static void money_timer_cb(lv_timer_t *t)
{
    (void)t;
    hc_net_status st;
    net_status(&st);
    if(money_seen_valid && st.events == money_seen_events) return;
    money_seen_events = st.events;
    money_seen_valid = true;
    money_refresh_dyn();
}

static void money_add_account_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_ACCOUNTS);
}

static void money_transfer_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_TRANSFER);
}

static void money_fx_cb(lv_event_t *e)
{
    (void)e;
    ui_go(PAGE_FX);
}

static void money_whatif_cb(lv_event_t *e)
{
    (void)e;
    whatif_set_context("", "");
    ui_go(PAGE_WHATIF);
}

static void build_money(void)
{
    lv_obj_t *body = ui_page_open(T("nav.money"), false, true);
    money_dyn = lv_obj_create(body);
    lv_obj_set_width(money_dyn, LV_PCT(100));
    lv_obj_set_height(money_dyn, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(money_dyn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(money_dyn, 0, 0);
    lv_obj_set_style_pad_row(money_dyn, bridge_dp(12), 0);
    lv_obj_set_style_bg_opa(money_dyn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(money_dyn, 0, 0);
    lv_obj_set_style_shadow_width(money_dyn, 0, 0);
    lv_obj_set_scrollable(money_dyn, false);
    money_seen_valid = false;
    ui_timer(money_timer_cb, 1000, NULL);
    money_refresh_dyn();

    ui_button(body, T("money.add_account"), money_add_account_cb, NULL,
        BTN_SECONDARY);
    lv_obj_t *more = ui_disclosure(body, T("money.more_ops"), false);
    lv_obj_t *row = ui_button_row(more);
    lv_obj_t *b = ui_button_pct(row, T("money.transfer_title"),
        money_transfer_cb, NULL, BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    b = ui_button_pct(row, T("money.fx_title"), money_fx_cb, NULL,
        BTN_SECONDARY, 48);
    lv_obj_set_flex_grow(b, 1);
    ui_button(more, T("whatif.open"), money_whatif_cb, NULL, BTN_SECONDARY);
}

/* ---------------- exchange rate ---------------- */

static void upper_copy(const char *in, char *out, size_t cap)
{
    char tmp[32];
    ui_trim_copy(in, tmp, sizeof(tmp));
    size_t i = 0;
    for(; tmp[i] != '\0' && i + 1u < cap; i++) {
        char c = tmp[i];
        if(c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[i] = c;
    }
    out[i] = '\0';
}

static lv_obj_t *fx_base_ta, *fx_quote_ta, *fx_rate_ta, *fx_status;

static void fx_submit_cb(lv_event_t *e)
{
    (void)e;
    char base[16], quote[16], rate_text[32], err[256], why[UI_STATUS_LEN];
    char date[11];
    long long rate_micro = 0;
    ui_field_error(fx_base_ta, false);
    ui_field_error(fx_quote_ta, false);
    ui_field_error(fx_rate_ta, false);
    upper_copy(ui_picker_text(fx_base_ta), base, sizeof(base));
    upper_copy(ui_picker_text(fx_quote_ta), quote, sizeof(quote));
    ui_trim_copy(lv_textarea_get_text(fx_rate_ta), rate_text,
        sizeof(rate_text));
    if(base[0] == '\0' || quote[0] == '\0' || rate_text[0] == '\0') {
        if(base[0] == '\0') ui_field_error(fx_base_ta, true);
        if(quote[0] == '\0') ui_field_error(fx_quote_ta, true);
        if(rate_text[0] == '\0') ui_field_error(fx_rate_ta, true);
        ui_status_set(fx_status, T("form.err.fill"), 2);
        return;
    }
    if(!ui_parse_amount(rate_text, 6, &rate_micro) || rate_micro <= 0) {
        ui_field_error(fx_rate_ta, true);
        ui_status_set(fx_status, T("form.status.bad_price"), 2);
        return;
    }
    plat_today(date);
    if(net_record_fx_rate(date, base, quote, rate_micro, "manual", NULL,
        err, sizeof(err))) {
        ui_flash(T("money.rate_done"));
        ui_pop_to(PAGE_MONEY);
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(fx_status, why, 2);
    }
}

static void build_fx(void)
{
    lv_obj_t *body = ui_page_open(T("money.fx_title"), true, true);
    ui_caption(body, T("money.fx_hint"));
    fx_base_ta = ui_picker(body, T("money.base"), PICK_CURRENCY, "");
    fx_quote_ta = ui_picker(body, T("money.quote"), PICK_CURRENCY, "");
    ui_caption(body, T("money.rate_help"));
    fx_rate_ta = ui_textarea(body, "", T("money.rate_placeholder"),
        HC_INPUT_DECIMAL, 16, false);
    ui_button(body, T("money.set_rate"), fx_submit_cb, NULL, BTN_PRIMARY);
    fx_status = ui_status_label(body);
}

/* ---------------- transfer ---------------- */

static lv_obj_t *tr_from_ta, *tr_to_ta, *tr_amt_ta, *tr_rate_ta, *tr_note_ta;
static lv_obj_t *tr_status;

static void transfer_submit_cb(lv_event_t *e)
{
    (void)e;
    char from_text[128], to_text[128], amt_text[32], rate_text[32], note[128];
    char from_id[64], to_id[64], err[256], why[UI_STATUS_LEN], date[11];
    long long exponent = 0, amount = 0, rate_micro = 0;
    ui_field_error(tr_from_ta, false);
    ui_field_error(tr_to_ta, false);
    ui_field_error(tr_amt_ta, false);
    ui_field_error(tr_rate_ta, false);
    ui_field_error(tr_note_ta, false);
    ui_trim_copy(ui_picker_text(tr_from_ta), from_text,
        sizeof(from_text));
    ui_trim_copy(ui_picker_text(tr_to_ta), to_text, sizeof(to_text));
    ui_trim_copy(lv_textarea_get_text(tr_amt_ta), amt_text, sizeof(amt_text));
    ui_trim_copy(lv_textarea_get_text(tr_rate_ta), rate_text,
        sizeof(rate_text));
    ui_trim_copy(lv_textarea_get_text(tr_note_ta), note, sizeof(note));
    if(from_text[0] == '\0' || to_text[0] == '\0' || amt_text[0] == '\0') {
        if(from_text[0] == '\0') ui_field_error(tr_from_ta, true);
        if(to_text[0] == '\0') ui_field_error(tr_to_ta, true);
        if(amt_text[0] == '\0') ui_field_error(tr_amt_ta, true);
        ui_status_set(tr_status, T("form.err.fill"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, from_text, from_id, sizeof(from_id),
        &exponent)) {
        ui_field_error(tr_from_ta, true);
        ui_status_set(tr_status, T("form.status.paying_account_not_found"),
            2);
        return;
    }
    if(!net_view_find_account(&q, to_text, to_id, sizeof(to_id), NULL)) {
        ui_field_error(tr_to_ta, true);
        ui_status_set(tr_status, T("form.status.destination_not_found"), 2);
        return;
    }
    if(!ui_parse_amount(amt_text, exponent, &amount) || amount <= 0) {
        ui_field_error(tr_amt_ta, true);
        ui_status_set(tr_status, T("form.status.bad_price"), 2);
        return;
    }
    if(rate_text[0] != '\0'
        && (!ui_parse_amount(rate_text, 6, &rate_micro) || rate_micro <= 0)) {
        ui_field_error(tr_rate_ta, true);
        ui_status_set(tr_status, T("form.status.bad_price"), 2);
        return;
    }
    plat_today(date);
    if(net_record_transfer(date, from_id, to_id, amount, rate_micro,
        note[0] != '\0' ? note : NULL, err, sizeof(err))) {
        ui_flash(T("money.transfer_done"));
        ui_pop_to(PAGE_MONEY);
    }
    else {
        ui_err_text(err, why, sizeof(why));
        ui_status_set(tr_status, why, 2);
    }
}

static void build_transfer(void)
{
    lv_obj_t *body = ui_page_open(T("money.transfer_title"), true, true);
    tr_from_ta = ui_picker(body, T("money.from"), PICK_ACCOUNT, "");
    tr_to_ta = ui_picker(body, T("money.to"), PICK_ACCOUNT, "");
    tr_amt_ta = ui_field(body, T("money.amount"), "", HC_INPUT_DECIMAL, 16);
    lv_obj_t *extra = ui_disclosure(body, T("ui.advanced"), false);
    ui_caption(extra, T("money.rate_optional_help"));
    tr_rate_ta = ui_textarea(extra, "", T("money.rate_placeholder"),
        HC_INPUT_DECIMAL, 16, false);
    tr_note_ta = ui_field(extra, T("money.note"), "", HC_INPUT_TEXT, 120);
    ui_button(body, T("money.transfer"), transfer_submit_cb, NULL,
        BTN_PRIMARY);
    tr_status = ui_status_label(body);
}

/* ---------------- what-if ---------------- */

static bool account_currency_by_id(const char *account_id, char out[16],
    long long *exp_out)
{
    hc_arena a;
    hc_view_query q;
    const hc_view_account *rows = NULL;
    size_t n = 0, total = 0;
    bool found = false;
    if(out != NULL) out[0] = '\0';
    ui_query_init(&q, 0, 64);
    if(hc_arena_init(&a, 16u * 1024u, 128u * 1024u)) {
        if(net_view_accounts(&q, &a, &rows, &n, &total)) {
            for(size_t i = 0; i < n; i++) {
                if(strcmp(rows[i].id, account_id) == 0) {
                    if(out != NULL) (void)SDL_snprintf(out, 16, "%s",
                        rows[i].currency);
                    if(exp_out != NULL) *exp_out = rows[i].exponent;
                    found = true;
                    break;
                }
            }
        }
        hc_arena_free(&a);
    }
    return found;
}

static lv_obj_t *wf_acct_ta, *wf_amt_ta, *wf_every_dd, *wf_status;
static lv_obj_t *wf_result_card, *wf_verdict, *wf_summary, *wf_details;

static void whatif_submit_cb(lv_event_t *e)
{
    (void)e;
    char acct[128], amt_text[32], err[256];
    char acct_id[64], cur[16], date[11];
    long long exponent = 0, amount = 0;
    ui_field_error(wf_acct_ta, false);
    ui_field_error(wf_amt_ta, false);
    ui_trim_copy(ui_picker_text(wf_acct_ta), acct, sizeof(acct));
    ui_trim_copy(lv_textarea_get_text(wf_amt_ta), amt_text, sizeof(amt_text));
    if(acct[0] == '\0' || amt_text[0] == '\0') {
        if(acct[0] == '\0') ui_field_error(wf_acct_ta, true);
        if(amt_text[0] == '\0') ui_field_error(wf_amt_ta, true);
        ui_status_set(wf_status, T("whatif.enter_short"), 2);
        return;
    }
    hc_view_query q;
    ui_query_init(&q, 0, 1);
    if(!net_view_find_account(&q, acct, acct_id, sizeof(acct_id),
        &exponent)) {
        ui_field_error(wf_acct_ta, true);
        ui_status_set(wf_status, T("form.status.paying_account_not_found"), 2);
        return;
    }
    if(!ui_parse_amount(amt_text, exponent, &amount) || amount <= 0) {
        ui_field_error(wf_amt_ta, true);
        ui_status_set(wf_status, T("form.status.bad_price"), 2);
        return;
    }
    {
        long long exp2 = 2;
        if(!account_currency_by_id(acct_id, cur, &exp2)) {
            ui_field_error(wf_acct_ta, true);
            ui_status_set(wf_status, T("form.status.paying_account_not_found"),
                2);
            return;
        }
        exponent = exp2;
    }
    static const int every_map[] = { 0, 2, 1, 3 };
    uint32_t sel = ui_select_get_selected(wf_every_dd);
    if(sel > 3u) sel = 0;
    plat_today(date);
    hc_whatif_result res;
    if(!net_whatif_preview(amount, cur, every_map[sel], date, &res, err,
        sizeof(err))) {
        char line[320];
        const hc_i18n_arg a[] = { { "why", err } };
        ui_fmt(line, sizeof(line), "whatif.failed", a, 1u);
        ui_status_set(wf_status, line, 2);
        return;
    }
    char m1[80], m2[80], m3[80], m4[80], m5[80];
    char verdict[400];
    bool negative = false, floor_verdict = false;
    size_t neg_i = 0;
    for(size_t i = 0; i < res.n_rows; i++) {
        if(res.rows[i].balance_minor < 0) {
            negative = true;
            neg_i = i;
            break;
        }
    }
    if(negative) {
        char mb[16];
        (void)SDL_snprintf(mb, sizeof(mb), "%d", res.rows[neg_i].month);
        fmt_money(m4, sizeof(m4), res.rows[neg_i].balance_minor,
            res.preferred_currency, res.preferred_exponent);
        const hc_i18n_arg av[] = { { "months", mb }, { "balance", m4 } };
        ui_fmt(verdict, sizeof(verdict), "whatif.verdict_short", av, 2u);
    }
    else if(res.floor_month > 0) {
        char mb[16], mb2[16];
        (void)SDL_snprintf(mb, sizeof(mb), "%d", res.floor_month);
        (void)SDL_snprintf(mb2, sizeof(mb2), "%d", res.baseline_floor_month);
        const hc_i18n_arg af[] = { { "month", mb }, { "base", mb2 } };
        ui_fmt(verdict, sizeof(verdict),
            res.baseline_floor_month == 0 ? "whatif.floor_nobase"
                : "whatif.floor", af, 2u);
        floor_verdict = true;
    }
    else {
        (void)SDL_snprintf(verdict, sizeof(verdict), "%s",
            T("whatif.verdict_ok"));
    }
    lv_label_set_text(wf_verdict, verdict);
    lv_obj_set_style_text_color(wf_verdict,
        (negative || floor_verdict) ? ui_col_err() : ui_col_ok(), 0);

    char summary[800], details[2600];
    size_t su = 0, du = 0;
    fmt_money(m1, sizeof(m1), res.rows[0].extra_first_month_minor,
        res.preferred_currency, res.preferred_exponent);
    {
        char line[200];
        const hc_i18n_arg a[] = { { "amount", m1 } };
        ui_fmt(line, sizeof(line), "whatif.first_month", a, 1u);
        su += (size_t)SDL_snprintf(summary + su, sizeof(summary) - su,
            "%s", line);
    }
    fmt_money(m2, sizeof(m2), res.rows[0].extra_year_minor,
        res.preferred_currency, res.preferred_exponent);
    {
        char line[200];
        const hc_i18n_arg a[] = { { "amount", m2 } };
        ui_fmt(line, sizeof(line), "whatif.year", a, 1u);
        su += (size_t)SDL_snprintf(summary + su, sizeof(summary) - su,
            "\n%s", line);
    }
    summary[su] = '\0';
    lv_label_set_text(wf_summary, summary);
    details[0] = '\0';
    for(size_t i = 0; i < res.n_rows; i++) {
        char mb[16], line[360];
        (void)SDL_snprintf(mb, sizeof(mb), "%d", res.rows[i].month);
        fmt_money(m3, sizeof(m3), res.rows[i].extra_horizon_minor,
            res.preferred_currency, res.preferred_exponent);
        fmt_money(m4, sizeof(m4), res.rows[i].balance_minor,
            res.preferred_currency, res.preferred_exponent);
        fmt_money(m5, sizeof(m5), res.rows[i].baseline_balance_minor,
            res.preferred_currency, res.preferred_exponent);
        const hc_i18n_arg ah[] = {
            { "months", mb }, { "amount", m3 }, { "balance", m4 },
            { "base", m5 }
        };
        ui_fmt(line, sizeof(line), "whatif.horizon_spent", ah, 4u);
        if(du + strlen(line) + 2u >= sizeof(details)) break;
        du += (size_t)SDL_snprintf(details + du, sizeof(details) - du,
            "%s%s", du > 0 ? "\n" : "", line);
        ui_fmt(line, sizeof(line), "whatif.horizon_left", ah, 4u);
        if(du + strlen(line) + 2u >= sizeof(details)) break;
        du += (size_t)SDL_snprintf(details + du, sizeof(details) - du,
            "\n%s", line);
        ui_fmt(line, sizeof(line), "whatif.horizon_nobuy", ah, 4u);
        if(du + strlen(line) + 2u >= sizeof(details)) break;
        du += (size_t)SDL_snprintf(details + du, sizeof(details) - du,
            "\n%s", line);
    }
    details[du] = '\0';
    lv_label_set_text(wf_details, details);
    lv_obj_set_hidden(wf_result_card, false);
    ui_status_set(wf_status, "", 0);
}

static void build_whatif(void)
{
    lv_obj_t *body = ui_page_open(T("whatif.title"), true, true);
    char acct[UI_TEXT_MAX];
    if(wf_account[0] == '\0') {
        char pay[UI_TEXT_MAX], expn[UI_TEXT_MAX], place[UI_TEXT_MAX];
        account_default_names(pay, expn, place);
        (void)SDL_snprintf(acct, sizeof(acct), "%s", pay);
    }
    else {
        (void)SDL_snprintf(acct, sizeof(acct), "%s", wf_account);
    }
    wf_acct_ta = ui_picker(body, T("whatif.account"), PICK_ACCOUNT, acct);
    wf_amt_ta = ui_field(body, T("whatif.amount"), wf_amount,
        HC_INPUT_DECIMAL, 16);
    static const char *const every_keys[] = {
        "whatif.once", "whatif.weekly", "whatif.daily", "whatif.monthly"
    };
    wf_every_dd = ui_dropdown_keys(body, T("whatif.every"), every_keys, 4, 0);
    ui_button(body, T("whatif.preview"), whatif_submit_cb, NULL, BTN_PRIMARY);
    wf_status = ui_status_label(body);
    wf_result_card = ui_card(body);
    lv_obj_set_hidden(wf_result_card, true);
    ui_caption(wf_result_card, T("whatif.result_label"));
    wf_verdict = ui_label(wf_result_card, "", bridge_font_heading(),
        ui_col_text(), true);
    wf_summary = ui_text(wf_result_card, "");
    wf_details = ui_label(wf_result_card, "", bridge_font_caption(),
        ui_col_text(), true);
}

void money_show(ui_page_t page)
{
    if(page == PAGE_MONEY) build_money();
    else if(page == PAGE_FX) build_fx();
    else if(page == PAGE_TRANSFER) build_transfer();
    else build_whatif();
}

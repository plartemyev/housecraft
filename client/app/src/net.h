/* net.h — two phones finding each other and synchronising with no hub
 * (spike 2, 12 §13.2; the design is 12 §7).
 *
 * One thread owns the sockets and the store: the listener, the
 * announcement socket, the knock. The interface and the Java shims only
 * post commands to it and read a status snapshot.
 */
#ifndef HC_NET_H
#define HC_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_arena.h"
#include "hc_handshake.h"
#include "hc_view.h"
#include "hc_whatif.h"

/* The ports of the private announcement and the listener (12 §7.2): chosen
 * in the second spike; unassigned at the time and out of the ephemeral
 * range. The group address is of organisation-local scope (RFC 2365). */
#define HC_NET_UDP_PORT 47831u
#define HC_NET_TCP_PORT 47832u
#define HC_NET_GROUP "239.192.99.37"
#define HC_NET_KNOCK_PERIOD_S 900u /* the quarter of an hour (D51) */
#define HC_NET_MAX_ADDR 8u
#define HC_NET_PEERS_MAX 8u

/* A snapshot of the net thread's state, for the interface. */
typedef struct {
    char dev[37];
    char key_fp[17];
    bool running;
    bool foreground;
    bool battery_exempt;
    size_t n_addr;
    char addr[HC_NET_MAX_ADDR][40];
    size_t events, own_events, peers;
    uint32_t syncs, sessions_failed;
    uint32_t knocks_sent, knocks_rcvd, announces_sent, answers_rcvd, datagrams_bad;
    uint32_t rx_mcast, rx_bcast, rx_ucast; /* how our datagrams arrived (the lock question, 12 §7.1) */
    uint32_t events_in, events_out;
    uint64_t last_contact_ms; /* Unix milliseconds, 0 when none */
    char last_peer[37];
    uint32_t last_in, last_out;
    uint32_t last_ms;
    bool searching;
    bool peer_missing;
    uint32_t search_asked;
    bool clock_skew; /* a session was refused for a clock difference */
    int64_t clock_skew_ms; /* peer wall clock minus this device's, when set */
    size_t future_events; /* own events stamped beyond the clock-skew bound */
    size_t n_peer_list;
    char peer_short[HC_NET_PEERS_MAX][17];
    uint64_t peer_last_ms[HC_NET_PEERS_MAX];
} hc_net_status;

/* Start once: the key and the device id of dir (made when absent; a
 * passphrase, when given, derives a key alike on every device), the store,
 * the sockets and the thread. Idempotent; false when it cannot run. */
bool net_start(const char *dir, const char *passphrase);

/* The application is in front: announcements begin and multicast frames
 * are let in; in the background only knocks and answers flow (12 §7.3). */
void net_foreground(bool on);

/* Lab switch --hc-quiet: no announcement when the application comes to
 * the front (knocks, answers and searches go on) — to exercise a search
 * between two devices that have not met. */
void net_quiet(void);

/* One announcement now, to the group and the broadcast. */
void net_announce(void);

/* Knock every remembered peer now (the alarm and a new network do this). */
void net_knock(void);

/* The two searches for a missing peer (D53): one address every two
 * seconds up to 256, or every address of the range at speed. Addresses in
 * the skip list (net_skip) are never asked. */
void net_search_slow(void);
void net_search_aggressive(void);
void net_skip(const char *ip);

/* Own events: a group of count notes. Asked for before the thread runs,
 * they are written when it starts. */
void net_add_events(uint32_t count);

/* Empty the store before it opens — the lab's "a phone cleared" (12
 * §13.3): the key, the device id and the device's sequence stay. Asked for
 * after the net thread runs, it does nothing. */
void net_wipe(void);

/* A bundle (../core/src/hc_bundle.h): the whole log written to the state
 * directory under <file> (a path is taken as it is), or read back from
 * there. Asked for before the net thread runs, they wait for it; the
 * result is in the log. The passphrase travels with the request: on Android
 * the listener service may start the thread before the activity has handed
 * it anything. */
void net_bundle_export(const char *file, const char *passphrase);
/* The manual Export of the Sync tab: after a successful export the platform
 * offers the file to the share sheet to choose a place outside the app. */
void net_bundle_export_share(const char *file, const char *passphrase);
void net_bundle_import(const char *file, const char *passphrase);
/* Daily scheduled backup (13 §4): on Android the private preferences keep
 * the passphrase and the listener's alarm exports into the app's external
 * folder when a day has passed; elsewhere the calls fail. */
bool net_backup_schedule_set(bool on, const char *passphrase);
bool net_backup_schedule_enabled(void);

/* Pairing (12 §7.6). An offer stands for five minutes, and for one device:
 * net_pair_offer writes the code the screen shows. While a request is
 * being answered, net_pair_safety holds the safety number for the screen;
 * the user's answer goes back through net_pair_answer. A request is one
 * session to the offering device at addr (host byte order), with the code its
 * screen shows; asked for before the thread runs, it waits for it. The
 * result is in the log. */
bool net_pair_offer(char code[HC_PAIR_CODE_DIGITS + 1u]);
void net_pair_cancel(void);
bool net_pair_safety(char out[HC_SAFETY_TEXT + 1u]);
void net_pair_answer(bool match);
void net_pair_request(uint32_t addr, const char *code);
/* The lab's answer — "the numbers match" given with no one to compare on
 * a screen; for a drill from the command line. */
void net_pair_auto(void);

/* Clock recovery: open the platform's time settings, or re-sign this
 * device's future-stamped events after the clock is corrected. */
void net_open_time_settings(void);
void net_clock_repair(void);

/* The interface's read side (../core/src/hc_view.h), under the store's
 * lock; the rows live in a. False when the store is not open or the query
 * failed. */
bool net_view_kinds(const hc_view_query *q, hc_arena *a,
    const hc_view_kind **rows, size_t *n, size_t *total);
bool net_view_locations(const hc_view_query *q, hc_arena *a,
    const hc_view_location **rows, size_t *n, size_t *total);
bool net_view_stock(const hc_view_query *q, const char *kind_id, hc_arena *a,
    const hc_view_stock_row **rows, size_t *n, size_t *total);
bool net_view_find_kind(const hc_view_query *q, const char *text,
    char *id, size_t cap);
bool net_view_find_kind_unit(const hc_view_query *q, const char *text,
    char *id, size_t cap, char *unit, size_t unit_cap);
bool net_view_find_location(const char *text, char *id, size_t cap);
bool net_view_find_account(const hc_view_query *q, const char *text,
    char *id, size_t cap, long long *exponent);
bool net_view_inbox(char *id, size_t cap);
bool net_view_find_lot(const char *kind_id, const char *text,
    char *id, size_t cap);
bool net_view_find_unit(const char *kind_id, const char *text,
    char *id, size_t cap);
bool net_view_transactions(const hc_view_query *q, hc_arena *a,
    const hc_view_transaction **rows, size_t *n, size_t *total);
bool net_view_accounts(const hc_view_query *q, hc_arena *a,
    const hc_view_account **rows, size_t *n, size_t *total);
bool net_view_currencies(const hc_view_query *q, hc_arena *a,
    const hc_view_currency **rows, size_t *n, size_t *total);
bool net_view_wishes(const hc_view_query *q, hc_arena *a,
    const hc_view_wish **rows, size_t *n, size_t *total);
bool net_view_orders(const hc_view_query *q, hc_arena *a,
    const hc_view_order **rows, size_t *n, size_t *total);
bool net_view_order_lines(const hc_view_query *q, const char *order_id,
    hc_arena *a, const hc_view_order_line **rows, size_t *n, size_t *total);
bool net_view_conflicts(const hc_view_query *q, hc_arena *a,
    const hc_view_conflict **rows, size_t *n, size_t *total);

/* Stock entries typed on the phone (../core/src/hc_action.h): the core
 * checks the references and emits the signed event. */
bool net_record_count(const char *kind, const char *lot, const char *loc,
    long long qty, const char *counted_on, char *err, size_t errsz);
bool net_record_stock_in(const char *kind, const char *lot, const char *loc,
    long long qty, const char *reason, char *err, size_t errsz);
bool net_record_stock_out(const char *kind, const char *lot, const char *loc,
    long long qty, const char *reason, char *err, size_t errsz);
bool net_record_move(const char *kind, const char *lot, const char *from,
    const char *to, long long qty, char *err, size_t errsz);
bool net_record_purchase(const char *kind, long long qty,
    long long unit_price_minor, const char *paying_account,
    const char *expense_account, const char *inbox, const char *on,
    char *err, size_t errsz);
bool net_record_lot_open(const char *lot, const char *on,
    char *err, size_t errsz);
bool net_record_unit_move(const char *unit, const char *to,
    char *err, size_t errsz);
bool net_record_wish_add(const char *kind, long long qty,
    const char *needed_by, char *err, size_t errsz);
bool net_record_wish_status(const char *id, const char *status,
    char *err, size_t errsz);
bool net_record_transform(const char *in_kind, const char *in_lot,
    const char *in_loc, long long in_qty, const char *out_kind,
    const char *out_loc, long long out_qty, char *err, size_t errsz);
bool net_record_conflict_resolve(const char *conflict, const char *choice,
    const char *note, char *err, size_t errsz);
bool net_record_basket(const char *paying_account, const char *expense_account,
    const char *inbox, const char *on, const char *const *kinds,
    const long long *qtys, const long long *prices, size_t n_lines,
    char *err, size_t errsz);
bool net_record_order_create(const char *on, const char *currency,
    const char *kind, long long qty, long long unit_price_minor,
    const char *expense_account, char *order_id, size_t cap,
    char *err, size_t errsz);
bool net_record_order_pay(const char *order_id, const char *paying_account,
    long long amount_minor, const char *on, char *err, size_t errsz);
bool net_record_order_deliver(const char *order_id, const char *on,
    const char *inbox, long long qty, const char *order_line_id,
    const char *batch_code, const char *expires_on, const char *serial,
    char *err, size_t errsz);
bool net_record_order_cancel(const char *order_id, char *err, size_t errsz);
bool net_view_money_overview(const hc_view_query *q, const char *today,
    hc_arena *a, hc_view_money_summary *out);
bool net_record_fx_rate(const char *on, const char *base, const char *quote,
    long long rate_micro, const char *source, const char *note,
    char *err, size_t errsz);
bool net_record_transfer(const char *on, const char *from_account,
    const char *to_account, long long amount_minor, long long rate_micro,
    const char *note, char *err, size_t errsz);
bool net_whatif_preview(long long amount_minor, const char *currency,
    int every, const char *on, hc_whatif_result *out, char *err, size_t errsz);
bool net_view_suggest_kinds(const hc_view_query *q, hc_arena *a,
    const char *text, const hc_view_kind_suggestion **rows, size_t *n,
    size_t *total);
bool net_record_kind_merge(const char *survivor, const char *const *merged,
    size_t n, char *err, size_t errsz);
bool net_record_kind_add(const char *base_unit, const char *tracking,
    const char *name, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz);
bool net_record_location_add(const char *parent, const char *code,
    const char *type, const char *environment, bool is_inbox,
    const char *name, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz);
bool net_record_location_move(const char *location, const char *to,
    char *err, size_t errsz);
bool net_record_currency_add(const char *code, long long exponent,
    bool preferred, char *err, size_t errsz);
bool net_record_measure_unit_add(const char *code, const char *dimension,
    long long factor, char *err, size_t errsz);
bool net_record_account_add(const char *name, const char *type,
    const char *currency, const char *lang, char *id_out, size_t id_cap,
    char *err, size_t errsz);
bool net_render_label(const char *location_text, bool include_name,
    char *path_out, size_t path_cap, char *err, size_t errsz);
/* Build a snapshot now and prune the log to it (also triggered when the
 * database passes the D52 threshold); the log says what happened. */
void net_snapshot_prune(void);

void net_status(hc_net_status *st);

#endif /* HC_NET_H */

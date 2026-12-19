/* mock_data.h — the household the rules build and the events they make of
 * it. Internal to the generator: mock.c holds the engine and the rules,
 * mock_events.c one small function an event type.
 *
 * Every text lives in one of two arenas: `keep` for as long as the run
 * (names, codes), `arena` for the week, dropped when the week is over — a
 * ten-year profile would else keep the ids of five million events.
 */
#ifndef HC_MOCK_DATA_H
#define HC_MOCK_DATA_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_hlc.h"
#include "hc_id.h"
#include "hc_identity.h"

#define MOCK_DEVS 3            /* two phones and the module, MOCK_MODULE */
#define MOCK_MODULE 2
#define MOCK_CLASSES 4         /* food, household, workshop, tools */
#define MOCK_CURRENCIES 2
#define MOCK_ACCOUNTS 11
#define MOCK_LOCS 12
#define MOCK_SUPPLIERS 2
#define MOCK_KIND_MAX 20000
#define MOCK_LOT_RING 2048     /* the newest lots: what is consumed */
#define MOCK_LINES_MAX 1000    /* lines a run */
#define MOCK_ITEM_MAX 128      /* items in a proposal */
#define MOCK_ITEM_EVENTS 4     /* events in an item */
#define MOCK_DAY_MS (24ull * 3600ull * 1000ull)
#define MOCK_KEY_CHARS 44u  /* a public key as base64: 32 bytes and the padding */

/* The rules a profile sets: a profile is a few lines of data (14 §6). */
typedef struct {
	const char *name;
	int weeks;         /* shopping runs, one a week (W1) */
	int lines;         /* lines a run (W1) */
	int phones;        /* devices recording life, 1 or 2 */
	int new_kind;      /* lines in a hundred that create a kind (W3) */
	bool clashes;      /* the deliberate overlaps of 14 §5 */
	int catalog;       /* extra kinds for the search test (10 §7), 0 otherwise */
	int langs;         /* languages of the catalog's names: 2 or 5 */
} hc_mock_rules;

/* A class of kinds: where they live, what their lines are booked on, and
 * how they are followed. */
typedef struct {
	int home;      /* the first index in loc where they live */
	int homes;     /* how many such places */
	int expense;   /* the index in account the money of a line goes to */
	bool units;    /* followed as units: a line delivers one, qty 1 */
} mock_class_t;

typedef struct {
	char id[HC_ID_TEXT];
	int cls;
	const char *en, *ru; /* in keep */
	const char *unit, *tracking;
	int unopened, opened; /* shelf life, days; 0: none */
} mock_kind_t;

typedef struct { /* what the rules believe of a lot */
	char id[HC_ID_TEXT];
	int kind, loc;
	long long qty;
} mock_lot_t;

typedef struct {
	const char *type, *pay; /* an event of an item, as it was made */
} mock_item_event_t;

typedef struct {
	mock_item_event_t ev[MOCK_ITEM_EVENTS];
	int n;
} mock_item_t;

typedef struct { /* a line of the run being followed through its week */
	int kind;
	char lot[HC_ID_TEXT], unit[HC_ID_TEXT], line[HC_ID_TEXT];
	int home;         /* where it is put away */
	long long qty, left;
	int move_day;     /* 0: the day of the run; -1: never */
	int open_day;     /* the day the lot is opened; -1: never */
	int out_day[2];   /* days of consumption; -1: none */
	bool counted;     /* counted at the end of the week */
	bool late;        /* 14 §5: phone 1 consumes of it, then phone 0 counts */
	bool both;        /* 14 §5: both phones take of it the same day */
} mock_run_line_t;

typedef struct {
	/* the generator */
	uint64_t s;
	hc_arena keep, arena;
	hc_buf pay, line;
	FILE *out;
	bool broken;
	char why[128]; /* what broke the run, when it is known */
	/* the devices */
	char dev[MOCK_DEVS][HC_ID_TEXT];
	hc_identity id[MOCK_DEVS];
	hc_hlc hlc[MOCK_DEVS];
	uint64_t seq[MOCK_DEVS];
	int clock;           /* the device whose clock stamps now */
	const char *approve; /* approved_by, while a proposal's items are appended */
	/* the story */
	uint64_t ms, day;    /* the clock, and the day it is in */
	char today[11];
	size_t events;
	unsigned runs;
	/* the household */
	const char *unit[5];               /* g, kg, ml, l, pc */
	const char *currency[MOCK_CURRENCIES];
	const char *account[MOCK_ACCOUNTS];
	char loc[MOCK_LOCS][HC_ID_TEXT];
	mock_class_t cls[MOCK_CLASSES];
	mock_kind_t kind[MOCK_KIND_MAX];
	int n_kind;
	mock_lot_t lot[MOCK_LOT_RING]; /* a ring */
	int lots, next_lot;
	const char *supplier[MOCK_SUPPLIERS], *user;
	/* the proposal being written */
	mock_item_t item[MOCK_ITEM_MAX];
	int n_item;
	bool recording;
	/* the lines of the run being followed through their week */
	mock_run_line_t run_line[MOCK_LINES_MAX];
	int n_line;
} hc_mock_t;

/* ─────────────────────────── mock.c ─────────────────────────── */

/* 0 below n; n may be 0. */
uint32_t hc_mock_below(hc_mock_t *m, uint32_t n);
/* True pct times in a hundred. */
bool hc_mock_chance(hc_mock_t *m, uint32_t pct);
/* A number between low and high, both in. */
long long hc_mock_between(hc_mock_t *m, long long low, long long high);
/* A new id at the story's time, in the week's arena. */
const char *hc_mock_id(hc_mock_t *m);
/* The story's day as YYYY-MM-DD, and n days after it. */
const char *hc_mock_today(hc_mock_t *m);
const char *hc_mock_after(hc_mock_t *m, int days);
/* A copy in keep; three texts joined; a number. */
const char *hc_mock_keep(hc_mock_t *m, const char *s);
const char *hc_mock_join(hc_mock_t *m, const char *a, const char *b, const char *c);
const char *hc_mock_num(hc_mock_t *m, long long v);
/* Minutes and days past. */
void hc_mock_tick(hc_mock_t *m, unsigned minutes);
void hc_mock_next_day(hc_mock_t *m, unsigned hour);
/* The week's arena is dropped: what was made in it is gone. */
void hc_mock_week_end(hc_mock_t *m);
/* An event goes out: the envelope around the payload, signed, checked, written.
 * While a set-up block is recorded, the event is taken down as part of the
 * item being written instead. */
void hc_mock_emit(hc_mock_t *m, int dev, const char *grp, const char *type,
	bool encoded);

/* ─────────────────────── the set-up (mock.c) ─────────────────────── */

/* The devices and the user, the devices' own plain events. */
void hc_mock_household(hc_mock_t *m);
/* Record the set-up block: its items become one proposal of the module's,
 * which the scripted user approves; the approved events are appended on
 * the module's behalf, one group an item. */
void hc_mock_block(hc_mock_t *m, const char *kind, const char *title);
/* End the item being recorded; the next event starts another. */
void hc_mock_item(hc_mock_t *m);
/* A kind with its two names, as three events: what a set-up item holds. */
void hc_mock_kind_with_names(hc_mock_t *m, const char *en, const char *ru,
	int cls, const char *unit, const char *tracking, int unopened, int opened);
/* The story's set-up and its weeks (mock_life.c). */
void hc_mock_scenario(hc_mock_t *m);
void hc_mock_life(hc_mock_t *m, const hc_mock_rules *r);

/* ─────────────────── the events (mock_events.c) ─────────────────── */

void ev_measure_unit(hc_mock_t *m, int dev, const char *code, const char *dimension,
	long long factor);
void ev_currency(hc_mock_t *m, int dev, const char *code, long long exponent);
void ev_setting(hc_mock_t *m, int dev, const char *key, const char *value);
void ev_account(hc_mock_t *m, int dev, const char *id, const char *type,
	const char *currency);
void ev_fx_rate(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *base, const char *quote, long long rate_micro,
	const char *source, const char *note);
void ev_location(hc_mock_t *m, int dev, const char *id, const char *parent,
	const char *code, const char *type, const char *environment, bool inbox,
	long long position);
void ev_translation(hc_mock_t *m, int dev, const char *entity, const char *entity_id,
	const char *field, const char *lang, const char *text);
void ev_kind(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, int unopened, int opened);
/* The edits two devices may make apart: the pack, or the specifications. */
void ev_kind_pack(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, long long size);
void ev_kind_specs(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, const char *specs);
void ev_supplier(hc_mock_t *m, int dev, const char *id);
void ev_device(hc_mock_t *m, int dev, const char *id, const char *user,
	const char *name, const char *kind, const char *public_key);
void ev_person(hc_mock_t *m, int dev, const char *id);
void ev_app_user(hc_mock_t *m, int dev, const char *id, const char *role,
	const char *person);
void ev_proposal(hc_mock_t *m, int dev, const char *id, const char *kind,
	const char *title, const char *const *items, size_t n);
void ev_decide(hc_mock_t *m, int dev, const char *id, const char *decision);

void ev_order(hc_mock_t *m, int dev, const char *grp, const char *id, const char *on,
	const char *supplier, const char *status, const char *currency);
void ev_order_payment(hc_mock_t *m, int dev, const char *grp, const char *order,
	const char *txn);
void ev_order_line(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *order, const char *kind, long long qty, long long price,
	const char *currency, const char *expense);
void ev_txn(hc_mock_t *m, int dev, const char *grp, const char *id, const char *on,
	const char *currency, const char *payee, const char *origin,
	const char *transfer);
void ev_split(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *txn, const char *account, long long amount, const char *kind,
	const char *loc);
void ev_delivery(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *order, const char *inbox);
/* lot NULL: bulk; unit NULL unless the kind is followed as units. */
void ev_delivery_line(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *delivery, const char *line, const char *kind, long long qty,
	const char *lot, const char *produced_on, const char *expires_on,
	const char *batch, long long cost, const char *currency, const char *unit,
	const char *home);
void ev_stock_in(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *ref);
void ev_stock_out(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason);
void ev_stock_move(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *from, const char *to, long long qty);
void ev_stock_count(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *on);
void ev_lot_open(hc_mock_t *m, int dev, const char *grp, const char *lot,
	const char *on);
void ev_unit_move(hc_mock_t *m, int dev, const char *grp, const char *unit,
	const char *to, const char *status);
void ev_wish(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *kind, long long qty, const char *status, const char *source,
	const char *line);
void ev_transfer(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *from, long long from_amount, const char *to,
	long long to_amount);
void ev_note(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *text, const char *entity, const char *entity_id);

#endif /* HC_MOCK_DATA_H */

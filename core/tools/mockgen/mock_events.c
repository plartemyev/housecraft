/* mock_events.c — one small function an event type: the payload on the
 * codec's struct, the envelope around it (mock_data.h). A helper sets what
 * the rules decided and leaves the rest absent or null as its schema says;
 * a payload its codec refuses marks the run broken, and nothing more is
 * written. */

#include "mock_data.h"

#include <string.h>

#include "hc_events.h"

/* The payload just encoded goes out; a NULL grp: the event stands alone. */
#define OUT(m, dev, grp, CName, wire) \
	hc_mock_emit((m), (dev), (grp), wire, \
		((m)->pay.len = 0, hc_ev_encode_##CName(&(m)->pay, &e)))

/* One or two strings as a codec's list; NULL, marking the run broken, when
 * the arena has no room. */
static hc_ev_list_t *str_list(hc_mock_t *m, const char *a, const char *b)
{
	hc_ev_list_t *l = hc_arena_alloc(&m->arena, sizeof(*l));
	const char **data = hc_arena_alloc(&m->arena, 2u * sizeof(*data));

	if(l == NULL || data == NULL) {
		m->broken = true;
		return NULL;
	}
	data[0] = a;
	data[1] = b;
	l->data = data;
	l->n = (b == NULL) ? 1u : 2u;
	return l;
}

/* ─────────────────────────── the set-up ─────────────────────────── */

void ev_measure_unit(hc_mock_t *m, int dev, const char *code, const char *dimension,
	long long factor)
{
	hc_ev_measure_unit_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.code = code;
	e.dimension = dimension;
	e.factor = factor;
	OUT(m, dev, NULL, measure_unit_upsert, "measure_unit.upsert");
}

void ev_currency(hc_mock_t *m, int dev, const char *code, long long exponent)
{
	hc_ev_currency_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.code = code;
	e.exponent = exponent;
	OUT(m, dev, NULL, currency_upsert, "currency.upsert");
}

void ev_setting(hc_mock_t *m, int dev, const char *key, const char *value)
{
	hc_ev_setting_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.key = key;
	e.value = value;
	OUT(m, dev, NULL, setting_upsert, "setting.upsert");
}

void ev_account(hc_mock_t *m, int dev, const char *id, const char *type,
	const char *currency)
{
	hc_ev_account_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.type = type;
	e.currency = currency;
	OUT(m, dev, NULL, account_upsert, "account.upsert");
}

void ev_fx_rate(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *base, const char *quote, long long rate_micro,
	const char *source, const char *note)
{
	hc_ev_fx_rate_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.on = on;
	e.base_currency = base;
	e.quote_currency = quote;
	e.rate_micro = rate_micro;
	e.source = source;
	e.note = note;
	e.has_note = true;
	e.null_note = (note == NULL);
	OUT(m, dev, grp, fx_rate_upsert, "fx_rate.upsert");
}

void ev_location(hc_mock_t *m, int dev, const char *id, const char *parent,
	const char *code, const char *type, const char *environment, bool inbox,
	long long position)
{
	hc_ev_location_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.has_parent_id = (parent != NULL);
	e.parent_id = parent;
	e.code = code;
	e.type = type;
	e.environment = environment;
	e.has_environment = (environment != NULL);
	e.is_inbox = inbox;
	e.position = position;
	e.has_position = (position >= 0);
	OUT(m, dev, NULL, location_upsert, "location.upsert");
}

void ev_translation(hc_mock_t *m, int dev, const char *entity, const char *entity_id,
	const char *field, const char *lang, const char *text)
{
	hc_ev_translation_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.entity = entity;
	e.entity_id = entity_id;
	e.field = field;
	e.lang = lang;
	e.text = text;
	OUT(m, dev, NULL, translation_upsert, "translation.upsert");
}

void ev_kind(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, int unopened, int opened)
{
	hc_ev_kind_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.base_unit = unit;
	e.tracking = tracking;
	e.shelf_life_unopened_days = unopened;
	e.has_shelf_life_unopened_days = (unopened > 0);
	e.shelf_life_opened_days = opened;
	e.has_shelf_life_opened_days = (opened > 0);
	OUT(m, dev, NULL, kind_upsert, "kind.upsert");
}

/* An edit says again what the schema requires of every kind.upsert, and
 * changes one thing. */
static void kind_edit(hc_ev_kind_upsert_t *e, const char *id, const char *unit,
	const char *tracking)
{
	memset(e, 0, sizeof(*e));
	e->id = id;
	e->base_unit = unit;
	e->tracking = tracking;
}

void ev_kind_pack(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, long long size)
{
	hc_ev_kind_upsert_t e;

	kind_edit(&e, id, unit, tracking);
	e.pack_size = size;
	e.has_pack_size = true;
	e.pack_unit = unit;
	e.has_pack_unit = true;
	OUT(m, dev, NULL, kind_upsert, "kind.upsert");
}

void ev_kind_specs(hc_mock_t *m, int dev, const char *id, const char *unit,
	const char *tracking, const char *specs)
{
	hc_ev_kind_upsert_t e;

	kind_edit(&e, id, unit, tracking);
	e.specs = specs;
	e.has_specs = true;
	OUT(m, dev, NULL, kind_upsert, "kind.upsert");
}

void ev_supplier(hc_mock_t *m, int dev, const char *id)
{
	hc_ev_supplier_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	OUT(m, dev, NULL, supplier_upsert, "supplier.upsert");
}

void ev_device(hc_mock_t *m, int dev, const char *id, const char *user,
	const char *name, const char *kind, const char *public_key)
{
	hc_ev_device_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.user_id = user;
	e.has_user_id = (user != NULL);
	e.name = name;
	e.has_name = true;
	e.kind = kind;
	e.public_key = public_key;
	OUT(m, dev, NULL, device_upsert, "device.upsert");
}

void ev_person(hc_mock_t *m, int dev, const char *id)
{
	hc_ev_person_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	OUT(m, dev, NULL, person_upsert, "person.upsert");
}

void ev_app_user(hc_mock_t *m, int dev, const char *id, const char *role,
	const char *person)
{
	hc_ev_app_user_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.role = role;
	e.person_id = person;
	e.has_person_id = true;
	e.locales = str_list(m, "ru", "en");
	OUT(m, dev, NULL, app_user_upsert, "app_user.upsert");
}

/* The proposal as 08 §3.2 carries it: items of events. */
void ev_proposal(hc_mock_t *m, int dev, const char *id, const char *kind,
	const char *title, const char *const *items, size_t n)
{
	hc_ev_proposal_create_t e;
	hc_ev_list_t list;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.kind = kind;
	e.title = title;
	e.has_title = true;
	list.data = (void *)items;
	list.n = n;
	e.items = &list;
	e.note = NULL;
	e.has_note = true;
	e.null_note = true;
	OUT(m, dev, NULL, proposal_create, "proposal.create");
}

void ev_decide(hc_mock_t *m, int dev, const char *id, const char *decision)
{
	hc_ev_proposal_decide_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.decision = decision;
	e.note = NULL;
	e.has_note = true;
	e.null_note = true;
	OUT(m, dev, NULL, proposal_decide, "proposal.decide");
}

/* ─────────────────────────── shopping ─────────────────────────── */

void ev_order(hc_mock_t *m, int dev, const char *grp, const char *id, const char *on,
	const char *supplier, const char *status, const char *currency)
{
	hc_ev_order_create_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.on = on;
	e.supplier = supplier;
	e.status = status;
	e.currency = currency;
	OUT(m, dev, grp, order_create, "order.create");
}

void ev_order_payment(hc_mock_t *m, int dev, const char *grp, const char *order,
	const char *txn)
{
	hc_ev_order_payment_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.order_id = order;
	e.transaction_id = txn;
	OUT(m, dev, grp, order_payment_upsert, "order_payment.upsert");
}

void ev_order_line(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *order, const char *kind, long long qty, long long price,
	const char *currency, const char *expense)
{
	hc_ev_order_line_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.order_id = order;
	e.kind_id = kind;
	e.qty = qty;
	e.unit_price_minor = price;
	e.currency = currency;
	e.expense_account_id = expense;
	e.has_expense_account_id = true;
	OUT(m, dev, grp, order_line_upsert, "order_line.upsert");
}

void ev_txn(hc_mock_t *m, int dev, const char *grp, const char *id, const char *on,
	const char *currency, const char *payee, const char *origin,
	const char *transfer)
{
	hc_ev_txn_post_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.on = on;
	e.currency = currency;
	e.payee = payee;
	e.has_payee = true;
	e.origin = origin;
	e.has_origin = true;
	e.transfer_id = transfer;
	OUT(m, dev, grp, txn_post, "txn.post");
}

void ev_split(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *txn, const char *account, long long amount, const char *kind,
	const char *loc)
{
	hc_ev_split_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.transaction_id = txn;
	e.account_id = account;
	e.amount_minor = amount;
	e.kind_id = kind;
	e.has_kind_id = (kind != NULL);
	e.location_id = loc;
	e.has_location_id = (loc != NULL);
	OUT(m, dev, grp, split_upsert, "split.upsert");
}

void ev_delivery(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *order, const char *inbox)
{
	hc_ev_delivery_record_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.on = on;
	e.order = order;
	e.inbox = inbox;
	OUT(m, dev, grp, delivery_record, "delivery.record");
}

void ev_delivery_line(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *delivery, const char *line, const char *kind, long long qty,
	const char *lot, const char *produced_on, const char *expires_on,
	const char *batch, long long cost, const char *currency, const char *unit,
	const char *home)
{
	hc_ev_delivery_line_upsert_t e;
	hc_ev_delivery_line_upsert_lot_t lot_o;
	hc_ev_delivery_line_upsert_unit_t unit_o;

	memset(&e, 0, sizeof(e));
	memset(&lot_o, 0, sizeof(lot_o));
	memset(&unit_o, 0, sizeof(unit_o));
	e.id = id;
	e.delivery_id = delivery;
	e.order_line_id = line;
	e.has_order_line_id = true;
	e.kind_id = kind;
	e.qty = qty;
	if(unit != NULL) {
		unit_o.id = unit;
		unit_o.serial = hc_mock_join(m, "SN-", hc_mock_num(m, hc_mock_between(m, 100000, 999999)), "");
		unit_o.price_minor = cost;
		unit_o.has_price_minor = true;
		unit_o.currency = currency;
		unit_o.warranty_until = hc_mock_after(m, 730);
		unit_o.home_location_id = home;
		e.unit = &unit_o;
	}
	else if(lot != NULL) {
		lot_o.id = lot;
		lot_o.produced_on = produced_on;
		lot_o.expires_on = expires_on;
		lot_o.batch_code = batch;
		lot_o.unit_cost_minor = cost;
		lot_o.has_unit_cost_minor = true;
		lot_o.currency = currency;
		e.lot = &lot_o;
	}
	OUT(m, dev, grp, delivery_line_upsert, "delivery_line.upsert");
}

/* ─────────────────────────── stock ─────────────────────────── */

void ev_stock_in(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *ref)
{
	hc_ev_stock_in_t e;

	memset(&e, 0, sizeof(e));
	e.kind = kind;
	e.lot = lot;
	e.loc = loc;
	e.qty = qty;
	e.reason = "purchase";
	e.ref = ref;
	OUT(m, dev, grp, stock_in, "stock.in");
}

void ev_stock_out(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *reason)
{
	hc_ev_stock_out_t e;

	memset(&e, 0, sizeof(e));
	e.kind = kind;
	e.lot = lot;
	e.loc = loc;
	e.qty = qty;
	e.reason = reason;
	OUT(m, dev, grp, stock_out, "stock.out");
}

void ev_stock_move(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *from, const char *to, long long qty)
{
	hc_ev_stock_move_t e;

	memset(&e, 0, sizeof(e));
	e.kind = kind;
	e.lot = lot;
	e.from = from;
	e.to = to;
	e.qty = qty;
	OUT(m, dev, grp, stock_move, "stock.move");
}

void ev_stock_count(hc_mock_t *m, int dev, const char *grp, const char *kind,
	const char *lot, const char *loc, long long qty, const char *on)
{
	hc_ev_stock_count_t e;

	memset(&e, 0, sizeof(e));
	e.kind = kind;
	e.lot = lot;
	e.loc = loc;
	e.qty = qty;
	e.counted_on = on;
	OUT(m, dev, grp, stock_count, "stock.count");
}

void ev_lot_open(hc_mock_t *m, int dev, const char *grp, const char *lot,
	const char *on)
{
	hc_ev_lot_open_t e;

	memset(&e, 0, sizeof(e));
	e.lot = lot;
	e.on = on;
	OUT(m, dev, grp, lot_open, "lot.open");
}

void ev_unit_move(hc_mock_t *m, int dev, const char *grp, const char *unit,
	const char *to, const char *status)
{
	hc_ev_unit_move_t e;

	memset(&e, 0, sizeof(e));
	e.unit = unit;
	e.to = to;
	e.status = status;
	OUT(m, dev, grp, unit_move, "unit.move");
}

/* ─────────────────────────── the rest ─────────────────────────── */

void ev_wish(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *kind, long long qty, const char *status, const char *source,
	const char *line)
{
	hc_ev_wish_update_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.kind_id = kind;
	e.qty = qty;
	e.status = status;
	e.source = source;
	e.order_line_id = line;
	e.has_order_line_id = (line != NULL);
	OUT(m, dev, grp, wish_update, "wish.update");
}

void ev_transfer(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *on, const char *from, long long from_amount, const char *to,
	long long to_amount)
{
	hc_ev_transfer_post_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.on = on;
	e.from_account = from;
	e.from_amount_minor = from_amount;
	e.to_account = to;
	e.to_amount_minor = to_amount;
	e.note = NULL;
	e.has_note = true;
	e.null_note = true;
	OUT(m, dev, grp, transfer_post, "transfer.post");
}

void ev_note(hc_mock_t *m, int dev, const char *grp, const char *id,
	const char *text, const char *entity, const char *entity_id)
{
	hc_ev_note_upsert_t e;

	memset(&e, 0, sizeof(e));
	e.id = id;
	e.entity = entity;
	e.has_entity = true;
	e.entity_id = entity_id;
	e.has_entity_id = true;
	e.text = text;
	OUT(m, dev, grp, note_upsert, "note.upsert");
}

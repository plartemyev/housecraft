/* hc_events.h — generated from the payload schemas by
 * defgen (D49, 13 §5). Do not edit; run the generator.
 *
 * One struct per event payload, described by the property
 * tables in hc_events.c and filled by the generic engine in
 * core/src/hc_codec.c. Strings and raw JSON point into the
 * decode arena. An optional integer or boolean carries a
 * has_ flag; a nullable field also carries a null_ flag — an
 * explicit unset (02 §10.3). A list member points at
 * hc_ev_list_t; cast its data per kind.
 */
#ifndef HC_EVENTS_H
#define HC_EVENTS_H

#include <stdbool.h>
#include <stddef.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_codec.h"

/* ---- account.delete ---- */
typedef struct {
	const char *id;
} hc_ev_account_delete_t;

bool hc_ev_encode_account_delete(hc_buf *out, const hc_ev_account_delete_t *ev);
bool hc_ev_decode_account_delete(hc_arena *a, const char *json, size_t len, hc_ev_account_delete_t **out);

/* ---- account.upsert ---- */
typedef struct {
	const char *id;
	const char *parent_id;
	bool has_parent_id;
	bool null_parent_id;
	const char *type;
	const char *currency;
	const char *closed_on;
	bool has_closed_on;
	bool null_closed_on;
} hc_ev_account_upsert_t;

bool hc_ev_encode_account_upsert(hc_buf *out, const hc_ev_account_upsert_t *ev);
bool hc_ev_decode_account_upsert(hc_arena *a, const char *json, size_t len, hc_ev_account_upsert_t **out);

/* ---- app_user.delete ---- */
typedef struct {
	const char *id;
} hc_ev_app_user_delete_t;

bool hc_ev_encode_app_user_delete(hc_buf *out, const hc_ev_app_user_delete_t *ev);
bool hc_ev_decode_app_user_delete(hc_arena *a, const char *json, size_t len, hc_ev_app_user_delete_t **out);

/* ---- app_user.upsert ---- */
typedef struct {
	const char *id;
	const char *person_id;
	bool has_person_id;
	bool null_person_id;
	const char *role;
	hc_ev_list_t *locales;
	const char *preferred_currency;
	bool has_preferred_currency;
	bool null_preferred_currency;
	const char *time_zone;
	bool has_time_zone;
	bool null_time_zone;
} hc_ev_app_user_upsert_t;

bool hc_ev_encode_app_user_upsert(hc_buf *out, const hc_ev_app_user_upsert_t *ev);
bool hc_ev_decode_app_user_upsert(hc_arena *a, const char *json, size_t len, hc_ev_app_user_upsert_t **out);

/* ---- assumption.delete ---- */
typedef struct {
	const char *id;
} hc_ev_assumption_delete_t;

bool hc_ev_encode_assumption_delete(hc_buf *out, const hc_ev_assumption_delete_t *ev);
bool hc_ev_decode_assumption_delete(hc_arena *a, const char *json, size_t len, hc_ev_assumption_delete_t **out);

/* ---- assumption.upsert ---- */
typedef struct {
	const char *id;
	const char *key;
	long long value_low_micro;
	long long value_high_micro;
	const char *unit;
	const char *valid_from;
	bool has_valid_from;
	bool null_valid_from;
	const char *valid_to;
	bool has_valid_to;
	bool null_valid_to;
	const char *source;
	const char *confidence;
} hc_ev_assumption_upsert_t;

bool hc_ev_encode_assumption_upsert(hc_buf *out, const hc_ev_assumption_upsert_t *ev);
bool hc_ev_decode_assumption_upsert(hc_arena *a, const char *json, size_t len, hc_ev_assumption_upsert_t **out);

/* ---- category.delete ---- */
typedef struct {
	const char *id;
} hc_ev_category_delete_t;

bool hc_ev_encode_category_delete(hc_buf *out, const hc_ev_category_delete_t *ev);
bool hc_ev_decode_category_delete(hc_arena *a, const char *json, size_t len, hc_ev_category_delete_t **out);

/* ---- category.upsert ---- */
typedef struct {
	const char *id;
	const char *parent_id;
	bool has_parent_id;
	bool null_parent_id;
	const char *spec_schema;
	bool has_spec_schema;
	bool null_spec_schema;
	long long position;
	bool has_position;
} hc_ev_category_upsert_t;

bool hc_ev_encode_category_upsert(hc_buf *out, const hc_ev_category_upsert_t *ev);
bool hc_ev_decode_category_upsert(hc_arena *a, const char *json, size_t len, hc_ev_category_upsert_t **out);

/* ---- conflict.resolve ---- */
typedef struct {
	const char *conflict;
	const char *choice;
	const char *note;
	bool has_note;
	bool null_note;
} hc_ev_conflict_resolve_t;

bool hc_ev_encode_conflict_resolve(hc_buf *out, const hc_ev_conflict_resolve_t *ev);
bool hc_ev_decode_conflict_resolve(hc_arena *a, const char *json, size_t len, hc_ev_conflict_resolve_t **out);

/* ---- currency.delete ---- */
typedef struct {
	const char *code;
} hc_ev_currency_delete_t;

bool hc_ev_encode_currency_delete(hc_buf *out, const hc_ev_currency_delete_t *ev);
bool hc_ev_decode_currency_delete(hc_arena *a, const char *json, size_t len, hc_ev_currency_delete_t **out);

/* ---- currency.upsert ---- */
typedef struct {
	const char *code;
	long long exponent;
} hc_ev_currency_upsert_t;

bool hc_ev_encode_currency_upsert(hc_buf *out, const hc_ev_currency_upsert_t *ev);
bool hc_ev_decode_currency_upsert(hc_arena *a, const char *json, size_t len, hc_ev_currency_upsert_t **out);

/* ---- delivery.record ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *order;
	const char *inbox;
} hc_ev_delivery_record_t;

bool hc_ev_encode_delivery_record(hc_buf *out, const hc_ev_delivery_record_t *ev);
bool hc_ev_decode_delivery_record(hc_arena *a, const char *json, size_t len, hc_ev_delivery_record_t **out);

/* ---- delivery_line.delete ---- */
typedef struct {
	const char *id;
} hc_ev_delivery_line_delete_t;

bool hc_ev_encode_delivery_line_delete(hc_buf *out, const hc_ev_delivery_line_delete_t *ev);
bool hc_ev_decode_delivery_line_delete(hc_arena *a, const char *json, size_t len, hc_ev_delivery_line_delete_t **out);

/* ---- delivery_line.upsert ---- */
typedef struct {
	const char *id;
	const char *produced_on;
	const char *expires_on;
	const char *batch_code;
	long long unit_cost_minor;
	bool has_unit_cost_minor;
	const char *currency;
} hc_ev_delivery_line_upsert_lot_t;

typedef struct {
	const char *id;
	const char *serial;
	long long price_minor;
	bool has_price_minor;
	const char *currency;
	const char *warranty_until;
	const char *home_location_id;
} hc_ev_delivery_line_upsert_unit_t;

typedef struct {
	const char *id;
	const char *delivery_id;
	const char *order_line_id;
	bool has_order_line_id;
	bool null_order_line_id;
	const char *kind_id;
	long long qty;
	hc_ev_delivery_line_upsert_lot_t *lot;
	hc_ev_delivery_line_upsert_unit_t *unit;
} hc_ev_delivery_line_upsert_t;

bool hc_ev_encode_delivery_line_upsert(hc_buf *out, const hc_ev_delivery_line_upsert_t *ev);
bool hc_ev_decode_delivery_line_upsert(hc_arena *a, const char *json, size_t len, hc_ev_delivery_line_upsert_t **out);

/* ---- device.delete ---- */
typedef struct {
	const char *id;
} hc_ev_device_delete_t;

bool hc_ev_encode_device_delete(hc_buf *out, const hc_ev_device_delete_t *ev);
bool hc_ev_decode_device_delete(hc_arena *a, const char *json, size_t len, hc_ev_device_delete_t **out);

/* ---- device.upsert ---- */
typedef struct {
	const char *id;
	const char *user_id;
	bool has_user_id;
	bool null_user_id;
	const char *name;
	bool has_name;
	bool null_name;
	const char *kind;
	const char *public_key;
	long long last_seq;
	bool has_last_seq;
	bool null_last_seq;
	const char *revoked_at;
	bool has_revoked_at;
	bool null_revoked_at;
} hc_ev_device_upsert_t;

bool hc_ev_encode_device_upsert(hc_buf *out, const hc_ev_device_upsert_t *ev);
bool hc_ev_decode_device_upsert(hc_arena *a, const char *json, size_t len, hc_ev_device_upsert_t **out);

/* ---- extension_record.delete ---- */
typedef struct {
	const char *id;
} hc_ev_extension_record_delete_t;

bool hc_ev_encode_extension_record_delete(hc_buf *out, const hc_ev_extension_record_delete_t *ev);
bool hc_ev_decode_extension_record_delete(hc_arena *a, const char *json, size_t len, hc_ev_extension_record_delete_t **out);

/* ---- extension_record.upsert ---- */
typedef struct {
	const char *id;
	const char *module;
	bool has_module;
	bool null_module;
	const char *type;
	bool has_type;
	bool null_type;
	const char *payload;
} hc_ev_extension_record_upsert_t;

bool hc_ev_encode_extension_record_upsert(hc_buf *out, const hc_ev_extension_record_upsert_t *ev);
bool hc_ev_decode_extension_record_upsert(hc_arena *a, const char *json, size_t len, hc_ev_extension_record_upsert_t **out);

/* ---- fx_rate.delete ---- */
typedef struct {
	const char *id;
} hc_ev_fx_rate_delete_t;

bool hc_ev_encode_fx_rate_delete(hc_buf *out, const hc_ev_fx_rate_delete_t *ev);
bool hc_ev_decode_fx_rate_delete(hc_arena *a, const char *json, size_t len, hc_ev_fx_rate_delete_t **out);

/* ---- fx_rate.upsert ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *base_currency;
	const char *quote_currency;
	long long rate_micro;
	const char *source;
	const char *note;
	bool has_note;
	bool null_note;
} hc_ev_fx_rate_upsert_t;

bool hc_ev_encode_fx_rate_upsert(hc_buf *out, const hc_ev_fx_rate_upsert_t *ev);
bool hc_ev_decode_fx_rate_upsert(hc_arena *a, const char *json, size_t len, hc_ev_fx_rate_upsert_t **out);

/* ---- kind.delete ---- */
typedef struct {
	const char *id;
} hc_ev_kind_delete_t;

bool hc_ev_encode_kind_delete(hc_buf *out, const hc_ev_kind_delete_t *ev);
bool hc_ev_decode_kind_delete(hc_arena *a, const char *json, size_t len, hc_ev_kind_delete_t **out);

/* ---- kind.merge ---- */
typedef struct {
	const char *survivor;
	hc_ev_list_t *merged;
} hc_ev_kind_merge_t;

bool hc_ev_encode_kind_merge(hc_buf *out, const hc_ev_kind_merge_t *ev);
bool hc_ev_decode_kind_merge(hc_arena *a, const char *json, size_t len, hc_ev_kind_merge_t **out);

/* ---- kind.upsert ---- */
typedef struct {
	const char *id;
	const char *category_id;
	bool has_category_id;
	bool null_category_id;
	const char *base_unit;
	const char *tracking;
	const char *specs;
	bool has_specs;
	bool null_specs;
	long long pack_size;
	bool has_pack_size;
	bool null_pack_size;
	const char *pack_unit;
	bool has_pack_unit;
	bool null_pack_unit;
	long long shelf_life_unopened_days;
	bool has_shelf_life_unopened_days;
	bool null_shelf_life_unopened_days;
	long long shelf_life_opened_days;
	bool has_shelf_life_opened_days;
	bool null_shelf_life_opened_days;
	const char *storage_class;
	bool has_storage_class;
	bool null_storage_class;
	const char *reorder;
	bool has_reorder;
	bool null_reorder;
} hc_ev_kind_upsert_t;

bool hc_ev_encode_kind_upsert(hc_buf *out, const hc_ev_kind_upsert_t *ev);
bool hc_ev_decode_kind_upsert(hc_arena *a, const char *json, size_t len, hc_ev_kind_upsert_t **out);

/* ---- kind_alias.delete ---- */
typedef struct {
	const char *id;
} hc_ev_kind_alias_delete_t;

bool hc_ev_encode_kind_alias_delete(hc_buf *out, const hc_ev_kind_alias_delete_t *ev);
bool hc_ev_decode_kind_alias_delete(hc_arena *a, const char *json, size_t len, hc_ev_kind_alias_delete_t **out);

/* ---- kind_alias.upsert ---- */
typedef struct {
	const char *id;
	const char *kind_id;
	const char *scheme;
	const char *value;
} hc_ev_kind_alias_upsert_t;

bool hc_ev_encode_kind_alias_upsert(hc_buf *out, const hc_ev_kind_alias_upsert_t *ev);
bool hc_ev_decode_kind_alias_upsert(hc_arena *a, const char *json, size_t len, hc_ev_kind_alias_upsert_t **out);

/* ---- kind_part.delete ---- */
typedef struct {
	const char *kind_id;
	const char *part_kind_id;
} hc_ev_kind_part_delete_t;

bool hc_ev_encode_kind_part_delete(hc_buf *out, const hc_ev_kind_part_delete_t *ev);
bool hc_ev_decode_kind_part_delete(hc_arena *a, const char *json, size_t len, hc_ev_kind_part_delete_t **out);

/* ---- kind_part.upsert ---- */
typedef struct {
	const char *kind_id;
	const char *part_kind_id;
	const char *role;
} hc_ev_kind_part_upsert_t;

bool hc_ev_encode_kind_part_upsert(hc_buf *out, const hc_ev_kind_part_upsert_t *ev);
bool hc_ev_decode_kind_part_upsert(hc_arena *a, const char *json, size_t len, hc_ev_kind_part_upsert_t **out);

/* ---- kind_tag.delete ---- */
typedef struct {
	const char *kind_id;
	const char *tagset;
	const char *tag;
} hc_ev_kind_tag_delete_t;

bool hc_ev_encode_kind_tag_delete(hc_buf *out, const hc_ev_kind_tag_delete_t *ev);
bool hc_ev_decode_kind_tag_delete(hc_arena *a, const char *json, size_t len, hc_ev_kind_tag_delete_t **out);

/* ---- kind_tag.upsert ---- */
typedef struct {
	const char *kind_id;
	const char *tagset;
	const char *tag;
} hc_ev_kind_tag_upsert_t;

bool hc_ev_encode_kind_tag_upsert(hc_buf *out, const hc_ev_kind_tag_upsert_t *ev);
bool hc_ev_decode_kind_tag_upsert(hc_arena *a, const char *json, size_t len, hc_ev_kind_tag_upsert_t **out);

/* ---- location.delete ---- */
typedef struct {
	const char *id;
} hc_ev_location_delete_t;

bool hc_ev_encode_location_delete(hc_buf *out, const hc_ev_location_delete_t *ev);
bool hc_ev_decode_location_delete(hc_arena *a, const char *json, size_t len, hc_ev_location_delete_t **out);

/* ---- location.move ---- */
typedef struct {
	const char *location;
	const char *to;
} hc_ev_location_move_t;

bool hc_ev_encode_location_move(hc_buf *out, const hc_ev_location_move_t *ev);
bool hc_ev_decode_location_move(hc_arena *a, const char *json, size_t len, hc_ev_location_move_t **out);

/* ---- location.upsert ---- */
typedef struct {
	const char *id;
	const char *parent_id;
	bool has_parent_id;
	bool null_parent_id;
	const char *code;
	const char *type;
	const char *environment;
	bool has_environment;
	bool null_environment;
	bool is_inbox;
	long long position;
	bool has_position;
} hc_ev_location_upsert_t;

bool hc_ev_encode_location_upsert(hc_buf *out, const hc_ev_location_upsert_t *ev);
bool hc_ev_decode_location_upsert(hc_arena *a, const char *json, size_t len, hc_ev_location_upsert_t **out);

/* ---- lot.delete ---- */
typedef struct {
	const char *id;
} hc_ev_lot_delete_t;

bool hc_ev_encode_lot_delete(hc_buf *out, const hc_ev_lot_delete_t *ev);
bool hc_ev_decode_lot_delete(hc_arena *a, const char *json, size_t len, hc_ev_lot_delete_t **out);

/* ---- lot.open ---- */
typedef struct {
	const char *lot;
	const char *on;
} hc_ev_lot_open_t;

bool hc_ev_encode_lot_open(hc_buf *out, const hc_ev_lot_open_t *ev);
bool hc_ev_decode_lot_open(hc_arena *a, const char *json, size_t len, hc_ev_lot_open_t **out);

/* ---- lot.upsert ---- */
typedef struct {
	const char *id;
	const char *kind_id;
	long long qty_initial;
	const char *produced_on;
	bool has_produced_on;
	bool null_produced_on;
	const char *expires_on;
	bool has_expires_on;
	bool null_expires_on;
	const char *batch_code;
	bool has_batch_code;
	bool null_batch_code;
	long long unit_cost_minor;
	bool has_unit_cost_minor;
	bool null_unit_cost_minor;
	const char *currency;
	bool has_currency;
	bool null_currency;
} hc_ev_lot_upsert_t;

bool hc_ev_encode_lot_upsert(hc_buf *out, const hc_ev_lot_upsert_t *ev);
bool hc_ev_decode_lot_upsert(hc_arena *a, const char *json, size_t len, hc_ev_lot_upsert_t **out);

/* ---- measure_unit.delete ---- */
typedef struct {
	const char *code;
} hc_ev_measure_unit_delete_t;

bool hc_ev_encode_measure_unit_delete(hc_buf *out, const hc_ev_measure_unit_delete_t *ev);
bool hc_ev_decode_measure_unit_delete(hc_arena *a, const char *json, size_t len, hc_ev_measure_unit_delete_t **out);

/* ---- measure_unit.upsert ---- */
typedef struct {
	const char *code;
	const char *dimension;
	long long factor;
} hc_ev_measure_unit_upsert_t;

bool hc_ev_encode_measure_unit_upsert(hc_buf *out, const hc_ev_measure_unit_upsert_t *ev);
bool hc_ev_decode_measure_unit_upsert(hc_arena *a, const char *json, size_t len, hc_ev_measure_unit_upsert_t **out);

/* ---- note.delete ---- */
typedef struct {
	const char *id;
} hc_ev_note_delete_t;

bool hc_ev_encode_note_delete(hc_buf *out, const hc_ev_note_delete_t *ev);
bool hc_ev_decode_note_delete(hc_arena *a, const char *json, size_t len, hc_ev_note_delete_t **out);

/* ---- note.upsert ---- */
typedef struct {
	const char *id;
	const char *entity;
	bool has_entity;
	bool null_entity;
	const char *entity_id;
	bool has_entity_id;
	bool null_entity_id;
	const char *text;
} hc_ev_note_upsert_t;

bool hc_ev_encode_note_upsert(hc_buf *out, const hc_ev_note_upsert_t *ev);
bool hc_ev_decode_note_upsert(hc_arena *a, const char *json, size_t len, hc_ev_note_upsert_t **out);

/* ---- order.cancel ---- */
typedef struct {
	const char *id;
} hc_ev_order_cancel_t;

bool hc_ev_encode_order_cancel(hc_buf *out, const hc_ev_order_cancel_t *ev);
bool hc_ev_decode_order_cancel(hc_arena *a, const char *json, size_t len, hc_ev_order_cancel_t **out);

/* ---- order.create ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *supplier;
	const char *status;
	const char *currency;
	const char *origin;
	bool has_origin;
	bool null_origin;
} hc_ev_order_create_t;

bool hc_ev_encode_order_create(hc_buf *out, const hc_ev_order_create_t *ev);
bool hc_ev_decode_order_create(hc_arena *a, const char *json, size_t len, hc_ev_order_create_t **out);

/* ---- order.update ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *supplier;
	const char *status;
	const char *currency;
	const char *origin;
	bool has_origin;
	bool null_origin;
} hc_ev_order_update_t;

bool hc_ev_encode_order_update(hc_buf *out, const hc_ev_order_update_t *ev);
bool hc_ev_decode_order_update(hc_arena *a, const char *json, size_t len, hc_ev_order_update_t **out);

/* ---- order_line.delete ---- */
typedef struct {
	const char *id;
} hc_ev_order_line_delete_t;

bool hc_ev_encode_order_line_delete(hc_buf *out, const hc_ev_order_line_delete_t *ev);
bool hc_ev_decode_order_line_delete(hc_arena *a, const char *json, size_t len, hc_ev_order_line_delete_t **out);

/* ---- order_line.upsert ---- */
typedef struct {
	const char *id;
	const char *order_id;
	const char *kind_id;
	long long qty;
	long long unit_price_minor;
	const char *currency;
	const char *expense_account_id;
	bool has_expense_account_id;
	bool null_expense_account_id;
	long long received_qty;
	bool has_received_qty;
	bool null_received_qty;
} hc_ev_order_line_upsert_t;

bool hc_ev_encode_order_line_upsert(hc_buf *out, const hc_ev_order_line_upsert_t *ev);
bool hc_ev_decode_order_line_upsert(hc_arena *a, const char *json, size_t len, hc_ev_order_line_upsert_t **out);

/* ---- order_payment.delete ---- */
typedef struct {
	const char *order_id;
	const char *transaction_id;
} hc_ev_order_payment_delete_t;

bool hc_ev_encode_order_payment_delete(hc_buf *out, const hc_ev_order_payment_delete_t *ev);
bool hc_ev_decode_order_payment_delete(hc_arena *a, const char *json, size_t len, hc_ev_order_payment_delete_t **out);

/* ---- order_payment.upsert ---- */
typedef struct {
	const char *order_id;
	const char *transaction_id;
} hc_ev_order_payment_upsert_t;

bool hc_ev_encode_order_payment_upsert(hc_buf *out, const hc_ev_order_payment_upsert_t *ev);
bool hc_ev_decode_order_payment_upsert(hc_arena *a, const char *json, size_t len, hc_ev_order_payment_upsert_t **out);

/* ---- person.delete ---- */
typedef struct {
	const char *id;
} hc_ev_person_delete_t;

bool hc_ev_encode_person_delete(hc_buf *out, const hc_ev_person_delete_t *ev);
bool hc_ev_decode_person_delete(hc_arena *a, const char *json, size_t len, hc_ev_person_delete_t **out);

/* ---- person.upsert ---- */
typedef struct {
	const char *id;
	const char *born_on;
	bool has_born_on;
	bool null_born_on;
	const char *sex;
	bool has_sex;
	bool null_sex;
	long long height_cm;
	bool has_height_cm;
	bool null_height_cm;
	long long weight_g;
	bool has_weight_g;
	bool null_weight_g;
	long long activity_level;
	bool has_activity_level;
	bool null_activity_level;
	hc_ev_list_t *diet_tags;
	hc_ev_list_t *allergens;
	hc_ev_list_t *intolerances;
	hc_ev_list_t *dislikes;
} hc_ev_person_upsert_t;

bool hc_ev_encode_person_upsert(hc_buf *out, const hc_ev_person_upsert_t *ev);
bool hc_ev_decode_person_upsert(hc_arena *a, const char *json, size_t len, hc_ev_person_upsert_t **out);

/* ---- proposal.create ---- */
typedef struct {
	const char *id;
	const char *kind;
	const char *title;
	bool has_title;
	bool null_title;
	hc_ev_list_t *items;
	const char *note;
	bool has_note;
	bool null_note;
} hc_ev_proposal_create_t;

bool hc_ev_encode_proposal_create(hc_buf *out, const hc_ev_proposal_create_t *ev);
bool hc_ev_decode_proposal_create(hc_arena *a, const char *json, size_t len, hc_ev_proposal_create_t **out);

/* ---- proposal.decide ---- */
typedef struct {
	const char *id;
	const char *decision;
	const char *note;
	bool has_note;
	bool null_note;
} hc_ev_proposal_decide_t;

bool hc_ev_encode_proposal_decide(hc_buf *out, const hc_ev_proposal_decide_t *ev);
bool hc_ev_decode_proposal_decide(hc_arena *a, const char *json, size_t len, hc_ev_proposal_decide_t **out);

/* ---- rule.create ---- */
typedef struct {
	const char *id;
	const char *template;
	const char *frequency;
	const char *next_on;
	long long indexation_ppm;
	const char *end_on;
} hc_ev_rule_create_t;

bool hc_ev_encode_rule_create(hc_buf *out, const hc_ev_rule_create_t *ev);
bool hc_ev_decode_rule_create(hc_arena *a, const char *json, size_t len, hc_ev_rule_create_t **out);

/* ---- rule.delete ---- */
typedef struct {
	const char *id;
} hc_ev_rule_delete_t;

bool hc_ev_encode_rule_delete(hc_buf *out, const hc_ev_rule_delete_t *ev);
bool hc_ev_decode_rule_delete(hc_arena *a, const char *json, size_t len, hc_ev_rule_delete_t **out);

/* ---- rule.update ---- */
typedef struct {
	const char *id;
	const char *template;
	const char *frequency;
	const char *next_on;
	long long indexation_ppm;
	bool has_indexation_ppm;
	const char *end_on;
	bool has_end_on;
	bool null_end_on;
} hc_ev_rule_update_t;

bool hc_ev_encode_rule_update(hc_buf *out, const hc_ev_rule_update_t *ev);
bool hc_ev_decode_rule_update(hc_arena *a, const char *json, size_t len, hc_ev_rule_update_t **out);

/* ---- scenario.delete ---- */
typedef struct {
	const char *id;
} hc_ev_scenario_delete_t;

bool hc_ev_encode_scenario_delete(hc_buf *out, const hc_ev_scenario_delete_t *ev);
bool hc_ev_decode_scenario_delete(hc_arena *a, const char *json, size_t len, hc_ev_scenario_delete_t **out);

/* ---- scenario.upsert ---- */
typedef struct {
	const char *id;
	const char *overrides;
} hc_ev_scenario_upsert_t;

bool hc_ev_encode_scenario_upsert(hc_buf *out, const hc_ev_scenario_upsert_t *ev);
bool hc_ev_decode_scenario_upsert(hc_arena *a, const char *json, size_t len, hc_ev_scenario_upsert_t **out);

/* ---- setting.delete ---- */
typedef struct {
	const char *key;
} hc_ev_setting_delete_t;

bool hc_ev_encode_setting_delete(hc_buf *out, const hc_ev_setting_delete_t *ev);
bool hc_ev_decode_setting_delete(hc_arena *a, const char *json, size_t len, hc_ev_setting_delete_t **out);

/* ---- setting.upsert ---- */
typedef struct {
	const char *key;
	const char *value;
} hc_ev_setting_upsert_t;

bool hc_ev_encode_setting_upsert(hc_buf *out, const hc_ev_setting_upsert_t *ev);
bool hc_ev_decode_setting_upsert(hc_arena *a, const char *json, size_t len, hc_ev_setting_upsert_t **out);

/* ---- split.delete ---- */
typedef struct {
	const char *id;
} hc_ev_split_delete_t;

bool hc_ev_encode_split_delete(hc_buf *out, const hc_ev_split_delete_t *ev);
bool hc_ev_decode_split_delete(hc_arena *a, const char *json, size_t len, hc_ev_split_delete_t **out);

/* ---- split.upsert ---- */
typedef struct {
	const char *id;
	const char *transaction_id;
	const char *account_id;
	long long amount_minor;
	const char *person_id;
	bool has_person_id;
	bool null_person_id;
	const char *kind_id;
	bool has_kind_id;
	bool null_kind_id;
	const char *location_id;
	bool has_location_id;
	bool null_location_id;
} hc_ev_split_upsert_t;

bool hc_ev_encode_split_upsert(hc_buf *out, const hc_ev_split_upsert_t *ev);
bool hc_ev_decode_split_upsert(hc_arena *a, const char *json, size_t len, hc_ev_split_upsert_t **out);

/* ---- stock.count ---- */
typedef struct {
	const char *kind;
	const char *lot;
	const char *loc;
	long long qty;
	const char *counted_on;
} hc_ev_stock_count_t;

bool hc_ev_encode_stock_count(hc_buf *out, const hc_ev_stock_count_t *ev);
bool hc_ev_decode_stock_count(hc_arena *a, const char *json, size_t len, hc_ev_stock_count_t **out);

/* ---- stock.in ---- */
typedef struct {
	const char *kind;
	const char *lot;
	const char *loc;
	long long qty;
	const char *reason;
	const char *ref;
} hc_ev_stock_in_t;

bool hc_ev_encode_stock_in(hc_buf *out, const hc_ev_stock_in_t *ev);
bool hc_ev_decode_stock_in(hc_arena *a, const char *json, size_t len, hc_ev_stock_in_t **out);

/* ---- stock.move ---- */
typedef struct {
	const char *kind;
	const char *lot;
	const char *from;
	const char *to;
	long long qty;
} hc_ev_stock_move_t;

bool hc_ev_encode_stock_move(hc_buf *out, const hc_ev_stock_move_t *ev);
bool hc_ev_decode_stock_move(hc_arena *a, const char *json, size_t len, hc_ev_stock_move_t **out);

/* ---- stock.out ---- */
typedef struct {
	const char *kind;
	const char *lot;
	const char *loc;
	long long qty;
	const char *reason;
	const char *ref;
} hc_ev_stock_out_t;

bool hc_ev_encode_stock_out(hc_buf *out, const hc_ev_stock_out_t *ev);
bool hc_ev_decode_stock_out(hc_arena *a, const char *json, size_t len, hc_ev_stock_out_t **out);

/* ---- stock.transform ---- */
typedef struct {
	const char *kind;
	const char *lot;
	const char *loc;
	long long qty;
} hc_ev_stock_transform_inputs_item_t;

typedef struct {
	const char *kind;
	const char *loc;
	long long qty;
	const char *lot;
} hc_ev_stock_transform_outputs_item_t;

typedef struct {
	hc_ev_list_t *inputs;
	hc_ev_list_t *outputs;
} hc_ev_stock_transform_t;

bool hc_ev_encode_stock_transform(hc_buf *out, const hc_ev_stock_transform_t *ev);
bool hc_ev_decode_stock_transform(hc_arena *a, const char *json, size_t len, hc_ev_stock_transform_t **out);

/* ---- supplier.delete ---- */
typedef struct {
	const char *id;
} hc_ev_supplier_delete_t;

bool hc_ev_encode_supplier_delete(hc_buf *out, const hc_ev_supplier_delete_t *ev);
bool hc_ev_decode_supplier_delete(hc_arena *a, const char *json, size_t len, hc_ev_supplier_delete_t **out);

/* ---- supplier.upsert ---- */
typedef struct {
	const char *id;
} hc_ev_supplier_upsert_t;

bool hc_ev_encode_supplier_upsert(hc_buf *out, const hc_ev_supplier_upsert_t *ev);
bool hc_ev_decode_supplier_upsert(hc_arena *a, const char *json, size_t len, hc_ev_supplier_upsert_t **out);

/* ---- transfer.post ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *from_account;
	long long from_amount_minor;
	const char *to_account;
	long long to_amount_minor;
	const char *fx_rate_id;
	const char *note;
	bool has_note;
	bool null_note;
} hc_ev_transfer_post_t;

bool hc_ev_encode_transfer_post(hc_buf *out, const hc_ev_transfer_post_t *ev);
bool hc_ev_decode_transfer_post(hc_arena *a, const char *json, size_t len, hc_ev_transfer_post_t **out);

/* ---- translation.delete ---- */
typedef struct {
	const char *entity;
	const char *entity_id;
	const char *field;
	const char *lang;
} hc_ev_translation_delete_t;

bool hc_ev_encode_translation_delete(hc_buf *out, const hc_ev_translation_delete_t *ev);
bool hc_ev_decode_translation_delete(hc_arena *a, const char *json, size_t len, hc_ev_translation_delete_t **out);

/* ---- translation.upsert ---- */
typedef struct {
	const char *entity;
	const char *entity_id;
	const char *field;
	const char *lang;
	const char *text;
} hc_ev_translation_upsert_t;

bool hc_ev_encode_translation_upsert(hc_buf *out, const hc_ev_translation_upsert_t *ev);
bool hc_ev_decode_translation_upsert(hc_arena *a, const char *json, size_t len, hc_ev_translation_upsert_t **out);

/* ---- txn.post ---- */
typedef struct {
	const char *id;
	const char *on;
	const char *currency;
	const char *payee;
	bool has_payee;
	bool null_payee;
	const char *origin;
	bool has_origin;
	bool null_origin;
	const char *transfer_id;
	const char *fx_rate_id;
} hc_ev_txn_post_t;

bool hc_ev_encode_txn_post(hc_buf *out, const hc_ev_txn_post_t *ev);
bool hc_ev_decode_txn_post(hc_arena *a, const char *json, size_t len, hc_ev_txn_post_t **out);

/* ---- unit.move ---- */
typedef struct {
	const char *unit;
	const char *to;
	const char *holder;
	const char *status;
} hc_ev_unit_move_t;

bool hc_ev_encode_unit_move(hc_buf *out, const hc_ev_unit_move_t *ev);
bool hc_ev_decode_unit_move(hc_arena *a, const char *json, size_t len, hc_ev_unit_move_t **out);

/* ---- wish.update ---- */
typedef struct {
	const char *id;
	const char *kind_id;
	long long qty;
	const char *status;
	const char *needed_by;
	bool has_needed_by;
	bool null_needed_by;
	const char *source;
	const char *order_line_id;
	bool has_order_line_id;
	bool null_order_line_id;
} hc_ev_wish_update_t;

bool hc_ev_encode_wish_update(hc_buf *out, const hc_ev_wish_update_t *ev);
bool hc_ev_decode_wish_update(hc_arena *a, const char *json, size_t len, hc_ev_wish_update_t **out);

/* The dispatch: one codec per event type, by (type, version). */
const hc_codec_t *hc_ev_find(const char *type, int version);

extern const hc_codec_t *const hc_ev_codecs[];
#define HC_EV_CODEC_COUNT 72

#endif /* HC_EVENTS_H */

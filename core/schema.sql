-- housecraft — the physical schema (D49, 13 §5).
--
-- This file is the single source of the phase-1 tables: core, inventory,
-- procurement, money (01 §4). The hub-only tables (access_token, job) and the
-- parked areas (food, utilities) and parked records (import_batch, import_row,
-- receipt_draft — D42, D44) are not here yet; they arrive with their phases.
--
-- The generator core/tools/defgen parses this dialect strictly and derives the
-- physical diagrams in docs/design/db/. Rules of the dialect:
--
--   * statements: CREATE TABLE and CREATE INDEX only, each closed with ';';
--   * column type is one of TEXT, INTEGER, DATE, JSON, BOOLEAN (DATE and JSON
--     are TEXT, BOOLEAN is INTEGER, for SQLite's sake; the affinity of a JSON
--     column assumes object payloads — a bare numeric scalar would be stored
--     as a number, which parses to the same JSON value);
--   * column constraints: NOT NULL, PRIMARY KEY, REFERENCES table(column);
--   * table constraints: PRIMARY KEY (columns), FOREIGN KEY (columns)
--     REFERENCES table(column);
--   * a '-- hc: area <name> <file-basename>' line opens an area for the
--     diagram and names the diagram file it is written to; a
--     '-- hc: areatitle <text>' line sets the diagram's title; a
--     '-- hc: note <text>' line appends a line to the area's legend; a
--     '-- hc: tnote <table> <text>' line appends a line to a table's note; a
--     '-- hc: rel table.column "label"' line labels a foreign-key edge;
--   * anything else is a generator error, on purpose (one definition).
--
-- Nullability: PK and event-envelope columns are NOT NULL (02 §10.1), and so
-- are the fields the domain model states as intrinsic (02 §8.3, 02 §5.1);
-- everything else stays nullable as the first-cut diagrams had it.
--
-- Soft delete (02 §1, 02 §11): a record table ends in deleted_at, the stamp
-- of its *.delete event; a later upsert clears it, and the row is never
-- removed. The link and key-value tables (setting, kind_part, kind_tag,
-- translation) have no such column: a row of theirs exists while its latest
-- event is an upsert.
--
-- FKs are declared as the diagram's edges and as a check; the store does not
-- enforce them (core/README.md): an empty key column means "none", which is
-- no parent row, and events arrive in any order, a reference before what it
-- refers to.

-- hc: area core 01-core
-- hc: areatitle Core: settings, people, devices, event log, shared services
-- hc: rel app_user.person_id "is"
-- hc: rel device.user_id "owns"
-- hc: rel event.dev "authored by"
-- hc: rel blob.thumb_sha256 "thumbnail"
-- hc: rel proposal.author_device_id "authored by"
-- hc: rel proposal.decided_by "approved or rejected by"
-- hc: note Most tables are projections folded from the event log; <b>event</b>,
-- hc: note <b>blob</b>, <b>projection_cache</b> and the <b>snapshot_*</b>
-- hc: note bookkeeping are the explicit non-event tables (db README; 13 §2).
-- hc: note <b>translation</b> holds all display text of all records (09 §5).
-- hc: note A tool's edits wait in <b>proposal</b> until a user approves them
-- hc: note (08 §3, D24).

CREATE TABLE setting (
  key TEXT PRIMARY KEY,
  value JSON
);

CREATE TABLE person (
  id TEXT PRIMARY KEY,
  born_on DATE,
  sex TEXT,
  height_cm INTEGER,
  weight_g INTEGER,
  activity_level INTEGER,
  diet_tags JSON,
  allergens JSON,
  intolerances JSON,
  dislikes JSON,
  deleted_at TEXT
);

CREATE TABLE app_user (
  id TEXT PRIMARY KEY,
  person_id TEXT REFERENCES person(id),
  role TEXT NOT NULL,
  locales JSON,
  preferred_currency TEXT,
  time_zone TEXT,
  deleted_at TEXT
);

CREATE TABLE device (
  id TEXT PRIMARY KEY,
  -- user_id is nullable for module devices (02 §8.3 user_id?).
  user_id TEXT REFERENCES app_user(id),
  name TEXT,
  kind TEXT NOT NULL,
  public_key TEXT NOT NULL,
  last_seq INTEGER,
  revoked_at TEXT,
  deleted_at TEXT
);

CREATE TABLE event (
  -- dev references the authoring device (the envelope of 02 §10.1).
  dev TEXT NOT NULL REFERENCES device(id),
  seq INTEGER NOT NULL,
  hlc TEXT NOT NULL,
  grp TEXT,
  type TEXT NOT NULL,
  version INTEGER NOT NULL,
  payload JSON NOT NULL,
  sig TEXT NOT NULL,
  approved_by TEXT REFERENCES app_user(id),
  PRIMARY KEY (dev, seq)
);

CREATE INDEX idx_event_hlc ON event (hlc, dev, seq);
CREATE INDEX idx_event_grp ON event (grp);

CREATE TABLE translation (
  entity TEXT NOT NULL,
  entity_id TEXT NOT NULL,
  field TEXT NOT NULL,
  lang TEXT NOT NULL,
  text TEXT NOT NULL,
  PRIMARY KEY (entity, entity_id, field, lang)
);

CREATE TABLE blob (
  sha256 TEXT PRIMARY KEY,
  media_type TEXT,
  size_bytes INTEGER,
  thumb_sha256 TEXT REFERENCES blob(sha256)
);

CREATE TABLE note (
  id TEXT PRIMARY KEY,
  entity TEXT,
  entity_id TEXT,
  text TEXT NOT NULL,
  deleted_at TEXT
);

CREATE INDEX idx_note_entity ON note (entity, entity_id);

CREATE TABLE extension_record (
  id TEXT PRIMARY KEY,
  module TEXT,
  type TEXT,
  payload JSON,
  deleted_at TEXT
);

CREATE TABLE proposal (
  id TEXT PRIMARY KEY,
  author_device_id TEXT NOT NULL REFERENCES device(id),
  kind TEXT NOT NULL,
  title TEXT,
  status TEXT NOT NULL,
  items JSON NOT NULL,
  decided_by TEXT REFERENCES app_user(id),
  decided_at TEXT,
  note TEXT
);

-- A conflict a user must decide (D54): recorded locally when the core
-- detects one, or projected from a conflict.resolve event; the resolution
-- is itself an event, so every phone reaches the same state, while the
-- open conflict lives in the local inbox of the phone that saw it.
CREATE TABLE conflict (
  id TEXT PRIMARY KEY,
  kind TEXT NOT NULL,
  detail JSON NOT NULL,
  state TEXT NOT NULL,
  choice TEXT,
  note TEXT,
  created_hlc TEXT,
  resolved_hlc TEXT
);

CREATE INDEX idx_conflict_state ON conflict (state);

-- hc: area inventory 02-inventory
-- hc: areatitle Inventory: catalog, space, lots, units, stock levels
-- hc: rel category.parent_id "parent of"
-- hc: rel kind.category_id "classifies"
-- hc: rel kind.base_unit "base unit"
-- hc: rel kind_part.kind_id "consumes or fits"
-- hc: rel kind_redirect.old_id "merged from"
-- hc: rel kind_redirect.kind_id "survivor"
-- hc: rel location.parent_id "contains"
-- hc: rel unit.parent_unit_id "installed in"
-- hc: rel unit.home_location_id "home"
-- hc: rel unit.current_location_id "current"
-- hc: note Quantities are integer base units; fractions are integers scaled by
-- hc: note a million (db README; 02 §1).

CREATE TABLE category (
  id TEXT PRIMARY KEY,
  parent_id TEXT REFERENCES category(id),
  spec_schema JSON,
  position INTEGER,
  deleted_at TEXT
);

-- hc: tnote measure_unit Only exact integer factors are allowed (02 §2).

CREATE TABLE measure_unit (
  code TEXT PRIMARY KEY,
  dimension TEXT NOT NULL,
  factor INTEGER NOT NULL,
  deleted_at TEXT
);

CREATE TABLE kind (
  id TEXT PRIMARY KEY,
  category_id TEXT REFERENCES category(id),
  base_unit TEXT NOT NULL REFERENCES measure_unit(code),
  tracking TEXT NOT NULL,
  specs JSON,
  pack_size INTEGER,
  pack_unit TEXT,
  shelf_life_unopened_days INTEGER,
  shelf_life_opened_days INTEGER,
  storage_class TEXT,
  reorder JSON,
  deleted_at TEXT
);

CREATE INDEX idx_kind_category ON kind (category_id);

CREATE TABLE kind_alias (
  id TEXT PRIMARY KEY,
  kind_id TEXT NOT NULL REFERENCES kind(id),
  scheme TEXT NOT NULL,
  value TEXT NOT NULL,
  deleted_at TEXT
);

-- A merged kind redirects to the survivor (02 §3.1): the old id stays in
-- the history, the views resolve it here; merging B into C later updates
-- the redirects that pointed at B.
CREATE TABLE kind_redirect (
  old_id TEXT PRIMARY KEY REFERENCES kind(id),
  kind_id TEXT NOT NULL REFERENCES kind(id)
);

CREATE INDEX idx_kind_alias_value ON kind_alias (scheme, value);
CREATE INDEX idx_kind_alias_kind ON kind_alias (kind_id);

CREATE TABLE kind_tag (
  kind_id TEXT NOT NULL,
  tagset TEXT NOT NULL,
  tag TEXT NOT NULL,
  PRIMARY KEY (kind_id, tagset, tag),
  FOREIGN KEY (kind_id) REFERENCES kind(id)
);

CREATE TABLE kind_part (
  kind_id TEXT NOT NULL,
  part_kind_id TEXT NOT NULL,
  role TEXT NOT NULL,
  PRIMARY KEY (kind_id, part_kind_id),
  FOREIGN KEY (kind_id) REFERENCES kind(id),
  FOREIGN KEY (part_kind_id) REFERENCES kind(id)
);

CREATE TABLE location (
  id TEXT PRIMARY KEY,
  parent_id TEXT REFERENCES location(id),
  code TEXT NOT NULL,
  type TEXT NOT NULL,
  environment TEXT,
  is_inbox BOOLEAN NOT NULL,
  position INTEGER,
  deleted_at TEXT
);

-- The code is unique and never reused (02 §5.1, I5).
CREATE UNIQUE INDEX idx_location_code ON location (code);

CREATE TABLE lot (
  id TEXT PRIMARY KEY,
  kind_id TEXT NOT NULL REFERENCES kind(id),
  qty_initial INTEGER NOT NULL,
  produced_on DATE,
  expires_on DATE,
  opened_on DATE,
  batch_code TEXT,
  unit_cost_minor INTEGER,
  currency TEXT,
  deleted_at TEXT
);

CREATE INDEX idx_lot_kind ON lot (kind_id);

CREATE TABLE unit (
  id TEXT PRIMARY KEY,
  kind_id TEXT NOT NULL REFERENCES kind(id),
  serial TEXT,
  status TEXT NOT NULL,
  is_equipment BOOLEAN NOT NULL,
  acquired_on DATE,
  price_minor INTEGER,
  currency TEXT,
  warranty_until DATE,
  home_location_id TEXT REFERENCES location(id),
  current_location_id TEXT REFERENCES location(id),
  holder_person_id TEXT REFERENCES person(id),
  parent_unit_id TEXT REFERENCES unit(id),
  expected_life_months INTEGER,
  deleted_at TEXT
);

CREATE INDEX idx_unit_kind ON unit (kind_id);

-- hc: tnote stock_level One row per (kind, lot, location); lot_id is an empty
-- hc: tnote stock_level string for kinds tracked in bulk, because NULL does
-- hc: tnote stock_level not behave in unique keys (db README).

CREATE TABLE stock_level (
  kind_id TEXT NOT NULL,
  lot_id TEXT NOT NULL,
  location_id TEXT NOT NULL,
  qty INTEGER NOT NULL,
  last_count_hlc TEXT,
  PRIMARY KEY (kind_id, lot_id, location_id),
  FOREIGN KEY (kind_id) REFERENCES kind(id),
  FOREIGN KEY (lot_id) REFERENCES lot(id),
  FOREIGN KEY (location_id) REFERENCES location(id)
);

CREATE INDEX idx_stock_level_location ON stock_level (location_id);

-- hc: area procurement 03-procurement
-- hc: areatitle Procurement: wish list, orders, payments, deliveries
-- hc: rel wish_item.order_line_id "ordered as"
-- hc: rel delivery_line.lot_id "creates"
-- hc: rel delivery_line.unit_id "creates"
-- hc: note An over-the-counter purchase is one <b>purchase_order</b> with one
-- hc: note <b>delivery</b> written in the same group of events (02 §7.2).
-- hc: note A late-delivery order is paid weeks before its <b>delivery</b> exists.
-- hc: note A delivery without an order is allowed: its lines carry
-- hc: note <b>kind_id</b> and no <b>order_line_id</b>.
-- hc: note The import and receipt records are parked (D42, D44); when they
-- hc: note return, purchase_order.import_batch_id and order_line.import_row_id
-- hc: note gain their REFERENCES clauses.

CREATE TABLE supplier (
  id TEXT PRIMARY KEY,
  deleted_at TEXT
);

CREATE TABLE wish_item (
  id TEXT PRIMARY KEY,
  kind_id TEXT NOT NULL REFERENCES kind(id),
  qty INTEGER NOT NULL,
  status TEXT NOT NULL,
  needed_by DATE,
  source TEXT,
  order_line_id TEXT REFERENCES order_line(id)
);

CREATE TABLE purchase_order (
  id TEXT PRIMARY KEY,
  "on" DATE NOT NULL,
  supplier_id TEXT REFERENCES supplier(id),
  status TEXT NOT NULL,
  currency TEXT NOT NULL,
  origin TEXT,
  import_batch_id TEXT
);

CREATE TABLE order_line (
  id TEXT PRIMARY KEY,
  order_id TEXT NOT NULL REFERENCES purchase_order(id),
  kind_id TEXT NOT NULL REFERENCES kind(id),
  qty INTEGER NOT NULL,
  unit_price_minor INTEGER NOT NULL,
  currency TEXT NOT NULL,
  expense_account_id TEXT REFERENCES account(id),
  -- Nothing received yet is no value: order_line.upsert may say null.
  received_qty INTEGER,
  import_row_id TEXT,
  deleted_at TEXT
);

CREATE INDEX idx_order_line_order ON order_line (order_id);

CREATE TABLE order_payment (
  order_id TEXT NOT NULL,
  transaction_id TEXT NOT NULL,
  PRIMARY KEY (order_id, transaction_id),
  FOREIGN KEY (order_id) REFERENCES purchase_order(id),
  FOREIGN KEY (transaction_id) REFERENCES "transaction"(id)
);

CREATE TABLE delivery (
  id TEXT PRIMARY KEY,
  "on" DATE NOT NULL,
  order_id TEXT REFERENCES purchase_order(id),
  inbox_location_id TEXT NOT NULL REFERENCES location(id)
);

CREATE TABLE delivery_line (
  id TEXT PRIMARY KEY,
  delivery_id TEXT NOT NULL REFERENCES delivery(id),
  order_line_id TEXT REFERENCES order_line(id),
  kind_id TEXT NOT NULL REFERENCES kind(id),
  qty INTEGER NOT NULL,
  lot_id TEXT REFERENCES lot(id),
  unit_id TEXT REFERENCES unit(id),
  deleted_at TEXT
);

CREATE INDEX idx_delivery_line_delivery ON delivery_line (delivery_id);

-- hc: area money 04-money
-- hc: areatitle Money: accounts, transactions, rules, rates, assumptions, scenarios
-- hc: rel fx_rate.base_currency "base"
-- hc: rel fx_rate.quote_currency "quote"
-- hc: rel account.parent_id "parent of"
-- hc: rel transaction.reversed_by "reversal"
-- hc: rel transaction.transfer_id "linked transactions"
-- hc: rel transaction.fx_rate_id "rate used"
-- hc: rel transfer.from_account_id "from"
-- hc: rel transfer.to_account_id "to"
-- hc: rel transfer.fx_rate_id "transfer rate"
-- hc: note Accounts are per currency; balances may go negative and are settled
-- hc: note by transfers (04 §2.2). The splits of a transaction sum to zero,
-- hc: note in one currency (I1).
-- hc: note A cross-currency transfer links two transactions through
-- hc: note <b>transfer</b> at the rate of the transfer date (04 §2.2).
-- hc: note <b>projection_cache</b> is local to each device and is never synced.

CREATE TABLE currency (
  code TEXT PRIMARY KEY,
  exponent INTEGER NOT NULL,
  deleted_at TEXT
);

CREATE TABLE account (
  id TEXT PRIMARY KEY,
  parent_id TEXT REFERENCES account(id),
  type TEXT NOT NULL,
  currency TEXT NOT NULL REFERENCES currency(code),
  closed_on DATE,
  deleted_at TEXT
);

CREATE INDEX idx_account_parent ON account (parent_id);

CREATE TABLE fx_rate (
  id TEXT PRIMARY KEY,
  "on" DATE NOT NULL,
  base_currency TEXT NOT NULL REFERENCES currency(code),
  quote_currency TEXT NOT NULL REFERENCES currency(code),
  rate_micro INTEGER NOT NULL,
  source TEXT NOT NULL,
  note TEXT,
  deleted_at TEXT
);

CREATE TABLE "transaction" (
  id TEXT PRIMARY KEY,
  "on" DATE NOT NULL,
  currency TEXT NOT NULL REFERENCES currency(code),
  payee TEXT,
  origin TEXT,
  reversed_by TEXT REFERENCES "transaction"(id),
  transfer_id TEXT REFERENCES transfer(id),
  fx_rate_id TEXT REFERENCES fx_rate(id)
);

CREATE TABLE transfer (
  id TEXT PRIMARY KEY,
  "on" DATE NOT NULL,
  from_account_id TEXT NOT NULL REFERENCES account(id),
  from_amount_minor INTEGER NOT NULL,
  to_account_id TEXT NOT NULL REFERENCES account(id),
  to_amount_minor INTEGER NOT NULL,
  fx_rate_id TEXT REFERENCES fx_rate(id),
  note TEXT
);

CREATE INDEX idx_transfer_from ON transfer (from_account_id);
CREATE INDEX idx_transfer_to ON transfer (to_account_id);

CREATE TABLE split (
  id TEXT PRIMARY KEY,
  transaction_id TEXT NOT NULL REFERENCES "transaction"(id),
  account_id TEXT NOT NULL REFERENCES account(id),
  amount_minor INTEGER NOT NULL,
  person_id TEXT REFERENCES person(id),
  kind_id TEXT REFERENCES kind(id),
  location_id TEXT REFERENCES location(id),
  deleted_at TEXT
);

CREATE INDEX idx_split_transaction ON split (transaction_id);
CREATE INDEX idx_split_account ON split (account_id);

CREATE TABLE recurring_rule (
  id TEXT PRIMARY KEY,
  template JSON NOT NULL,
  frequency TEXT NOT NULL,
  next_on DATE NOT NULL,
  indexation_ppm INTEGER NOT NULL,
  end_on DATE,
  deleted_at TEXT
);

CREATE TABLE assumption (
  id TEXT PRIMARY KEY,
  key TEXT NOT NULL,
  value_low_micro INTEGER NOT NULL,
  value_high_micro INTEGER NOT NULL,
  unit TEXT NOT NULL,
  valid_from DATE,
  valid_to DATE,
  source TEXT NOT NULL,
  confidence TEXT NOT NULL,
  deleted_at TEXT
);

CREATE TABLE scenario (
  id TEXT PRIMARY KEY,
  overrides JSON NOT NULL,
  deleted_at TEXT
);

-- Snapshot bookkeeping, local to a phone and never synced (13 §4, 10 §6):
-- the vector clock of the pruned prefix (a snapshot's boundary), the stock
-- levels the boundary starts from, and the newest HLC it folded.
CREATE TABLE snapshot_boundary (
  dev TEXT PRIMARY KEY,
  seq INTEGER NOT NULL
);

CREATE TABLE snapshot_stock (
  kind_id TEXT NOT NULL,
  lot_id TEXT NOT NULL,
  location_id TEXT NOT NULL,
  qty INTEGER NOT NULL,
  last_count_hlc TEXT,
  last_count_dev TEXT,
  last_count_seq INTEGER,
  PRIMARY KEY (kind_id, lot_id, location_id)
);

CREATE TABLE snapshot_meta (
  key TEXT PRIMARY KEY,
  value TEXT
);

CREATE TABLE projection_cache (
  key TEXT PRIMARY KEY,
  computed_at TEXT NOT NULL,
  baseline_hlc TEXT NOT NULL,
  payload JSON NOT NULL
);

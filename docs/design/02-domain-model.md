# Domain model

Status: draft v2 (2026-12-16). The vocabulary here is normative for the other design
documents. The relational form is in `db/` (PlantUML, information-engineering
notation). Related decisions: D2 (event log), D7 (double-entry), D12 (currencies),
D13 (orders), D15 (external API).

## 1. Conventions

- **Identity.** Every record has an immutable id: a UUID (version 7, time-ordered)
  generated on the device that created it, so records made offline never collide.
- **Time.** Ordering uses hybrid logical clocks (06 §5.2). Business dates (`on`,
  `expires_on`) are calendar dates in the installation's time zone. A backdated entry
  (yesterday's generator run, typed today) keeps its business date; its position in
  the log is the moment it was recorded. A clock more than 30 minutes ahead of local
  time is refused and warned about; future-stamped events of this device can be
  repaired after the clock is corrected (D62, 06 §5.2).
- **Quantities.** `{amount, unit}`. An amount is an integer count of the base unit
  (gram, millilitre, piece). Kilograms and litres are display formats, never storage.
- **Money.** `{amount_minor, currency}` with an ISO 4217 code, in the currency the
  money moved in. A different currency is never an amount in disguise: conversion
  goes through an exchange rate for the day of the transaction (04 §2.4).
- **Text.** Display text lives in `translation` rows
  `{entity, entity_id, field, lang, text}`. A record has no name column of its own
  (09 §5).
- **Settings.** Installation-wide key–value records (`setting`) and per-user
  overrides (§8.4).
- **Soft delete.** Records are never removed; `deleted_at` is set by an event.
- **Projections.** Every record in §3–§9 is a projection built by folding the event
  log (§10). Editing means appending an event.
- **Household.** One installation is one household. There is no tenant column.

## 2. Units

| Dimension | Base unit | Display units (exact factor) |
| --- | --- | --- |
| mass | g | kg (1000), t (1 000 000) |
| volume | ml | l (1000) |
| piece | pc | pack (per-kind `pack.size`) |
| length | mm | cm (10), m (1000) |
| area | m² | — |
| time | min | h (60), d (1440) |
| energy | Wh | kWh (1000) |
| power | W | kW (1000) |
| money | minor unit | major unit (10^exponent of the currency) |

Units are data (`measure_unit`: code, dimension, factor) with localized symbols.
Only exact integer factors are allowed. Non-metric units are notes on a kind, not
convertible units. Currency codes and their ISO 4217 minor-unit exponents are data
(`currency`: code, exponent); a currency is not assumed to have two decimals.

## 3. Catalog

### 3.1 Kind — what a thing is

One record per product type, model or stuff. Examples: "wheat flour, premium",
"self-tapping screw 4.2×51, TX20, black, hardened", "pruning shears, bypass, 8 mm",
"petrol", "washing-machine belt for model X".

| Field | Meaning |
| --- | --- |
| `name` | Translation rows |
| `category_id` | Node of the category tree (3.2) |
| `base_unit` | Base unit from §2 |
| `tracking` | `bulk`: quantity only (screws, nails). `lot`: batches with dates (food, fuel, chemicals, batteries). `unit`: individual items with identity (tools, appliances, instruments). `lot+unit`: both |
| `specs` | Attribute values defined by the category's schema |
| `aliases[]` | Barcodes (GTIN/EAN), manufacturer and OEM part numbers, spellings in other scripts, own codes |
| `tags[]` | Tag sets: allergen, antinutrient, flavour, diet, general |
| `pack` | Default purchase unit: `{size, unit}`, e.g. 200 pc or 2 kg |
| `shelf_life` | `{unopened_days, opened_days}`; drives lot expiry |
| `storage_class` | `ambient`, `cool`, `freezer`, `cellar` |
| `reorder` | `{lead_days_p50, lead_days_p90, safety_days, target_days}` (§7.4) |
| `food` | Optional nutrition facts (03 §2) |
| `consumes[]`, `parts[]` | For equipment kinds: consumable kinds and fitting spare-part kinds |

Rule of thumb: count it as a lot when *when it expires* matters; as a unit when
*which one* matters; otherwise in bulk.

**Duplicates are normal.** At a thousand quick entries a week the same product gets
typed twice and becomes two kinds. Suggestions rank existing kinds while the user
types, and `kind.merge` folds duplicates afterwards: one kind survives, it inherits
the merged kinds' aliases, and the old ids become redirects in the projection so
events and history are never rewritten. Both belong to the core (10 §5).

### 3.2 Category

A tree node with a `spec_schema`: an ordered list of typed attributes (number with
unit, enum, text). Example for `fasteners > screws > self-tapping`: `diameter_mm`,
`length_mm`, `drive` (TX, PZ, PH, hex), `head` (countersunk, pan, hex washer),
`material`, `coating`. The schema gives search filters and the "what varieties do we
have" report: group kinds by `specs` and sum stock per location.

## 4. Physical things

### 4.1 Lot — a batch of a consumable

| Field | Meaning |
| --- | --- |
| `kind_id` | The kind |
| `qty_initial` | Amount at creation, base unit |
| `produced_on`, `expires_on` | Dates; `expires_on` defaults to `produced_on + shelf_life.unopened_days` |
| `opened_on` | When set, effective expiry is `min(expires_on, opened_on + shelf_life.opened_days)` |
| `batch_code`, `unit_cost_minor` | As printed on the package; cost per base unit in its currency |

Remaining quantity is always derived (§6.2), never edited directly. Opening applies
to the whole lot; portions opened at different times are created as separate lots
(one delivery line may create a lot per package, or a transform may split one, its
outputs naming lot ids created by `lot.upsert`). A lot made by a delivery line is
soft-deleted when that line is tombstoned or moved to another lot, and revived by a
later creator; an explicit `lot.upsert`/`lot.delete` follows the same soft-delete
rule (D63, D64).

### 4.2 Unit — one durable item

| Field | Meaning |
| --- | --- |
| `kind_id` | The kind |
| `serial` | If it has one |
| `status` | `unsorted`, `ok`, `needs-service`, `broken`, `lent`, `lost`, `retired` |
| `acquired_on`, `price_minor`, `warranty_until` | Origin and value |
| `home_location_id` | Where it belongs when not in use |
| `parent_unit_id` | Installed in another unit (a belt inside a washing machine) |
| `expected_life_months` | For replacement projections (04 §4.2) |

Derived: `current_location_id` and `holder_person_id`, taken from the latest
`unit.move` event. `unsorted` is the state of an item that came in through an import
and has not been placed or written off yet (07 §7). A unit made by a delivery line
is soft-deleted when that line is tombstoned or moved to another unit, and revived
by a later line (D64).

### 4.3 Equipment

A role of a unit, switched on by `is_equipment`: machines, vehicles and appliances
that need maintenance or have meters (generator, boat engine, pumps, boiler, UPS,
washing machine). Equipment carries maintenance plans; consumables and spare parts link to
it through its kind (3.1) and through `parent_unit_id` on installed parts.

## 5. Space

### 5.1 Location

| Field | Meaning |
| --- | --- |
| `code` | Short human code, unique and permanent, e.g. `WS-A-03-12` |
| `name` | Translation rows: "Workshop, rack A, shelf 3, box 12" |
| `type` | `site`, `building`, `room`, `furniture`, `container`, `vehicle`, `equipment` |
| `parent_id` | Tree structure, at most 12 levels deep |
| `environment` | `heated`, `ambient`, `cold`, `freezer`, `outdoor`, or empty to inherit the enclosing place's environment |
| `is_inbox` | Marks the building's arrival inbox (§6.3) |

Rules:

- The code is printed on a label once and never changes; renaming changes only the
  name.
- The code is mandatory and always contains at least one digit: uppercase Latin
  letters and digits with hyphens or dots as separators, 3–16 characters, unique and
  never reused. Digits remove the ambiguity of hand-written and typed codes.
  Example: `W1-A-03-12`, building W1, zone A, shelf 3, box 12.
- Containers are locations. Moving a container (`location.move`, which re-parents a
  subtree) moves everything recorded inside it; stock and units stay recorded at
  the same place ids, and the whole subtree follows. The tree is acyclic and may
  nest at most 12 levels; a move that would create a cycle or exceed the depth is
  refused.
- Environment belongs to the encompassing places: a site, building, room or vehicle
  may set it (or inherit from its parent). Furniture, equipment and ordinary
  containers never set it themselves; they inherit the nearest ancestor's
  environment. A special container — a fridge or freezer — is a `container` that
  may set `cold` or `freezer` explicitly, so its contents see a different
  environment from the room holding it.
- Every building has an **inbox** marked `is_inbox`: the place where newly bought or
  found things land before they are put away.

### 5.2 Labels

Labels (human-readable code, full path, QR code with the id) are rendered as SVG or
PDF for printing on the hub when there is one, on the phone otherwise (13 §3). Labels
make the database and the shelves agree with each other;
without them the location model decays within weeks. A label prints in one language
chosen for the installation, and its name line is optional: the code alone is enough
to file a thing. The code is set in large type (D25).

## 6. Stock

### 6.1 Stock events

| Event | Payload | Effect |
| --- | --- | --- |
| `stock.in` | kind, lot?, location, qty, reason, ref | Adds. Reasons: `purchase`, `harvest`, `production`, `return`, `found` |
| `stock.out` | kind, lot?, location, qty, reason, ref | Removes. Reasons: `consumed`, `used`, `given`, `sold`, `lost`, `spoiled` |
| `stock.move` | kind, lot?, from, to, qty | Moves |
| `stock.count` | kind, lot?, location, qty, counted_on | Sets the level. The truth observed on the shelf |
| `stock.transform` | inputs[], outputs[] (`lot?` per output) | Converts: 10 kg potatoes → 7.5 kg peeled; strawberries + sugar → jam (new lot). A lot output names a lot id created by `lot.upsert` in the same group (D63) |
| `lot.open` | lot, on | Starts the opened shelf life |
| `lot.upsert` | id, kind_id, qty_initial, produced_on?, expires_on?, batch_code?, unit_cost_minor?, currency? | Creates or updates a lot explicitly (a transform's output lot, D63) |
| `lot.delete` | id | Tombstones an explicitly managed lot (D64) |
| `unit.move` | unit, to, holder?, status? | Places a durable item |

`ref` points at the cause: an order line, a menu item, a maintenance job, a boat
trip, an outage's generator session. Every stock change has a cause or says `manual`.

### 6.2 Derived level

```
level(kind, lot?, location) =
    (latest stock.count in log order).qty + Σ deltas recorded after it
```

Negative levels are allowed to exist and are flagged *needs count*: two phones may
each consume the last kilogram while offline. A count fixes it. The system never
blocks an operation because stock "ran out"; it reports what it observed.

### 6.3 Put-away flow

1. Goods recorded (often away from home, offline): `stock.in` or `unit.move` into
   the building's inbox.
2. Goods shelved: a move from the inbox to the labelled place, by typing or scanning
   the label code.
3. A count of one location group per week keeps drift small.

## 7. Procurement

Details, including money for orders paid before delivery and receipts from a photo,
are in 07. The records:

### 7.1 Supplier

`name` (translations), `url`, `notes`. Lead-time statistics (7.4) are derived from
orders.

### 7.2 Order and delivery

- **Order.** `{on, supplier_id, status, currency, origin}` with **order lines**
  `{kind_id, qty, unit_price_minor, currency, expense_account_id, received_qty}` and
  payments, which are ledger transactions (04 §2) linked to the order by
  `order_payment.upsert` / `order_payment.delete` record events.
- **Delivery.** What actually arrived, when, and where it was put: `{on, order_id?,
  inbox_location_id}` with **delivery lines** `{order_line_id?, kind_id, qty,
  lot_id?, unit_id?}`. A delivery without an order is allowed (a gift, home-made
  goods, a purchase without documents). Each delivery line creates the lot and/or
  unit it names; a unit-tracked quantity gets one line per unit, and a lot-tracked
  quantity may be split into one line per lot. A delivery creates the lots and units
  and posts the `stock.in` events. Deleting or reassigning a delivery line
  soft-deletes the lot/unit it created when that was their latest creator; a later
  active line or `lot.upsert` revives it (D64).
- An over-the-counter purchase is an order, its payment and its delivery written in
  one group of events. A late-delivery order is paid weeks before its delivery
  exists, and may arrive in several deliveries.

### 7.3 Shopping item — the wish list

| Field | Meaning |
| --- | --- |
| `kind_id`, `qty` | What and how much |
| `status` | `wanted` → `ordered` → `received` or `cancelled` |
| `needed_by`, `source` | Deadline; `manual`, `reorder`, `menu` |
| `order_line_id` | Set when ordered |

"Have we bought the pruning shears yet?" is answered by the shopping item's status
and, once delivered, by the unit's current location.

### 7.4 Lead time and reorder policy

- `lead_days_p50`, `lead_days_p90`: days from order to delivery, as estimates on the
  kind, corrected by observed orders.
- Suggestion rule: if `cover_days = on_hand / daily_use` is at or below
  `lead_days_p90 + safety_days`, suggest buying `daily_use × target_days − on_hand`,
  rounded up to the pack size.
- With multi-week lead times, the p90 figure and a generous `safety_days` carry the
  stockpile policy; `daily_use` comes from menu plans for food (03 §5) and from
  consumption history for everything else.

## 8. People, users, devices

### 8.1 Person

`born_on`, `sex` (used only to pick a nutrition norm row), `height_cm`, `weight_g`,
`activity_level`, `diet_tags[]`, `allergens[]`, `intolerances[]`, `dislikes[]`
(03 §4.2). Health-related fields are the most sensitive data in the system and never
leave the property unencrypted.

### 8.2 User

A person who signs in: `person_id?`, `role` (`admin`, `member`), `locales[]`
(09 §4), `preferred_currency`. Roles: `admin` changes structure (kinds, locations,
recipes, accounts, users, tokens); `member` records daily life (stock events,
orders, menus) and approves proposals (08 §3).

### 8.3 Device

One replica identity per client or module: `id`, `user_id?`, `name`, `kind`
(`client`, `module`), `public_key`, `revoked_at`. Events are authored by devices
(§10.1). Access tokens are the hub's business and are never synced: hashed at rest,
scoped, revocable.

### 8.4 Settings

Installation-wide (`setting` key → value): name, default currency, time zone, enabled
languages, default locales, label language, projection horizons, norm-source
priority, exchange-rate source, tariff structure, sensor mappings. Per user: locales,
preferred currency, time zone?, theme. Everything that differs between households is
a setting or a record, not code.

## 9. Records defined elsewhere

| Area | Records | Document |
| --- | --- | --- |
| Procurement | `import_batch`, `import_row`, `receipt_draft`, `job` | 07 |
| Food | `nutrient`, `nutrition_fact`, `recipe`, `recipe_line`, `recipe_step`, `recipe_requirement`, `yield_rule`, `norm_set`, `norm_row`, `norm_value`, `source_conflict`, `menu`, `menu_item`, `menu_item_eater` | 03 |
| Money | `account`, `transaction`, `split`, `transfer`, `currency`, `recurring_rule`, `fx_rate`, `assumption`, `scenario` | 04 |
| Utilities | `meter`, `reading`, `tariff`, `tariff_zone`, `run_session`, `outage`, `maintenance_plan`, `service_event`, `series`, `series_rollup` | 05 |
| External tools | `proposal` (edits awaiting a user's approval), `extension_record` (a module's own namespaced data) | 08 |
| Cross-cutting | `translation` (all display text), `note`, `blob` (file addressed by SHA-256) | 06 §9 |

## 10. Event log

### 10.1 Envelope

```json
{
  "dev": "7f3c…",            // author: a device id
  "seq": 4211,               // per device, strictly increasing; id = "dev:seq"
  "hlc": "0193a2b4c5d6e7f8", // hybrid logical clock: total order across devices
  "grp": "9d1e…",            // group id or null
  "t":   "stock.out",
  "v":   1,
  "p":   { "kind": "…", "lot": "…", "loc": "…", "qty": 1000,
           "reason": "consumed", "ref": "menu-item-id" },
  "sig": "base64(64-byte Ed25519 signature)"
}
```

Every event is signed by its authoring device (D60): `sig` covers the domain
`housecraft-event-v1` and the length-prefixed semantic fields `dev`, `seq`, `hlc`,
`grp`, `t`, `v`, `p` and `approved_by`. A receiver verifies it against the public
key in the device directory; a new device enrolls itself with its own signed
`device.upsert` record. Events authored by a module carry `approved_by`: the user
who accepted the proposal (08 §3). The wire keys `t`, `v`, `p` map to the `type`,
`version`, `payload` columns of the event table. Events are immutable and small.
Attachments are blobs referenced by hash.
There is one event per record change: the children of a record are events of their
own inside the same group, so an order of a thousand lines is one header event and a
thousand line events, and no event has to carry a list.

### 10.2 Groups

One user action often means several events (an order with its delivery and payment, a
move, a menu cooked). They share a `grp`. A page carries whole groups where they fit;
a group larger than one message (or the page's event capacity) travels in several
messages, and the fold applies its events as they arrive without waiting for the
whole group (12 §13.3).

### 10.3 Event types

| Area | Types |
| --- | --- |
| Records | `<entity>.upsert` (set and unset fields), `<entity>.delete` (tombstone), `kind.merge`, `conflict.resolve` (a user's decision, 13 §4) |
| Stock | `stock.in`, `stock.out`, `stock.move`, `stock.count`, `stock.transform`, `lot.open`, `lot.upsert`, `lot.delete`, `unit.move`, `location.move` |
| Procurement | `order.create`, `order.update`, `order.cancel`, `order_payment.upsert`, `order_payment.delete`, `delivery.record`, `wish.update`, `import.*`, `receipt.*` (07 §8) |
| Food | `menu.cooked` (emits its `stock.out` group) |
| Money | `txn.post` (immutable; corrections are reversing transactions), `transfer.post` (cross-currency transfer group), `rule.*` |
| Utilities | `reading.add`, `run.record`, `outage.open`, `outage.close`, `service.record` |
| External tools | `proposal.create`, `proposal.decide` |

Each type carries a schema version (`v`). Unknown types are stored and skipped, so an
old cached client cannot corrupt data produced by a newer one. Sensor samples are not
events: when the hub returns they go straight into series storage on it (05 §4, D44).

### 10.4 Retention

A phone keeps the full log until its database passes 1 GB or a tenth of the free
storage, whichever is smaller; pruning then starts, and it keeps the state tables and
the events since its latest adopted snapshot (D47, D52, 13 §4). The hub, when it
exists, keeps the full log as the archive (D30).

## 11. Merge rules

Two replicas converge by taking the union of their logs and folding in total order
`(hlc, dev, seq)`. What the rules mean for each kind of data:

| Data | Rule |
| --- | --- |
| Quantity changes | Commutative deltas in log order. A `stock.count` resets its level; deltas recorded after it apply on top |
| Descriptive fields | Last writer wins per field, by `hlc` |
| Ordered lists (recipe steps, order lines) | Items are records with their own ids; the `position` field is last-writer-wins |
| Deletes | Tombstone by `hlc`; a later upsert revives the record |
| Money | Immutable postings; mistakes get reversing entries |
| Tool edits | Never in the log until approved. The hub appends them on the module's behalf at approval time (08 §3) |

Late arrivals: a late delta behind the newest `stock.count` is stored but does not
change the level (the count observed the shelf later); a late `stock.count` newer
than the stored count supersedes it and the key is rebased from the events after it.
When the client still holds those events (retained since its snapshot), that is a
handful of events. A late count landing inside a pruned snapshot range is marked
needs-rebase; the client fetches that key's history from any peer that still holds it,
including the hub when one exists, and folds it in order. When no peer holds it, the
phone records a conflict for a user's decision (13 §4, D54). Late descriptive fields
are ordinary last-writer-wins by `hlc`. A worked case is in 06 §5.4.

## 12. Invariants

- I1. The splits of a transaction sum to zero, in one currency.
- I2. Every `stock.in` with reason `purchase` references a delivery line.
- I3. A lot's remaining quantity may not exceed `qty_initial` without a warning.
- I4. A recipe line references an existing kind or recipe, never both; its yield
  factor is in (0, 1].
- I5. The location tree is acyclic; codes are unique, never reused, and contain at
  least one digit.
- I6. A unit has exactly one current location.
- I7. `seq` is strictly increasing per device; event ids are unique.
- I8. An event authored by a module references an approval by a user.
- I9. An order line's `received_qty` never exceeds `qty` without a warning.

## 13. Worked examples

**How much wheat flour is left?** Kind "wheat flour, premium", tracking `lot`, base
unit g, shelf life 12 months. Lots: 10 kg bought in September (6 kg at
`PANTRY.S2.B3`, 4 kg at `STOREHOUSE.R1`) and 20 kg bought in November at
`CELLAR.BIN4`. On hand = Σ remaining of lots with `expires_on` in the future.
Cover = on hand ÷ (Σ planned flour per day from the current menu cycle, gross).
The report shows both figures and the expiry dates of the lots.

**Have we bought the pruning shears, and where are they?** A wish item for kind
"pruning shears, bypass" turns `ordered` when an order line references it and
`received` when the delivery creates a unit and places it in the building's inbox.
A later `unit.move` takes it to `WORKSHOP.TW.H5`, another to a person's hand
when lent. Search by name finds the unit, its location and its holder.

**What self-tapping screws do we have, how much of each?** Kinds under
`fasteners > screws > self-tapping`, each with `specs`, tracking `bulk`, base unit
pc. Stock lives per location (drawers with labels). The report groups by `specs`
(diameter × length × drive × head × coating) and lists on-hand totals with a
per-location breakdown and the reorder suggestion where a kind has a `reorder` policy.

**A part paid for and delivered weeks later.** An order for a washing-machine belt
is placed and paid on 3 March: a ledger transaction moves the money from the card
into *in transit* (04 §2.5), the wish item turns `ordered`, and the order shows up
as locked money. On 29 March the parcel arrives: a delivery references the
order line, creates the unit, places it in the workshop inbox, and a second
transaction moves the amount from *in transit* to the expense category. If the
seller never delivers, a refund reverses the first transaction.

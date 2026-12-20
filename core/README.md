# housecraft core

The shared core in C23 (13 §2): the single definitions and the one library the
phones and the hub are built around. No interface and no platform call in it.
This directory holds the first implementation pieces — the definitions and the
generator that derives everything else from them (D49, 13 §5); since spike 2
(12 §13.2) the pieces two phones need to find each other and exchange events;
and since spike 3 (12 §13.3) the store — the log and its fold in SQLite, and
the bundle — and the mock data generator (14).

## Layout

- `schema.sql` — the physical schema, the single source of the phase-1 tables
  (core, inventory, procurement, money). Written by hand in a dialect the
  generator parses strictly; its header documents the dialect. The generated
  physical diagrams of these areas live in `docs/design/db/` and replace the
  hand-written ones (db README).
- `events/` — the JSON Schema payload files, one per event type, and
  `defs.json` with the shared constraints (`id`, `date`, `hlc`, `lang`,
  `qty`). Wire keys follow the envelope of 02 §10.1. A property carries
  `hcColumn` when its wire name differs from the schema column; a file carries
  `hcColumns: "<table>"` when every property binds to that table's columns,
  and `hcFields: true` when the event carries columns of that table and
  nothing else, so that the generator projects it like an upsert (a
  `delivery.record`, a `location.move`). The generator fails the build on a
  wrong binding, on a property that may be null where the column is NOT NULL,
  and on a NOT NULL column that no event requires.
- `catalogs/` — the message catalogs (`en.json`, `ru.json`, 09 §3): key →
  text, or key → plural forms by CLDR category; defgen checks every
  language has every key and the same placeholders, and embeds them as
  `gen/hc_catalogs.c`. `src/hc_i18n.c` reads them with the fallback chain
  of 09 §4 and supplies CLDR plurals, number/date/money formats, Unicode
  NFKC case folding and collation through ICU4C (D55).
- `tools/defgen/` — the generator (13 §5): parses `schema.sql` and the
  payload schemas, cross-checks them, and writes the physical diagrams, the
  C structures, codecs and dispatch — and the SQL of the store, below. It
  links the bundled engine and prepares every projection on the schema, so a
  statement the engine refuses fails the generation, not a phone.
- `projections.sql` — what the event types that are not plain records do to
  the state tables, in SQL, executed as it is: the stock events, lots and
  units, orders, proposals; the types this build stores and does not fold
  yet. Its head documents the dialect.
- `tools/mockgen/` — the mock data generator (14, below): `mock.c` the
  engine, `mock_life.c` the rules of the story, `mock_events.c` one small
  function an event type, and `mockgen.c` the host tool.
- `tools/bench/` — `hcbench`, the host measurement harness of 10 §7:
  folds a profile into memory or a file, writes or adopts a snapshot, and
  times kind search (`hc_view_find_kind`, `hc_view_suggest_kinds`) over the
  five-language `search` profile.
- `gen/` — generated, committed (`hc_events.h`, `hc_events.c`,
  `hc_records.sql`, `hc_sql.h`, `hc_sql.c`, `hc_catalogs.h`,
  `hc_catalogs.c`). Never edited by hand; `check.sh`
  regenerates and fails on a difference, which stands in for continuous
  integration until there is CI (06 §4).
- `src/` — the hand-written runtime: `hc_buf` (growable buffer), `hc_arena`
  (bump allocator), `hc_json` (strict JSON DOM parser, explicit stack),
  `hc_valid` (the fixed string formats), `hc_codec` (the generic encode and
  decode engine the generated tables drive). The identity and
  synchronisation pieces of spike 2: `hc_id` (UUID version 7), `hc_seal`
  (sealed datagrams under the household key, through libsodium),
  `hc_announce` (the private announcement, the knock and its answer),
  `hc_vc` (the vector clock), `hc_hlc` (the hybrid logical clock stamp),
  `hc_sync` (the event envelope's check and the message of 06 §5.3). The
  store of spike 3: `hc_db` (the database handle — the one file that calls
  SQLite), `hc_fold` (the projections' sections and their statements, per
  event type), `hc_store` (the log, the vector clock, paging, the merge and
  the fold), `hc_bundle` (the log in a file under a passphrase, and back),
  and the pairing of the third spike: `hc_identity` (the device's key
  pair), `hc_handshake` (the signed handshake of a session, the pairing
  code, the safety number). The interface's read side is `hc_view` (the
  localized, paged lists of kinds, locations, open accounts, transactions,
  orders and wishes, lookup by name, alias or code, lots and units, where a
  kind is: its lot and bulk stock levels and its units, and the inbox);
  `hc_money` (rates, conversion, transfers, locked money and the overview)
  and `hc_whatif` (the what-if preview); `hc_label` renders a location's
  storage label as SVG with its code in large type, full path, optional name
  line and a QR code of the location id (qrcodegen, `third_party/qrcodegen`);
  the entry checks and payloads of common actions are `hc_action` (a stock
  count, receipt, write-off, move, lot opening, unit move or wish update as
  one signed event, a one-item purchase or stock transform as one group of
  events, kind merge, kind and location creation, and location moves with
  the tree depth and environment checks).
- `tests/` — the round-trip test (every codec, byte-identical through
  decode-encode-decode-encode, plus negatives), the schema smoke test
  (executes `schema.sql` on an in-memory database with foreign keys on),
  `test_net` (sealing, the announcement, ids, the clocks, the envelope and
  the message, each rejected where it must be), `test_store` (the fold and
  the store, below), `test_bundle` (the bundle, below), `test_mock` (the
  generator's profiles on the store, below), `test_pair` (the device
  identity and the handshake, below) and `test_view` (the read side, stock
  actions, accounts, balances, transactions, orders, lots, units, wishes,
  a purchase group and transforms, below), `test_i18n` (catalogs,
  fallback, plurals, formats, folding, collation) and `test_snapshot`
  (snapshots, pruning, folding over the baseline, adoption and a sequence
  collision conflict), `test_orders` (basket, late delivery, partial
  delivery, cancel, in-transit money), `test_money` (rates, transfers,
  overview, locked money, what-if and its time budget) and `test_kinds`
  (merge redirects, resolved views and fuzzy suggestions), `test_labels`
  (location codes, catalog/space setup actions and SVG labels); `state_text.h`
  is what two replicas must hold the same.
- Third party (`../third_party/PIN`): SQLite (public domain), the
  amalgamation built with the core for the host and both ABIs with one
  engine everywhere; libsodium (ISC), built out of tree by
  `../third_party/libsodium.sh`; ICU4C (Unicode License v3), built out of
  tree by `../third_party/icu.sh` with static data; zstd (BSD-3, snapshots),
  built with the core from the vendored `lib/`.

## Event signatures (D60)

Every event carries `sig`, a 64-byte Ed25519 signature by its authoring
device over the domain `housecraft-event-v1` and the length-prefixed semantic
fields `dev`, `seq`, `hlc`, `grp`, `t`, `v`, `p` and `approved_by`
(`hc_sync.h`: `hc_event_sign`, `hc_event_verify`). The envelope check keeps
`sig` syntax only; the store verifies the signature before keeping an event,
under this device's identity for its own events and under the directory's
`public_key` for others (`hc_store_set_identity`, `hc_store_trust_device`).
A new device enrolls itself with its own signed `device.upsert` record, whose
payload `id` must equal the envelope's `dev` and whose `public_key` is the key
the signature verifies under. Revocation is enforced when a session opens (a
revoked device is refused before events move); old signed events remain valid
because they were signed by the key the directory records. The bundle format is
version 2 because its envelopes now carry `sig`.

## Clock skew (D62)

`hc_store_apply_at` takes the local wall clock and refuses events whose HLC is
more than `HC_CLOCK_SKEW_MS` (30 minutes) ahead of it; `hc_store_apply` is the
unchecked fixture form. `hc_store_future_events` counts this device's
future-stamped events, and `hc_store_repair_future` re-signs them with fresh
HLC stamps at or after `now`, keeping `dev:seq`, payload and order, then
rebuilds the fold. Bundle import takes `now_ms` and refuses a future-stamped
bundle whole. The signed handshake hello carries the wall clock as well
(`hc_handshake.h`, hello version 2), so a session more than 30 minutes apart
is refused on both sides before events move.

## The store (spike 3, 12 §13.3)

The log is the record and the state tables are what the fold makes of it
(01 §3). `event` holds every event as it arrived, verbatim in its payload;
everything else in `schema.sql` but `event`, `blob` and `projection_cache` is
derived, and `hc_store_rebuild` empties the state tables and folds the whole
log again — the proof the incremental fold is the fold.

**The fold recomputes what an event touches, from the log.** A record's
statement reads every event of that record and writes the row the latest of
them describe; a stock key's statement reads every count and change of that
key and writes the level of 02 §6.2. Nothing is carried from one event to the
next, so the state never depends on the order events arrive in: a log
delivered shuffled, partitioned and duplicated folds to the same tables as
one delivered in order (`test_store` holds three stores to it), and 02 §11
falls out — a late delta behind the newest count is stored and changes
nothing, a late count supersedes. The worked case of 06 §5.4 is a test.

**Two kinds of projections.** A record table — written only by `*.upsert`,
`*.delete` and `hcFields` events — is projected by statements the generator
derives from the column bindings (`gen/hc_records.sql`, readable SQL): every
column from the latest event carrying its property (an absent key leaves it,
an explicit null unsets it), `deleted_at` from the latest of the upserts and
deletes (a tombstone by hlc; a later upsert revives). A table without
`deleted_at` — the link and key-value tables — keeps a row only while its
latest event carries fields. Each event type may name the key on the wire its
own way (`location.upsert` says `id`, `location.move` says `location`), and
the statements seek through expression indexes the generator emits for each
way. Everything with a value of its own — an `order.cancel` that means
`cancelled`, a `proposal.decide`, a `unit.move` — is hand-written in
`projections.sql`. The generator refuses an event type that is projected
nowhere and not listed under `-- hc: deferred`: today `kind.merge` (its
redirects need a table the schema has not) and `conflict.resolve`.

**Lots and units (D63, D64).** A lot or unit follows its latest creator
event: a delivery line's `delivery_line.upsert` or an explicit `lot.upsert`,
while `lot.delete`, a line delete or reassignment stops that creator. Both the
old and the new ids are touched on every line change; a row whose latest
creator is stopped is soft-deleted (`deleted_at`), keeps its last metadata for
stock and moves, and a later creator revives it. A lot's fields merge the
latest carrier from delivery lines and explicit `lot.upsert`; `lot.open`
still takes the earliest opening. `stock.transform` outputs name an optional
lot id and credit their stock key to it, while the output lot's metadata is
the explicit `lot.upsert` in the same group.

**What is not enforced, and why.** Foreign keys are declared, for the
diagrams and for a check, and the store does not enforce them: an empty key
column means "none" (`stock_level.lot_id` of a kind tracked in bulk), and
events arrive in any order, a reference before what it refers to. An event
whose projection refuses it — a unit before the delivery line that makes it
— is kept in the log, counted, and leaves nothing behind (its statements run
in a savepoint); the later event of what it touches recomputes it.

**Messages and pages.** A message's events go into the log in one
transaction, each checked whole and kept when its `dev:seq` is new, and the
new ones are then folded in (hlc, dev, seq) order; a failure rolls the whole
message back. A page is a prefix of the log in that order, cut where no
group is open, about 192 KiB (the event capacity is a hard bound), never more
than one message holds — a group larger than a message or the event capacity
is cut, which the fold tolerates: nothing in it waits for a group to be
complete (02 §10.2 is kept on the wire where groups fit, not in the fold).

**The clock says what is held above a hole.** The vector clock is a
contiguous prefix per device (06 §5.2): `vc[dev] = n` means 1..n are held.
A hole is usually brief, but it is permanent on a phone restored from an
older bundle: its events below the hole are gone for good. The prefix cannot
say that the phone holds 601..902, and the baseline phone and its guest
looped two thousand rounds in one session, each sending the other the
events above the hole (`x`, below, arrived from that). So a message's clock
goes with the ranges a device holds above its holes (`hc_vc.h`: at most
eight a device — a ninth is not recorded, and its events may be sent again,
which costs bytes, never correctness), `hc_store_clock` reads both from the
log, and a page leaves out what the peer said it holds.

**The device's own sequence has a floor.** `hc_store_own_floor` never lets
the next own sequence fall below a number: a phone that lost its log must
not write an event under a `dev:seq` its peers hold with other content
(13 §4). The client keeps the floor beside the store (`device.seq`), where a
wipe cannot reach it.

## Snapshots, pruning and conflicts (D52, D54; 13 §4, 10 §6)

A snapshot is the state tables plus the clock of the log prefix they
represent, in clear lines compressed with zstd (`hc_store_snapshot_write`,
`hc_store_snapshot_prune`, `hc_store_snapshot_adopt` in `hc_store.h`). The
lines are a header (`{"v":1,"schema":N,"max_hlc":"…","clock":{dev:seq}}`),
then one `{"t":"table","r":[values…]}` per row, with every column as its
text or null, and the stock baseline rows the fold needs (each stock
level with the position of its latest count) generated on the fly. The
file starts with the eight bytes `HCSNAP01`; a bad header, schema version
or stream refuses it whole.

Pruning (`hc_store_snapshot_prune`) writes the snapshot and deletes every
event it covers: the log becomes empty, the boundary clock is kept in
`snapshot_boundary`, the stock levels at the boundary in `snapshot_stock`,
and the highest HLC in `snapshot_meta`. The vector clock reports the
boundary as held, and this device's own sequence continues above it — a
pruned phone never writes a sequence it lost. Later events fold over the
baseline: the generated record statements keep the existing column when
no event after the boundary carries the field, the hand-written stock, lot,
unit, order and proposal statements do the same, and the stock level is
the base level plus the deltas after the latest count of the baseline or
log — order-independent among the post-boundary events (`test_snapshot`).

Adopting a snapshot replaces the state tables with the snapshot's, sets
the boundary and folds on top whatever local events the snapshot does not
cover (their sequences are above the boundary or their device is absent
from its clock); the retained events stay in the log and sync as usual.
The database size (`hc_store_db_bytes`) feeds the D52 threshold — 1 GB or
a tenth of the free storage, whichever is smaller — which the client's
net thread checks after each store refresh (`maybe_snapshot_locked`): when
the database passes it, the log is pruned to `snapshot.hcs` in the state
directory.

A `dev:seq` already held with different content (a restored phone writing
under a sequence a peer kept) is not overwritten: the core records a
deterministic `conflict` row (`kind = sequence_collision`, the local and
incoming types and HLCs in `detail`, `state = open`) and keeps the
original event. A user decides through `hc_action_conflict_resolve`
(choices of `conflict.resolve`; the event is signed and folded by the
`conflict.resolve` projection, which closes the row or leaves it
`waiting`), and `hc_view_conflicts` lists what is open; the client's Sync
tab shows them with Recount / Keep / Wait buttons. `kind.merge` remains
stored and not folded until its redirect table arrives.

## Orders, deliveries, basket and in-transit money (07 §2–4, D23)

`hc_action_basket` writes a whole basket as one group of events: one
order with its lines, a payment transaction that moves the paying account
into the per-currency **in-transit** account (`account.type =
'in_transit'`, added to the account.upsert enum), a delivery with its
lines, lots or units and `stock.in`, and a delivery transaction that moves
each line's expense account out of in-transit; `hc_action_purchase` is the
same path with one line, and so `order_payment` links the payment, not the
delivery. A line that is lot-tracked names a lot created by its
delivery line; a unit-tracked line takes one unit (qty 1). A per-line
expense account falls back to the basket's.

Orders paid before delivery have their own actions: `hc_action_order_create`
(open order with lines; an empty order may take lines through
`hc_action_order_line_add`), `hc_action_order_pay` (amount 0 pays what is
still unpaid; money leaves the paying account into in-transit),
`hc_action_order_deliver` (all outstanding lines, or one line and a
quantity, the line id omitted when exactly one line is outstanding; records
the delivery, stock, lots/units, the expense from in-transit, updates
`received_qty` and the order's status to partially delivered or delivered),
and `hc_action_order_cancel`. The in-transit account is found by type and
currency; a basket or payment without one is refused. `test_orders` covers
the basket, a late order paid then delivered, a partial delivery of one
line named and unnamed, cancel and the locked balance.

The mock generator sets up in-transit accounts for its two currencies
(ids derived without touching its random stream) and posts every weekly
run through them: the payment moves the bank into in-transit, the delivery
moves the lines' expense accounts out of it. The number of events a run
makes is therefore a few more than before (the profile table in 14 is
updated with the measurements).

## Ledger, rates, locked money and what-if (04, D12, D16, D23, D65)

`hc_money` is the one currency-conversion rule: `hc_money_rate` takes the
latest `fx_rate` on or before a date, inverting the pair when only the
inverse exists; `hc_money_convert` rounds minor units through a long double
and clamps at the range. `hc_action_fx_rate_set` records a rate (source
`manual` or a provider); `hc_action_transfer` moves money between accounts
of one currency in one transaction, or between two currencies through the
per-currency `equity` clearing accounts with a stored or manual rate(id)
and two linked transactions. `hc_view_money_overview` sums each currency's
available (`asset` and `liability`, not `in_transit`) and locked
(`in_transit`) balances, converts them to the preferred currency
(`setting default_currency`, else the first currency) at the rates of
today with the latest rate date, and reports open orders, the oldest and
how many pass `money.locked_flag_days` (default 30).

`hc_whatif` (`hc_whatif_preview`) is the preview of 04 §5: the baseline
starts from the available balance converted at today's rate, adds the
recurring rules (`template.amount_minor`, optional currency and `income`,
frequencies daily/weekly/monthly/quarterly/yearly) grown by the rule's
`indexation_ppm` or the `inflation.annual_ppm` assumption, expands one
extra expense stream once / daily / weekly (weekday mask) / monthly over
the horizons 1, 3, 6, 12, 24, 36, 60 and 120 months with the same
inflation, and returns the first month the balance falls below
`projection.reserve_floor_minor` before and after. `test_money` checks
the arithmetic and prints the timing of a preview: 0.65 ms on the host and
1.26 ms on the baseline phone, well inside the 150 ms budget (the growth
measurements are in 10 §7). The client's Money tab shows the overview, locked
money, open-order ages/flags, rates and transfers, and the Basket tab has
the what-if preview (amount defaults to the basket total).

## Kind merge and suggestions (02 §3.1, 10 §5)

`kind_redirect (old_id, kind_id)` is the projection of `kind.merge`: the
event's `merged` ids become redirects to `survivor`, and redirects that
pointed at a merged id are repointed to the survivor (chains collapse).
`hc_action_kind_merge` validates live survivors and merged kinds and emits
one signed `kind.merge` group. History and state rows keep their old kind
ids; the core resolves them in views: merged kinds disappear from
`hc_view_kinds`, their stock levels, lots and units are summed or listed
under the survivor (stock levels and units resolve by redirect; stock rows
follow the survivor's tracking), their names and aliases still resolve
through `hc_view_find_kind` to the survivor, and `hc_view_find_lot`/
`hc_view_find_unit` accept either id. `hc_view_suggest_kinds` ranks live
kinds while typing over every translation and alias: exact, prefix,
substring, then bounded Levenshtein distance, returning id, localized name
and score; merged old kinds are skipped. The client's Catalog tab (which
takes the place of the spike's photo tab) shows suggestions as the kind
field changes and has the merge form. `test_kinds` covers redirects, the
resolved views, old names/aliases, fuzzy ranking and refusals.

## Labels, catalog and space setup (02 §5, D25)

`hc_valid_location_code` checks the code rule of 02 §5.1: 3–16 uppercase
Latin letters, digits, hyphens or dots, with at least one digit.
`hc_action_kind_add` emits a `kind.upsert` and its name translation in one
group after checking that the base unit is live and the tracking is one of
the four enum values; `hc_action_location_add` checks the code rule, its
uniqueness among all rows (deleted ones too, so a code is never reused), the
type and environment enums and the parent, then emits `location.upsert` and
the optional name translation in one group.

`hc_label_language` picks the installation's label language from the
`label_language` setting, else the first language of the `languages`
setting, else English (09 §9). `hc_label_location_svg` walks the location's
parent chain (bounded at 24 levels), renders the target's code large, the
localized path "name / name" and, when asked, the target's name line, all
XML-escaped, and the location id as a QR code with a quiet zone; it refuses
a dead location, a cycle past the depth bound and an invalid language. The
client's Catalog tab creates kinds and locations through the two actions and
writes a location's SVG label into the state directory through
`net_render_label`. `test_labels` covers the code rule, refusals, created
rows and names through the views, language selection and the SVG contents.

## The bundle (spike 3, 12 §13.3)

The log in one file, encrypted and authenticated under a passphrase — the
transport of last resort, the restore path and the readable backup (06 §5.5,
06 §7). The file is ours (`hc_bundle.h`): Argon2id over the passphrase and a
random salt gives the key; the content is a stream (XChaCha20 with
Poly1305) in blocks of 64 KiB whose last block carries a final tag. The
clear text is lines: a head with the version (2), the count and the clock of
what the writer held, then the signed events, one envelope a line, the JSON of the
wire unchanged, in fold order. A bundle is read twice on import: once to
the final tag and the count, and only then into the store — a wrong
passphrase, a changed byte, a truncated file or something after the end
refuses it whole with nothing applied. Measured: 1,200 events written in
0.25 s and read in 0.36 s of processor time on the host, 301 events in
1.2 s and 1.3 s on the baseline device — most of it, by subtraction, the
key's derivation (Argon2id at its "interactive" limits, with 64 MiB of
memory), the stream itself negligible.

## The device identity and the handshake (12 §7.6)

A device is an Ed25519 key pair from libsodium (`hc_identity.h`), made at
its first start and never leaving it: 56 bytes in a file of its own
directory, the id then the seed, readable by the device alone. Its public
key is the device's in the directory — the `device` table of the fold, each
device's row its own `device.upsert` — as base64 of the 32 bytes; the event
says only that the field is a string, and this is the format. Every session
between devices opens with the signed handshake over the client's TLS
channel (`hc_handshake.h`): two hellos — id, public key, nonce, the hash of
the TLS certificate — both signed by each side; the client end checks the
hash it was told against the certificate it saw and signs only then, and
the server end proceeds only on the client's signature. A peer is trusted
by the directory's key for its id and by nothing else. The first pairing
goes without a directory: the offering device's six-digit code, proved by
the request; the safety number of the two public keys, twelve groups of
five digits, compared by the people on both screens and confirmed on both;
then the signatures, the two records exchanged, and the household key
handed over on the channel. `test_pair` holds the identity, both
signatures and what they refuse, the code and the safety number;
`client/tests/test_session.c` runs the whole of it between two stores.

## The interface's read side

`hc_view` answers what the interface's lists show without a second
projection: live kinds in pages, each with the name its locales pick (the
caller's list, then English, then any translation, then the record's own
id — 09 §4), its unit and tracking, the sum of its stock levels (plus the
live units of a unit-tracked kind) and how many places hold some of it;
live locations in code order with code, name and the inbox mark; and a
kind's places in pages — its non-zero stock levels per lot and location
(batch and expiry when the lot has them) and its live units (serial and
status, or unplaced) — ordered by location code, then lot and unit id.
Open accounts come in localized-name pages with type, currency, minor-unit
exponent and balance (the sum of their live splits); transactions come
newest first with date, payee's localized name or origin, currency exponent
and the positive total of their splits; orders come newest first with
status, supplier's localized name, currency exponent, ordered and received
totals of their live lines and the line count; wishes come with their
kind's localized name, ordered wanted then ordered, received and cancelled,
each by needed-by date (none last) and id; `hc_view_find_account` resolves a
typed name or id alike; `hc_view_inbox` names the first live inbox
location; `hc_view_find_lot` and `hc_view_find_unit` resolve a batch code
or serial (or id) within a kind. The rows and strings live in the caller's
arena.
`hc_view_find_kind`, `hc_view_find_location`, `hc_view_find_account`,
`hc_view_find_lot` and `hc_view_find_unit` resolve typed text to an id,
ignoring case for ASCII and Cyrillic (full Unicode folding comes with
ICU4C); aliases match beside names. The pages are ordered by the
localized name, then the id.

`hc_action` is where entry begins: `hc_action_count`, `hc_action_stock_in`,
`hc_action_stock_out` and `hc_action_move` check that the kind, locations
and optional lot exist and are live, that the quantity is allowed (a count
may be zero, a change must be positive), that the reason is one of the
event's reasons, and that a move names two different places;
`hc_action_lot_open` checks a live lot and date, and
`hc_action_unit_move` checks a live unit, destination, optional live holder
and unit status; `hc_action_wish_add` checks a live kind, a positive
quantity and an optional date and files a `wanted` wish, while
`hc_action_wish_status` re-writes a live wish's required fields with a new
status, leaving its optional fields alone; `hc_action_transform` converts
one or more bulk/lot inputs to outputs (up to sixteen each), emitting a
`lot.upsert` for each lot-tracked output and one `stock.transform` in one
group (a transform cannot target a unit-tracked kind). They encode the
event with the generated codec and emit it as its own group of one event.
`hc_action_purchase` writes a one-item
over-the-counter purchase as one transaction and one group: the order and
line for `delivered`, the
transaction with an expense split and a paying split in the paying
account's currency, the order payment link, the delivery and line, the
lot or unit the delivery line creates (one unit at a time for a
unit-tracked kind), and the `stock.in` of a bulk or lot kind with reason
`purchase` and the order line as its ref. Its checks refuse closed or
wrong-type accounts, accounts in different currencies, a non-positive
quantity, a negative price, a bad date, an absent kind, location or
supplier, and lot/unit fields that do not fit the kind's tracking; a
failure rolls the whole group back. The client's Stock tab reads
`hc_view_kinds` a window of 64 rows at a time and refreshes when the event
count moves; tapping a kind reads `hc_view_stock` and shows its places,
lots and units below the list; its Money tab shows account balances, the
newest transactions and the newest orders, formatted in each currency's
exponent; its Wishes tab adds wanted items and lists them. Its Entry tab
looks up the typed kind,
places, accounts, lots and units and records a count, a receipt, a
write-off, a put-away move, a unit move, a lot opening, a purchase or a
transform, choosing the reason from the event's enum.

## The mock data generator (14)

One engine for the profiles of 14 §6 — events only, in the wire envelope,
never a folded database (D57) — built on the generated codecs' structs, so
a payload schema that changes without it fails the build; and every event is
checked as an arriving one is before it is written. The same (generator
version, rules version, seed) gives the same bytes: the source is splitmix64
inside the tool, the ids and the stamps come from the story's clock, and the
`week` file is byte-identical from the host and from the baseline device.

```
./tmp/build-host/mockgen --profile tiny|week|year|ten-year|merge|search --seed 1 --out FILE
```

| Profile | Events (seed 1) | For |
| --- | --- | --- |
| `tiny` | 247 | a household's set-up and a small run: the interface's lists (the client's Stock and Entry tabs read it) |
| `week` | 7,345 | one run of a thousand lines, end to end |
| `merge` | 599 | four weeks, two phones, the overlaps of 14 §5: the fixture of `test_mock` |
| `year` | 368,554 | 52 runs: the feedstock of the measurements of 10 §7 |
| `ten-year` | about 3.65 million | 520 runs: about 1.7 GB of signed envelopes |
| `search` | 108,210 | 18,000 numbered kinds with names in five languages (10 §7) |

A profile is one row of rule parameters (`hc_mock_rules` in
`tools/mockgen/mock_data.h`); `search` adds 18,000 numbered kinds with names
in English, Russian, German, French and Spanish (90,240 translations in all)
for the 10 §7 search measurement. The story: two people, their users and three
devices — two phones and a module. The set-up is three proposals of the
module's (units, currencies, accounts and suppliers; the places; a seed
catalog of 37 kinds named in Russian and in English); the scripted user
approves each and its phone appends every item on the module's behalf with
`approved_by` (08 §3.2). Then a run a week — the order, its payment with a
ledger split a line, the delivery into the inbox with its `stock.in` — at
the rules and bounds of 10 §2–3: lots on 70 % of the lines, a new kind with
its two names on 5 % (a fifth less every two years), put-away moves on 80 %,
lots opened, 1.3 consumptions and 0.2 counts a line, a wish or a note now
and then. A line makes 7.1 events, not eight: "lot created" has no event of
its own — the delivery line makes the lot.

`test_mock` folds the `merge` profile on three replicas — in the order made;
a device's stream at a time, so that one phone's late consumption lands
after the other's count; shuffled, partitioned and duplicated — holds them
to the same tables, and then to the overlaps as the merge rules settle them:
the pack both phones set is the later edit's while the other's
specifications stand, ten lots both phones emptied are below zero, eight
counts over another phone's older consumption stand at the counted level.
The week folds in 3.1 s of processor time on the host and 13.8 s on the
baseline phone with signed events, 0.43 and 1.90 ms an event (10 §7); the
earlier 1.7 s and 6.1 s measured before signatures. Its first run found three defects that a hundred-event scenario
could not (12 §13.3): the store refused an event over 8 KiB, and two
statements of the fold scanned the log for every event — the week took 62 s.

## Build

```
./build.sh        # defgen, mockgen, hcbench, the core library, the tests (host, Ninja)
ctest --test-dir tmp/build-host
./check.sh        # regenerate + diff (the CI stand-in) + tests
```

The growth measurements of 10 §7 are reproducible with `hcbench` (and are
recorded in 10 §7):

```
./tmp/build-host/mockgen --profile year --seed 1 --out tmp/year.jsonl
./tmp/build-host/hcbench fold tmp/year.jsonl --db tmp/year.db --snapshot tmp/year.hcs
./tmp/build-host/hcbench adopt tmp/year.hcs
./tmp/build-host/mockgen --profile search --seed 1 --out tmp/search.jsonl
./tmp/build-host/hcbench search tmp/search.jsonl --iterations 3
```

The same tests run on the baseline device (found necessary by spike 2: a
misaligned load that an x86 host tolerates is a bus error on its 32-bit ARM;
spike 3 ran all eight there, the store test in a file too):

```
cmake -S core -B core/tmp/build-android-armeabi-v7a -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=armeabi-v7a -DANDROID_PLATFORM=android-24
cmake --build core/tmp/build-android-armeabi-v7a \
    --target test_net test_roundtrip test_store test_bundle test_mock test_pair
for t in test_net test_roundtrip test_store test_bundle test_mock test_pair test_view test_i18n test_snapshot test_orders test_money test_kinds test_labels; do
    adb push core/tmp/build-android-armeabi-v7a/$t /data/local/tmp/hc-$t
    adb shell /data/local/tmp/hc-$t
done
```

Under the sanitizers, with the assertions on (a debug build refuses the
asserts a release build compiles out):

```
cmake -S core -B core/tmp/build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build core/tmp/build-asan
```

After changing `schema.sql` or a payload schema, re-run the generator and
commit the regenerated files together with the change (`check.sh` fails
until you do):

```
./tmp/build-host/defgen --schema core/schema.sql --events core/events \
    --projections core/projections.sql \
    --projections-snap core/projections_snap.sql --catalogs core/catalogs \
    --gen core/gen --puml docs/design/db
plantuml -tsvg docs/design/db/*.puml
```

## Conventions

- C23, `-Wall -Wextra -Wpedantic`, zero warnings; the "Power of Ten" rules
  as read in 06 §16 (explicit stacks instead of recursion, bounded loops,
  functions of one screen, assertions without side effects — the test suite
  once lost an hour to a side-effecting one).
- The codec engine is table-driven: `gen/hc_events.c` holds per type a
  `hc_prop_t` table addressed by `offsetof`; `src/hc_codec.c` holds the one
  encoder and decoder. Nesting is bounded at one level (an object, or a list
  of objects, of scalars and lists); the generator refuses deeper schemas.
- Decode is strict: an unknown key, a wrong type, a bad format or enum, an
  out-of-range integer, a missing required key — the payload is rejected
  whole. `null` beside a type means an explicit unset (02 §10.3) and is
  allowed only on string and integer fields; the version of an event type is
  the extension mechanism (06 §5.5). A field a NOT NULL column needs is
  required in the event that writes it (the generator checks).
- The affinity of a JSON column in SQLite assumes object payloads; a bare
  numeric scalar would be stored as a number, which parses to the same JSON
  value (see the header of `schema.sql`). On the bundled engine the `->`
  operator gives the text `null` for an explicit null, so the generated
  statements take SQL NULL for one themselves.
- Every arena block is aligned for any object, whatever came before it:
  a node after a 37-byte string used to land on an odd address, which the
  host never noticed and the baseline device answered with SIGBUS.
  `test_net` pins it.
- `hc_sync_decode` checks each event in an arena of its own, dropped at
  once: in one shared arena 510 events did not fit on a 64-bit device.
- The announcement's clock is a damping window against replays (24 hours
  either way), not an authentication; the key is the authentication.
- The store is owned by one thread, which pays no lock. A statement that
  fails is reset before it is used again (the fold's statements run inside a
  savepoint), and nothing per event walks the log: listing the events to
  fold is no join with it, and a page asks once where a group ends.
- Every statement the store prepares is freed on close: one left open held
  its database connection from being released (the leak checker found it in
  the file mode — a megabyte and a half a store).
- `hc_store_apply` answers SIZE_MAX when its transaction failed; 0 is an
  answer too, a message of events all held already. The session treats
  them apart.
- An index's expression column is sought by its whole key only where
  nothing applies an affinity to it: the carriers of the hand-written
  statements take none (a BLOB column is one without), for a TEXT column
  beside the expression made the engine seek by the type alone — every
  event of the type, for every field, the week of the mock generator at
  9 ms a delivery line. And a constraint on a view of a union is not
  carried into its arms when it names an outer row: the stock level writes
  the key's constraints in every arm. `test_plans` pins both.
- `hc_event_check` copies the whole event into one chunk of the arena it is
  given, so the chunk must hold the event — the store sizes it by the event,
  and refused everything over 8 KiB before.
- Parked out of this increment: `projections.sql` for `kind.merge` and
  `conflict.resolve` (deferred, above), the snapshot and the pruning of
  D52, the hub-only tables (`access_token`, `job`), the import and receipt
  records (D42, D44), and the food and utilities areas (phases 3 and 5).

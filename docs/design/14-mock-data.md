# Mock data: the generator and its scenarios

Status: draft v4 (2026-12-20). Decided on 2026-12-17: D56–D59, recorded in §8
and in the decision log (01 §7). Written with spike 3 on 2026-12-18: the
record is in §9. Related decisions: D49, D50 (definitions and
formats). Ground it in 02 §3, §8, §10 (catalog, devices, the event envelope),
06 (convergence fixtures), 07 (procurement), 08 §3 (the proposal rule),
10 §2–3, §6, §7 (the workload, snapshots, measurements) and 12 §13.3 (the
storage spike).

## 1. What it is for

One engine, four consumers:

| Consumer | What it needs | Where it is asked for |
| --- | --- | --- |
| Interface development | a few hundred realistic events folded into state; names in Russian and English | the client's Stock and Entry tabs, which read the store through `hc_view` (§9) |
| Merge convergence | fixture streams delivered shuffled, partitioned, duplicated, with conflicts and late arrivals | 06: "the same event fixtures are folded by the hub and by the client and must give identical tables" |
| Storage and sync measurements | year and ten-year volumes, 0.42 M and 4.2 M events at the mix of 10 §3 | 10 §7 already calls for "a synthetic event generator that implements §3" |
| Restore and bundle tests | bundles carrying event ranges; snapshots to adopt | 12 §13.3; 10 §6 |

A hand-written list in a screen exercises widgets and nothing else. The
generator stands in for a household: kinds with names, storage locations,
weekly shopping runs, lots with dates, consumption, counts, ledgers, menus,
readings — as events and API operations, in the same shape the household will
produce, at every scale the design has to survive.

## 2. Shape

- A host tool in C23, `tools/mockgen`, in the core tree. No Python anywhere
  (D49's rule extends naturally: the tool reuses what the core already has).
- **Scenarios are generated, not hand-written (D58).** The tool encodes
  realistic rules — the shopping rhythm and the event mix of 10 §2–3,
  seasonality, price drift, consumption habits, plausible kinds with names in
  the scenario's languages — and produces concrete scenarios stochastically
  under a seed. Randomness follows the rules and never overrides them: a
  generated week is a plausible week. The rules and their bounds are data
  where practical, so tuning does not recompile the world.
- Deterministic: (generator version, rules version, seed) produces
  byte-identical output. Every bundle records the three; test expectations
  pin generator versions. The pseudo-random source is a small explicit PRNG
  inside the tool (no libc `rand`), so platform libraries cannot perturb a
  fixture.
- It emits **events and API operations** — §3 — the events in the wire
  envelope of 02 §10.1 (`dev`, `seq`, `hlc`, `grp`, `t`, `v`, `p`, `sig`),
  one group per user action as 02 §10.2 asks. Each mock device has a
  deterministic Ed25519 key pair and signs its events; the device records
  carry the matching public keys (D60).
- Every payload validates against the JSON Schema files that the D49
  generator derives codecs from; mockgen compiles against those codecs, so a
  schema change that forgets mockgen fails the build. One definition, many
  uses, in both directions.
- The bundle is the only artifact: no folded databases come out of the tool
  (D57). Folding the bundle is the consumer's move, and the point.

## 3. Two vocabularies: events for the traffic, API operations for the setup

The event log is the source of truth; state is a derived view (01 §3, 02).
Mock rows would bypass the fold and prove nothing about it. The same bundle
then serves every consumer unchanged: the client imports it as a bundle, the
convergence tests fold it on every replica, the measurement harness times
folding it, and every event has to validate exactly like a synced one. A
generator that produces rows could silently diverge from the log the phones
actually exchange.

Household setup is the other vocabulary (D57): storage locations, labels,
units, the seed catalog, people, devices, settings are emitted as API
operations — proposals under the rule of 08 §3, because a tool never appends
to the event log. A scripted user decides them, as the approvals inbox would;
the setup path is thereby exercised end to end, the same one an import tool
or a future MCP server will use. The household's own devices need no such
path — they are the authorities of the log — so the year's traffic (shopping
runs, consumption, counts, menus, readings) is their plain events.

## 4. What it generates

Driven by the generated scenario, per the areas of 02 §10.3:

- **Household setup as API operations** (§3): storage locations with their
  kind of space, labels, units and categories, the seed catalog, a handful of
  users and devices with the key material of the device directory (02 §8),
  the settings the scenario assumes. Each setup block is one proposal the
  scripted user approves.
- **Catalog growth as events.** Kinds carry names in the scenario's languages
  (Russian and English by default; the `search` profile names them in five
  languages for the 10 §7 search test).
  The seed catalog arrives with the setup; new kinds appear during the
  simulated weeks at the falling rate of W3 — about 2,600 kinds after a
  year (10 §4).
- **Shopping weeks** per 10 §2–3: one run a week, about a thousand lines, one
  group per run — a header event and one event per line (02 §10.1). Lots with
  dates for the tracked share (W2), put-away moves (W4), consumption (W5),
  counts (W6).
- **Procurement** (07): orders with delivery and payment as one group, the
  payment linked to the order by `order_payment.upsert`; wish-list items;
  lead times long enough to exercise late deliveries.
- **Money** (04): one ledger split per line; several currencies as the
  scenario says; reversing transactions as corrections.
- **Food** (03): menus cooked at the scenario's rhythm, each emitting its
  `stock.out` group (02 §10.3).
- **Utilities** (05): meter readings, generator runs, outages — small streams
  with a two-zone tariff as the generic example.

Receipt photographs stay out entirely (capture is parked, D42; placeholder
blobs parked with phase 2, D59). All names and facts are generic — "a
two-zone tariff", not which zones (the repository rule).

## 5. Sync and merge mode

A `merge` profile emits several device streams — each with its own `dev`,
`seq` and HLC — of the same household scenario, with deliberate overlaps:
the same kinds edited on two devices, a count on one and a consumption on the
other. The harness, not mockgen, shuffles, partitions and duplicates the
delivery of these streams, as 06 describes. mockgen also emits the awkward
inputs the merge rules exist for: late events that fall behind a stock count
(the fetch-and-rebase case, 02 §11), events behind a snapshot boundary, and
snapshot prefixes cut at the 10 §6 boundaries.

## 6. Profiles

| Profile | Events, about | For |
| --- | --- | --- |
| `tiny` | 200 | the interface's Stock list and Entry form, read from the store (§9) |
| `week` | 8,000 | one shopping run end to end; the phase-1 acceptance day (01 §4) |
| `year` | 416,000 | the 10 §7 measurements at 0.4 M events |
| `ten-year` | 4.2 M | the 10 §7 measurements at scale; snapshot build and adopt |
| `merge` | configurable | the convergence fixtures |
| `search` | 108,000 | 18,000 kinds with names in five languages for the 10 §7 search test |

The numbers are the growth model's (10 §3): eight events a line, a run a
week. A profile is a set of rule parameters and a seed, so a new one is a
few lines of data, not code (D58). *Written (§9):* the generator counts 7.1
events a line — "lot created" has no event of its own — so `week` is about
7,300, `year` 369,000, `ten-year` 3.6 million; `search` adds 18,000 kinds
with five names each.

## 7. When it is written

With spike 3 (12 §13.3, "storage and pairing"): by then `schema.sql`, the
JSON Schema files and the D49 generator exist, and mockgen is a consumer of
that pipeline — writing it earlier would invent payloads no schema describes.
Its `tiny` profile feeds the interface's list and form (§9).
The growth measurements of 10 §7 stay deferred as they are today; mockgen is
their feedstock, not their excuse to start early.

## 8. Decided (2026-12-17)

| # | Decision |
| --- | --- |
| D56 | One engine for all four consumers of §1; no separate fixture tool |
| D57 | Events are the output, and API operations for household setup — storage locations and the like, as proposals under 08 §3; no folded databases as artifacts |
| D58 | Scenarios are generated, not hand-written: generic scenarios from realistic rules with seeded randomness, reproducible byte for byte from (generator version, rules version, seed) |
| D59 | Placeholder receipt-photo blobs are parked with phase 2 |

What remains is engineering, not decision: the rule tables and their bounds,
the PRNG, the shape of the scripted user that approves setup proposals. The
generator is written with spike 3 (§7).

## 9. Written (2026-12-18)

With spike 3, as §7 asked: `core/tools/mockgen` — `mock.c` the engine,
`mock_life.c` the rules, `mock_events.c` one small function an event type —
and the host tool `mockgen`; `core/README.md` says how to run them.

- **Profiles** (generator 1, rules 1, seed 1, 2026-12-20): `tiny` 247
  events, `merge` 599, `week` 7,345, `year` 368,554, `search` 108,210 —
  the ten-year profile, 520 runs, is about 3.65 million events in about
  1.7 GB of signed envelopes (signing and verifying every event adds
  minutes to the host run; before signatures it was 53 s and 1.3 GB at
  3,647,335 events). The counts grew when the in-transit accounts, the rate
  and the kinds' new names entered the set-up and each run. A profile is
  one row of rule parameters (`hc_mock_rules` in `mock_data.h`): the runs,
  the lines a run, the phones, the rate of new kinds, whether the overlaps
  of §5 are planned, the extra kinds and languages for `search`. A line
  makes 7.1 events, not the eight of 10 §3: "lot created" has no event of
  its own, for a delivery line makes the lot (02 §7.2). The owner is asked
  to look at 10 §3.
- **The same bytes everywhere.** splitmix64 inside the tool, ids and stamps
  from the story's clock, no library between: the `week` and the `merge`
  file are byte-identical from the host (x86_64, glibc) and from the
  baseline device (armeabi-v7a, bionic).
- **The set-up as proposals** (§3, D57) — three: the units, the currencies,
  the accounts and the suppliers; the storage locations with their names;
  the seed catalog of 36 kinds, each named in Russian and in English. The
  module writes each, the scripted user approves it, and the user's phone
  appends every item on the module's behalf, one group an item, stamped
  `approved_by` (08 §3.2) — by the phone, for the hub 08 names is parked.
  The devices' own records, the people, the users and the settings are the
  devices' plain events: a device is the authority of its row. Every name
  and place is a vocabulary, no household's fact.
- **The weeks** at the rules of 10 §2–3: one run a week, a thousand lines,
  one group — the order, its payment with a ledger split a line and the
  balancing one, the delivery that takes everything into the inbox with its
  `stock.in`. Lots with dates on 70 % of the lines (W2); a new kind with its
  two names on 5 % of the lines, a fifth less every two years (W3); put-away
  moves (W4, 80 %); lots opened; consumption 1.3 a line (W5); counts (W6,
  a fifth of the lines); wishes and notes (W7). In five runs one is paid in
  the second currency. Where a profile has two phones, both record life.
- **The overlaps of §5** the `merge` profile plans — on two lots of each run
  and one kind a week — and what `test_mock` checks of them on three
  replicas (in the order made; a device's stream at a time, so one phone's
  late consumption lands after the other's count; shuffled, partitioned and
  duplicated): the same tables; the pack both phones set is the later
  edit's while the other's specifications stand; lots both phones emptied
  are below zero; a consumption older than a count leaves the counted level.
  Thirteen events arrive before what they depend on in the shuffled replica
  and are recomputed: folded again from the start, none fails.
- **What its first week found** (12 §13.3): the store refused an event over
  8 KiB, and two statements of the fold scanned the log for every event. The
  week folded in 62 s on the host; it folds in 1.7 s now, and in 6.1 s on
  the baseline device.
- **The interface's lists read the store:** the Stock tab shows the live
  kinds from `hc_view_kinds` (localized names, stock on hand, paged windows)
  and tapping a kind shows its places, lots and units from `hc_view_stock`;
  the Money tab shows account balances, newest transactions and orders; the
  Wishes tab adds and lists wanted items; the Entry tab records stock counts,
  receipts, write-offs, put-away moves, unit moves, lot openings, one-item
  purchases and transforms through `hc_action`; a host run on a store
  folded from `tiny` (247 events) painted the list.
- **The search fixture and the harness (2026-12-20):** the `search` profile
  adds 18,000 numbered variants of the seed nouns (37 nouns, names in
  English, Russian, German, French and Spanish — 90,240 translation events
  in 108,210 events) and sets the installation's languages to the five.
  `core/tools/bench` (`hcbench`) is the host measurement harness of 10 §7:
  it folds a profile into memory or a file, writes and adopts snapshots,
  and times `hc_view_find_kind` and `hc_view_suggest_kinds`; §7 of 10
  records its results. The fold of the `week` profile found two snapshot
  defects on the way (a line spanning two 64 KiB decompression chunks lost
  its beginning; a snapshot row holding a string longer than the 4 KiB
  parse chunk was refused); both are fixed and `test_snapshot` covers a
  70 KiB note row.
- **Not yet**: menus, meter readings and reversing transactions (§4);
  snapshot prefixes and the events behind a snapshot boundary of §5 in
  the generated streams; `stock.transform` and transfers between
  currencies in the rules.

# Mock data: the generator and its scenarios

Status: draft v2 (2026-12-17). Decided the same day: D56–D59, recorded in §8
and in the decision log (01 §7). Related decisions: D49, D50 (definitions and
formats). Ground it in 02 §3, §8, §10 (catalog, devices, the event envelope),
06 (convergence fixtures), 07 (procurement), 08 §3 (the proposal rule),
10 §2–3, §6, §7 (the workload, snapshots, measurements) and 12 §13.3 (the
storage spike).

## 1. What it is for

One engine, four consumers:

| Consumer | What it needs | Where it is asked for |
| --- | --- | --- |
| Interface development | a few hundred realistic events folded into state; names in Russian and English | the client spikes; 12 §13.1 fills its list with 24 hardcoded placeholder rows today |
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
  envelope of 02 §10.1 (`dev`, `seq`, `hlc`, `grp`, `t`, `v`, `p`), one group
  per user action as 02 §10.2 asks.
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
  (Russian and English by default; five languages for the 10 §7 search test).
  The seed catalog arrives with the setup; new kinds appear during the
  simulated weeks at the falling rate of W3 — about 2,600 kinds after a
  year (10 §4).
- **Shopping weeks** per 10 §2–3: one run a week, about a thousand lines, one
  group per run — a header event and one event per line (02 §10.1). Lots with
  dates for the tracked share (W2), put-away moves (W4), consumption (W5),
  counts (W6).
- **Procurement** (07): orders with delivery and payment as one group;
  wish-list items; lead times long enough to exercise late deliveries.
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
| `tiny` | 200 | the interface spike's list, form and photo screens, once they read from the store |
| `week` | 8,000 | one shopping run end to end; the phase-1 acceptance day (01 §4) |
| `year` | 416,000 | the 10 §7 measurements at 0.4 M events |
| `ten-year` | 4.2 M | the 10 §7 measurements at scale; snapshot build and adopt |
| `merge` | configurable | the convergence fixtures |

The numbers are the growth model's (10 §3): eight events a line, a run a
week. A profile is a set of rule parameters and a seed, so a new one is a
few lines of data, not code (D58).

## 7. When it is written

With spike 3 (12 §13.3, "storage and pairing"): by then `schema.sql`, the
JSON Schema files and the D49 generator exist, and mockgen is a consumer of
that pipeline — writing it earlier would invent payloads no schema describes.
Its `tiny` profile replaces the placeholder rows of the interface spike then.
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

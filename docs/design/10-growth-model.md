# Growth model: one year, ten years

Status: draft v3 (2026-12-20). Back-of-envelope numbers under a stated workload.
They are here to shape the design; §7 records the measurements from the
implementation on the host and on the baseline phone. Related decision: D30
(retention). The hub of §4 and §6 is parked (D44); without one the full log
lives on the phones (13 §4).

## 1. Question

How does the system behave after a year, and after ten years, under a simple
generalization: one shopping run a week brings 1,000 items, and most of them are
consumed within the week?

## 2. Assumptions

| # | Assumption | Value |
| --- | --- | --- |
| W1 | Shopping runs | One a week, 1,000 lines each: 52,000 lines a year |
| W2 | Lines tracked as lots (food and consumables with dates) | 70 % |
| W3 | Lines that create a new kind | 5 % in the first year, falling by a fifth every two years |
| W4 | Lines put away by a separate move | 80 % |
| W5 | Consumption events per line | 1.3 on average |
| W6 | Stock counts | 0.2 count events per line |
| W7 | Other events (wish items, notes, menus, kinds) | 0.2 per line |
| W8 | Receipt photos | Five a week, 300 KB each (receipt capture is parked, D42) |
| S1 | Stored size per event, indexes included | 0.7 KB (likely range 0.5–0.9) |
| S2 | Fold cost | 0.5 ms per event in SQLite on a phone; 0.05 ms on the hub |

## 3. Events per line

| Event | Per line |
| --- | --- |
| Order line, delivery line | 2 |
| Lot created, lot opened (70 % tracked) | 1.3 |
| `stock.in`, `stock.move` (80 %), `stock.out` (1.3) | 3.1 |
| Ledger splits (one per line) | 1 |
| Order and transaction headers | 0.002 |
| Counts, other | 0.4 |
| **Total** | **about 8** |

So 8,000 events a week, **416,000 events a year**, 4.2 million in ten years. A
shopping run is one group: a header event and one small event per line (02 §10.1).

*Measured with the mock generator (14 §9, 2026-12-18):* at these rules a line
makes **7.1 events**, so a year is 369,000 — the table's "lot created" has no
event of its own, for a delivery line makes the lot (02 §7.2). The other rows
hold. Whether the model or the event list should change is the owner's to say.

## 4. After one year and after ten years

| Measure | One year | Ten years |
| --- | --- | --- |
| Events in the full log | 0.42 million | 4.2 million |
| Size of the full log | 0.29 GB | 2.9 GB |
| Closed order lines, delivery lines, ledger splits | 52,000 each | 520,000 each |
| Lots, closed and open | 36,000 | 364,000 |
| Kinds in the catalog | about 2,600 plus the seed data | about 18,000 |
| State tables, total | about 25 MB | about 260 MB |
| Receipt photos | 78 MB | 0.8 GB |
| Full database with blobs | about 0.4 GB | about 4 GB |
| Sync traffic | about 5–6 MB a week raw (8,000 × 0.7 KB), about 1 MB compressed | the same |
| Open lots and stock levels at any moment | a few thousand rows | a few thousand rows |
| People, devices, settings | tens of rows | tens of rows |

## 5. What the numbers say

1. **The present stays flat; the past grows linearly.** What a phone needs for a
   day's work — catalog, open lots, stock levels, menus, wish list — is tens of
   megabytes. What grows is the record of what happened.
2. **The event log is the heavy part.** 2.9 GB at ten years, almost all of it history
   that no client ever needs to replay, because the state tables already contain its
   result. A phone carries it while it fits and prunes after the D52 threshold (§6).
3. **Sync stays small.** A week offline is about a megabyte.
4. **Folding stays fast where it happens.** A day of events folds in about a second on
   a phone, a week in about four seconds. Folding a year's backlog would take three
   and a half minutes, which is why a long-absent device takes a snapshot instead.
5. **Reports over history need aggregates.** Monthly totals per category and per
   person are accumulated as rollup tables when events are folded; a monthly report
   is then a lookup, not a scan of half a million lines.
6. **The catalog collects duplicates.** At a thousand quick entries a week, the same
   product gets typed differently and becomes two kinds. Eighteen thousand kinds
   with overlaps is the foreseeable result. A merge-and-alias tool and fuzzy
   suggestions belong in the core, not in a later cleanup.
7. **Entry time is the real bottleneck.** A thousand lines at five seconds each is
   83 minutes a week of typing; with a parsed receipt confirmed at 1.5 seconds a
   line it is 25 minutes; repeating last week's basket costs seconds. At this volume
   receipt parsing and repeat-entry are what keep the data true, not conveniences.
8. **Schema change is concentrated in snapshot building.** Old events keep their old
   payload versions. A snapshot folds the history in the current schema, and clients
   fold recent events on top of a snapshot.
9. **Household life changes underneath.** In ten years children become adults (norm
   rows switch by age on their own), devices are replaced (pairing or bundle
   restore), the hub, when it exists, is replaced (restore from backup),
   certificates renew (automatic), and languages may be added (09 §12). None of
   these needs a change of model.

## 6. Retention (D30)

| Store | Keeps |
| --- | --- |
| Phone | The full log until its database passes 1 GB or a tenth of the free storage, whichever is smaller (D52); then the state tables and the events since its latest adopted snapshot |
| Hub, when it exists | The full log, forever, as the archive; snapshots; blobs |
| Optional tier, later | Closed lines older than a chosen age stay in the archive; clients keep their monthly aggregates |

How it runs:

- A snapshot is the synced state tables and the vector clock of the included log
  prefix, compressed. The hub, when it exists, builds one nightly and whenever 20,000
  new events have accumulated, and serves it. Without a hub, a phone builds a snapshot
  from its state tables when it is about to prune at the D52 threshold or when a peer
  asks for one, and takes a snapshot from any peer that has one (13 §4).
- A phone prunes events older than its latest snapshot's vector clock once its
  database passes the D52 threshold. A device installed or restored adopts a snapshot
  from a peer when one is available; a long-absent device takes a snapshot rather than
  replaying missed events, and merges its own unsent events as late arrivals in HLC
  order.
- An event behind the snapshot boundary that changes a stock count's key triggers a
  rebase from any peer that still holds that key's history (02 §11, 13 §4).
- Pruning never touches the archive where one exists. A bundle can carry any range of
  events.

| Client database | One year | Five years | Ten years |
| --- | --- | --- | --- |
| No retention | 0.32 GB | 1.6 GB | 3.2 GB |
| Log pruning | 30 MB | 140 MB | 270 MB |
| Log pruning and two years of detail | 30 MB | 60 MB | 80 MB |

Log pruning is part of the core. The detail tier is designed here and switched on
when a client's state passes a threshold; nothing in the model depends on it being
built first.

## 7. What to measure in the first implementation spike

- Bytes per event in the real schema, indexes included.
- Fold time per event in SQLite on the baseline phone and on a current phone.
- Snapshot build time and compressed size at 0.4 million and at 4.2 million events,
  from a synthetic event generator that implements §3.
- Time and memory to adopt a snapshot on a phone.
- Search latency over 18,000 kinds with names in five languages.

### Measured (2026-12-20, host and baseline phone)

The host is an x86_64 Linux VM, four cores, 15 GiB RAM, Release build, bundled
SQLite 3.55.0; the baseline phone is the lab XT1562 (Android 7.1.1, API 25,
armeabi-v7a, 8 cores) with the same engine and the signed events of D60. Both
use `core/tools/bench` (`hcbench`): it folds a mockgen file into a memory or
file store, writes and adopts snapshots, and times search; the `search`
profile carries 18,000 numbered kinds named in English, Russian, German,
French and Spanish (18,074 kinds, 90,240 names, 108,210 events).

| Measure | Result |
| --- | --- |
| Wire size per event | `year` profile: 368,554 signed events in 167,083,284 bytes — 453 bytes an event |
| Database bytes per event, indexes included | host `year` in a file store: 600,027,136 bytes — 1,628 bytes an event; baseline phone `week` (7,345 events): 12,480,512 bytes — 1,699 bytes an event. The earlier 1.29 KB a phone event was measured before signatures, tight on a small store. |
| Fold time per event | host memory: about 0.4 ms (108,210 `search` events in 41.1 s; `test_mock`'s week 0.43 ms); baseline phone memory: 1.59 ms (`search`, 108,210 events in 172.2 s) and 1.90 ms (`test_mock`'s week, 7,259 events in 13.8 s); baseline phone file store `week`: 15.58 s, 2.12 ms an event (including 12.5 MB written); host file store `year`: 927 s, 2.52 ms an event (I/O-bound on this VM). The 0.28 ms a event rebuild of 12 §13.3 predates signed events and the newer projections. |
| Snapshot at week scale (7,345 events, baseline phone) | written in 191 ms, 147,044 bytes compressed (144 KiB); adopted into a fresh memory store in 337 ms, 8.9 MB peak RSS |
| Snapshot at 0.37 million events (`year`, host) | written in 2.45 s; 9,779,520 bytes compressed (9.4 MiB), from a 573 MiB database; adopted into a fresh memory store in 3.29 s with 143.6 MB peak RSS. The baseline phone was not put through the year profile (~10 min for the file fold) |
| Snapshot at 3.65 million events (`ten-year`) | not run in this round: the `ten-year` profile would take about an hour to generate and fold on this host (~2.5 h in the file store by the linear rate), so the ten-year measurement stays open; at the same state growth the compressed snapshot would be about 10× the year's (~95–100 MB, an estimate only) |
| Search latency over 18,000 kinds × 5 languages | host: `hc_view_find_kind` about 0.30 s a query (287–319 ms best) and `hc_view_suggest_kinds` about 0.70 s a query (665–729 ms best); baseline phone: find 1.08–1.10 s and suggest 2.52–2.61 s a query. Both scan and ICU-fold every translation on each call; a folded search index or column is the next step before the UI can use this scale. |
| What-if preview | host: 0.65 ms; baseline phone: **1.26 ms** (`test_money`), against the 150 ms budget (D65) |

All thirteen core test entries pass on the baseline phone as well (including
the new snapshot, orders, money, kinds and labels tests), the Android build
links both APIs, and the search and snapshot defects found by the week
profile are covered by `test_snapshot`.

The search result is the main finding: at one year's two names it is fine, but
at ten years and five languages the linear scan of `translation` with ICU
folding per row is a visible cost — 2.5 s a suggestion on the baseline phone;
it is recorded here rather than hidden.

## 8. Deferred to later sessions

By the owner's decision of 2026-12-16: benchmarks of the vision model on the hub
(Vulkan against CPU). The real-phone experiments ran on 2026-12-16 (06 §3.4, 11).
The first growth measurements are recorded in §7 (host and baseline phone,
2026-12-20); the ten-year fold and a year-scale snapshot run on the phone
remain for a later session. Until then §4 rests on the assumptions in §2 and
the measured rows above.

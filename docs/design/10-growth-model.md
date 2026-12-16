# Growth model: one year, ten years

Status: draft v1 (2026-12-16). Back-of-envelope numbers under a stated workload.
They are here to shape the design, and are to be replaced by measurements from the
first implementation spike (§7). Related decision: D30 (retention). The hub of
§4 and §6 is parked (D44); without one the full log lives on the phones (13 §4).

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
| W8 | Receipt photos | Five a week, 300 KB each, on the hub only |
| S1 | Stored size per event, indexes included | 0.7 KB (likely range 0.5–0.9) |
| S2 | Fold cost | 0.5 ms per event in SQLite-WASM on a phone; 0.05 ms on the hub |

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

## 4. After one year and after ten years

| Measure | One year | Ten years |
| --- | --- | --- |
| Events in the full log | 0.42 million | 4.2 million |
| Size of the full log | 0.29 GB | 2.9 GB |
| Closed order lines, delivery lines, ledger splits | 52,000 each | 520,000 each |
| Lots, closed and open | 36,000 | 364,000 |
| Kinds in the catalog | about 2,600 plus the seed data | about 18,000 |
| State tables, total | about 25 MB | about 260 MB |
| Receipt photos on the hub | 78 MB | 0.8 GB |
| Hub database with blobs | about 0.4 GB | about 4 GB |
| Sync traffic | about 5–6 MB a week raw (8,000 × 0.7 KB), about 1 MB compressed | the same |
| Open lots and stock levels at any moment | a few thousand rows | a few thousand rows |
| People, devices, settings | tens of rows | tens of rows |

## 5. What the numbers say

1. **The present stays flat; the past grows linearly.** What a phone needs for a
   day's work — catalog, open lots, stock levels, menus, wish list — is tens of
   megabytes. What grows is the record of what happened.
2. **The event log is the heavy part.** 2.9 GB at ten years, almost all of it history
   that no client ever needs to replay, because the state tables already contain its
   result. Clients must not carry it (§6).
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
8. **Schema change is concentrated on the hub.** Old events keep their old payload
   versions. Only the hub ever folds the whole history, when it builds a snapshot;
   clients fold recent events on top of a snapshot in the current schema.
9. **Household life changes underneath.** In ten years children become adults (norm
   rows switch by age on their own), devices are replaced (pairing), the hub is
   replaced (restore from backup), certificates renew (automatic), and languages may
   be added (09 §12). None of these needs a change of model.

## 6. Retention (D30)

| Store | Keeps |
| --- | --- |
| Hub | The full log, forever, as the archive; snapshots; blobs |
| Client | The state tables and the events since its latest adopted snapshot |
| Optional tier, later | Closed lines older than a chosen age stay on the hub; clients keep their monthly aggregates |

How it runs:

- The hub builds a snapshot — the synced state tables and the vector clock of the
  included log prefix — nightly and whenever 20,000 new events have accumulated, and
  serves it compressed.
- A client adopts a snapshot when it is installed or restored, when its backlog of
  events to pull exceeds 50,000, and otherwise whenever one is available while it is
  idle. After adopting, it prunes events older than the snapshot's vector clock.
- A device returning after a long absence does not replay the missed events: it takes
  a snapshot and merges its own unsent events as late arrivals in HLC order. An
  event behind the snapshot boundary that changes a stock count's key triggers a
  rebase from the hub's full log (02 §11, 06 §5.5).
- Pruning never touches the hub's archive. A bundle can carry any range of events.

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
- Fold time per event in SQLite-WASM on a mid-range phone.
- Snapshot build time and compressed size at 0.4 million and at 4.2 million events,
  from a synthetic event generator that implements §3.
- Time and memory to adopt a snapshot on a phone.
- Search latency over 18,000 kinds with names in five languages.

## 8. Deferred to later sessions

By the owner's decision of 2026-12-16: experiments on a real phone (Fennec's
persistent-storage prompt, installation, OPFS, a WebRTC data channel) and benchmarks
of the vision model on the hub (Vulkan against CPU). Until then §4 rests on the
assumptions in §2.

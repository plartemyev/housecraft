# One core, an optional hub

Status: draft v1 (2026-12-16). Related decisions: D5 (superseded), D10, D14,
D15, D18, D21, D24, D26, D28–D30, D42–D48. The hub's earlier design is in 06,
together with the parked web client; what replaces its stack, and what a
household does without it, is here. The client is in 12.

## 1. Decisions of 2026-12-16

- **The hub is in C23, on the same code as the app** (D43). Much of the logic
  would be shared, so Python, poetry, SQLModel and FastAPI are out, and D5 is
  superseded.
- **The hub is parked** (D44): phones only, synchronising with each other
  directly.
- **The hub stays optional for good.** It is to return for sensors over MQTT
  and for other work, and every function has to work without it: the hub adds,
  it never enables.

## 2. The core

One library in C23, with no interface and no platform call in it:

| Module | Holds |
| --- | --- |
| Log and merge | The append-only log, sequence numbers and clocks, groups, the idempotent merge (02 §10–11) |
| Fold and projections | `projections.sql`, the rollups, the recompute after a late count (02 §11, 06 §4) |
| Synchronisation | Vector clocks, the message codec (JSON, D50), paging, the snapshot and bundle formats (06 §5) |
| Identity | Device keys, the device directory, the signed handshake, revocation (12 §7.6) |
| Domain rules | The invariants (02 §12), the checks on entry, the what-if (04 §5) |
| Formats | Message catalogs, plural rules, number and date formats, as data (09) |

Outside the core, once per platform: storage, behind one file that calls
SQLite; the interface (LVGL on SDL3); sockets and TLS; the clock; scheduled
jobs; the Java shims.

Rule: the app and the hub are two programs around one core. A rule that exists
in one and not in the other is a defect, and the fixture events must fold to
the same tables in both (06 §4).

## 3. The hub's roles, each optional

| Role | With the hub | Without it, on phones alone |
| --- | --- | --- |
| Meeting point | A replica that is always on | Every phone keeps a listener and knocks on the others, all equal (12 §7.3) |
| Archive | The full log; snapshots for devices that fell behind (D30, D52) | §4 |
| Jobs | Receipt parsing, rollups, exports | Purchases are typed; a photograph waits (D42) |
| External API | Tools, a future MCP server, approvals (08, D15, D24) | None; every change is made in an app |
| Sensors | Series over MQTT (05, D10) | Meters are read and typed by hand |
| Remote access | A relay for devices away from home, a public name and certificate (D28) | Phones that share an active VPN meet through it; the others do not synchronise across networks, except by a bundle carried by hand (12 §7.3) |
| Housekeeping | Nightly copies, labels rendered centrally, exchange-rate refresh | A bundle exported from a phone; labels drawn on the phone; rates typed or fetched by a phone |

"Optional for good" is to hold in the code: the core has no notion of a hub.
A hub is a device with roles, and the roles are settings, so the same program
runs with or without them.

## 4. What phones alone have to do

- **The archive.** With no hub, the full log lives on the phones. A year is
  about 0.3 GB of log and 0.4 GB with photographs (10 §4), which fits them.
  Decided (D47): all phones are equal and every phone keeps the full log while
  it fits; pruning (D30) begins at a threshold on each phone instead of at a
  hub's snapshot. The threshold (D52): 1 GB or a tenth of the free storage,
  whichever is smaller.
- **Pairing.** Two phones, a code, and a safety code compared by the people
  holding them (12 §7.6). There is no token and no one-time code from an
  administrator's hub (06 §7).
- **Falling behind.** A phone builds a snapshot from its state tables and the
  vector clock of the retained log prefix when it is about to prune at the D52
  threshold, or when a returning peer asks for one; the compressed snapshot has
  the format of 06 §5.5. A device returning after a long absence takes a snapshot
  from any peer that has one. A late event behind a pruned range is rebased from
  any peer that still holds that key's history; when none does, it becomes a
  conflict for a user (D54, below).
- **Backups.** R6, a week of work surviving a wiped phone, rests on three
  things: an event reaching a second phone within the week (the windows of 12
  §7.3); an encrypted bundle exported to a place the user chooses, by hand or
  by the periodic job into a folder (one shim); and more than one phone.
- **Photographs.** A photograph exists on the phone that took it until a peer
  fetches it. 06 gives blobs a path over HTTP only; the synchronisation engine
  gets a blob transfer over the connection between devices.
- **Time.** The hybrid logical clocks already tolerate a phone's clock
  (02 §10).

### Conflicts a user decides (D54)

Most merges resolve themselves by the rules of 02 §11. Two cases cannot be
settled on a phone alone: a late count whose key history no peer holds, and a
restored phone whose new events reuse a `dev:seq` already holding different
events on a peer. The core records such a case as a *conflict* and the app
presents it as a decision; it never guesses.

The decision screen shows one conflict at a time, in the user's language and plain
language first:

- **What happened and what it affects.** Item and place by name and location
  code, the dates and the phones involved; technical fields (HLC, device id,
  hashes) are behind a "details" control.
- **What is at stake.** A timeline of the events involved, the numbers before
  and after each choice, and the effect on stock cover or a projection where
  relevant.
- **The choices, with one recommended.** The recommended choice comes first and
  is marked with one sentence saying why; every choice previews its result.
  Nothing is applied until the user confirms, and unrelated work is not blocked.
- **Help.** A short "why this happened" explanation and a link to the relevant
  device or location; the conflict waits in a "needs decision" inbox and works
  offline.

For a late count with no history: recount the shelf now (recommended; opens the
count form for that item and location), keep the current computed level and
record the late count as not applied, or wait and search for a peer or bundle
that holds the history. For a restored phone whose sequence collides: keep both
versions by moving this phone's new local events to a fresh device identity
(recommended; existing merge rules then apply, with a preview per affected
item), discard this phone's conflicting local changes (listed item by item), or
review the affected items one by one.

The chosen resolution is recorded as events (`conflict.resolve`, a new count, or
re-authored events under a fresh identity), so every phone reaches the same
state without a special merge rule.

## 5. One definition, without Python (D18, D21)

D18 made the Python models the single source and derived the rest from them.
With no Python, the source is data, and what is derived comes from a generator
written in C23:

| Source | Derived |
| --- | --- |
| `schema.sql` | The tables, on every device |
| JSON Schema files for the event payloads | C structures and their codecs; the validation |
| `projections.sql` | Nothing: it is executed as it is |
| Message catalogs, plural rules, formats | Loaded as data |

Decided (D49): JSON Schema files are the source for the payloads, and the
generator, in C23, derives the C structures, the codecs and the validation. It
also derives the physical diagrams from `schema.sql`, which is what D21 asked
the Python models for. The generator is the first thing written when
implementation starts. Written on 2026-12-17: it is `core/tools/defgen`, with
`core/schema.sql` and the payload schemas in `core/events/` beside it; the
phase-1 physical diagrams of `docs/design/db/` are its output (`core/README.md`
carries the record).

Settled (2026-12-17): every projection stays pure SQL; `projections.sql` is
executed as it is, and host code only shuttles rows (D18, D49).
Settled by the third spike (2026-12-18, 12 §13.3): the record tables'
projections are derived by the generator from the column bindings, the other
event types' are written in `core/projections.sql`, and every statement
recomputes what an event touches from the log — so the fold does not depend
on the order events arrive in. The generator prepares each statement on the
schema, and the same SQL runs on the host and on the phone.

## 6. The hub when it returns

- A service on Linux from the same core: a replica that is always on, with the
  roles of §3.
- Its libraries, under GPL-2.0-only: an HTTP server, an MQTT library, a JSON
  library and a validator. None is chosen; each is checked for its licence
  when it is. To be checked among them: the Mosquitto client library, which is
  under the Eclipse licences.
- Deployment as the owner has preferred it: containers from `archlinux:latest`,
  nginx in front, Compose with an override file for private tuning.
- It joins as a device: the same pairing, the same directory, the same
  messages. Phones that have never met it lose nothing.

## 7. Effect on the phases (01 §4)

The first version is phones only, all equal: there is no designated device, and
nothing a household has to leave switched on.

- Phase 1 runs on phones alone: the store, discovery and synchronisation
  between devices, pairing, bundles. The HTTPS transport goes, and so does the
  snapshot served by the hub. The external API (08) waits with the hub.
- Phase 2 waits: receipts read on the device are parked (D42), and the hub's
  job is parked with the hub.
- Phases 3 and 4, food and projections, are unaffected: they are folds and
  rules of the core.
- Phase 5 waits: the sensors need the hub.
- Phase 6 becomes the Android package and its signing, with the install kit for
  other households: APK files and a manifest for in-app updates live in the
  plain public repository.

## 8. What remains

No decision is open. The hub's libraries are chosen when it returns (§6), and
the generator is written when implementation starts (§5).

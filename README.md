# housecraft

A local-first household management system for a remote home: what we have, where it
is, how long it lasts, and what it will cost.

Housecraft is written for places where the network and the home server cannot be
taken for granted, where shops are far away and unusual parts take weeks to arrive,
so the household keeps deep stockpiles: food, spare parts, tools, components. Every
device holds a full working copy and works on its own. Phones merge with each
other directly; a self-hosted hub is optional and joins them when there is one.

## Modules

| Module | Answers questions like |
| --- | --- |
| Inventory | How much flour is left, and where? Have we bought the pruning shears yet, and where are they? Which self-tapping screws do we have, and how many of each? |
| Procurement | Wish list; orders paid now and delivered weeks later; a receipt from a photo or typed by hand |
| Food and kitchen | Recipes with verified yields, menu plans, nutrient balance for the family, storage rules |
| Budget | Income and expenses in several currencies, long-horizon projections, "what if I buy this?" before pressing confirm |
| Energy and utilities | Power balance and tariffs, generator fuel, outages, water, heat |

## What shapes the design

- Offline first: a full working copy on every device; sync directly between
  devices that share a network, or through an encrypted file bundle.
- One append-only event log; every report is a derived view.
- A receipt is entered once and updates stock, price history and the ledger.
- Localized from the first line: Russian and English, locale per user.
- An open, versioned API, ready for an MCP server; every change made through it by a
  tool waits for a user's approval.
- Household facts are data, never code.

## Status

Implementation is under way (spikes 1–3 are recorded below). Everything below is a
working draft; the decision log in the overview says what is settled.

The experiments planned for a real phone (Fennec's persistent-storage prompt,
installation, OPFS with SQLite-WASM, a WebRTC data channel) were run on a baseline
device; the measurements and what follows from them are in the architecture
document, section 3.4. Research the same day showed what a browser cannot do for
this system: a page cannot be found or waited for on a network, and the baseline
device computes at about a hundredth of a desktop core. The web client is parked.
The client is a native Android app in C23, with LVGL on SDL3 for the interface.
The hub is parked as well: in C23 on the same core as the app when it returns,
and optional for good. Receipts read on the device or on the hub are parked too;
purchases are typed for now. For now there are phones only, synchronising with
each other directly. Implementation has started: the first interface spike
(12 §13.1) ran on the host and on the baseline device; the record, with the
numbers, is in `docs/design/12-native-client.md` — its one open question,
the Android keyboard on focus, is resolved there — the code in `client/`.
A second round the same day put the font into RAM and moved the flush onto a
GLES2 renderer texture scaled up from 360×640: on the baseline device the
first paint fell from ~26 s to ~0.25 s and a scrolled frame to ~35 ms
average; the "seconds to decode a tiny image" of the first round turned out
to be the font, not the PNG. That low-resolution scaled-texture optimization
is parked (D66): the interface renders at the window's pixel resolution with
its layout and fonts scaled by the display density. The core tree has begun
the same way: `core/` holds the single
definitions — `schema.sql`, the JSON Schema payloads and the D49 generator
that derives the physical diagrams and the C codecs from them — with its
own record in `core/README.md`. The second spike ran the same day
(12 §13.2): on the baseline phone and an Android 16 guest, two devices
find each other with a sealed announcement, connect and synchronise
events with no hub in existence — 18 meetings in three hours with the
phone's screen off, the app's part a few hundred milliseconds of processor
time; whether a knock wakes a suspended phone is still to be measured.
libsodium (ISC) entered for the sealing, vendored in `third_party/`. The third spike began the
next day (12 §13.3), with its storage part: the events live in the core's
store — SQLite bundled from sqlite.org, the schema and the projections in
the core, the generator deriving the record tables' SQL from the column
bindings — and the fold recomputes what an event touches from the log, so
the order events arrive in does not matter. On the baseline phone and the
Android 16 guest two devices held 3,800 events alike after 53 sessions, none
failed; the phone folds an event in 0.28 ms and takes a thousand in 0.85 s.
The core's tests run on the phone. The bundle came the same day: the log in
a file under a passphrase, read back only when the whole of it has proved
intact — on the phone 301 events out in 1.2 s and back in 1.3 s, and a
device restored from an old bundle goes on at a sequence of its own above
what it lost. The mock data generator came with the spike (14): one seeded
engine for profiles of 247 events to 3.6 million, byte-identical on the host
and on the phone, and set-up as proposals a user approves. Its first week
found three defects in the store — an event over 8 KiB refused, and two fold
statements that scanned the log for every event — and a week of 7,300 events
now folds in 1.7 s on the host and 6.1 s on the phone. Then pairing: every
session between devices runs over TLS (mbed TLS under the GPL option) and is
authenticated by a handshake both sides sign with Ed25519 device keys,
trusted by the synchronised device directory alone; a device in no
directory is refused. The baseline phone and the guest paired with a code
and a safety number that read the same on both, the household key went
over, and an empty session between them now costs 139–266 ms against 21–52
ms on plain TCP. Events are signed individually by their authoring device
(D60), pairing and the household backup live under More → Family and devices, clock skew beyond 30
minutes is refused and recoverable (D62), and transform lots and lot/unit
lifecycles are explicit and soft-deleted (D63, D64). The interface speaks
Russian and English through the core's message catalogs and ICU4C (D55):
per-language strings, CLDR plurals, number, date and money formats, full
Unicode case folding; the language switch lives under More → Language.
Snapshots are state-plus-clock files compressed with zstd; a phone prunes
its log at the D52 threshold (1 GB or a tenth of the free storage), folds
later events over the snapshot baseline, and a sequence collision is
recorded as a conflict for the user to decide on the Sync tab (D52, D54) and
shows as plain-language, one-at-a-time conflict cards under More.
Orders are first-class: create an open order, pay into the per-currency
in-transit account, deliver later in whole or in part out of it; a basket
is confirmed once (order, payment, delivery and stock in one group), and
single-item purchase goes the same way (D23, 07 §2–4). The ledger keeps
currencies separate, converts to the preferred currency through recorded
exchange rates, shows locked money apart from available balances, and the
what-if preview folds an extra expense stream into the baseline within
150 ms (D65); the purchase review previews it before confirming. Duplicate kinds
merge through redirects (names, aliases and stock resolve to the survivor)
and the shared picker suggests kinds while typing (fuzzy matches included),
creates unknown kinds inline, and Items and places (under More) creates kinds
and locations and renders SVG storage labels with a QR code of the place id
(02 §5). Backups export through the Android share sheet to a place the user
chooses, and the backup page can enable a daily encrypted copy into the app's
folder (13 §4). The growth measurements of 10 §7 are recorded:
the year profile's bytes and fold time, snapshot build/adopt and the
five-language 18,000-kind search latency on the host and the baseline
phone; what-if is 1.26 ms a preview on the phone (10 §7). The interface was
redesigned around four household destinations (D67): Stock (search-first
list, item page with contextual Recount, Used/wrote off, Received, Move and
Buy more, rare operations collapsed), Shop (shopping list, real purchase
cart with review and confirmation, orders in transit), Money (readable
overview, spending, secondary transfer/rate/what-if pages) and More (first-run
setup, accounts and categories, Items and places, Family and devices, backup,
pairing, conflicts, collapsed diagnostics). Pages are built lazily with a
back stack, internal ids stay out of the flow, every Item/Place/Account/Currency
field is autocomplete, dates use pickers and localized ICU short dates, and
destructive actions confirm. A follow-up UI/UX review on 2026-12-21 fixed the
defects it found — localized ledger origins, working what-if prefill and
readable results, unit/currency captions and formatting, styled pickers with
chevrons and all choices on focus, dialog back handling and danger styling,
backup file picking and inline statuses, stock context and over-write-off
warnings, and account/category and device layouts (docs/design/ui/README.md).
The same day the place and input pass (D68) made every place view a tree of at
most 12 levels, added moving a place with its whole subtree, moved environment
to enclosing places (with fridge/freezer containers as the explicit exception),
and replaced native popup dropdowns with titled selection sheets: options are
listed first, places are an indented tree, search appears in the sheet and
raises the keyboard only when tapped, and numeric fields ask for the integer or
decimal numpad (docs/design/ui/README.md, v4).
The interface model and its Salt wireframes are generated from
`client/ui/model.json` and checked by `client/check.sh`. All writes still pass through the core's
`hc_view` and `hc_action` (stock counts, receipts, write-offs, moves, unit
moves, lot openings, purchases/baskets, stock transforms, wishes, merges,
kind/location/currency/unit/account setup); a fresh store can be set up from
the UI, and backups export/import encrypted bundles from the backup page. Device
acceptance of phase 1 ran on the baseline phone and the Android 16 guest on
2026-12-20: a day's shopping with its what-if preview, a late-delivery order
followed through partial and full delivery, a stock count and a one-item
purchase, a location label, the share-sheet and daily scheduled backups, a
bundle restored on a fresh installation, and pairing between the devices;
the defects the devices found — the pairing timeout, the missing safety
number on a restored side, and an order-line id the Orders form could not
show — are fixed.

- [Overview: goals, scope, phases, decisions, open questions](docs/design/01-overview.md)
- [Domain model](docs/design/02-domain-model.md)
- [Food and nutrition](docs/design/03-food-and-nutrition.md)
- [Budget and expense projections](docs/design/04-budget-and-projections.md)
- [Energy and utilities](docs/design/05-energy-and-utilities.md)
- [Architecture: storage, sync, transports, security, hub, deployment](docs/design/06-architecture.md)
  (the parked web client)
- [Procurement: orders, late delivery, receipts from a photo, imports](docs/design/07-procurement.md)
- [External API: contract, scopes, approvals](docs/design/08-api.md)
- [Localization](docs/design/09-localization.md)
- [Growth model: one year, ten years under a weekly shopping run](docs/design/10-growth-model.md)
- [Web client research: reachability, relays, compute and receipts in the browser](docs/design/11-web-client-research.md)
- [Native client in C23: what stays, what changes, finding devices, the licence, decisions and spikes](docs/design/12-native-client.md)
- [One core, an optional hub: the core shared by the app and the hub, the hub's roles, phones alone](docs/design/13-shared-core-and-hub.md)
- [Mock data: the generator and its scenarios — events, not rows, at every scale](docs/design/14-mock-data.md)
- [Relational model: entity-relationship diagrams](docs/design/db/README.md)
- [Interface: PlantUML Salt wireframes of the redesigned task-based client (D67)](docs/design/ui/README.md)
- [Core: the single definitions and the D49 generator](core/README.md)

## Standing constraints

- Client: a native Android app in C23, with LVGL on SDL3 for the interface; no
  web technologies in the interface; Java only for thin shims.
- Phones only for now, fully offline, synchronising directly with each other.
- The hub is parked and optional for good: C23 on the same core as the app when
  it returns; containers start from `archlinux:latest`; nginx in front; Docker
  Compose with an override file for private tuning.
- GPL-2.0-only: a library is linked only under a licence that mixes with it.
- The browser client is parked. Its constraints are kept with its record in the
  architecture document: Firefox (desktop), Fennec F-Droid (Android) and
  Chromium as targets, plain JavaScript without third-party scripts or CSS, and
  SQLite-WASM as the approved exception.

## License

GPL-2.0-only, see [LICENSE](LICENSE).

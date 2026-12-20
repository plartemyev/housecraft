# Housecraft — overview

Status: draft v8 (2026-12-20). The decision log (§7) records what is settled; §8
lists what is open and deferred.

## 1. Purpose

Housecraft serves a household on a remote property: several buildings, harsh
winters, backup power, water from a well, a boat and engines to maintain. Power can
be out for days. The nearest shop is far away, and an unusual spare part (a
washing-machine belt, for instance) can take weeks to arrive after ordering. The
household therefore keeps deep stockpiles: food, spare parts, tools, electronic
components, diagnostic equipment.

The system must answer, on any device, with or without connectivity:

- How much wheat flour do we have left, where is it, when does it run out?
- Have we bought the pruning shears yet, and where are they stored?
- Which varieties of self-tapping screws do we have, and how much of each?
- We paid for a part three weeks ago — has it arrived, and where is it? How much of
  our money is locked in orders that have not arrived?
- What did we earn and spend — in several currencies — and what will the next month,
  year, ten years cost?
- If I buy this today, once a week, every day: what does it do to the projections?
- What is the electrical power balance, what does energy cost per zone, how long
  would the fuel on hand last?

Audience: one household first; then anyone interested. Consequence: nothing about a
household may be hard-coded. Household facts are data, and this household's own facts
are not in the repository at all (§9).

## 2. Goals and non-goals

Goals

- G1. Full function offline. Days without power or network are a normal mode, not a
  failure case: record purchases in town, count stock in a cold cellar, log generator
  runs by phone light.
- G2. One fact, one entry. A receipt updates stock, price history and the ledger.
  Cooking a menu deducts stock. A generator run deducts fuel and adds hours.
- G3. Every thing has a place and the system can tell where it is. Physical labels
  mirror the location tree in the database.
- G4. Money projections built from real consumption and replacement cycles, with
  assumptions that are visible, sourced and editable.
- G5. A balanced family menu baseline derived from institutional catering literature
  and scaled to the family.
- G6. Installable by another household without our data, our language or our
  currency being assumed.

Non-goals (for now)

- N1. Multi-tenant hosting or a public service. One installation is one household.
- N2. iOS/Safari support, Electron. Native Android apps left this list on
  2026-12-16 (D35).
- N3. Public exposure of the service on the internet.
- N4. Real-time collaborative editing of one screen. Devices merge; they do not
  co-edit.
- N5. A hub in the first version, and any client but the Android app: phones
  only, synchronising directly (D41, D44).
- N6. Medical or dietary prescriptions. The nutrition module informs; it does not
  diagnose.

## 3. Principles

1. **Local-first.** Every device holds a complete working copy and is fully
   functional on its own. Synchronisation is background plumbing, never a
   precondition for work.
2. **Events are the record; everything else is a view.** All changes go into an
   append-only operation log. Stock levels, balances and projections are folds over
   that log. Mistakes are corrected with new events, never by rewriting history.
3. **One fact, one entry point** (G2).
4. **Honest locations.** Goods land in an *inbox* when they arrive and are moved to
   their storage place when put away. Stock levels drift; periodic counts by location
   are part of the workflow.
5. **Transparent arithmetic.** Every projected number traces to named assumptions.
6. **Data stays on the property.** No third-party cloud by default. Anything that
   leaves is encrypted. The inventory of a remote home is sensitive.
7. **Generic core, personal data.** Schemas and logic are generic; kinds, locations,
   norms, recipes and people are records.
8. **Data over code.** Recipes, norms, yields, categories, currencies, horizons and
   languages are records and files, never branches in code.
9. **Define once, derive the rest.** Each concept has one definition; schemas,
   diagrams and validation are generated from it (13 §5).
10. **Tools propose, people dispose.** An edit arriving through the API from a tool
    waits for a user's approval (08 §3).
11. **Localized from the first line.** Russian and English from the start; locale per
    user; other languages later without redesign (09).
12. **Smallest thing that works per phase.** No speculative flexibility.

## 4. Capability map and phases

| Phase | Scope | Acceptance |
| --- | --- | --- |
| 0 | Design | This document set; decisions closed |
| 1 | Core: local store and sync between phones (discovery, direct connection, bundle); snapshots and log pruning; inventory with labels; orders and deliveries, single and basket entry; ledger with several currencies, locked money and the what-if preview; kind merge and fuzzy suggestions; Russian and English interface; backups | A day's shopping typed on the phone with no hub in use; a late-delivery order followed end to end; what-if in under 150 ms; growth measurements recorded (10 §7) |
| 2 | Receipts: photo capture, jobs on the hub, the optional local vision model | A photographed receipt confirmed with few corrections; manual entry untouched |
| 3 | Food: yields, recipes, menus, norms and adequacy checks, storage rules; the cookbook data, yield tables first | A week's menu deducts stock gross-to-net and flags allergens and shortfalls |
| 4 | Projections: all components, scenarios, plan against actual | Every horizon from one month to ten years, reviewed monthly |
| 5 | Utilities: meters, zoned tariffs, outages, fuel, water, heat; MQTT ingestion | Cost per zone; outage statistics; a freeze alarm |
| 6 | Packaging: APK files in the public repository with a manifest for in-app updates from the same repository; an install kit for other households | A second household installs and updates from the public repository alone |

Phase order accepted on 2026-12-16. The client changed the same day (D35) and
the hub was parked (D44): phase 1 runs on phones alone, without the HTTPS
transport, the hub's snapshot or the external API; phases 2 and 5 wait. The
spikes of 12 §13 come before phase 1 (13 §7).

## 5. Assumptions

- A1. The hub is one always-on machine on the house UPS; it is almost never down.
  Clients work without it regardless. Parked with the hub (D44).
- A2. Up to about ten devices. Users are not always on the premises and the internet
  fails from time to time; local-first remains the doctrine.
- A3. Concurrent conflicting edits are rare. Correct totals matter more than live
  presence.
- A4. Locale, currencies, tariff structure, horizons and norm sources are
  configuration. The first household's choices are its own business (§9).
- A5. Phones are the main input device; laptops and the desktop are parked
  (D41).
- A6. Metering and temperature sensors arrive later, over MQTT or HTTPS; they
  wait for the hub (D44).
- A7. Devices reach the hub through a private VPN. The network is nevertheless
  treated as public (06 §7). Parked with the hub (D44).
- A8. The repository is public. The household's own facts and copyrighted sources
  live in a git-ignored folder.
- A9. Licence: GPL-2.0-only (`LICENSE`; D39).
- A10. The hub has a hostname of its own, and its certificate comes from a public
  certificate authority. Parked with the hub (D44).
- A11. Scale follows the growth model: about a thousand purchased lines a week,
  mostly consumed within the week (10).

## 6. How the documents fit together

| Document | Scope |
| --- | --- |
| [02 Domain model](02-domain-model.md) | Vocabulary, records, events, merge rules, invariants. Normative for the rest |
| [03 Food and nutrition](03-food-and-nutrition.md) | Recipes, yields, menu plans, nutrition baseline, the 1980 field cookbook as a data source |
| [04 Budget and projections](04-budget-and-projections.md) | Ledger, currencies, locked money, projection engine, what-if preview, scenarios |
| [05 Energy and utilities](05-energy-and-utilities.md) | Power balance, fuel, outages, water, heat, sensor ingestion |
| [06 Architecture](06-architecture.md) | Client storage, single definitions, sync, transports, security, hub, deployment, verification (the record of the parked web client) |
| [07 Procurement](07-procurement.md) | Wish list, orders paid before delivery, receipts from a photo, imports and the sorting queue |
| [08 External API](08-api.md) | Contract, scopes, proposals and approvals, readiness for an MCP server |
| [09 Localization](09-localization.md) | Languages, formats, localized data, process, languages to come |
| [10 Growth model](10-growth-model.md) | One year and ten years under a weekly thousand-line shopping run; retention |
| [11 Web client research](11-web-client-research.md) | Why the browser client cannot be found or wait on a network, a public relay, an installation without a hub, compute and receipts in the browser; the record behind D35 |
| [12 Native client](12-native-client.md) | The native Android client in C23: what stays, what changes, LVGL on SDL3, finding devices, the job that synchronises, the licence, decisions, open questions, spikes |
| [13 One core, an optional hub](13-shared-core-and-hub.md) | The core in C23 shared by the app and the hub; the hub's roles, each optional; what phones do alone; the phases without a hub |
| [db/ Relational model](db/README.md) | Entity-relationship diagrams (PlantUML) and what is generated |
| [ui/ Interface model](ui/README.md) | PlantUML Salt wireframes of the redesigned task-based native client (D67) |

## 7. Decision log

| # | Decision | Status | Details |
| --- | --- | --- | --- |
| D1 | Local-first: a full working copy on every device; the hub is the usual meeting point, never a precondition | Accepted | 06 §2 |
| D2 | Append-only event log; per-device sequence numbers and hybrid logical clocks; vector clocks for sync | Accepted | 02 §10–11, 06 §5 |
| D3 | Client store: the official SQLite-WASM build over OPFS in a dedicated worker; `localStorage` for UI preferences; Cache API for the shell. Approved exception to the no-third-party frontend rule (2026-12-16) | Accepted | 06 §3 |
| D4 | Transports from the start: HTTPS to the hub; WebRTC data channel with hand-carried descriptions; encrypted file bundle. Iroh dropped | Accepted | 06 §6 |
| D5 | Hub: FastAPI with SQLModel (one definition for tables, validation and OpenAPI), SQLite in WAL mode, poetry, `archlinux:latest` containers, nginx, Docker Compose with a private override file. No Django | Superseded (D43) | 06 §8 |
| D6 | The network is treated as public: TLS with verified certificates, device tokens and keys, DTLS and fingerprint checks between devices, encrypted bundles | Accepted | 06 §7 |
| D7 | Double-entry ledger; orders and deliveries bridge stock and money | Accepted | 04 §2, 07 §3 |
| D8 | The 1980 field cookbook is the primary source for norms, yields and recipes — as data, never code. Disagreements with other sources go into a register and are parked until debated | Accepted | 03 §4, 03 §6 |
| D9 | The cookbook corpus is a separate dataset; the scan stays outside git; only cited facts are public | Accepted | 03 §6.5 |
| D10 | Sensor series live on the hub only; clients get rollups; MQTT is the planned ingress | Parked (D44) | 05 §4 |
| D11 | Full localization from the design stage; Russian and English shipped; locale per user | Accepted | 09 |
| D12 | Amounts in their own currency; exchange rates as data for the day the money moved; a pluggable provider with a readily available international feed first | Accepted | 04 §2.4 |
| D13 | Orders are first-class: order → payment → delivery, possibly weeks apart | Accepted | 07 §2–3 |
| D14 | Receipt capture: photo → job on the hub → confirmation by a user; single and basket entry always available; the vision model is optional and local | Parked (D42, D44) | 07 §4–5 |
| D15 | Versioned external API from the start, designed for a future MCP server; every tool edit is a proposal until a user approves it | Parked (D44) | 08 |
| D16 | What-if preview computed on the device from the same projection function, before confirm | Accepted | 04 §5 |
| D17 | Projection horizons 1, 3, 6 months and 1, 2, 3, 5, 10 years by default; configurable | Accepted | 04 §4.1 |
| D18 | Define once, derive the rest: SQLModel → schema, OpenAPI, diagrams; JSON Schema for payloads; projections in SQL shared by both engines | Accepted; revised (D49) | 06 §4 |
| D19 | Public repository; household facts and the book in a git-ignored folder; the owner reviews before every commit | Accepted | §9 |
| D20 | The "Power of Ten" rules are applied liberally and kept as an ideal | Accepted | 06 §16 |
| D21 | Conceptual model in hand-written PlantUML (information-engineering notation); diagrams of the physical schema are generated from the models | Accepted; revised (D49) | db/README |
| D22 | Norm rows: the cookbook first; where it has none, rows of a national normative document, marked provisional; where none exist, coefficients derived from the adult row — a subject of later research | Accepted | 03 §4.1 |
| D23 | Money paid for undelivered goods sits in *in transit* and is shown as locked: separate from available balances, with the age of every open order | Accepted | 04 §2.5 |
| D24 | Proposals are approved in the app by a user; module tokens and agents never approve, through the API or otherwise | Accepted | 08 §3 |
| D25 | Storage labels print in one language, with the name optional; the location code is mandatory and always contains digits | Accepted | 02 §5 |
| D26 | An import proposes at most 1,000 items; proposals expire after 90 days unless decided | Parked (D44) | 08 §7 |
| D27 | Each user has a preferred currency, the unit of that user's reports and projections; an installation default serves everything that has no viewer | Accepted | 04 §2.4 |
| D28 | The hub gets its own hostname; certificates from a public certificate authority, renewed automatically at nginx | Parked (D44) | 06 §7 |
| D29 | Back office: the app's own admin screens and a command line. No field-level encryption at rest in the first version | Parked (D44) | 06 §7–8 |
| D30 | Retention: the hub keeps the full log; clients keep state and the events since the latest snapshot. A snapshot carries a vector clock; late events behind it are rebased from hub history. A detail tier is designed and optional | Accepted; revised (D52) | 10 §6, 06 §5.5 |
| D31 | Languages after the first release: Chinese, French, Dutch, Arabic, Portuguese. The design accommodates them now | Accepted | 09 §12 |
| D32 | Accounts are per currency; spending may take an account negative. The overview shows total available in the viewer's preferred currency with the rate date; cross-currency settlement is a transfer between accounts at the rate of the transfer date | Accepted | 04 §2.2, 04 §2.4 |
| D33 | Client database: SQLite-WASM over the `opfs-sahpool` VFS, which needs no COOP/COEP headers and commits a single entry in about 50 ms on the baseline device; one tab owns the database at a time, elected with a Web Lock | Parked (D35) | 06 §3.1, 06 §3.4 |
| D34 | Support floor: Android 7 with Fennec 143, the oldest engine the client meets; speed is judged on such a device | Accepted | 06 §3.4, 12 §4 |
| D35 | The web client is parked and the next client is designed as a native Android app: no web technologies in the interface, C wherever possible; 06 stays as the record of the web design | Accepted | 11, 12 §1 |
| D36 | Interface of the native client: LVGL on SDL3, written in C; a screen reader is not available for it | Accepted | 12 §6 |
| D37 | Devices find each other on every network, discreetly: on a shared network by DNS-SD or a broadcast datagram, by Wi-Fi Aware where it exists, otherwise by an explicit introduction; a plain connection with TLS and a handshake signed with the device keys | Accepted; revised (D46) | 12 §7 |
| D38 | Synchronisation while the app is closed: a job scheduled by the system, periodically, light on the battery; its last clause is taken back by D45 | Accepted; revised (D45) | 12 §7.3 |
| D39 | Licence: GPL-2.0-only; a library is linked only under a licence that mixes with it | Accepted | 12 §8 |
| D40 | Shims in Java only, none in Kotlin, as little as necessary: the Kotlin runtime is Apache-2.0 and does not mix with D39 | Accepted | 12 §5, §8 |
| D41 | Desktop and laptops: the C application and the web client are parked | Accepted | 12 §4 |
| D42 | Receipts read on the device are parked; a purchase is typed, one item or a basket | Accepted | 12 §9 |
| D43 | The hub is in C23 on the same core as the app; Python, poetry, SQLModel and FastAPI are out; D5 is superseded | Accepted | 13 §1–2 |
| D44 | The hub is parked: phones only, synchronising directly. It returns later and stays optional; every function works without it | Accepted | 13 |
| D45 | A listener kept by a foreground service that holds no wake lock while idle; the user exempts the application from battery optimisation, and then the listener shows no persistent notice wherever the platform allows none | Accepted | 12 §7.3 |
| D46 | Discretion: look unremarkable; our own implementation, which takes the ideas of other software and none of their mechanisms | Accepted | 12 §7.2 |
| D47 | All phones are equal, and each keeps the full archive | Accepted; revised (D52) | 12 §7.3, 13 §4 |
| D48 | C++ inside third-party code is acceptable, through its C interface | Accepted | 12 §8 |
| D49 | `schema.sql` and JSON Schema files are the single source; a generator in C23 derives the C structures, the codecs, the validation and the physical diagrams. D18 and D21 revised | Accepted | 13 §5 |
| D50 | Messages between devices are JSON | Accepted | 13 §2 |
| D51 | Every phone knocks every 15 minutes, whenever it has a local network or an active VPN interface, and at once when such an interface appears | Accepted | 12 §7.3 |
| D52 | A phone keeps the full archive until its database passes 1 GB or a tenth of the free storage, whichever is smaller. D30 revised | Accepted | 13 §4 |
| D53 | When a peer is missing: a slow search on any VPN or local network, at most once in twelve hours, one address at a time from the phone's own address outward in both directions; and a button, shown only while a peer is missing, for a broadcast or an aggressive search behind a warning and a confirmation. No list of the household's VPNs | Accepted | 12 §7.3 |
| D54 | Conflicts that sync cannot resolve mechanically are presented to a user for decision, in plain language, with affected values, a recommended option and a preview of every alternative; the decision is recorded as events | Accepted | 13 §4 |
| D55 | Localization: ICU4C bundled with subset data supplies locale rules and formats; message catalogs remain ours | Accepted | 09, 12 §8 |
| D56 | Mock data: one generator engine serves all its consumers — interface development, merge fixtures, the growth measurements, restore and bundle tests | Accepted | 14 §1 |
| D57 | Mock data: the generator emits event bundles, and API operations for household setup — storage locations and the like, through the proposal rule of 08 §3; no folded databases as artifacts | Accepted | 14 §3–4, 08 §3 |
| D58 | Mock data: scenarios are generated, not hand-written — generic scenarios from realistic rules with seeded randomness, reproducible byte for byte from (generator version, rules, seed) | Accepted | 14 §2 |
| D59 | Receipt-photo placeholder blobs in the mock data are parked with phase 2 | Accepted | 14 §4 |
| D60 | Every event is signed by its authoring device with Ed25519; the envelope carries `sig`, verified against the device directory (a device's own signed `device.upsert` enrolls its key) | Accepted | 02 §10.1, 12 §7.6 |
| D61 | A group larger than one message or the page's event capacity is split across messages; the fold tolerates partial groups | Accepted | 02 §10.2, 12 §13.3 |
| D62 | Clock skew: a session or event more than 30 minutes ahead of the local wall clock is refused and warned; the user can open time settings and repair this device's unsynced future-stamped events | Accepted | 06 §5.2, 12 §7.6 |
| D63 | `stock.transform` output lots are explicit `lot.upsert` events in the same group; an output names its lot id and bulk outputs omit it | Accepted | 02 §4.1, §6.1 |
| D64 | Lots and units created by delivery lines are soft-deleted when their latest creator is tombstoned or reassigned, and revived by a later creator; both old and new ids are recomputed | Accepted | 02 §4.1–4.2, §7.2 |
| D65 | What-if preview budget raised from 50 ms to 150 ms on the baseline phone; performance remains a goal | Accepted | 04 §5.2 |
| D66 | Low-resolution rendering with a GPU-scaled texture is parked; the interface renders at the window's pixel resolution with layout and fonts scaled by the display density | Parked (2026-12-20) | 12 §13.1 |
| D67 | Interface redesign for the household user: four bottom destinations (Stock / Shop / Money / More), task-based detail pages with a real page stack, plain household wording, shared autocomplete pickers, explicit prefilled defaults, review/confirmations for writes and destructive actions, optional/advanced sections collapsed by default, first-run setup, and catalog/diagnostics moved to More; all v1 review findings fixed. A follow-up UI/UX review (2026-12-21) fixed the remaining defects, and the interface model is now generated from `client/ui/model.json` by `client/tools/uigen.c` and verified by `client/check.sh` (ui/README.md, v4) | Accepted (2026-12-20) | ui/README, ui/*.puml, client/ui/model.json |
| D68 | Storage places are a tree of at most 12 levels, presented as a tree everywhere (catalog, selectors, item paths); moving a place moves its whole subtree with everything inside. Environment is set on enclosing places (site, building, room, vehicle) and inherited by furniture, equipment and ordinary containers; a special fridge or freezer container may set cool or freezer explicitly. Numeric fields ask for the integer or decimal numpad; selectors open a titled selection sheet whose options are listed first and whose search field raises the keyboard only when tapped | Accepted (2026-12-21) | 02 §5.1, ui/README (v4) |

D3, D4 and D33 describe the web client's storage and transports; they stay as
its record and are not built while it is parked (D35), and D33 stays parked
until the web client returns. D34 is accepted: the Android 7 floor carries over
to the native client (12 §4). The rows parked with the hub return with it, or
are revised then. D18, D21 and D30 were re-decided without Python and without a
hub (D49, D52); D37 was revised by D46 (a private announcement, not DNS-SD),
D38 by D45 and D47 by D52; their rows keep the original text.

## 8. Open and deferred

The client and the hub both changed on 2026-12-16 (D35, D43, D44); D36–D55
are decided, and the mock data generator was decided on 2026-12-17 (D56–D59,
14); event signing was decided on 2026-12-18 (D60), clock skew, transform
lots and lot/unit lifecycle on 2026-12-19 (D62–D64), and the low-resolution
render with a scaled texture was parked on 2026-12-20 (D66), and the
interface was redesigned around four household destinations (D67). What remains are
checks, which the spikes and the first linking of each library settle:
whether each phone's network chip
wakes it for a knock and what the listener costs (12 §7.3) — answered in
light doze for the baseline device (12 §13.2), open for deep sleep and a
real battery; the multicast
address and port of the private announcement (12 §7.2), chosen; the C++ runtime of
third-party engines against GPL-2.0-only (12 §8) — ICU4C settled on
2026-12-19, the parked inference engines wait with D42; the hub's
libraries, when it returns (13 §6).

Implementation, and the spikes of 12 §13 in that order (the fourth is parked
with D42), started on 2026-12-17 with the owner's go-ahead: the first spike
(12 §13.1) ran on the host and on the
baseline device; the IME question it left open is recorded there; the
core's single definitions were written — `core/schema.sql`, the payload
schemas and the D49 generator (`core/README.md`), with the phase-1 physical
diagrams generated from them; and the second spike (12 §13.2) ran on the
baseline device and an Android 16 guest: two devices find each other,
connect and synchronise with no hub, met 18 times in three hours with the
phone's screen off, and the announcement's address and port are chosen.
The phone did not suspend in that run, so whether a knock wakes a sleeping
phone is still to be measured; what else the spike could not exercise is
listed in its record. The third spike (12 §13.3) started on 2026-12-18:
the store — SQLite bundled, the schema and the projections in the core, the
fold independent of the order of arrival — runs on the host and on the
baseline device, where two devices held 3,800 events alike after 53
sessions. Its bundle followed: the log in a file under a passphrase, read
back whole or not at all, and a restored device that never reuses a sequence
number it lost. The same day the mock data generator (14) and pairing:
every session between devices runs over TLS and is authenticated by a
handshake both sides sign with their device keys, trusted by the device
directory alone; the baseline phone and the guest paired with a code and a
safety number (12 §13.3), with the pairing UI added on 2026-12-18. Parked
with the web
client: D3,
D4, D33 (until the web client returns) and the browser parts of 06 §15. Parked
with the hub: D10, D14, D15, D26, D28, D29, the external API (08) and phases 2
and 5. The findings behind the web client's parking are in 11. Parked by the
owner's decision:

- Benchmarks of the vision model on the hub: Vulkan against CPU, and the choice of
  model.
- The first implementation spike of the parked web client (06 §15), and the
  growth measurements of 10 §7 (on the native client).
- The low-resolution render with a GPU-scaled texture (D66); the interface
  renders at the window's pixel resolution in the display density.
- Research: deriving age-specific nutrition norms as coefficients of adult norms
  (D22).
- Implementation choices: meter and sensor hardware classes and the on-site MQTT
  broker with buffering (05 §6); product details left to the build, such as
  photographing goods during sorting and entry aids (07 §9).
- Reference-data checks: confirming the EAEU allergen list (03 §4.5) while
  preparing seed data.

## 9. Public repository, private household (D19)

The repository is public from the start. Everything specific to the household — who
is in it, where it is, what hardware it runs, what it earns, the scan of the cookbook
— lives in a folder that git ignores. The design documents describe the system and
use generic examples. Before every commit the owner reviews the working tree.

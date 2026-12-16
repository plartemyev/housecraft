# Housecraft — overview

Status: draft v4 (2026-12-16). The decision log (§7) records what is settled; §8
lists what is deferred.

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
- N2. Native mobile apps, iOS/Safari support, Electron.
- N3. Public exposure of the service on the internet.
- N4. Real-time collaborative editing of one screen. Devices merge; they do not
  co-edit.
- N5. Medical or dietary prescriptions. The nutrition module informs; it does not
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
   diagrams and validation are generated from it (06 §4).
10. **Tools propose, people dispose.** An edit arriving through the API from a tool
    waits for a user's approval (08 §3).
11. **Localized from the first line.** Russian and English from the start; locale per
    user; other languages later without redesign (09).
12. **Smallest thing that works per phase.** No speculative flexibility.

## 4. Capability map and phases

| Phase | Scope | Acceptance |
| --- | --- | --- |
| 0 | Design | This document set; decisions closed |
| 1 | Core: local store and sync (HTTPS, WebRTC, bundle); snapshots and log pruning; inventory with labels; orders and deliveries, single and basket entry; ledger with several currencies, locked money and the what-if preview; kind merge and fuzzy suggestions; Russian and English interface; API v1 with proposals; backups | A day's shopping typed on the phone with the hub switched off; a late-delivery order followed end to end; what-if in under 50 ms; growth measurements recorded (10 §7) |
| 2 | Receipts: photo capture, jobs on the hub, the optional local vision model | A photographed receipt confirmed with few corrections; manual entry untouched |
| 3 | Food: yields, recipes, menus, norms and adequacy checks, storage rules; the cookbook data, yield tables first | A week's menu deducts stock gross-to-net and flags allergens and shortfalls |
| 4 | Projections: all components, scenarios, plan against actual | Every horizon from one month to ten years, reviewed monthly |
| 5 | Utilities: meters, zoned tariffs, outages, fuel, water, heat; MQTT ingestion | Cost per zone; outage statistics; a freeze alarm |
| 6 | Packaging: sensor dashboards; an install kit for other households | A second household runs it from the public repository alone |

Phase order accepted on 2026-12-16.

## 5. Assumptions

- A1. The hub is one always-on machine on the house UPS; it is almost never down.
  Clients work without it regardless.
- A2. Up to about ten devices. Users are not always on the premises and the internet
  fails from time to time; local-first remains the doctrine.
- A3. Concurrent conflicting edits are rare. Correct totals matter more than live
  presence.
- A4. Locale, currencies, tariff structure, horizons and norm sources are
  configuration. The first household's choices are its own business (§9).
- A5. Phones are the main input device; laptops and the desktop do bulk work.
- A6. Metering and temperature sensors arrive later, over MQTT or HTTPS.
- A7. Devices reach the hub through a private VPN. The network is nevertheless
  treated as public (06 §7).
- A8. The repository is public. The household's own facts and copyrighted sources
  live in a git-ignored folder.
- A9. Licence: GPL-2.0 (`LICENSE`).
- A10. The hub has a hostname of its own, and its certificate comes from a public
  certificate authority.
- A11. Scale follows the growth model: about a thousand purchased lines a week,
  mostly consumed within the week (10).

## 6. How the documents fit together

| Document | Scope |
| --- | --- |
| [02 Domain model](02-domain-model.md) | Vocabulary, records, events, merge rules, invariants. Normative for the rest |
| [03 Food and nutrition](03-food-and-nutrition.md) | Recipes, yields, menu plans, nutrition baseline, the 1980 field cookbook as a data source |
| [04 Budget and projections](04-budget-and-projections.md) | Ledger, currencies, locked money, projection engine, what-if preview, scenarios |
| [05 Energy and utilities](05-energy-and-utilities.md) | Power balance, fuel, outages, water, heat, sensor ingestion |
| [06 Architecture](06-architecture.md) | Client storage, single definitions, sync, transports, security, hub, deployment, verification |
| [07 Procurement](07-procurement.md) | Wish list, orders paid before delivery, receipts from a photo, imports and the sorting queue |
| [08 External API](08-api.md) | Contract, scopes, proposals and approvals, readiness for an MCP server |
| [09 Localization](09-localization.md) | Languages, formats, localized data, process, languages to come |
| [10 Growth model](10-growth-model.md) | One year and ten years under a weekly thousand-line shopping run; retention |
| [db/ Relational model](db/README.md) | Entity-relationship diagrams (PlantUML) and what is generated |

## 7. Decision log

| # | Decision | Status | Details |
| --- | --- | --- | --- |
| D1 | Local-first: a full working copy on every device; the hub is the usual meeting point, never a precondition | Accepted | 06 §2 |
| D2 | Append-only event log; per-device sequence numbers and hybrid logical clocks; vector clocks for sync | Accepted | 02 §10–11, 06 §5 |
| D3 | Client store: the official SQLite-WASM build over OPFS in a dedicated worker; `localStorage` for UI preferences; Cache API for the shell. Approved exception to the no-third-party frontend rule (2026-12-16) | Accepted | 06 §3 |
| D4 | Transports from the start: HTTPS to the hub; WebRTC data channel with hand-carried descriptions; encrypted file bundle. Iroh dropped | Accepted | 06 §6 |
| D5 | Hub: FastAPI with SQLModel (one definition for tables, validation and OpenAPI), SQLite in WAL mode, poetry, `archlinux:latest` containers, nginx, Docker Compose with a private override file. No Django | Accepted | 06 §8 |
| D6 | The network is treated as public: TLS with verified certificates, device tokens and keys, DTLS and fingerprint checks between devices, encrypted bundles | Accepted | 06 §7 |
| D7 | Double-entry ledger; orders and deliveries bridge stock and money | Accepted | 04 §2, 07 §3 |
| D8 | The 1980 field cookbook is the primary source for norms, yields and recipes — as data, never code. Disagreements with other sources go into a register and are parked until debated | Accepted | 03 §4, 03 §6 |
| D9 | The cookbook corpus is a separate dataset; the scan stays outside git; only cited facts are public | Accepted | 03 §6.5 |
| D10 | Sensor series live on the hub only; clients get rollups; MQTT is the planned ingress | Accepted | 05 §4 |
| D11 | Full localization from the design stage; Russian and English shipped; locale per user | Accepted | 09 |
| D12 | Amounts in their own currency; exchange rates as data for the day the money moved; a pluggable provider with a readily available international feed first | Accepted | 04 §2.4 |
| D13 | Orders are first-class: order → payment → delivery, possibly weeks apart | Accepted | 07 §2–3 |
| D14 | Receipt capture: photo → job on the hub → confirmation by a user; single and basket entry always available; the vision model is optional and local | Accepted | 07 §4–5 |
| D15 | Versioned external API from the start, designed for a future MCP server; every tool edit is a proposal until a user approves it | Accepted | 08 |
| D16 | What-if preview computed on the device from the same projection function, before confirm | Accepted | 04 §5 |
| D17 | Projection horizons 1, 3, 6 months and 1, 2, 3, 5, 10 years by default; configurable | Accepted | 04 §4.1 |
| D18 | Define once, derive the rest: SQLModel → schema, OpenAPI, diagrams; JSON Schema for payloads; projections in SQL shared by both engines | Proposed | 06 §4 |
| D19 | Public repository; household facts and the book in a git-ignored folder; the owner reviews before every commit | Accepted | §9 |
| D20 | The "Power of Ten" rules are applied liberally and kept as an ideal | Accepted | 06 §16 |
| D21 | Conceptual model in hand-written PlantUML (information-engineering notation); diagrams of the physical schema are generated from the models | Proposed | db/README |
| D22 | Norm rows: the cookbook first; where it has none, rows of a national normative document, marked provisional; where none exist, coefficients derived from the adult row — a subject of later research | Accepted | 03 §4.1 |
| D23 | Money paid for undelivered goods sits in *in transit* and is shown as locked: separate from available balances, with the age of every open order | Accepted | 04 §2.5 |
| D24 | Proposals are approved in the app by a user; module tokens and agents never approve, through the API or otherwise | Accepted | 08 §3 |
| D25 | Storage labels print in one language, with the name optional; the location code is mandatory and always contains digits | Accepted | 02 §5 |
| D26 | An import proposes at most 1,000 items; proposals expire after 90 days unless decided | Accepted | 08 §7 |
| D27 | Each user has a preferred currency, the unit of that user's reports and projections; an installation default serves everything that has no viewer | Accepted | 04 §2.4 |
| D28 | The hub gets its own hostname; certificates from a public certificate authority, renewed automatically at nginx | Accepted | 06 §7 |
| D29 | Back office: the app's own admin screens and a command line. No field-level encryption at rest in the first version | Accepted | 06 §7–8 |
| D30 | Retention: the hub keeps the full log; clients keep state and the events since the latest snapshot. A snapshot carries a vector clock; late events behind it are rebased from hub history. A detail tier is designed and optional | Proposed | 10 §6, 06 §5.5 |
| D31 | Languages after the first release: Chinese, French, Dutch, Arabic, Portuguese. The design accommodates them now | Accepted | 09 §12 |
| D32 | Accounts are per currency; spending may take an account negative. The overview shows total available in the viewer's preferred currency with the rate date; cross-currency settlement is a transfer between accounts at the rate of the transfer date | Accepted | 04 §2.2, 04 §2.4 |
| D33 | Client database: SQLite-WASM over the `opfs-sahpool` VFS, which needs no COOP/COEP headers and commits a single entry in about 50 ms on the baseline device; one tab owns the database at a time, elected with a Web Lock | Proposed | 06 §3.1, 06 §3.4 |
| D34 | Support floor: Android 7 with Fennec 143, the oldest engine the client meets; speed is judged on such a device | Proposed | 06 §3.4 |

## 8. Deferred to later sessions

Design questions are closed. Five entries in the decision log remain Proposed:
D18 (pure SQL projections), D21 (generated physical diagrams) and D30 (retention
detail tier), which the implementation spike validates, and D33 and D34, which wait
for the owner's acceptance. The experiments on a real phone (Fennec's
persistent-storage prompt, installation, OPFS with SQLite-WASM, a WebRTC data
channel) were run on 2026-12-16 on the baseline device (06 §3.4). Parked by the
owner's decision:

- Benchmarks of the vision model on the hub: Vulkan against CPU, and the choice of
  model.
- The first implementation spike (06 §15), including whether every projection can
  stay pure SQL (06 §4), and the growth measurements of 10 §7.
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

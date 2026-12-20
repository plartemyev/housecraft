# Interface — wireframe model (PlantUML Salt)

Status: draft v1 (2026-12-20). PlantUML Salt model of the native Android
client's interface as built at the close of phase 1 (`client/app/src/`,
`core/catalogs/`). It is the starting point for a systematic UI review and
redesign: the model is of what the tabs do today, not of a proposed design.

## View

| Area | Source | Rendered |
| --- | --- | --- |
| Shell and navigation | `01-shell.puml` | ![shell](01-shell.svg) |
| Stock: live kinds, a tapped kind's places and lots | `02-stock.puml` | ![stock](02-stock.svg) |
| Entry: shared layout (Count shown) | `03-entry.puml` | ![entry](03-entry.svg) |
| Entry: all eight operations and their fields | `04-entry-operations.puml` | ![entry operations](04-entry-operations.svg) |
| Basket and what-if preview | `05-basket.puml` | ![basket](05-basket.svg) |
| Money: summary, exchange rate, transfer | `06-money.puml` | ![money](06-money.svg) |
| Orders: create, pay, deliver, cancel, list | `07-orders.puml` | ![orders](07-orders.svg) |
| Wishes: add and list | `08-wishes.puml` | ![wishes](08-wishes.svg) |
| Catalog: suggestions, merge, kinds, locations, labels | `09-catalog.puml` | ![catalog](09-catalog.svg) |
| Sync: status, conflicts, controls, backup, peers, log | `10-sync.puml` | ![sync](10-sync.svg) |
| Sync pairing section: offer, join, safety number | `11-pairing.puml` | ![pairing](11-pairing.svg) |
| Shared patterns: widgets, feedback, interaction rules | `12-patterns.puml` | ![patterns](12-patterns.svg) |

Render the SVGs next to their sources with the system PlantUML:

```
plantuml -tsvg docs/design/ui/*.puml
```

The SVG files are committed because GitHub does not render PlantUML itself.
The diagrams are single-page files under the 4096 px PlantUML limit; keep them
so when extending them.

## As-built snapshot (2026-12-20)

One window: an LVGL tab view with eight persistent tabs in fixed order —
Stock, Entry, Basket, Money, Orders, Wishes, Catalog, Sync. There is
no app title bar (the first row is the tab bar), no back stack, no navigation
drawer and no detail page. The design width is 360 dp; the tab bar uses a
10 dp font with clipped labels; LVGL renders at the window's native pixel
resolution with layout and fonts scaled by display density (D66).

Every tab is a single vertically scrolling column except Stock, whose
language button and detail label sit above its own virtualized list. Forms
and read views share the same scroll: Money, Orders, Catalog and Sync stack
several unrelated sections in one column. Results and errors are plain
wrapped labels under the controls — grey for neutral feedback, orange for
clock warnings, teal for section headings and the Stock detail label. There
are no in-app modal dialogs or toasts. The only two-step confirmation is the
lab's Aggressive search; all other actions, including Confirm basket, Cancel
order and Merge, run immediately.

Data refreshes on timers (500–1000 ms) when the store's event count or the net
status changes; there is no pull-to-refresh. The locale switch (English /
Русский) lives on the Stock tab, not in a settings place; switching it
rebuilds every tab and clears typed text. Labels come from
`core/catalogs/*.json` through ICU4C; the New location Type and Environment
dropdown items are hard-coded English. The Android IME, the share sheet (on a
manual backup export) and the system time-settings screen are the external
surfaces. No screen reader is available (D36).

### Tab inventory

| Tab | Read view | Write / actions | Conditional states |
| --- | --- | --- | --- |
| Stock | Live kinds and on-hand quantities; tapped kind's places, lots and units | Language switch | Empty list; no stock; unit rows; unplaced rows; more count; negative on-hand mark |
| Entry | None (status line only) | Count, stock in, stock out, move, move unit, open lot, purchase, transform | Visible fields and captions follow the operation; success and error text |
| Basket | What-if preview result | Confirm basket; what-if preview | Preview errors; recurrence; floor crossing; confirm success/errors |
| Money | Read-only text block: available/locked totals, accounts, transactions, orders; rate date | Exchange rate; transfer | No data; no accounts/transactions/orders; missing rates; form statuses |
| Orders | Orders list, newest first | Create order; pay; deliver; cancel | Empty/no data/more; shared status line |
| Wishes | Wish list | Add wish | Empty/no data/more |
| Catalog | Clickable kind suggestions while typing | Merge kinds; new kind; new location; location label | Per-section status; hard-coded dropdown words |
| Sync | Device/network status, conflicts, peers, log; pairing section: local addresses, pairing code, safety number | Conflict choice; announce, knock, search; aggressive search; backup export/import; daily backup; time settings/repair; lab +events; offer/cancel; request; match/reject | Clock warning; peer missing; aggressive armed; schedule on/off/unavailable; conflicts present/absent; pairing idle; offer open; request sent; safety number shown; matched awaiting; cancelled/rejected; validation errors |

## What the model shows

The first pass of the model already exposes structural reasons the interface
is hard to use; these are observations about the baseline, not yet a redesign:

- **Eight equal tabs at 10 dp.** Read views (Stock, Money, Orders), quick
  actions (Entry, Basket, Wishes) and administration (Catalog, Sync, with
  pairing at the bottom of Sync) share one 360 dp bar.
- **Read views are buried in forms.** Money, Orders, Catalog and Sync stack
  several independent forms and views in one long scroll. Sync mixes
  household backup controls with network counters and lab event-injection
  buttons; Money's whole dashboard is one plain-text label.
- **Text-as-selection everywhere.** Kinds, places, accounts, orders, lots,
  units and currencies are typed as free text and looked up after the fact;
  a failed lookup appears only as a status line after pressing the button.
  Catalog's suggestions are the only assistance.
- **Fields change meaning silently.** Entry's Operation dropdown hides and
  shows fields and rewrites captions; Orders interleaves the fields of Pay,
  Deliver and Cancel around three separate buttons; the shared Orders status
  label starts as the word Orders.
- **No visual hierarchy or validation cues.** There are no cards, dividers,
  field highlights or icons; all emphasis is colour. Raw catalog grammar
  leaks through (for example "1 orders wait over …"), and New location's
  Type and Environment dropdowns bypass localization.
- **Writes have no review step.** Confirm basket, Cancel order and Merge are
  immediate; the Aggressive search is the only confirmation in the app.
- **Dense diagnostics on a household screen.** The Sync tab exposes device
  ids, key fingerprints, counters, a scroll of log text and lab controls
  next to the backup and pairing flows a person actually needs.

## Conventions in the diagrams

- One file per screen or area; the file number matches the order in the
  table above. The tab bar is repeated on every screen with the active tab
  in bold.
- The left panel mocks the screen in top-to-bottom order (the real layout is
  one vertical scroll unless noted). The right panel records options,
  limits, state changes and status messages as prose in Salt, because Salt
  models the layout and not behaviour.
- Labels are the English catalog strings from `core/catalogs/en.json`; the
  Russian catalog is a parallel translation. Sample values are generic.
- Diagrams are a baseline, not a specification to preserve: when the
  redesign replaces a screen, update its diagram and notes so the model stays
  a truthful picture of what is built.
- Salt syntax notes: escape a literal `|` as `\|`, do not start a prose line
  with `caption` (it becomes a diagram caption), and avoid literal double
  quotes or braces in plain cells (they open text-area or group elements).

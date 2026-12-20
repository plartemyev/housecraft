# Interface — wireframe model (PlantUML Salt)

Status: v2.1 (2026-12-21). PlantUML Salt model of the native Android client's
interface after the household redesign (D67). It models what is built in
`client/app/src/` (`screens.c`, `ui_stock.c`, `ui_shop.c`, `ui_money.c`,
`ui_more.c`) and the strings of `core/catalogs/`. The v1 baseline of the
phase-1 tabs is superseded; its findings are recorded in the decision (D67)
and in the section below.

## View

| Area | Source | Rendered |
| --- | --- | --- |
| Shell and navigation | `01-shell.puml` | ![shell](01-shell.svg) |
| Stock: search, item page and operations | `02-stock.puml` | ![stock](02-stock.svg) |
| Shopping: list, orders in transit, wishes | `03-shop.puml` | ![shop](03-shop.svg) |
| Purchase draft, basket, review | `04-purchase.puml` | ![purchase](04-purchase.svg) |
| Orders: order page, pay, deliver, cancel | `05-orders.puml` | ![orders](05-orders.svg) |
| Money: overview and secondary operations | `06-money.puml` | ![money](06-money.svg) |
| More: setup, accounts, catalog | `07-more.puml` | ![more](07-more.svg) |
| Devices, backup, pairing, conflicts, diagnostics | `08-sync.puml` | ![sync](08-sync.svg) |
| Shared patterns and widget vocabulary | `09-patterns.puml` | ![patterns](09-patterns.svg) |

Render the SVGs next to their sources with the system PlantUML:

```
plantuml -tsvg docs/design/ui/*.puml
```

The SVG files are committed because GitHub does not render PlantUML itself.
The diagrams are single-page files under the 4096 px PlantUML limit; keep them
so when extending them.

## As-built snapshot (2026-12-20, v2)

**Four bottom destinations**, not eight equal tabs: **Запасы** (Stock),
**Купить** (Shop), **Деньги** (Money), **Ещё** (More). The bar is 64 dp high
with 13 dp labels, active destination highlighted, and 48+ dp touch targets.
Each page has a 23 dp title in a fixed header; detail pages add a 48 dp back
arrow and Android Back / Escape pops a small page stack over the current
tab root. Switching a destination resets the stack to its root.

The interface is task-based and speaks household language (Russian and
English catalogs; dates and money through ICU4C). Internal names — kinds,
lots, order ids, line ids, device ids, state paths — are not shown in the
primary flow.

### Destinations and pages

| Destination | Root | Pages above the root |
| --- | --- | --- |
| Stock | Search field, virtualized live-kind list (human place names); empty-state card (fresh store: Set up only; later: Record a purchase / Set up); search-with-no-match offers Record a purchase with this item | Item page (total with unit, place names, grouped identical place rows, lots with batch/expiry, units with serial/status, Show more, Recount as the single primary action, Used or wrote off, Received, Move, Buy more as secondary, collapsed Optional details). Operation page (current-stock summary, prefilled first place, quantity caption with unit, real batch/serial labels, inline errors, over-stock warning in the write-off confirmation, fixed Save footer) |
| Shop | Record a purchase (fresh store: setup card only); shopping list (active wishes with units and status); orders in transit (units); collapsed order history (chevron) | Add wish (quantity unit, optional clamped date picker); Wish detail (quantity with unit); Purchase draft (accounts/place, cart lines with units and ICU money on a second line, total, clear confirmation, collapsed Paste as lines, fixed primary footer); Add item (unit/currency captions, autocomplete + inline new-item modal); Purchase review; New order (unit/currency captions); Order page (date/status/total hierarchy, lines with units); Pay (order total shown); Deliver (radio-marked ●/○ all/line choice, units, place, collapsed batch/expiry/serial) |
| Money | Available and Paid-waiting-for-delivery cards; open-orders line; rate date; user accounts (asset/liability only); recent spending; Add an account | Collapsed More operations: Transfer; Exchange rate; What if ("Will there be enough money?") with prefill from a purchase |
| More | First-run setup card when no accounts; clock warning; conflict alert; compact whole-card menu rows with chevrons: Family and devices, Items and places, Accounts and categories, Language (shows the current language) | Setup; Accounts and categories (separate Accounts and Spending categories sections with paired rows, add account/category); Items and places (add item — piece default, add place — purpose caption, merge danger confirmation, make label — all collapsed by default, plus all-places list with Show more); Family and devices (connected phones with last-seen time); Connect a phone (one address per line, captioned address field, Cancel only with an open code); Backup (per-card inline statuses, passphrase kept for Daily copy, Choose file via OS document picker with Advanced filename fallback); Conflicts; collapsed The phone cannot be found and Diagnostics |

### Behavioural facts

- **Collapsible sections** (a shared disclosure widget) are collapsed by
  default for optional/advanced functionality: optional fields (batch,
  expiry, serial, rate, note, other amount), paste-as-lines, rare stock
  operations, all catalog/admin forms, order history, diagnostics and lab
  tools. Primary actions, errors and warnings are never collapsed.
- **Shared pickers**: every Item, Place and Account field is the same
  autocomplete widget over the store's views; suggestions show on typing and
  focus; an unmatched item offers an inline "Add «name»" modal (name, base
  unit, tracking) instead of failing. Paying accounts list asset/liability
  accounts only; spending categories list expense accounts only; internal
  in-transit/equity rows are hidden in Money and Accounts.
- **Dates and money**: ICU short dates without a time part are displayed;
  optional/needed/expiry dates use a day + localized month + year dropdown
  picker; money uses ICU currency formatting; plural strings use ICU CLDR
  categories where the catalog supplies them. No `YYYY-MM-DD` typing.
- **Validation and feedback**: a failing field gets a red 2 dp border (and
  the message sits under the form); success flashes at the top of the next
  page (green banner), errors that return from an action are red banners;
  destructive actions (write-off, cancel order/wish, merge, clear basket,
  restore) open a centred confirmation card. No modal dialogs for ordinary
  information; no toast/snackbar stack.
- **Onboarding**: a fresh store starts with an empty-state card and a Setup
  page that records standard measure units, the chosen currency as preferred,
  a main asset account, a spending category and an inbox place as signed
  events, then opens Stock.
- **Language** lives in More → Language and rebuilds the current page in
  place; saved purchase draft/preferences survive. No form text is kept
  hidden across tabs: pages are built lazily when shown.
- **Refresh** is event-count driven: visible pages update their data every
  1 s only when the store's event count moves (pairing 300 ms; Stock item and
  Money overview refresh labels/timers rather than rebuilding fields).
- **Accessibility**: D36 still rules out a screen reader. The redesign
  compensates with a larger type scale (23 dp titles, 19 dp headings, 16 dp
  body, 13 dp captions/tabs), 48 dp touch targets (including picker rows and
  dropdowns), 16 dp margins, contrast colours, readable placeholders,
  visible focus borders, plain wording, a ●/○ marker on delivery choices so
  colour is not the only selection signal, and predictable back/detail
  structure.
- **Lab switches**: `HC_AUTOTABS=1` cycles the four destinations; `HC_AUTOSCROLL=1`
  scrolls the Stock list for the frame measurement; service-only test data
  (+10/+500 events) sits under collapsed Diagnostics; the aggressive search
  is shown only while a peer is missing, inside The phone cannot be found,
  behind the warning + second tap of D53.

### What the redesign fixed (v1 findings, D67)

1. Eight 10 dp equal tabs replaced by four destinations (13 dp labels);
   read views and forms separated into detail pages with a real back stack.
2. Database jargon and translationese replaced by household wording
   (item/place/batch/account/category; no offer/оффер, вид, лот, seed, etc.);
   internal ids and state paths no longer shown in the primary flow.
3. Entry dissolved into contextual item actions and the purchase flow:
   no operation dropdown that rewrites fields silently, no decorative photo
   column; all eight stock actions remain reachable.
4. Free-text lookups replaced by shared autocomplete pickers for items,
   places, accounts and expense categories; lots/units chosen from dropdowns;
   blank-means-* defaults replaced by explicit prefilled values and hints.
5. Basket DSL replaced by a real cart: add-item form, editable list,
   running total, review step, confirmation and persisted last-used
   accounts/place; paste-as-lines kept collapsed for power users.
6. Orders rewritten around an order page: list with what/date/status/total,
   pay with default remaining amount, delivery with line selection and
   collapsed batch/expiry/serial, cancel behind confirmation, no ids typed.
7. Wishes became an actionable shopping list: add with autocomplete and
   date picker; detail page to buy (marks received on purchase) or update
   status; no raw `[Wanted]` text or read-only blob.
8. Money overview separated from operations: readable summary cards,
   localized dates/plurals, user accounts only, transactions and spending
   rows; exchange rate, transfer and what-if live on secondary pages, with
   plain-language result text.
9. Catalog moved to More, all forms collapsed by default, location type and
   environment localized, merge selectable by picker with confirmation,
   labels report "Label is ready" and use the share sheet, not a path.
10. Sync split into Family and devices: plain status, pairing wizard,
    backup with save/restore/daily copy, D54-style conflict cards (one at a
    time, recommended option, previews, decide later), diagnostics collapsed
    with service-only tools hidden inside.
11. First run is no longer a dead end: setup creates currency, units,
    accounts and inbox; accounts/categories can be extended later; empty
    states point to the next action.
12. Visual hierarchy: warm background, white bordered cards, dark teal
    accent, type scale, spacing, banners, inline field errors, red field
    borders, danger button style; colour is never the only signal.
13. Locale switch moved off Stock and no longer clears typed text; page
    state is explicit, and ICU date formatting no longer appends a time.

## Follow-up review fixes (2026-12-21, v2.1)

A UI/UX review of the redesigned client found and this pass fixed:

1. What-if from purchase review lost its pre-filled amount (overlapping
   `whatif_set_context` buffers); it now opens prefilled with the basket
   total in the locale's decimal separator.
2. Validation errors now clear as soon as a field is edited; focused fields
   show a teal 2 dp border; placeholder contrast was raised.
3. Android Back / Escape now closes an open modal first, then pops pages;
   destructive confirmations use the red danger button.
4. Money transaction origins are localized (Order / Delivery / Transfer /
   Transaction); accounts and transactions pair rows right-aligned; “Show
   more” buttons expand instead of dead “…” captions; the missing-rate
   warning links directly to Set rate.
5. Stock operations show current stock, quantity units, real batch/serial
   labels, hide Save when no lots/units, warn and show the resulting
   negative balance when a write-off exceeds on-hand stock, and keep Save in
   a fixed footer. Item place rows are grouped when identical (no lots),
   show place names, and have a Show more button.
6. Backup: passphrase is no longer cleared after saving a copy, each card
   owns its status line, and Restore can choose a file through the OS
   document picker (SDL dialog) with the filename field kept as an Advanced
   fallback.
7. Fresh-install Shop shows only the setup card; fresh Stock offers Set up
   rather than a dead-end purchase action.
8. Pickers and dropdowns have chevrons, show all choices on focus, use 48 dp
   rows/touch targets, and dropdown popups follow the teal theme (no default
   blue); empty item fields list kinds on focus; place names replace codes
   in the primary flow.
9. Units and currency appear in quantity/price captions and in cart, review,
   order, wish and deliver lines; cart/review prices use ICU formatting;
   cart lines put the price on a second line so amounts never split.
10. What-if results have a coloured verdict and short per-horizon lines
    that do not split numbers; the result card is hidden until preview.
11. Wish list keeps status on dated wishes and shows units; the date picker
    clamps days to the chosen month and leap year.
12. Pairing prints one address per line, captions the address field, hides
    Cancel until a code exists, and replaces “offer/IPv4” jargon. Devices
    lists connected phones with last-seen times from structured status.
13. More is a compact menu of whole-card rows with chevrons and shows the
    current language; it fits on one screen.
14. Accounts and categories are split into two sections; account titles and
    buttons say account or category; all places drops the extra inbox mark.
15. Russian reason/unit strings are neutral and plain; stale
    “YYYY-MM-DD”/offer wording is gone; new-item modal defaults to pieces
    and uses a short Add label; item page has one primary action; order
    detail uses short Receive label and shows an order-total line on Pay.

## Conventions in the diagrams

- One file per screen group; the file number matches the order in the table
  above. Wireframes show the Russian catalog labels where the household UI
  was exercised on the baseline device, with English notes; both catalogs
  and all 480+ keys are in `core/catalogs/`.
- Salt models layout and prose notes record behaviour, states and messages.
  The diagrams are the starting model of the redesign; when a screen
  changes, update its diagram and notes so the model stays truthful to what
  is built.
- Salt syntax notes: escape a literal `|` as `\|`, do not start a prose
  line with `caption` (it becomes a diagram caption), and avoid literal
  double quotes or braces in plain cells (they open text-area or group
  elements).

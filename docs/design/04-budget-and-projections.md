# Budget and expense projections

Status: draft v2 (2026-12-16). Related decisions: D7 (ledger), D12 (currencies),
D16 (what-if), D17 (horizons). Uses stock events and orders from 02 and 07, menus
from 03, energy data from 05.

## 1. Goals

- Record income and expenses once, where they happen, mostly through purchase entry.
- See past and current spending by category, supplier, person and asset, in several
  currencies.
- Project expenses far ahead from what the household actually consumes and replaces,
  not from a flat inflation guess.
- Before confirming a purchase, see instantly what it does to the projections.
- See when money runs short, and why, early enough to act.

## 2. Ledger

### 2.1 Accounts

| Type | Examples |
| --- | --- |
| Asset | Cash, cards, bank accounts, deposits, money lent out |
| In transit | **in transit** (asset role; account type `in_transit`): paid for, not yet delivered |
| Liability | Loans, credit cards, money owed |
| Income | Salary, sale of produce, benefits |
| Expense | The household's cost categories |
| Equity | Opening balances, per-currency currency-conversion clearing |

`account`: name (translations), `type`, `parent_id`, `currency`, `closed_on`. Each
account has one currency; accounts are per currency. A category used in several
currencies has one account per currency under the same parent; grouping parents hold
no postings, and reports roll up the subtree converting to the viewer's preferred
currency at the report date. The expense tree is also the budget category tree.

### 2.2 Transactions

Double-entry. A `transaction` is `{on, currency, payee, origin}`; a `split` is
`{transaction_id, account_id, amount_minor, person_id?, kind_id?, location_id?}`.
Invariant I1 (02 §12): splits sum to zero, in one currency.

Sign convention, household perspective: a positive amount increases the account it is
posted to. Groceries for 1 500 paid by card: `+1500 expense:food`, `−1500 asset:card`.
A transfer between accounts of the same currency is one transaction with two splits.
An asset balance is never a spending limit: spending may take an account below zero.
A negative balance is shown explicitly and flagged, not blocked; the household
settles it later by a transfer between accounts. A cross-currency transfer uses the
exchange rate of the transfer date: it is a `transfer` record linking two transactions
(one per currency), each balanced in its own currency against a per-currency
conversion clearing account (equity), so ordinary income and expense reports do not
count the movement and net worth counts only assets and liabilities. Mistakes are
corrected with a reversing transaction, never by editing.

### 2.3 Ways to enter

At the till on the phone, single item or basket, later from a photo, or in batches at
home; recurring rules for subscriptions, taxes, insurance, loans and fees
(`{template, frequency, next_on, indexation_ppm, end_on}`); imports from bank statements
later, not in the first implementation. Entry itself is described in 07 §4.

### 2.4 Currencies and exchange rates

- Every user chooses a **preferred currency**: the unit of that user's balances,
  reports and projections. Two users may prefer different currencies on the same
  books. The installation's default currency serves what has no viewer — tokens used
  by modules, printed exports, the hub's own jobs.
- Every amount is stored in the currency it moved in. Accounts are per currency: a
  transaction is in the currency of the account that pays; an original amount in
  another currency (the price on an invoice) stays on the order line.
- Balances are kept per account in its currency. The overview shows each account's
  available balance in its currency and a household **total available** converted to
  the viewer's preferred currency at the current cached rate, with the rate date
  visible; this is an explicit representation, not a mixed-currency account. Locked
  money is shown separately (2.5). Reports convert at the rate of the report date and
  say so.
- **Exchange rates are data**: `fx_rate {id, on, base_currency, quote_currency,
  rate_micro, source, note}`. They come through a provider interface. The first
  implementation uses a readily available international feed — Frankfurter, a free
  open-source API that collects
  rates from over a hundred central banks and serves historical rates, is the first
  candidate. At installation the provider is checked for every currency pair the
  household uses and for past dates.
- A phone fetches rates daily when it has a network, records them as `fx_rate` events
  and caches them, so conversion works offline; the hub, when it exists, is a device
  and does the same (13 §3). A user may
  type a rate for one transaction or transfer; that is another `fx_rate` row with
  source `manual` referenced by the record, so it does not collide with the
  provider's rate for the same pair.
- The rate of the day the money moved is used: the conversion date is the transaction
  date, for income and expenses alike. A cross-currency transfer uses the rate of
  the transfer date (2.2).
- Projections keep each income and expense stream in its own currency and convert it
  along the exchange-rate path of the scenario. When income and expenses are in
  different currencies the rate is a first-order risk, so it is a scenario parameter
  (4.5).

### 2.5 Orders paid before delivery

Payment moves money into *in transit*; delivery moves it into the expense category
(07 §3). Cash flow sees the payment; the expense counts on arrival.

**Visible as locked.** To the household that money is spent until the goods arrive,
and the interface says so (D23):

- account balances are shown as *available* and *locked*, per currency;
- a *locked money* figure — the total (per currency and converted to the viewer's
  preferred currency with its rate date), the number of orders, the oldest — sits on
  the overview next to the balances;
- each open order shows how long its money has been locked, and is flagged once that
  exceeds a chosen number of days;
- reports list the locked amount apart from spendable cash.

In projections the money is already gone, because it left at payment.

### 2.6 Category tree, starting point

housing (taxes, insurance, repairs), utilities (electricity, heat, water, fuel,
communications), food (staples, fresh, preserved, eating out), household (cleaning,
paper, textiles), maintenance (spare parts, consumables, service), tools and
equipment, transport (vehicles: fuel, parts, registration), health, education,
clothing, children, personal, leisure, debt service, reserves and savings.

## 3. Bridge to stock

- A delivery posts the expense for each line's category and receives the stock
  through the same event group.
- Home-produced goods (harvest, preserves) post stock and no money.
- Consumption posts no money: the household accounts on delivery.
- Optional report, inventory valuation: lots at remaining quantity × unit cost and
  durables at residual value — the money sitting on shelves.

## 4. Projection engine

### 4.1 Shape and horizons

Monthly steps from today. The horizons are a per-installation list; the default is
one month, three months, six months, one year, two years, three years, five years and
ten years. Deterministic: every line traces to records and to named assumptions
(4.7). Ranges come from low/high inputs and from scenarios.

```
balance(m) = balance(m−1) + income(m) − expenses(m)
```

### 4.2 Components

| # | Component | Source data |
| --- | --- | --- |
| C1 | Scheduled | Recurring rules; wish items with a `needed_by` date |
| C2 | Consumption-driven purchases | Per kind: `daily_use` from menu plans (food) or consumption history, seasonal where history shows it; stock on hand; reorder policy |
| C3 | Replacement of durables | Per unit: `expected_life_months`, replacement price, `acquired_on` |
| C4 | Maintenance plans | Per equipment: tasks by run-hours, days or distance, with parts, consumables and labour |
| C5 | Energy and fuel | Tariff zones and consumption profile; expected outage-hours × burn rate × fuel price; heat per heating degree-day; vehicle season (05) |
| C6 | Per-person costs | Cost items attached to a person with age ranges: clothing, school, hobbies, medical, transport |
| C7 | Property and lumpy costs | A share of insured value per year for buildings; one-off planned expenses (a roof, a trip) |
| C8 | Open orders | No future cash for what is already paid; future cash for wish items not yet ordered |
| C9 | Prices | Inflation per category: observed from purchase history by default, an assumption as fallback; exchange-rate path for foreign-currency streams |
| C10 | Income | Per earner: current and scheduled changes, in its currency |

### 4.3 Formulas

```
price(kind, m)   = last_price × Π over months (1 + infl(category, month))
need(kind, m)    = daily_use(m) × days(m) × (1 + waste_rate(kind))
buy(kind, m)     = ceil_to_pack(max(0, need(m) + safety_stock − stock_at_start(m)))
expense_C2(m)    = Σ buy(kind, m) × price(kind, m)
reserve(unit, m) = replacement_cost × (1 + infl)^(months_to_eol / 12) ÷ months_to_eol
```

For food, `daily_use` comes from the menu plan's **gross** requirement (03 §5), so
`waste_rate` is zero for food; for other kinds it captures breakage and scrap from
history. Never apply both to the same kind.

C3 has two views of the same money. The *cash-flow* view books the replacement in the
month the durable reaches the end of its life. The *reserve* view spreads it monthly,
which is how a household should save for it.

### 4.4 Outputs

- Monthly cash flow by component and category; the balance at each horizon.
- The first month in which the balance falls below the owner's reserve floor: the
  main alarm.
- Per person: cost per year, cumulative, total to age 18 or 23.
- Top cost drivers; share of fixed, consumption and replacement costs.
- Annual and seasonal views, because energy is seasonal.

### 4.5 Scenarios

A `scenario` is a named set of overrides: inflation by category, the exchange-rate
path, an income path (one earner without income for N months), an outage-heavy
year, another child, a large one-off expense. The base case and each scenario run
side by side.

### 4.6 Learning from actuals

Every month the owner compares plan and actual per component. `daily_use` updates
from recorded consumption (`menu.cooked`, stock events), lead times from orders,
prices from purchases. Forecast error is displayed, which is how a wrong assumption
gets noticed.

### 4.7 Assumption records

`assumption`: `{key, value_low_micro, value_high_micro, unit, valid_from, valid_to,
source, confidence}`. Examples: "generator burn rate 1.8 l/h (measured, three runs)",
"food inflation 8 % a year (owner estimate)". Reports link each projected figure to
its assumptions.

## 5. What-if preview

### 5.1 Requirement

A purchase is being entered — five for a takeaway meal — and before *confirm* is
pressed, the screen shows what it does to the projections if it is bought once, once
a week, or every day, up to each horizon. Instantly, offline if need be.

### 5.2 Design

The projection is a pure function: `project(inputs, extra_streams) → monthly rows`.
The device keeps the rows of the baseline, tagged with the event-log position they
were computed at. The preview calls the same function with one extra expense stream,
and nothing else is recomputed:

1. Keep the amount in its currency and show it in the user's preferred currency at
   today's rate (editable inline).
2. Expand the recurrence — once, daily, weekly, monthly, chosen weekdays — into a
   monthly stream over the horizon, applying the category inflation path and the
   scenario exchange-rate path from the same assumptions as the baseline; an
   uncategorised purchase uses the default inflation assumption.
3. Fold the cached monthly rows forward once with the extra amounts, checking the
   reserve floor on the way.

The work is bounded by the number of months, so the budget is 150 ms on the
baseline phone, offline included (raised from 50 ms, D65; performance remains a
goal). A saved preview becomes a recurring rule.

### 5.3 What is shown

| Bought, at 5 a time | Per month | Over one year |
| --- | --- | --- |
| Once | +5 | +5 |
| Every week | about +22 | +260 |
| Every day | +150 | +1 825 |

Amounts in the user's preferred currency.

Alongside: the new balance at each horizon, this month's total for the category next
to its budget, and the reserve-floor crossing month before and after, in the user's
preferred currency.

### 5.4 Where it appears

In every expense form (single item, the basket total, the recurring-rule editor),
and as an API call for external tools when the hub returns (08 §5, D44). The same
mechanism answers "what if the income changes" for free.

## 6. Reports

- Budget against actual, per calendar month and per year.
- Price index per category from observed purchases.
- Net worth: accounts converted at the report date, inventory valuation, durables at
  residual value, minus debts.
- Locked money: open orders, their total and their age, apart from available
  balances.
- Cost per person per year; runway in months.

## 7. Privacy

Financial records stay on the property like everything else. Anything for an
accountant leaves as an explicit file export.

## 8. Open questions

None. Currencies (D12, D27, D32), locked money (D23) and the ledger account model
(D32) were settled on 2026-12-16.

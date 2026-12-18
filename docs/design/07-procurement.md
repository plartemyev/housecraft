# Procurement

Status: draft v2 (2026-12-16). Related decisions: D7 (ledger), D12 (currencies),
D13 (orders), D14 (receipt jobs), D15 (external API). Records in 02 §7, money in
04, API in 08. Parked with the hub (D44): §5 and the API-driven imports of §7
wait; receipts read on the device are parked too (D42). Until then a purchase is
typed, one item or a basket (§4).

## 1. Scope

From "we should get one of these" to "it is on shelf B4": the wish list, orders that
are paid now and delivered whenever, deliveries, cancellations and refunds; the ways
to enter a purchase; receipts from a photograph processed as a job on the hub; bulk
imports from external modules with a queue for sorting.

## 2. Wish item, order, delivery

| Record | States and rules |
| --- | --- |
| Wish item | `wanted` → `ordered` → `received`; `cancelled` at any point before receipt |
| Order | `open` (placed or paid, nothing received yet) → `partially delivered` → `delivered`; `cancelled`, `refunded` |
| Order line | `qty`, `received_qty` (never above `qty` without a warning), price as paid, in its currency |
| Delivery | The day goods arrived, the order (or none for a direct/gift delivery), the inbox they landed in; one or more delivery lines per order line (or a kind for a delivery without an order), each naming the quantity, lot or unit it created |

- An over-the-counter purchase is one group of events: order, payment, delivery.
- A late-delivery order is paid on day one and delivered weeks later, sometimes in
  several deliveries. What was never shipped stays open until it is cancelled or the
  order is closed.
- A delivery lands everything in the inbox of a building; moves put things away
  (02 §6.3).
- Deliveries are prices-free: the price stays on the order line.
- A delivery without an order is allowed (a gift, home-made goods, a purchase
  without documents).

## 3. Money for orders paid before delivery

Booking the expense on the day of payment puts the cost in the wrong month and
hides money that is in flight. Double-entry gives a cleaner answer: an asset account
*in transit*.

| Moment | Posting |
| --- | --- |
| Payment | + in transit, − the paying account, dated the day the money left |
| Delivery | + the expense category of each line, − in transit, dated the day the goods arrived |
| Refund | + the paying account, − in transit |

Derived from it: locked money (the balance of *in transit*), the age of every open
order, and projections that are right on both counts: cash leaves when it is paid,
the expense counts when it arrives. **The locked money is shown as locked** — apart
from available balances, with its total, its age and a flag on orders that wait too
long (04 §2.5). A simpler alternative — expense at payment — is a per-installation
setting; *in transit* is the default (D23).

An order in one currency paid from an account in another keeps its price and
currency on the order line; the ledger records what left the account, in the
account's currency, with the rate of the day (04 §2.4). Several payments on one
order (deposit and balance) are several transactions linked to the order.

## 4. Ways to enter a purchase

| Mode | For | Flow |
| --- | --- | --- |
| Single item | One thing, at the till or in the evening | Pick the kind (search, alias, recents), quantity, price prefilled from the last purchase, supplier, paying account; see the what-if preview (04 §5); confirm |
| Basket | A grocery run with many lines | New basket, add lines fast (kind, quantity, price), check the total, confirm once |
| From a photo | A paper receipt | Photograph, upload, close the app; confirm the prepared draft later (§5) |
| Import | Order history from a marketplace, later bank statements | A module proposes rows through the API (§7, 08) |

Every mode is manual-capable, and the photograph is never required. Goods land in the
building's inbox by default. A kind that does not exist yet is created from the typed
name on the spot and filed in the catalog later.

## 5. Receipts from a photo: the hub job

### 5.1 Flow

1. The client takes one or more photos, with optional hints (which shop, which
   account, the total). Photos are queued and uploaded as soon as the hub is
   reachable. The app can be closed at any point.
2. The hub stores the photos and creates a `receipt_draft` (`queued`) with a job.
3. The worker prepares the draft: a readable image and, when the vision model is
   installed, a structured proposal (5.4).
4. The draft becomes `ready`; an event syncs; every device shows "receipts to
   confirm".
5. A user confirms in the review screen: photo beside an editable form, each line
   matched to a kind, totals checked, account chosen. Confirming emits the purchase
   group (order, payment, delivery) and marks the draft `confirmed`.
6. Edits made while confirming become hints for the next time (§6).

### 5.2 Jobs

Job states: `queued` → `running` → `ready` or `failed` (with a reason). Draft states:
`queued`, `ready`, `confirmed`, `discarded`. Jobs live in a table, so they survive a
restart of the hub; they have timeouts, retry with backoff, and the model runs one job
at a time.

### 5.3 Manual first

Without the model, step 3 produces only the prepared image and the user types the
lines with the photo beside them. With the model, the user still confirms. A purchase
is never posted from a photograph without a user.

### 5.4 The optional vision model

- A separate service, `receipt-ai`, behind an OpenAI-compatible endpoint. The worker
  sends the image and asks for JSON constrained by a schema: supplier, date,
  currency, total, lines (title, quantity, unit price, total), payment method.
  Temperature zero. The hub validates the output against the schema before storing it.
- It runs locally; no cloud call ever sees a receipt.
- Acceleration: a Vulkan compute backend. llama.cpp's Vulkan backend is the common
  choice on integrated GPUs. Gains on small integrated GPUs are real but
  bounded by memory shared with the CPU, and a hybrid split (some layers on the GPU,
  some on the CPU) is sometimes fastest, so the configuration is chosen from a
  benchmark on the hub, with the CPU as the fallback.
- In a container the GPU device and the Vulkan driver must be passed in; GPU
  detection in some prebuilt images has been unreliable, so the image is built or
  configured deliberately.
- Resources: its own container, with a CPU weight below `web` and `worker` and a
  memory limit, so that the hub stays responsive while a receipt is being read.
- Choice of model: a vision model of the 4–12 billion parameter class at four-bit
  quantization, selected by accuracy on a labelled sample of the household's own
  receipts and by latency (target: a draft within about a minute).

### 5.5 Privacy and failure

Receipts can show card digits, names and addresses. Photos stay on the hub; devices
keep thumbnails. A failed job never loses the photo; a draft can be discarded.

## 6. Learning the mapping from titles to kinds

A local table of title hints: a normalized title from a receipt or a marketplace
listing, the kind it was matched to, and how often. Suggestions rank by frequency.
No model training, nothing leaves the property, and it works across scripts because
aliases carry their own spelling.

## 7. Imports and the unsorted inbox

The driving example: ten years of order history from a marketplace, used to
catalogue the boxes of electronics that came out of it.

1. A module collects the rows and proposes import batches through the API, at most
   1,000 rows per proposal (D26): a stable source id per row, date, title, price,
   currency, quantity, optional identifiers and photo links.
2. The batch is a proposal (08 §3). The user sees counts, samples and totals and
   approves all or part of it.
3. On approval (on the hub, when it returns; D44) it writes historical orders and
   lines, with delivery unknown unless the source states it. For rows whose goods
   probably still exist, it creates units in status `unsorted` inside an "imported"
   inbox.
4. The sorting queue: with a physical box at hand, the user finds the item by title or
   picture and makes one decision per item — *place* (a move to a labelled location) or
   *write off* (`retired` or `lost`; bulk and lot goods are written off with a
   `stock.out` reason such as `consumed` or `spoiled`). The queue is worked on the
   phone; bulk entry waits for the parked desktop client (D41).
5. Source ids make re-imports idempotent: a repeated row updates instead of
   duplicating.
6. Whether a historical batch enters the ledger is the user's choice per batch.

## 8. Event types

`order.create`, `order.update`, `order.cancel`; `order_payment.upsert`,
`order_payment.delete`; `delivery.record`; `wish.update`;
`receipt.queued`, `receipt.ready`, `receipt.confirmed`, `receipt.discarded`;
`import.applied` (after the proposal was approved).

## 9. Deferred to the build

Settled on 2026-12-16: *in transit* with locked money visible (D23); 1,000 items per
import proposal (D26). Product details left to the build (01 §8):

- Whether goods should be photographed during sorting (thumbnails on units).
- Which entry aids matter most at a thousand lines a week: parsed receipts,
  repeating last week's basket, a barcode scanner (10 §5).
- Reading a receipt on the device is parked (D42), and so is the hub's job of
  §5 (D44). Until then a purchase is typed, one item or a basket (§4).

# External API

Status: draft v1 (2026-12-16). Related decisions: D6 (security), D15 (API from the
start), D19 (public repository). Serves the clients' sync (06 §5) and external tools.
Parked with the hub (D44): the API is served by the hub and returns with it, on
the same core as the app (13).

## 1. Purpose

External programs read household data and bring in data of their own:

- an importer of ten years of marketplace orders (07 §7);
- a nutrition adviser running a local model (03), reading menus and norms and
  returning advice;
- spreadsheets and scripts;
- home automation, later.

The API is designed so that a future MCP server is a thin layer over it, and so that
it is safe to hand to an agent: reads are cheap and scoped, **every edit from a tool
is a proposal until a user approves it**.

## 2. Principles

1. **One contract.** The app's own clients, modules and the future MCP server use the
   same versioned API and the same schemas (13 §5). OpenAPI is derived from the same
   source definitions, never written twice.
2. **Reads are cheap and scoped. Writes are proposals.**
3. **Context is explicit.** Time zone, currencies and language are parameters with
   defaults from the installation's settings and the token's owner for a client
   token, or the installation's defaults for a module token (D27).
4. **Safe to retry.** Idempotency keys on every creating call.
5. **Token economy.** Filters, sparse fields, bulk lookups, compact rows. An agent
   must never page through thousands of kinds.

## 3. The approval rule

### 3.1 Rule

A tool never appends to the event log. Its edits are *proposals*. A proposal becomes
data only when a user approves it. This holds for a future MCP server: the server is
a tool, whoever it acts for.

One exception: telemetry ingestion (sensor samples, meter pulses) — high-volume,
low-risk, and not part of the event log at all (05 §4). There is no setting that
lets a module or token auto-apply any other edit.

### 3.2 Proposal

| Field | Meaning |
| --- | --- |
| `author` | The module's device id |
| `kind` | `import`, `order`, `stock`, `catalog`, `money`, `note` |
| `title` | One line for the approvals inbox |
| `items[]` | Each item is a self-contained group of events; the unit of approval |
| `status` | `pending` → `approved`, `partially approved`, `rejected`, `expired`, `withdrawn` |
| `decided_by`, `decided_at`, `note` | Who decided, when, with a comment |

- Proposals are records: they sync to every device, and the app shows an **approvals
  inbox** with a count.
- The review screen shows a summary (counts, totals, sample rows) and a preview of
  the effects (records to be created, the inbox goods would land in, what-if numbers
  for money), and the approver can edit items before approving.
- Approval is per item: forty of fifty rows now, the rest later.
- On approval the hub validates every item against the schemas and invariants,
  assigns sequence numbers on the module's behalf, stamps `approved_by`, and appends
  one group of events per item. Rejected items are recorded as rejected.
- Who may approve: any user with role `member` or `admin`, by name, in the app
  (paired client session only). A module token, an agent acting for a user, or any
  other API caller never approves, through the API or otherwise (D24).
- Proposals expire after 90 days unless decided (configurable).
- Size: at most 1,000 items per proposal (D26). A module splits a larger import into
  several proposals.

### 3.3 Out of reach for tools

Users, devices, tokens, settings and approvals themselves are outside every tool
scope, whatever the token.

## 4. Authentication and scopes

- Bearer tokens, created by an administrator in the app, shown once, stored hashed,
  optionally expiring, revocable (06 §7).
- Principal kinds: `client` (the app on a user's device, paired to a user) and
  `module` (an external program or server). Only `client` sessions may decide
  proposals; module tokens never have an approval scope.

| Scope group | Scopes |
| --- | --- |
| Read | `catalog:read`, `stock:read`, `procurement:read`, `money:read`, `food:read`, `utilities:read`, `people:read` (health data; off by default) |
| Propose | `catalog:propose`, `stock:propose`, `procurement:propose`, `money:propose`, `food:propose` |
| Apply without approval | `utilities:ingest` only (telemetry) |

A module's own namespaced records (`extension_record`, the `ext.<module>.*` event
types) follow the same rule: proposed by default.

## 5. Endpoints, version 1

| Group | Endpoint | Purpose |
| --- | --- | --- |
| Catalog | `GET /api/v1/catalog/kinds` | Search by name and alias in every language; filter by category and specs; `fields`, `limit`, cursor |
| Catalog | `POST /api/v1/catalog/kinds:lookup` | Bulk: names, aliases or barcodes in, kinds out — the entry point for mapping receipt titles and import rows |
| Catalog | `GET /api/v1/catalog/categories`, `/locations` | Trees |
| Stock | `GET /api/v1/stock` | Levels by kind and location; lots with expiry |
| Procurement | `GET /api/v1/procurement/orders`, `/wish-items` | Orders with delivery state, locked money |
| Money | `GET /api/v1/money/transactions`, `/accounts`, `/fx-rates` | Ledger and rates |
| Food | `GET /api/v1/food/recipes`, `/menus/{id}`; `POST /api/v1/food/menus/{id}:analyse` | Recipes; adequacy report for a menu |
| Utilities | `GET /api/v1/utilities/readings`, `/outages`, `/rollups` | Meters, outages, rollups |
| Feed | `GET /api/v1/changes` | Events since a vector clock, for caches |
| Sync | `POST /api/v1/sync`; `GET /api/v1/snapshots/latest` | Event sync; compressed state tables plus vector clock (06 §5) |
| Blobs | `PUT /api/v1/blobs/{sha256}`; `GET /api/v1/blobs/{sha256}` | Content-addressed upload and download; authorization follows the referencing record |
| Preview | `POST /api/v1/what-if` | Projection deltas for a hypothetical stream (04 §5) |
| Propose | `POST /api/v1/proposals` | Items as event groups, with an idempotency key |
| Propose | `POST /api/v1/imports` | Rows in, one proposal out; at most 1,000 items; chunked upload |
| Propose | `POST /api/v1/proposals/{id}:preview` | What the proposal would change |
| Decide | `GET /api/v1/proposals`; `POST /api/v1/proposals/{id}:approve`, `:reject`, `:withdraw` | Paired client sessions only (the app UI); never module tokens |
| Receipts | `POST /api/v1/receipts`; `GET /api/v1/jobs/{id}` | Photo to draft; job status (07 §5) |
| Ingest | `POST /api/v1/ingest/series` | Batch of samples; `utilities:ingest` |
| Meta | `GET /api/v1/meta`; `GET /api/v1/openapi.yaml` | Visible settings (default currency, time zone, languages, horizons), schema versions, the contract |

## 6. Designed for a future MCP server

- **Tools derive from the contract.** Operations tagged `mcp` become tools: name
  from the operation id, description from the summary, input schema from the request
  schema (13 §5). A write tool always answers "proposed, awaiting approval" with the
  proposal id — never "done".
- **Human in the loop by construction.** An agent proposes; a person approves in the
  app. The agent can read the decision back through the feed.
- **Compact, predictable output.** List endpoints return short rows by default
  (`id`, localized name, quantity), honour `lang`, and are ordered by id. No
  server-generated prose; messages are codes plus localized text.
- **Dry runs everywhere.** Every proposal can be previewed; `what-if` returns the
  projection effect before anything is proposed.
- **Large extracts are files**, not pages.

## 7. Versioning, idempotency, limits

- Version in the path (`/v1`). Additive changes only inside a version; removals are
  announced with `Sunset` headers.
- `Idempotency-Key` on every creating call. For proposals the key is kept for the
  proposal's lifetime, so a retried import never duplicates.
- Rate limits per token; request size limits at nginx and in the app; backpressure on
  ingest.
- At most 1,000 items in one proposal; larger changes arrive as several proposals and
  are approved in the same sitting.
- Errors in problem-details form (`type`, `title`, `status`, `detail`, machine-readable
  `code`, field errors).

## 8. Examples

Create a proposal that imports two order rows; the response is a pending proposal:

```http
POST /api/v1/proposals
Authorization: Bearer <module token>
Idempotency-Key: marketplace-orders-2019-04
Content-Type: application/json

{
  "kind": "import",
  "title": "Orders 2019-04",
  "items": [
    { "events": [
      { "t": "order.create", "v": 1, "p": { "id": "0193…-a", "on": "2019-04-17",
          "supplier_id": "…", "status": "delivered", "currency": "USD",
          "origin": "import" } },
      { "t": "order_line.upsert", "v": 1, "p": { "id": "0193…-a-1",
          "order_id": "0193…-a", "kind_id": "…", "qty": 1,
          "unit_price_minor": 1240, "currency": "USD", "received_qty": 1 } } ] },
    { "events": [ { "t": "order.create", "v": 1, "p": { "id": "0193…-b", "…": "…" } } ] }
  ]
}
```

The owner approves the first item on the phone, in the app. The module reads the
decision back from `GET /api/v1/proposals/{id}`.

## 9. Open questions

None. Approvals (D24) and proposal size and expiry (D26) were settled on 2026-12-16.

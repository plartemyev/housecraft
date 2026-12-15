# Relational model — diagrams

Status: draft v0 (2026-12-16). Information-engineering (crow's foot) notation in
PlantUML. These diagrams are the first cut of the tables both SQLite engines will
hold; they will change before the first migration exists.

## View

| Area | Source | Rendered |
| --- | --- | --- |
| Core: settings, people, devices, event log, translations, proposals | [01-core.puml](01-core.puml) | ![core](01-core.svg) |
| Inventory: catalog, space, lots, units, stock levels | [02-inventory.puml](02-inventory.puml) | ![inventory](02-inventory.svg) |
| Procurement: wish list, orders, payments, deliveries, imports, receipts | [03-procurement.puml](03-procurement.puml) | ![procurement](03-procurement.svg) |
| Money: accounts, transactions, rules, rates, assumptions, scenarios | [04-money.puml](04-money.puml) | ![money](04-money.svg) |
| Food: nutrition facts, yields, recipes, norms, menus, source conflicts | [05-food.puml](05-food.puml) | ![food](05-food.svg) |
| Utilities: meters, tariffs, run sessions, outages, maintenance, series | [06-utilities.puml](06-utilities.puml) | ![utilities](06-utilities.svg) |

Regenerate after editing a source:

```
plantuml -tsvg docs/design/db/*.puml
```

GitHub does not render PlantUML itself, which is why the SVG files are committed next
to the sources.

## Hand-written and generated

The rule from 06 §4 applies: define once, derive the rest.

| Level | Who writes it | Source of truth |
| --- | --- | --- |
| Conceptual model — entities, relationships, meaning | Hand-written PlantUML (these files) | This directory, while the design is being discussed |
| Physical schema — tables, columns, types, keys | Generated from the SQLModel classes | `schema.sql` and the models; the generated diagram replaces the hand-written one per area when that area is implemented |
| Event and API payloads | Generated JSON Schema | Pydantic models |

The conceptual diagrams are expected to drift once code exists. To keep drift
visible, each area's hand-written file is retired at the moment its generated
counterpart lands, not kept "in sync" by hand.

## Conventions in the diagrams

- Table names are singular; columns are `snake_case`.
- `TEXT` ids are UUIDs (version 7); `JSON` is a TEXT column validated by a schema.
- `<<PK>>` primary key, `<<FK>>` foreign key, `*` mandatory column.
- Amounts are integer minor units; quantities are integer base units; fractions are
  integers scaled by a million (`_ppm`, `_micro`).
- Display names do not appear as columns: every name is a row in `translation`.
- Most tables are projections folded from the event log. Exceptions are `event`
  itself, the hub-only tables `access_token` and `job`, `blob` content metadata,
  the device-local `projection_cache`, and raw sensor samples with their hub-derived
  `series_rollup` cache. `series` mappings and `fx_rate` rows are ordinary records
  carried by events.
- An empty string in a key column means "none" (`stock_level.lot_id` for kinds
  tracked in bulk), because `NULL` does not behave in unique keys.

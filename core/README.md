# housecraft core

The shared core in C23 (13 §2): the single definitions and the one library the
phones and the hub are built around. No interface and no platform call in it.
This directory holds the first implementation pieces — the definitions and the
generator that derives everything else from them (D49, 13 §5); the log, the
fold and the synchronisation arrive with spike 3 (12 §13.3).

## Layout

- `schema.sql` — the physical schema, the single source of the phase-1 tables
  (core, inventory, procurement, money). Written by hand in a dialect the
  generator parses strictly; its header documents the dialect. The generated
  physical diagrams of these areas live in `docs/design/db/` and replace the
  hand-written ones (db README).
- `events/` — the JSON Schema payload files, one per event type, and
  `defs.json` with the shared constraints (`id`, `date`, `hlc`, `lang`,
  `qty`). Wire keys follow the envelope of 02 §10.1; a property carries
  `hcColumn` when its wire name differs from the schema column, and a file
  carries `hcColumns: "<table>"` when every property binds to that table's
  columns (the generator fails the build on a wrong binding).
- `tools/defgen/` — the generator (13 §5): parses `schema.sql` and the
  payload schemas, cross-checks them, and writes the physical diagrams and
  the C structures, codecs and dispatch.
- `gen/` — generated, committed (`hc_events.h`, `hc_events.c`). Never edited
  by hand; `check.sh` regenerates and fails on a difference, which stands in
  for continuous integration until there is CI (06 §4).
- `src/` — the hand-written runtime: `hc_buf` (growable buffer), `hc_arena`
  (bump allocator), `hc_json` (strict JSON DOM parser, explicit stack),
  `hc_valid` (the fixed string formats), `hc_codec` (the generic encode and
  decode engine the generated tables drive).
- `tests/` — the round-trip test (every codec, byte-identical through
  decode-encode-decode-encode, plus negatives) and the schema smoke test
  (executes `schema.sql` on an in-memory SQLite with foreign keys on).

## Build

```
./build.sh        # defgen, the core library, the tests (host, Ninja)
ctest --test-dir tmp/build-host
./check.sh        # regenerate + diff (the CI stand-in) + tests
```

After changing `schema.sql` or a payload schema, re-run the generator and
commit the regenerated files together with the change:

```
./tmp/build-host/defgen --schema core/schema.sql --events core/events \
	--gen core/gen --puml docs/design/db
plantuml -tsvg docs/design/db/*.puml
```

## Conventions

- C23, `-Wall -Wextra -Wpedantic`, zero warnings; the "Power of Ten" rules
  as read in 06 §16 (explicit stacks instead of recursion, bounded loops,
  functions of one screen, assertions without side effects — the test suite
  once lost an hour to a side-effecting one).
- The codec engine is table-driven: `gen/hc_events.c` holds per type a
  `hc_prop_t` table addressed by `offsetof`; `src/hc_codec.c` holds the one
  encoder and decoder. Nesting is bounded at one level (an object, or a list
  of objects, of scalars and lists); the generator refuses deeper schemas.
- Decode is strict: an unknown key, a wrong type, a bad format or enum, an
  out-of-range integer, a missing required key — the payload is rejected
  whole. `null` beside a type means an explicit unset (02 §10.3) and is
  allowed only on string and integer fields; the version of an event type is
  the extension mechanism (06 §5.5).
- The affinity of a JSON column in SQLite assumes object payloads; a bare
  numeric scalar would be stored as a number, which parses to the same JSON
  value (see the header of `schema.sql`).
- Parked out of this increment: `projections.sql` (written with spike 3),
  the hub-only tables (`access_token`, `job`), the import and receipt
  records (D42, D44), and the food and utilities areas (phases 3 and 5).

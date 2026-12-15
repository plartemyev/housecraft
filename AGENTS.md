# housecraft — notes for agents

Read `README.md`, then `docs/design/01-overview.md`: the decision log and the open
questions live there. Update the log when a decision changes.

## Public repository, private household

- The repository is public from the start. Everything under `private/` is git-ignored
  and holds this household's own facts and copyrighted books.
- Design documents, code, tests, fixtures, examples and commit messages stay generic.
  No names, ages, places, hardware, incomes, health facts or book passages from
  `private/` anywhere else. An example says "a two-zone tariff", not which zones.
- The owner reviews the working tree before every commit. Do not commit or push
  unasked.

## Approved exception to the global frontend rule

- SQLite-WASM: the official SQLite WebAssembly build with its JavaScript glue from
  sqlite.org (owner's approval of 2026-12-16; also recorded in the global rules). No
  other third-party frontend code; LozadJS remains allowed.

## Conventions

- Design documents: `docs/design/NN-topic.md`, numbered, cross-referenced by section
  number.
- Relational model: `docs/design/db/NN-area.puml`, PlantUML information-engineering
  notation, rendered to SVG next to the source with
  `plantuml -tsvg docs/design/db/*.puml` (plantuml, java and graphviz are installed).
  `docs/design/db/README.md` says what is hand-written and what will be generated.
- Recipes, norms, yield rules, categories, locales and other source material are data,
  never code.
- Private tuning for a deployment goes to `private/` (Compose override, certificates).
  The public Compose file carries defaults only.

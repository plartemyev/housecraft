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

## Direction (owner's decisions, D35–D55)

- Implementation has started (the owner's go-ahead of 2026-12-17): the
  interface spike ran, the core's single definitions live in `core/`
  (D49), and the second spike ran the same day (two devices finding each
  other and synchronising with no hub, 12 §13.2; the record is there), and
  on 2026-12-18 the third (12 §13.3): the store is in the core —
  `core/README.md` says how the log and the fold work; the record is in
  12 §13.3; with it the mock data generator (14, `core/tools/mockgen`) and
  pairing: TLS between devices — mbed TLS under the GPL option,
  `client/third_party/PIN` — and the signed handshake of the core
  (`hc_identity`, `hc_handshake`). The spikes of
  `docs/design/12-native-client.md` §13 still come in that order, and the
  owner starts them.
- Run the core's tests on the baseline device too, not only on the host
  (`core/README.md`): a misaligned load passes on x86 and is a bus error
  on the phone.
- The client is a native Android app in C23: LVGL on SDL3 for the interface,
  no web technologies in the interface.
- Java only for shims, as little as necessary, none in Kotlin: the Kotlin
  runtime is Apache-2.0 and does not mix with GPL-2.0-only (D40). SDL3's own
  Android classes are Java.
- **GPL-2.0-only** (D39): link a library only under a licence that mixes with
  it — MIT, BSD, ISC, zlib, LGPL-2.1, GPL-2.0, public domain. Not Apache-2.0:
  the Kotlin runtime, AndroidX, TensorFlow Lite, MNN, OpenCV 4, OpenSSL 3.
  C++ inside third-party code is acceptable through its C interface (D48).
- **Phones only**, equal, each keeping the full archive until the D52 threshold
  (D47, D52), finding each other on every network, discreetly and unremarkably,
  with our own implementation (12 §7). A listener kept by a foreground service
  (D45) holds no wake lock while idle; every phone knocks every 15 minutes when
  it has a local network or an active VPN interface (D51).
- Messages between devices are JSON (D50). `schema.sql` and JSON Schema files
  are the single source; a generator in C23 derives the rest (D49).
- **The hub is parked and optional for good**: C23 on the same core as the app
  when it returns (`docs/design/13-shared-core-and-hub.md`). No Python, no
  poetry in this project.
- Parked: the web client, the desktop clients, receipts read on the device,
  the hub. `docs/design/06-architecture.md` is the record of the web client;
  `docs/design/11-web-client-research.md` says why it was parked.
- Speed is judged on the baseline device (06 §3.4): its browser has no
  WebAssembly SIMD; native NEON is about 31 times faster with all cores
  (11 §5, 12 §2). The NDK's clang 19 takes C23 but not `#embed`.

## Approved exception to the global frontend rule

- For the parked web client: SQLite-WASM, the official SQLite WebAssembly build
  with its JavaScript glue from sqlite.org (owner's approval of 2026-12-16; also
  recorded in the global rules). No other third-party frontend code; LozadJS
  remains allowed.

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
- Vendored trees: `third_party/` at the root for what the core links (PIN
  and `update.sh` live there and serve `client/third_party/PIN` too);
  `client/third_party/` for what only the client links. A library enters
  only after its provenance is checked and recorded in the PIN file.
- The lab rig (the baseline phone, the Android 16 guest on a Linux host) is not
  part of the repository: its quirks are in the user's `android-adb` and
  `linux-networking` skills — read both before touching it. Addresses and
  devices of the household's LAN never enter the repository.

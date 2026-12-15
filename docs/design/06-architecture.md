# Architecture

Status: draft v3 (2026-12-16). Related decisions: D1–D6, D10, D15, D18, D28, D30.
Facts about browsers and libraries were checked against the sources in §18.

## 1. Requirements

- R1. Full function offline for days (01, G1).
- R2. Targets: Firefox on the desktop, Fennec F-Droid on Android, Chromium/Chrome.
- R3. Frontend in plain JavaScript without third-party scripts or CSS. Approved
  exceptions: LozadJS, and the official SQLite-WASM build with its JavaScript glue
  (D3). All assets come from our own origin.
- R4. The hub is normally up (it sits on the house UPS), but clients must not depend
  on it: it can be down for maintenance, and the LAN can be down while devices are
  not.
- R5. Hub: Python managed with poetry; containers from `archlinux:latest`; nginx as
  the reverse proxy; the whole system deployable with Docker Compose.
- R6. A week of work on one device must survive storage pressure and a wiped phone.
- R7. Small concurrency: a handful of devices and users.
- R8. The data is sensitive. Devices reach the hub through a private VPN, but the
  network is designed for as if it were public: encryption and authentication on
  every link.
- R9. Every change arriving through the external API from a tool is applied only
  after a user approves it (08 §3).

## 2. Topology

```
                 LAN or VPN, HTTPS (TLS, verified certificates)

  Phones and laptops          Hub: FastAPI + SQLModel        modules (external
  (Firefox, Fennec,     ◄──── SQLite, event log, jobs   ◄── programs, future
   Chromium)                   nginx, backups              MCP server)
  working copies + UI          ▲      ▲
                               │      └── MQTT (planned): meters, temperatures
        WebRTC data channel ◄──┼── device to device, descriptions carried by hand
        or an encrypted file   │
        bundle between devices │
```

- **Client.** Holds the state tables, the events since its latest snapshot, and all
  logic and validation. Outgoing events wait in an outbox.
- **Hub.** Another replica that is normally online. It merges, keeps the authoritative
  merged log, serves snapshots to new devices, runs jobs (receipt parsing), renders
  labels and exports, collects sensor data, makes backups, and exposes the external
  API.
- **Modules.** External programs that read through the API and propose edits; they
  never write to the log directly.

## 3. Client storage (D3)

### 3.1 What is stored where

| Store | Holds |
| --- | --- |
| SQLite-WASM database in OPFS | The events since the latest snapshot, the state tables, the projection cache, thumbnails, the outbox flag |
| Cache API (through the service worker) | The application shell, so the app starts offline |
| `localStorage` | UI preferences: last view, list sizes |

The database runs in a dedicated worker, because synchronous file handles in OPFS
exist only there. The page talks to it by message passing. One tab writes at a time.

### 3.2 Support in the target browsers

| Capability | Firefox desktop | Fennec F-Droid | Chromium/Chrome | Source |
| --- | --- | --- | --- | --- |
| IndexedDB, service workers, WebRTC data channels | Yes | Yes | Yes | Long-standing in all three |
| OPFS (`navigator.storage.getDirectory()`) | Since 111 | Same engine | Desktop 86, Android 109 | MDN compatibility data |
| `createSyncAccessHandle()` | Only inside a dedicated worker | Same | Same | MDN |
| `navigator.storage.persist()` | Since 57; Firefox asks the user with a prompt | Same engine; confirm on the device | Since 55 | MDN compatibility data, MDN quotas page |
| `BarcodeDetector` | No | No | Yes, platform-dependent | MDN, caniuse, Bugzilla 1553738 |

Fennec F-Droid is built from the current Firefox release, so it carries the same
storage engine as desktop Firefox. SQLite-WASM is the SQLite project's own build,
documented at sqlite.org.

What MDN documents about persistence: origin data is *best-effort* by default and is
evicted, least recently used first, when the device runs low on storage. Eviction
removes all of an origin's data at once. An origin that holds persistent storage
(`navigator.storage.persist()`) is skipped by that eviction. In Firefox the
best-effort quota is the lesser of 10 % of the disk and 10 GiB; persistent origins
may use up to half the disk. The app therefore asks for persistent storage on first
run, shows whether it got it, and treats the hub and the backups as the durable
copies.

### 3.3 Provenance

The WASM build is pinned to a SQLite release and vendored from sqlite.org together
with its JavaScript glue, served from our origin like every other asset. It is the
only third-party code in the frontend besides LozadJS.

## 4. One definition, many uses (D18)

The same model exists on the hub (Python) and in every client (JavaScript), which is
a duplication trap. Rule: each concept is defined once and derived everywhere else.

| Concept | Defined as | Derived to |
| --- | --- | --- |
| Tables and columns | SQLModel classes on the hub | Hub schema; `schema.sql` bundled with the client at build time; OpenAPI; physical ER diagrams |
| Event payloads, API bodies | Pydantic models | JSON Schema used by the client for validation and by the conformance tests |
| Projections (event → tables) | SQL statements in one `projections.sql` | Executed by both SQLite engines; host code only shuttles rows |
| UI strings | Message catalogs (09) | Loaded by the client and the hub |
| Reference data: categories, units, nutrients, norms, yields, recipes | Data files | Imported; never code |

Generated files are never edited by hand; continuous integration regenerates them
and fails on a difference. The same event fixtures are folded by the hub and by the
client and must give identical tables.

To be settled in the first implementation spike: whether every projection can stay
pure SQL, in particular the recompute-after-late-count case (02 §11). If not, the
host languages carry a small incremental fold and the SQL *views* remain the
reference the fold is tested against.

## 5. Synchronisation (D2)

### 5.1 Principles

- Events are what flows between devices, with a snapshot for a device that has
  fallen behind. Records and reports are derived on every device.
- Delivery is idempotent and order-independent: any two replicas that have seen
  the same set of events compute identical state.
- Groups (02 §10.2) are atomic; a message never splits one.
- The messages are the same whatever the transport: HTTPS to the hub or a WebRTC
  data channel to another device.

### 5.2 Ordering

Every event carries a hybrid logical clock value: the maximum of the device's
physical clock and the newest clock value it has seen, plus a counter. That gives a
total order `(hlc, dev, seq)` which respects cause and effect and tolerates clock
drift. A vector clock `vc: {device → highest seq seen}` tells a replica what the
other one already has. It has meaning only as a contiguous prefix: `vc[dev] = n`
means the replica holds every event `1..n` of that device. A replica never advances
that entry past a gap; on receiving a gap it requests the missing earlier sequence
numbers first.

### 5.3 Protocol

```
POST /api/v1/sync            (or the same JSON over a data channel)
  { "vc": {"phone-a": 4211, "hub": 9007},
    "events": [ …own events not yet pushed, whole groups only… ] }
→ { "vc": {…the peer's vector clock…},
    "events": [ …events the caller lacks, oldest first, groups intact… ],
    "more": false }
```

The caller applies what it receives, updates its vector clock and repeats until
neither side has anything left. Merging is idempotent on `dev:seq`. Responses are
paginated only at group boundaries: `more: true` means the caller repeats with its
updated vector clock for the next page, and a group is never split across pages or
messages. Request and response size limits allow one whole group (a shopping run may
be about a thousand small events). A peer that no longer holds events below its
snapshot boundary cannot serve them; it offers its snapshot instead (§5.5) or
directs the caller to another holder.

Outbox: an event is written as *not pushed* and flushed on start, on `online`, when
the page regains focus, and right after each local write when online. Firefox has no
background sync, so nothing is attempted while the page is closed; unflushed work
waits.

### 5.4 Worked merge case

Flour at `Cellar.Bin4`, level 1 000 g, two devices that cannot reach the hub:

1. Device A cooks borsch: `stock.out` 720 g → 280 g.
2. Device B counts the bin: `stock.count` 300 g.
3. Device A stores a new bag: `stock.in` 2 000 g.

Neither blocks the other. After the merge both fold the same three events in clock
order: 1 000 − 720 = 280; the count resets to 300; plus 2 000 = 2 300. A's own view
before the merge was 2 280, so A sees a correction arrive, which is what the count
meant. Had B's count been typed first but delivered after A had already applied
later events, A would recompute that one key from its history (02 §11).

### 5.5 Bootstrap, blobs, versions

- **New device.** Pairing, then a snapshot: the hub's synced state tables and the
  vector clock of the log prefix they represent, compressed. Hub-only tables
  (`access_token`, `job`, raw series) are not in it; rollups are fetched through the
  utilities API. The client writes it into OPFS and continues with incremental sync.
  If a device pushes a sequence number lower than what the hub already holds for
  that device (a stale restore), the hub refuses the push and orders a pull.
- **Snapshots and retention** (D30). The hub builds a snapshot of the state tables
  nightly and every 20,000 events. A client adopts one when installed or restored,
  when its backlog of events to pull exceeds 50,000, and when idle; it then prunes
  events older than the snapshot's vector clock. A device returning after a long
  absence does not replay the missed events: it takes a snapshot and merges its own
  unsent events as late arrivals in HLC order, never blindly on top. An event newer
  than the snapshot's per-device sequence numbers is fetched normally; an event
  that lands behind a stock count inside the pruned range marks that key
  needs-rebase and the client fetches that key's history from the hub, which keeps
  the full log (02 §11, 10 §6). A peer that no longer holds old events can offer its
  snapshot over the same transport instead of serving them; the receiving device
  keeps its outbox and applies unsent events as late arrivals.
- **Blobs.** Content-addressed by SHA-256, uploaded after the events that reference
  them over `PUT /api/v1/blobs/{sha256}`, downloaded on demand over
  `GET /api/v1/blobs/{sha256}`; phones keep thumbnails (§9).
- **Versions.** Each event type has a schema version. Unknown types are stored and
  skipped. The hub advertises the minimum client version.
- **Bundle.** A file of events plus a vector clock, encrypted and authenticated
  (§7). It is the transport of last resort, the restore path, and the readable
  backup.

## 6. Transports and peer-to-peer (D4)

### 6.1 Findings

- **Iroh in a browser is relay-only.** Iroh's documentation states it directly:
  "All connections from browsers to somewhere else need to flow via a relay server",
  because the browser sandbox cannot send UDP packets. Direct connections through
  WebTransport or WebRTC are described as possible future expansions. A relay is a
  server, on the internet or self-hosted, so Iroh cannot connect two devices while
  the hub and the internet are down; and it brings a large WASM module outside the
  approved exceptions. Dropped.
- **WebRTC data channels** work between all three targets on a LAN without any
  server, once the peers have exchanged session descriptions. WebRTC deliberately
  does not define how they are exchanged. Every WebRTC connection is encrypted by
  DTLS, and the description carries the peer's certificate fingerprint, which is
  what makes a hand-carried description an introduction.
- **HTTP to the hub** needs nothing else and is easy to debug.
- **A file bundle** needs no network at all and doubles as the human-readable
  backup.

### 6.2 Comparison

| Transport | Hub down | No infrastructure at all | Third-party code | Role |
| --- | --- | --- | --- | --- |
| HTTPS to the hub | — | No | None | Primary |
| WebRTC data channel, hand-carried descriptions | Yes | Yes, if the devices share a link | None | Second path, from the start |
| File bundle | Yes | Yes | None | Backup, restore, import |
| WebRTC with the hub as signalling relay | No | No | None | No advantage over HTTPS to the hub |
| Iroh (WASM) | No | No | Large | Dropped |

### 6.3 WebRTC data channel from the start

- **When it matters.** The hub is unreachable (maintenance, reconfiguration); the
  Wi-Fi is down but two phones can share a hotspot; or one device should see
  another's change at once while the hub is not on the path.
- **Introductions by hand.** The initiator's device produces one text blob: the
  offer with all connection candidates gathered *before* the blob is made, so one
  copy is enough (no trickle). The blob is compressed and base64-encoded, about a
  kilobyte, and travels by clipboard, by a messaging app, or as a QR code shown on
  another screen. The other device answers with a second blob.
- **Security.** DTLS encrypts the channel. The certificate fingerprint inside the
  description identifies the peer; because the owner carries the description
  personally, that is an authentication (§7). A short safety code computed from
  both fingerprints is shown on both screens for comparison.
- **Lifecycle.** The channel stays open while both pages are open. Each side sends
  its vector clock on connect and after every local change. Reconnecting repeats
  the introduction; the perfect-negotiation pattern resolves role conflicts.
- **Limits.** Only when both devices are switched on at the same time, and phones
  need a way to hand over a kilobyte of text. QR display on the client needs a QR
  encoder of our own, since no third-party library is allowed; clipboard comes
  first.

The sync layer is written against a small transport interface, so HTTPS and the
data channel are two modules behind the same messages.

## 7. Security: the network is treated as public (D6)

| Link or asset | Protection |
| --- | --- |
| Device ↔ hub, in transit | TLS with certificate verification on every connection. The hub has a hostname of its own; nginx obtains and renews its certificate from a public certificate authority (ACME). A certificate that does not verify is never accepted |
| Device ↔ hub, identity | Pairing with a one-time code created by an admin; the device receives a 256-bit token (stored hashed on the hub) and registers a public key generated with WebCrypto. Tokens are revocable; pairing attempts are rate-limited |
| Device ↔ device | DTLS, plus the fingerprint carried in the hand-carried description, plus the safety-code comparison (§6.3). The device directory (device id → public key) syncs as data, so a peer's key can be checked against what the hub registered |
| Authorship | Every event names the device that authored it; tool-authored events also name the approving user (08 §3). Batch signatures with the device keys are an optional later hardening |
| Hub at rest | Disk encryption recommended; the service runs as an unprivileged user in its container; no shell, no SSH inside the container |
| Clients at rest | Protected by the operating system (device encryption, screen lock). Field-level encryption at rest is out of scope for the first version (D29) |
| Bundles leaving the property | Encrypted and authenticated with a key derived from a passphrase (WebCrypto, AES-GCM) |
| External modules | Scoped tokens; reads limited by scope; edits only as proposals approved by a user |
| Off-site backups | Encrypted before they leave |

The origin (scheme, host, port) owns the browser's storage. A replica saved under one
address is invisible under another, so the canonical hub address is fixed before the
first device is paired and never changes; it is a hostname, never an IP.

Nothing is published to the public internet; remote access is the private VPN. The
system is nevertheless built to be safe without that assumption.

## 8. Hub (D5)

**Stack.** Python managed with poetry; FastAPI with SQLModel for models, request
and response schemas, and the OpenAPI document; Alembic for migrations; SQLite in
WAL mode — one file to back up, robust against power cuts, ample for this load; uvicorn
as the server.

**Processes.** One Compose project:

| Service | Work |
| --- | --- |
| `web` | FastAPI: sync, API, pairing, labels, exports, snapshot, sensor ingestion |
| `worker` | Jobs from the `job` table: receipt preparation and parsing (07 §5), rollups, backups, rate updates |
| `receipt-ai` (optional) | The local vision model behind an OpenAI-compatible endpoint; GPU through a Vulkan compute backend, CPU as the fallback (07 §5.4) |
| `nginx` | Reverse proxy: TLS termination, request size limits, static assets |

**Deployment.** `compose.yaml` carries the defaults; installation-specific tuning —
domain, certificate paths, model choice, resource limits, MQTT broker address — lives
in a Compose override file that is not committed. Containers start from
`archlinux:latest`.

**Back office.** No third-party admin panel (the frontend rule). Structure is
maintained in the app's own admin screens, and a `housecraft` command line covers
initialisation, users, tokens, imports, checks and backups.

**Backups.** Nightly `VACUUM INTO` copy moved to a second machine, and an encrypted
off-site copy. Clients are not backups of the log: under retention they hold recent
events only (10 §6).

## 9. Cross-cutting records and blobs

- **Translations.** All display text is a `translation` row (09 §5).
- **Notes.** Free text attached to any record.
- **Blobs.** Files addressed by SHA-256. Photos are resized in the client with the
  Canvas API before upload, so a receipt photo is a few hundred kilobytes. The hub
  keeps originals; phones keep thumbnails and fetch originals on demand. Receipt
  photos never leave the property.

## 10. Client application

- Static ES modules without a build step, plus the generated `schema.sql` and
  message catalogs: `db-worker.js` (SQLite-WASM in OPFS), `sync.js`, transports,
  `views/`, `ui.js`, `sw.js` for the shell. Own-origin assets, system fonts, inline
  SVG icons, LozadJS self-hosted for lazy images.
- Mobile first. The phone is the main input device; laptops and the desktop do bulk
  work.
- Offline is visible and calm: an outbox count and the time of the last sync.
  Nothing waits for the network.
- Installed from the browser's menu; persistent storage is requested on first run
  and its status shown.
- Labels carry a short code and a QR code rendered on the hub. Firefox has no
  `BarcodeDetector`, and camera scanning would need a third-party library. So:
  typed codes, a keyboard-style barcode scanner on the desktop, or the system
  camera app copying the QR text.

## 11. External API

Versioned under `/api/v1`, documented by OpenAPI, designed so that a future MCP
server is a thin layer over it. Every edit from a tool is a proposal until a user
approves it. Details in 08.

## 12. Localization

Full localization from the first line: Russian and English shipped, other languages
added as data. Locale per user. Details in 09.

## 13. Durability and backup

Copies, outermost first: working copies on phones and laptops (state and recent
events); the hub database with the full log; the nightly hub backup on a second
machine; an encrypted off-site copy; printable exports (labels, stock lists) for a
long outage. No telemetry, no requests to third parties.

## 14. Scale envelope

Scale follows the growth model (10). About a thousand purchased lines a week make
roughly 400,000 events and 0.3 GB of log a year; the present state stays small while
history grows linearly, which is what retention (§5.5) handles. The optional vision
model needs a few gigabytes of memory for a 4–12 billion parameter model at four-bit
quantization and is sized against the hub's actual hardware.

## 15. Verification strategy

Real-phone experiments and model benchmarks are deferred to later sessions (01 §8).
The list is what the implementation sessions will run.

- **Merge convergence.** Property-based tests deliver event streams shuffled,
  partitioned and duplicated; every replica must compute identical tables. The same
  fixtures run through the hub and the client.
- **Generated definitions.** Continuous integration regenerates `schema.sql`, JSON
  Schema and diagrams and fails on a difference.
- **Protocol.** Offline and online transitions, stale restores, group integrity,
  late events behind a snapshot or stock count (fetch and rebase), snapshot handoff
  from a pruned peer, WebRTC introduction and reconnection.
- **Security.** A connection with an untrusted certificate must fail; a revoked
  token must fail; a module token must not be able to write to the log.
- **UI.** Playwright with the system Chromium for flows with the network cut;
  Firefox through Playwright's Firefox build; Fennec on a real device over adb for
  what engines differ in (persistent storage prompt, install, service worker, OPFS).
- **Drills.** Hub switched off for a day; a phone wiped and restored from a bundle.

## 16. Reading of the coding rules

The owner's global "Power of Ten" rules were written for safety-critical C. They are
applied liberally here and kept as an ideal to strive for (D20):

| Rule | Reading here |
| --- | --- |
| 1. Simple control flow, no recursion | As written. Trees are walked with explicit stacks |
| 2. Bounded loops | Every `while` has a visible bound or an assertion |
| 3. No allocation after initialisation | Not applicable; replaced by the data budget in §14 |
| 4. Functions of at most 60 lines | As written |
| 5. Assertions, recovery on failure | Assertions on event payloads and invariants I1–I9; a failing event is rejected and reported, never half-applied |
| 6. Smallest scope for data | As written |
| 7. Check return values and parameters | As written |
| 8. Limited preprocessor use | No metaprogramming beyond what FastAPI and SQLModel do by design |
| 9. Restricted pointers | Not applicable |
| 10. All warnings, static analysis, zero warnings | Strict linters and type checks in continuous integration for both languages |

## 17. Risks

| Risk | Mitigation |
| --- | --- |
| Entry discipline decays and the system lies | Inbox flow, labels, weekly counts, low-friction forms, receipt photos |
| Phone storage evicted or wiped | Persistent storage request; the hub is authoritative; bundles |
| Canonical address changes and orphans a replica | Decide before pairing; hostname, never an IP |
| Stale device restore pushes old data | The hub refuses regressed sequences |
| WebRTC introductions are too clumsy to be used | They are the second path, not the first; clipboard first, measure before adding QR |
| Approval fatigue for tool proposals | Proposals are batched, previewed and approved in bulk (08 §3) |
| Projections cannot all stay pure SQL | Host-language fold with SQL views as the reference (§4) |
| The vision model is too slow or inaccurate on the hub | Manual entry always available; the model is an optional service, benchmarked first |
| Scope creep | Phases; each phase is usable on its own |
| Copyright of the cookbook | Private scan; only cited facts in the public repository |
| Typing the recipe corpus is slow | Start with the dishes the family eats; yield tables first |
| History outgrows a phone | Snapshots and log pruning in the core; the detail tier when a threshold is passed (10 §6) |
| The catalog fills with duplicate kinds | Merge and alias tool and fuzzy suggestions in the core (10 §5) |
| A thousand lines a week wear out the people who type them | Parsed receipts and repeat-last-basket (07 §4, 10 §5) |

## 18. References

- SQLite WebAssembly and JavaScript documentation:
  <https://sqlite.org/wasm/doc/trunk/index.md>;
  persistence options: <https://sqlite.org/wasm/doc/trunk/persistence.md>;
  overview: <https://powersync.com/blog/sqlite-persistence-on-the-web>.
- Iroh, WebAssembly and Browsers: <https://docs.iroh.computer/languages/wasm-browser>.
- MDN compatibility data, `StorageManager` (OPFS since Firefox 111; `persist()`
  since 57): <https://developer.mozilla.org/en-US/docs/Web/API/StorageManager>.
- MDN, `FileSystemFileHandle.createSyncAccessHandle()`:
  <https://developer.mozilla.org/en-US/docs/Web/API/FileSystemFileHandle/createSyncAccessHandle>.
- MDN, Storage quotas and eviction criteria:
  <https://developer.mozilla.org/en-US/docs/Web/API/Storage_API/Storage_quotas_and_eviction_criteria>.
- MDN, WebRTC: signalling <https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Signaling_and_video_calling>,
  protocols <https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Protocols>,
  perfect negotiation <https://developer.mozilla.org/en-US/docs/Web/API/WebRTC_API/Perfect_negotiation>.
- Fennec F-Droid: <https://f-droid.org/en/packages/org.mozilla.fennec_fdroid>.
- Barcode Detection API: <https://developer.mozilla.org/en-US/docs/Web/API/Barcode_Detection_API>,
  <https://caniuse.com/mdn-api_barcodedetector>.
- llama.cpp on integrated GPUs through Vulkan:
  <https://zenvanriel.com/ai-engineer-blog/local-ai-integrated-graphics-vulkan-offload>,
  <https://freakyjolly.com/llama-cpp-vulkan>;
  GPU detection in the official Docker image:
  <https://github.com/ggml-org/llama.cpp/issues/24474>.
- Local-first software: <https://www.inkandswitch.com/essay/local-first>.

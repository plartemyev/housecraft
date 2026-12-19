# Architecture

Status: draft v4 (2026-12-16). Related decisions: D1–D6, D10, D15, D18, D28, D30,
D33, D34. Facts about browsers and libraries were checked against the sources in §18
and measured on the baseline device (§3.4).

**Parked with the web client (D35, 2026-12-16).** This document describes the
browser client and stays as its record: §3 (storage), §6 (transports) and §10
(the application) are not built while it is parked. What transfers to the
native client is in 12 §3–4; the findings behind the decision are in 11. The
hub's stack of §8 (D5) is superseded (D43), and §7 and §8 are parked with the
hub (D44); the hub's direction is in 13. The Python models of §4 are superseded
by D49 (13 §5), and the question whether every projection stays pure SQL is
settled: it does (13 §5). §15 is the parked web client's verification record;
the native client's spikes are in 12 §13.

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
exist only there. The page talks to it by message passing. One tab writes at a time,
and on the baseline device (§3.4) that has to mean more than good intentions: a
second tab that arrives while a write transaction is open is refused, and with the
`opfs-sahpool` VFS a second tab is refused as long as the first one is open. One tab
therefore *owns* the database: it holds a Web Lock (`navigator.locks`) while it is
open, and any other tab of the origin waits for the lock or says that the app is
already open elsewhere.

### 3.2 Support in the target browsers

| Capability | Firefox desktop | Fennec F-Droid | Chromium/Chrome | Source |
| --- | --- | --- | --- | --- |
| IndexedDB, service workers, WebRTC data channels | Yes | Yes, verified on the device | Yes | Long-standing in all three; §3.4 |
| OPFS (`navigator.storage.getDirectory()`) | Since 111 | Same engine, verified | Desktop 86, Android 109 | MDN compatibility data; §3.4 |
| `createSyncAccessHandle()` | Only inside a dedicated worker | Same, verified; a second handle on an open file fails with `NoModificationAllowedError` | Same | MDN; §3.4 |
| SQLite-WASM VFS `opfs` | Needs the COOP and COEP response headers, because it uses `SharedArrayBuffer` | Verified under those headers | Same | sqlite.org persistence guide |
| SQLite-WASM VFS `opfs-sahpool` | No special headers; one connection to a database at a time | Verified | Same | sqlite.org persistence guide |
| SQLite-WASM VFS `opfs-wl` | Needs `Atomics.waitAsync()` | Not in Gecko 143, present in Gecko 161 | Since 2025 | sqlite.org persistence guide; §3.4 |
| `navigator.storage.persist()` | Since 57; Firefox asks the user with a prompt | Verified: a prompt, and both answers are remembered per origin | Since 55 | MDN compatibility data, MDN quotas page; §3.4 |
| Installing the web app from the browser's menu | Not applicable | Needs HTTPS: "Add app to Home screen" installs an app that opens without browser controls; over plain HTTP only a shortcut to a browser tab | Menu entry or an install prompt | §3.4 |
| A private certificate authority | `about:config` | Not trusted unless the hidden setting "Use third party CA certificates" is switched on; verified on the device | Not trusted by default | §18; §3.4 |
| WebRTC data channel, largest single message | 1 GiB | 1 GiB, but 256 KiB when the peer is Chromium | 256 KiB | §3.4 |
| `BarcodeDetector` | No | No, verified | Yes, platform-dependent | MDN, caniuse, Bugzilla 1553738 |

Fennec F-Droid is built from the current Firefox release, so it carries the same
storage engine as desktop Firefox. Releases after 143 need Android 8, so a phone on
Android 7 stays on Gecko 143: it is the oldest engine the client meets and the
baseline of §3.4. SQLite-WASM is the SQLite project's own build, documented at
sqlite.org.

What MDN documents about persistence: origin data is *best-effort* by default and is
evicted, least recently used first, when the device runs low on storage. Eviction
removes all of an origin's data at once. An origin that holds persistent storage
(`navigator.storage.persist()`) is skipped by that eviction. In Firefox the
best-effort quota is the lesser of 10 % of the disk and 10 GiB; persistent origins
may use up to half the disk. The app therefore asks for persistent storage on first
run, shows whether it got it, and treats the hub and the backups as the durable
copies.

Measured on the baseline device: the prompt names the origin, and *Allow* as well as
*Don't allow* is remembered, so a later call returns at once without asking; a user
who declined has to change it in the browser's site settings. Allowing raised the
quota from a tenth of the data partition to half of it. Installing the app does not
by itself grant persistence, so the request stays necessary.

### 3.3 Provenance

The WASM build is pinned to a SQLite release and vendored from sqlite.org together
with its JavaScript glue, served from our origin like every other asset. It is the
only third-party code in the frontend besides LozadJS.

### 3.4 The baseline device

The floor the client has to work on is a phone on Android 7 with a 32-bit ARM
processor and 2 GB of memory. Android 7 cannot install Fennec F-Droid after 143, so
Gecko 143 is the oldest engine the client meets, and a browser that no longer
receives updates (§17). The measurements below were taken
on such a phone on 2026-12-16, with SQLite-WASM 3.54.1, pages served from the phone
itself, and Chromium 159 on a desktop machine as the other WebRTC peer.

| Operation | Result |
| --- | --- |
| SQLite-WASM loaded in a dedicated worker | 1–2 s |
| 5,000 events in one transaction, VFS `opfs-sahpool` | 0.8–1.7 s |
| One event committed on its own, VFS `opfs-sahpool` | 47 ms |
| The same two operations, VFS `opfs` | 1.1 s; 139 ms per commit |
| `GROUP BY` over 5,200 events | 72–119 ms |
| 200 single-row changes applied and rolled back | 47–82 ms with `opfs-sahpool`, 310 ms with `opfs` |
| 1 MiB written to and read from a plain OPFS file | 23–36 ms written and flushed, 2–5 ms read |
| Events still there after the browser was killed | Yes; `integrity_check` ok |
| Service worker registered, activated and in control | 0.25–0.5 s |
| Application shell from the cache, server down, browser cold-started | Yes, in a tab and as an installed app |
| WebRTC offer and answer, complete with candidates | 0.6–0.7 kB each |
| WebRTC data channel, phone to desktop Chromium, 1 MiB each way | 0.4 s each way, about 20 Mbit/s |
| WebRTC round-trip time on the LAN | 5–8 ms |

What follows from it:

- Single entries commit in the foreground; a receipt with hundreds of lines goes
  into one transaction. `opfs-sahpool` is the faster VFS for both, and it needs no
  response headers (§3.1, D33).
- A what-if preview that writes and rolls back 200 changes takes 47–82 ms, which is
  at the limit of the old budget of 50 ms (01 §4; raised to 150 ms, D65); a preview computed by `SELECT` over
  the pending changes, without writing, is the shape to aim for.
- A message to a Chromium peer is at most 256 KiB, and both engines reject a larger
  one with an exception instead of dropping the channel. A group that is larger
  travels as several messages that the receiver applies as they arrive (§5.3, D61).
- The WebRTC descriptions are small enough to carry by hand as they are, before any
  compression (§6.3).
- On one LAN, ordinary UDP packets travelled both ways between a phone and the
  virtual machine, a broadcast datagram reached the machine from the phone, but a
  broadcast datagram did not reach the phone: its Wi-Fi was in power-save mode. A
  web page cannot send a broadcast in any case, so introductions stay hand-carried
  and nothing in the design relies on one.

The same probes ran on the current engine, Gecko 161 in a 64-bit Android 16 virtual
machine. SQLite-WASM loads in 0.3 s, 5,000 events take 0.5 s, `GROUP BY` 44 ms and
the 200-change what-if 93 ms with `opfs-sahpool`; `opfs-wl` is available there and
behaves like `opfs`; data survived a killed browser, and the shell started from the
cache with the server down. A single commit took 150 ms in that machine, an artefact
of its emulated disk, which says nothing about a real device of that class. Its
browser gathered no ICE candidates on any of its networks, even with an adapter on
the real LAN, so the data channel was not exercised there.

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
- A group (02 §10.2) keeps its events together where a message fits them; a
  group larger than a message or the page's event capacity is split, and the
  fold applies its events as they arrive without waiting for the group (D61).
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
Revised by the third spike (12 §13.3): a hole is permanent on a phone restored
from an older bundle, and the prefix alone made two devices send each other the
events above it without end. A message's clock now carries the ranges the sender
holds above its holes, and a page leaves those out.

**Clock skew (D62).** The signed handshake hello carries each side's wall clock;
a difference beyond 30 minutes refuses the session on both sides, and the store
refuses events stamped more than 30 minutes ahead of local time (bundle import
included). The client warns which clock is ahead, opens the system time settings,
and after the clock is corrected can re-sign this device's future-stamped events
with fresh HLC values, keeping `dev:seq`, payload and order, so a corrected clock
recovers without losing unsynced work.

### 5.3 Protocol

```
POST /api/v1/sync            (or the same JSON over a data channel)
  { "vc": {"phone-a": 4211, "hub": 9007},
    "events": [ …own events not yet pushed, groups together where they fit… ] }
→ { "vc": {…the peer's vector clock…},
    "events": [ …events the caller lacks, oldest first, groups together where they fit… ],
    "more": false }
```

The caller applies what it receives, updates its vector clock and repeats until
neither side has anything left. Merging is idempotent on `dev:seq`. Responses are
paginated where no group is open where groups fit; a group larger than one message
or the page's event capacity is split across pages (D61), and the receiver applies
its events as they arrive. Request and response size limits allow a shopping run
(a thousand small events) where it fits in one message. Over a data channel one
message is at most 256 KiB (§3.2), so a larger group travels as several messages
that carry the group's id, without waiting for its last one. A peer
that no longer holds events below its
snapshot boundary cannot serve them; it offers its snapshot instead (§5.5) or
directs the caller to another holder.

Outbox: an event is written as *not pushed* and flushed on start, on `online`, when
the page regains focus, and right after each local write when online. Firefox has no
background sync, so nothing is attempted while the page is closed; unflushed work
waits.

### 5.4 Worked merge case

Flour at `CELLAR.BIN4`, level 1 000 g, two devices that cannot reach the hub:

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
  copy is enough (no trickle). Measured on the baseline device, such an offer or
  answer is 0.6–0.7 kB before compression (§3.4); the blob is base64-encoded and
  travels by clipboard, by a messaging app, or as a QR code shown on another
  screen. The other device answers with a second blob.
- **Who offers.** The offering side is the one that starts the connection checks.
  When only one of the two devices can reach the other, the device that *cannot* be
  reached offers and the reachable one answers; phone to desktop was measured in
  that shape across a network address translation. Where both reach each other, as
  on one hotspot, either side can offer.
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
  first. Local discovery by broadcast cannot replace the introduction: a web page
  has no broadcast, and the phone on Wi-Fi in power-save mode received no UDP
  broadcast from the LAN (§3.4).

The sync layer is written against a small transport interface, so HTTPS and the
data channel are two modules behind the same messages.

## 7. Security: the network is treated as public (D6)

| Link or asset | Protection |
| --- | --- |
| Device ↔ hub, in transit | TLS with certificate verification on every connection. The hub has a hostname of its own; nginx obtains and renews its certificate from a public certificate authority (ACME). A certificate that does not verify is never accepted |
| Device ↔ hub, identity | Pairing with a one-time code created by an admin; the device receives a 256-bit token (stored hashed on the hub) and registers a public key generated with WebCrypto. Tokens are revocable; pairing attempts are rate-limited |
| Device ↔ device | TLS with a signed handshake and a safety number at first pairing; the device directory (device id → public key) syncs as data. Events are signed individually (D60) and future clock skew beyond 30 minutes is refused with a warning and recovery (D62) |
| Authorship | Every event names the device that authored it and carries its Ed25519 signature, verified against the device directory (02 §10.1, D60); tool-authored events also name the approving user (08 §3) |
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
- Installed from Fennec's menu with "Add app to Home screen". That entry appears
  only for an HTTPS origin with a manifest, icons of 192 px and 512 px, and a
  service worker; the installed app opens without browser controls. Installing
  does not grant persistent storage, so it is still requested on first run and its
  status shown (§3.2).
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

The real-phone experiments ran on 2026-12-16 on the baseline device (§3.4); the
vision-model benchmarks remain deferred (01 §8). The list is what the implementation
sessions will run. The device part uses a small rig: a static server on the phone
serves the probe pages at `http://localhost`, which is a secure context; every page
posts its steps to that server and takes its next address from it, so a session is
driven over adb without touching the browser's toolbar.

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
  what engines differ in (persistent storage prompt, install, service worker, OPFS),
  repeated on the baseline device for every release.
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
| A private certificate authority is tried on the hub | Fennec ignores it unless a hidden setting is changed; the hub's certificate comes from a public authority (D28) |
| A phone that stays on Android 7 runs Fennec 143, which receives no more updates | It is the floor, not a recommendation: such a phone is used behind the household VPN only (§7), and D34 lets the floor rise when the last such phone is retired |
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
- Mozilla, "Raising the Minimum Android Version for Firefox" (2025): from Firefox
  144 on, Android 8 is the minimum and 143 is the last release for Android 7,
  <https://blog.mozilla.org/futurereleases/2025/09/15/raising-the-minimum-android-version-for-firefox>.
- Fennec and certificate authorities of the operating system: Jeroen HD,
  "Firefox for Android: using a custom certificate authority" (2021),
  <https://blog.jeroenhd.nl/article/firefox-for-android-using-a-custom-certificate-authority>;
  Fenix issue 3728, <https://github.com/mozilla-mobile/fenix/issues/3728>.
- Barcode Detection API: <https://developer.mozilla.org/en-US/docs/Web/API/Barcode_Detection_API>,
  <https://caniuse.com/mdn-api_barcodedetector>.
- llama.cpp on integrated GPUs through Vulkan:
  <https://zenvanriel.com/ai-engineer-blog/local-ai-integrated-graphics-vulkan-offload>,
  <https://freakyjolly.com/llama-cpp-vulkan>;
  GPU detection in the official Docker image:
  <https://github.com/ggml-org/llama.cpp/issues/24474>.
- Local-first software: <https://www.inkandswitch.com/essay/local-first>.

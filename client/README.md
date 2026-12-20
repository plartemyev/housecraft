# housecraft client

The native Android client in C23: LVGL on SDL3 (D36). This directory holds
the spikes of `docs/design/12-native-client.md` §13 — the interface (§13.1),
two phones finding each other and synchronising with no hub (§13.2), and the
store of the third (§13.3: the events in SQLite, the core's) — and grows
into the app afterwards.

## Layout

- `ui/model.json` — the source of truth for the interface model: four
  destinations, all 25 pages with enum/title/builder/summary, shared
  behavioural facts and the typed Salt wireframe nodes. `tools/uigen.c`
  validates it against `app/src` and `core/catalogs/`, generates
  `docs/design/ui/*.puml` and updates the marked blocks of
  `docs/design/ui/README.md`; page `controls` (catalog keys) and `actions`
  (`*_cb` callbacks) are checked against each builder body. `client/check.sh`
  verifies the generated files, rendered SVGs (PlantUML required) and host
  tests; edit the model, not the generated wireframes or README blocks.
  Build `uigen` with the host target (below).
- `CMakeLists.txt` — one build for the host (a Linux SDL3 window) and for
  Android (libmain.so + a signed APK without Gradle). The APK machinery is
  SDL's own (`third_party/SDL/cmake/android/`): aapt2, javac, d8, zip,
  zipalign, apksigner as CMake custom commands.
- `app/src/` — the C sources: `main.c` (SDL3 main callbacks), `bridge.c`
  (the SDL3 glue LVGL does not ship: window, the software display buffer
  flushed 1:1 at the window's pixel resolution, input, filesystem, fonts),
  `screens.c` (the four-tab shell, router/page stack, shared widgets: cards,
  buttons, fields, selection-sheet selectors and pickers, place tree,
  date pickers, disclosures, confirm dialog, banners/status, colours and type
  scale), `ui_stock.c` (search-first
  Stock list, item page, contextual stock operations with contextual
  advanced actions), `ui_shop.c` (shopping list, purchase cart/review, orders
  in transit, pay/deliver/cancel), `ui_money.c` (overview, accounts and
  spending, transfer, exchange rate, what-if) and `ui_more.c` (first-run
  setup, accounts/categories, Items and places, Family and devices, backup,
  pairing wizard, conflict cards, collapsed diagnostics). All screens read
  and write the store through the core's `hc_view` and `hc_action` and the
  `net_*` wrappers; the layout follows `docs/design/ui` (D67); and the net
  code of spike 2:
  `net.c` (one thread: the listener, the announcement, the knock, the two
  searches, and since spike 3 the owner of the store; `net.h` carries the
  ports and the group address), `session.c` (one synchronisation session
  over TLS, 06 §5.3: the signed handshake of the core first, then the
  events, on the store it is given; the pairing offer and request run
  through it), `tls.c` (TLS between devices, 12 §7.6: mbed TLS over a
  connected socket, the device's self-signed certificate made at its first
  start; the configuration is `app/tls/mbedtls_config.h` and
  `app/tls/psa_crypto_config.h` beside it), `peers.c` (the addresses
  remembered from the last contact, 12 §7.3 — until spike 3 this file was
  the stand-in for the log as well, events in a JSON-lines file; the log and
  its fold are now the core's, `../core/src/hc_store.h`, in `housecraft.db`
  of the state directory), `platform.c` (the clock, the directory, the log,
  the two Android locks), `jni.c` (the door the Java shims come through).
- `java/org/housecraft/client/` — six small classes (D40): the exported
  `LauncherActivity` that starts the real activity without extras, the
  `SDLActivity` subclass, `NetBridge` (the locks, the files directory, the
  share sheet, the scheduled-backup preferences and the system time-settings
  screen the net thread calls), `BackupProvider` (a read-only content door
  for a bundle offered to the share sheet, since a target-31 app cannot send
  `file://` URIs), `ListenerService` (the foreground service of type
  connectedDevice, the quarter-hour alarm, the network callback, the daily
  scheduled export when enabled), `BootReceiver`.
- `android/` — manifest (the permissions of spike 2, the service, the
  receiver), resources, assets (the placeholder photo and the DejaVu font
  with its licence).
- `lv_conf.h` — the LVGL configuration; `cmake/lvgl.cmake` builds the
  vendored LVGL sources directly (its own CMake wants Python and
  FetchContent at configure time); `cmake/mbedtls.cmake` builds mbed TLS
  from exactly the sources the configuration names (the library's own
  build also compiles three drivers that are Apache-2.0 only, which D39
  forbids: `third_party/PIN`).
- `third_party/` — what only the client links (SDL, LVGL, mbed TLS), with
  `PIN`.
  The core (`../core`, with its libsodium and SQLite from `../third_party`)
  is added as a subproject: the client links `hc_core`.
- Localization (09, D55): screens take their strings from the core's
  message catalogs through `hc_i18n`; ICU4C formats money and dates and
  folds search text. More → Language (English / Русский) stores the choice in
  `locale` in the state directory and rebuilds the current page in place,
  keeping the saved purchase draft and preferences; a missing preference
  defaults to English (or `HC_LOCALE=ru` on the host). Dates are displayed
  with localized short dates (no time part) and chosen with day / localized
  month / year selectors; money uses ICU currency formatting. Numeric fields
  ask SDL for the Android integer or decimal numpad through the text-input
  properties (`bridge_input_type_set`).
- Purchase and basket (07 §4): the Shop destination keeps a cart (lines of
  item, quantity and price) with accounts/category/place autocomplete
  prefilled from `ui_prefs` (last used) or the first matching accounts and
  inbox, a running total, an optional collapsed paste-as-lines dialog, a
  review page with the what-if shortcut and a confirmation that records one
  signed basket group; a line created from a wish marks that wish received.
- Orders (07 §4): New order creates an open order from item, quantity, unit
  price, spending category and currency; the order page shows its lines and
  offers Pay (whole remaining amount or another sum), Record delivery
  (everything at once or a chosen line, with optional partial quantity and
  collapsed batch/expiry/serial) and Cancel behind a confirmation; the Shop
  root lists orders in transit and collapsed history. Both order and basket
  actions pass through `hc_action_order_*`/`hc_action_basket` and the
  in-transit account.
- Items and places (02 §3.1, §5.1, 10 §5, D68): item/place/account/currency
  fields use one selector field that opens a titled selection sheet backed by
  `hc_view_suggest_kinds`, `hc_view_locations`, `hc_view_accounts` and
  `hc_view_currencies`; options are listed first and the sheet's search field
  raises the keyboard only when tapped. Places form a tree up to 12 levels
  (`ui_places_tree`), shown in the catalog, selectors and item paths; the
  catalog can move a place with its subtree (`hc_action_location_move`). An
  unknown item offers an inline new-item modal (`hc_action_kind_add`); the
  merge form picks a survivor and other kinds, then asks for confirmation
  before `hc_action_kind_merge`; location creation uses localized type-aware
  environment choices (furniture/equipment inherit, ordinary containers
  inherit, fridge/freezer containers choose cool/freezer) and an
  auto-generated code when left blank; location labels render through
  `hc_label_location_svg` and open the share sheet.
- Money (04, D16, D23): available / paid-waiting-for-delivery cards,
  open-orders summary with localized dates, user accounts (asset/liability
  only) and recent spending; transfer, exchange rate and what-if live on
  secondary pages behind the collapsed More operations disclosure, and the
  purchase review opens what-if prefilled with the basket total and account.
- First-run setup: `hc_action_currency_add`, `hc_action_measure_unit_add`
  and `hc_action_account_add` (new core actions) let a fresh store create
  standard units, a preferred currency, a main account, a spending category
  and an inbox place from the Setup page; Accounts and categories adds more
  accounts later.
- Snapshots and conflicts (D52, D54): the net thread prunes the log to
  `snapshot.hcs` in the state directory once the database passes the D52
  threshold (1 GB or a tenth of the free storage), and the conflict page
  presents one open conflict at a time with a plain description, a
  recommended option with preview, another option and Decide later through
  `hc_view_conflicts` and `hc_action_conflict_resolve`.
- `tests/test_tls.c` — on the host, TLS between the two ends of the
  client's own over a loopback connection, the identity made once and read
  back. `tests/test_session.c` — one synchronisation session between two
  stores over a loopback connection over TLS with the signed handshake: the
  net thread's session (`net.c` runs it unchanged on a knock) on the real
  store, both sides; a device in no directory refused, the pairing by the
  code and the safety number, the household key handed over, a revoked
  device refused; and the sync cases. Both take a directory for the TLS
  identity.

## Build

```
./build.sh host              # a window on Linux, the tests and the uigen tool
./check.sh                   # regenerate the UI model into tmp and check it + tests
./build.sh android           # APKs for armeabi-v7a and arm64-v8a
./build.sh android armeabi-v7a
```

To change the interface model, edit `ui/model.json` and regenerate the
wireframes and README blocks:

```
tmp/build-host/uigen --model ui/model.json --catalogs ../core/catalogs \
  --ui app/src --ui-header app/src/ui.h --out ../docs/design/ui \
  --readme ../docs/design/ui/README.md
plantuml -tsvg ../docs/design/ui/*.puml
```

Requirements: cmake ≥ 3.21, ninja, a JDK (javac), the autotools and make
(libsodium, built by `../third_party/libsodium.sh`, which `build.sh` runs
for its target); for android: the NDK (28.2.13676358) and the SDK with
build-tools 36 and a plain platform such as `platforms;android-36` — SDL's
platform finder needs a directory named `android-N`, so the extension-named
`android-37.0`/`37.1` do not match. `SDL_ANDROID_HOME` points at the SDK (set
by `build.sh`).

Arguments of the net code (spike 2), on the host on the command line. On
Android the launcher activity takes no extras and `HousecraftActivity` is not
exported, so other applications cannot reach these switches or answer a
pairing (`LauncherActivity` is the only exported entry; the lab intent path
was removed for security):

- `--hc-key <passphrase>` — the lab provision: one key for every device
  given the same phrase (a plain hash). Without it a key is made at random
  or taken from the state directory; a device that paired holds the key
  the offering device handed over.
- `--hc-skip a.b.c.d[,…]` — addresses no search ever asks (a fragile device
  on the network).
- `--hc-quiet` — nothing announced in front; knocks and searches only.
- `--hc-trace` — the session step logs what each side holds.
- `--hc-add <n>` — a group of n notes written when the net thread starts,
  at most a thousand at a time (the spike's traffic, for a run a script
  drives).
- `--hc-headless` — no window and no interface: the net thread and the store
  alone, for a run a script drives on the host (SDL needs no display then).
- `--hc-wipe` — the store is emptied before it opens: the lab's "a phone
  cleared" (12 §13.3). The key, the device id and the device's sequence
  (`device.seq`) stay. On Android only an in-app launch could pass it (the
  exported launcher takes no arguments); once the net thread runs it does
  nothing.
- `--hc-export <file>`, `--hc-import <file>`, `--hc-bundle-pass <passphrase>`
  — a bundle of the whole log written to the state directory under `<file>`
  (a path is taken as it is), or read back from there, under the passphrase
  (../core/src/hc_bundle.h). The passphrase travels with the request; on
  Android the listener service can start the net thread before any in-app
  argument is seen, so the one given with `--hc-key` is not to be relied on
  for it. The result is in the log ("bundle: written …", "bundle: read
  …").
- `--hc-pair-offer` — a pairing is offered when the device starts (12
  §7.6): a six-digit code in the log, good for five minutes and for one
  device. `--hc-pair-auto` answers "the numbers match" on this device
  without a screen, for a drill nobody sits at. `--hc-pair-request
  <a.b.c.d>` with `--hc-pair-code <code>` asks the device at that address
  to pair. The More → Family and devices → Connect a phone flow carries the same pairing flow; no intent
  extra answers a safety number.

`HC_NET_DIR` (host) is the directory of the state: the key, the device id,
the device's sequence floor `device.seq`, the store `housecraft.db`,
`peers.txt`, `contacts.log`, the bundles, the device's key pair `identity` and
its TLS certificate `tls-identity`; on Android the application's files
directory.

`HC_AUTOSCROLL=1` scrolls the Stock list under load for three seconds, for a
reproducible frame-time measurement; frame intervals are logged once a
second. `HC_AUTOTABS=1` cycles the four destinations for screenshots. On Android these switches travel as `SDL_ENV.*` meta-data
entries in `android/AndroidManifest.xml` (SDL reads them into the
process environment at startup).

## Third-party sources (PIN)

| Name | Upstream | Tag | Upstream commit | Licence |
| --- | --- | --- | --- | --- |
| SDL | https://github.com/libsdl-org/SDL | release-3.4.20 | `f00dc919ca35b9756316e86c4777392de442f9b2` | zlib |
| lvgl | https://github.com/lvgl/lvgl | v9.6.1 | `a57f5f6880774798fed780267f0c7f7ed28e4973` | MIT |
| DejaVuSans.ttf | /usr/share/fonts (ttf-dejavu) | — | — | Bitstream Vera + public domain, see `android/assets/DEJAVU-LICENSE.txt` |
| mbedtls (+ its TF-PSA-Crypto) | https://github.com/Mbed-TLS/mbedtls, from the official release file | mbedtls-4.1.1 | `0a8fda272a5a0abef3b47c91bed37185d5a726b1` | Apache-2.0 OR GPL-2.0-or-later, under the GPL option |

This repository is SHA-256 and git (2.56) cannot fetch from GitHub's SHA-1
repositories — `git submodule` and `git subtree` are both refused
("mismatched algorithms"), and `extensions.compatObjectFormat` does not
enable the fetch (documented as incomplete upstream). The trees are
therefore vendored as plain files, pinned by upstream commit;
`../third_party/update.sh` replaces one tree with another tag and leaves the
diff for review (it serves this `PIN` and `../third_party/PIN`, where libsodium
— linked through the core — is recorded). The
licences mix with GPL-2.0-only (D36, D39): SDL zlib, LVGL MIT — the SDL
driver question does not arise, because LVGL's SDL driver is SDL2-only in
9.6.0 and stays unused; lodepng (zlib) and stb_truetype (inside the MIT
tree) decode our assets.

mbed TLS came from its release file, digest against the release page, not
from a clone (its git tree carries TF-PSA-Crypto as a submodule): `PIN`
says how the next release is taken. It is built from exactly the sources
our configuration names, for a licence reason and a size reason
(`cmake/mbedtls.cmake`).

One patch rides on the vendored SDL tree: `android-project/app/src/main/java/org/libsdl/app/SDLActivity.java`
defers `InputMethodManager.showSoftInput` by one main-loop pass past
`requestFocus` (upstream issue 9068; unfixed in 3.4.x and master — the
synchronous call is dropped, and the Android keyboard never rises).
Re-apply it after `third_party/update.sh SDL …`.

## Findings so far (12 §13.1)

The findings below are the dated record of each spike and of the phase-1
interface; the interface was redesigned on 2026-12-20 (D67, `docs/design/ui`),
so references to the old eight tabs and their forms describe that baseline.

- LVGL 9.6.0 has no SDL3 driver — its driver speaks SDL2 only, and none
  is in the making upstream (the often-quoted lvgl/lvgl#6957 is about
  CMake linking, closed stale 2024-11). The SDL3 glue of this client is
  ours: `app/src/bridge.c` (window, software rendering blitted
  onto the window surface, mouse and keypad input, text input into the
  focused field, filesystem over SDL_IOStream, DejaVu fonts).
- Pixel naming: LVGL's ARGB8888 byte layout (blue, green, red, alpha) is
  SDL's `SDL_PIXELFORMAT_ARGB8888` on a little-endian host — SDL names
  packed formats by the packed value, which LE memory stores reversed.
  The renderer-texture path also mangled channels on this VM; the client
  blits straight onto the window surface instead, which is byte-exact.
- `LV_USE_PERF_MONITOR` in 9.6.0 poisons the measurement: with it on, the
  screen re-renders continuously; with it off, the screen is drawn once
  and stays. Frame time comes from the present-interval logging instead.
- `lv_table` cannot hold a 5,000-row list (it re-measures every cell on
  every set: 2.2 s on the host). The list is a virtualized pool of 40
  rows over a scrollable spacer (`app/src/screens.c`), refilled on
  scroll: 9 ms to build on the host, 622 ms on the device.
- The Android action bar covered the top of the surface; the manifest
  sets `Theme.Material.NoActionBar`.
- The device renders at 1080×1704; the first spike drew LVGL at the design's
  logical 360×640 and scaled the flush — nine times fewer pixels (parked
  2026-12-20, D66).
- APK, stripped at packaging (symbols kept in the build tree for
  ndk-stack): **1.72 MB** armeabi-v7a, 1.90 MB arm64-v8a; unstripped
  5.73 MB / 6.12 MB. No Gradle anywhere in the chain.
- Host (x86_64, -O3): first paint 0.7 s; frames under continuous scroll
  ~34 ms average, 41-59 ms maximum.
- Baseline device (Android 7, armeabi-v7a): installs and
  runs; Cyrillic, theme colours, the photograph and touch scroll all
  correct. First paint ~26 s (the PNG decode ~4.9 s, the first full
  render ~11.7 s); a scrolled frame 170–450 ms, average ~290 ms.
- *The IME on focus, resolved 2026-12-17 on the device.* The cause sat in
  SDL's Java glue: `ShowTextInputTask` called `showSoftInput` in the same
  main-loop pass as `requestFocus`, before the input method manager had
  promoted the view to its served one — the request is dropped silently
  (upstream issue 9068, unfixed in 3.4.x and master). A tap on the field
  that already holds focus fires no FOCUSED at all, so no show was ever
  requested. Fixed by a small patch to the vendored `SDLActivity.java`
  (the show deferred one main-loop pass; success reported by its return
  value) and by raising the keyboard on a CLICKED of the focused field.
  The keyboard now rises on every field on the baseline device, and
  typed text reaches the textareas through the IME.
- *Render experiments of 2026-12-17 (on the device).* With the image cache
  on, no individual flush exceeded 200 ms any more; the frame time is now
  dominated by the flush itself — the full-window surface update (1080×1704,
  7.4 MB) each present. An A/B with an instrumented continuous scroll
  measured ~105–163 ms per present in *both* configurations: ARGB8888
  scalar, and RGB565 with `LV_DRAW_SW_ASM_NEON` (the NEON kernels exist
  only for RGB565/RGB888 destinations). The render-phase win of RGB565+NEON
  is real but hidden under the flush, so ARGB8888 stays (the byte-exact
  single-format path); two draw units (`LV_OS_PTHREAD`, count 2) showed no
  gain either and were not kept. The lever that remains is the GLES2
  renderer path: update a 360×640 texture (0.92 MB) instead of the window
  surface and let the GPU scale — future work, to be verified against the
  channel-mangling once seen on the dev VM.
- *The row-1 "Text" ghosts, resolved 2026-12-17.* The unassigned slots of
  the 40-row pool sat at y=0 with their labels still holding LVGL's
  default text; they drew one "Text" per label column over row 1 until a
  scroll reassigned them. Unassigned pool rows are hidden now.
- *Transient burst after revisiting the photo tab:* a few 6×20-pixel
  redraws at ~2.4 Hz for about three seconds, then idle; tiny and bounded,
  left as is.
- *API floor aligned with D34:* `MIN_SDK_VERSION 24` and
  `-DANDROID_PLATFORM=android-24` (the build previously said API 21 while
  the supported floor is Android 7).
- *The GLES2 renderer round of 2026-12-17 (parked 2026-12-20, D66).* The
  flush uploaded each area into a persistent 360×640 ARGB8888 streaming
  texture and the last flush of a frame presented it stretched over the
  window — the GPU scaled, the 7.4 MB window-surface update was gone. The
  old blit path stayed selectable (`HC_RENDER=blit`). Channel mapping
  verified byte-exact through the texture path with the HC_BARS probe on
  the host and the device — the mangling once seen on the dev VM did not
  reproduce with the explicit `SDL_PIXELFORMAT_ARGB8888` texture.
  On-device A/B under HC_AUTOSCROLL, both after the font fix below:
  texture 35 ms avg / 39 max; blit 50 ms avg / 54 max. Texture was the
  default until D66.
- *Native-resolution render of 2026-12-20 (D66).* The low-resolution render
  with a scaled texture was turned off: the interface looked washed and
  did not scale with the display. LVGL now renders at the window's pixel
  resolution (1080×1704 on the baseline device) and multiplies its layout
  and font sizes by the display density (`SDL_GetDisplayContentScale`: 3
  on the phone, 1 on the mdpi guest); `bridge_dp()` converts design dp to
  native pixels. The flush blits 1:1 onto the window surface. The 360×640
  texture path and `HC_RENDER` are gone; the measurements above stay as
  the record of the parked experiment.
- *First paint round — the "5 s PNG decode" was misattributed.* The
  photograph (640×480, 14.5 kB PNG) decodes in ~18 ms with lodepng on
  the device; `lv_image_set_src` costs 1 ms. The seconds sat in the
  font: tiny_ttf in file mode streams the TTF through `lv_fs` on every
  glyph query, and over the Android asset stream each glyph-index
  lookup measured 6–8 ms and each bitmap-box query 15–19 ms — about
  30 ms per character of every string measured for the first time
  (~4.5 s inside the first forced layout of the form tab). Fixed by
  reading DejaVuSans.ttf (741 kB) whole into RAM once and creating the
  fonts from the data (`lv_tiny_ttf_create_data` in bridge.c). Baseline
  device numbers: first paint (SDL main → first present) 26 s →
  **~0.25 s**; `build_list` 620 → 27 ms; `build_form` 4975 → 8 ms; a
  scrolled frame (texture path) ~290 → 35 ms avg, 39 max. Patch to
  propose upstream (LVGL): `lv_tiny_ttf_create_file` should load the
  whole file into memory and take the existing data path — the record
  in `docs/design/12-native-client.md` §13.1 carries the evidence.
- *Image decoder bench of 2026-12-17 (on the device).* `tmp/bench/`
  holds the harness (`bench.c`) and the fetched sources, kept out of
  the repository; pinned upstreams: lodepng master `95678a98`,
  stb master `21866938`, libspng v0.7.4, zlib v1.3.1, libjpeg-turbo
  3.1.2 (licences: zlib, MIT/public domain, BSD-2, zlib, IJG+BSD-3 —
  all GPL-2.0-compatible). Decode to RGBA on the baseline device:

  | Image | lodepng | stb_image | libspng+zlib | libjpeg-turbo |
  | --- | --- | --- | --- | --- |
  | 640×480 PNG, 14.5 kB | 18 ms avg | 7 ms | 9 ms | — |
  | 640×480 JPEG, 15 kB | — | 24 ms | — | **4 ms** |
  | 4000×3000 PNG, 384 kB | 807 ms | 578 ms | 506 ms | — |
  | 4000×3000 JPEG, 153 kB | — | 626 ms | — | **137 ms** |

  Nothing wired in — photographs stay parked (D42). Direction
  proposed there: photographs as JPEG decoded by libjpeg-turbo when
  they return; PNG (lodepng) stays for interface graphics.

## Findings so far (12 §13.2)

- One net thread owns the sockets and the store (`net.c`): it polls the
  listener, the announcement socket and a command pipe, and between events
  holds no lock and turns no wheel. Everything else — the interface, the
  Java shims — posts commands to it and reads a snapshot.
- The private datagram is 82 bytes for one address (24 nonce, 16
  authenticator, 42 plaintext); the session frames are a 4-byte length and
  one JSON message. On the wire an announcement is answered in 8 ms and a
  session with nothing to exchange takes 5–40 ms end to end.
- On the baseline device the announcements arrive **by the multicast
  group** (239.192.99.37) and **never by broadcast** — the same phone that
  received no broadcast in the browser round (06 §3.4). Unicast knocks
  always arrive. With the application in the background, without the
  multicast lock, one run received an announcement and another did not:
  nothing relies on it (12 §7.3).
- A listener in the background answers a unicast knock and runs the
  session. The slow search of D53
  asked one address every two seconds from the searcher's own address
  outward and found a peer three addresses away on its fifth ask, after
  8.05 s.
- Volumes: 500 events (about 95 kB) went from the Android 16 guest to the
  baseline phone in 198 ms, checked and stored; 510 the other way in 38–66
  ms on the guest; a wiped device took all 1,020 events of its peer back
  in 198 ms — with no hub in existence.
- Android: the listener is a foreground service of type `connectedDevice`
  and runs so on Android 7.1.1 and on Android 16; `START_STICKY` brought
  it back after a crash by itself. A `PendingIntent` needs
  `FLAG_IMMUTABLE` from target SDK 31 on. The exemption dialog of the
  system pauses the activity — announcements stop while it is up.
- The core, linked into the client, met the baseline device for the first
  time and showed two defects the x86 host cannot see: the arena handed out
  misaligned blocks (a bus error on 32-bit ARM), and the message decoder
  checked every event in one arena, which 510 events exhausted on a 64-bit
  device. Both are fixed and the core's tests run on the phone now
  (`core/README.md`).
- The build's dex step did not re-run when the Java changed (a target-level
  dependency only): an APK shipped the old activity and nothing of the new
  classes. It now depends on the jar file.
- Not exercised on this rig: a hotspot and Wi-Fi Aware (neither device has
  the hardware for the latter), two networks with one VPN, the WAN
  unplugged (the LAN is shared), mobile data on (the phone's SIM brings up
  no data connection in either switch position), and the battery of a
  current telephone.
- Lab scaffolding still to go: the passphrase key (pairing replaces it as
  the way a device gets the household key; it still starts a lab device),
  the skip list, the quiet switch, `peers.txt`. Gone with spike 3: the
  JSON-lines store, and plain TCP between the devices — TLS and the signed
  handshake came with pairing.
- **The long run** (3 h 21 min, screen off, in light doze — the phone never
  suspended: Google Play services held a wake lock for 2 h 54 min): 18
  meetings, every session well, gaps 1 m 33 s to 23 m 21 s, sessions 8–20
  ms on the phone. The doze-tolerant alarm fired 15 to 25 minutes after a
  fifteen-minute request on the phone and every 26 m 15 s on the guest. A
  knock was answered in 49–205 ms (the guest's measure) and the phone's
  session was over 24–34 ms after the knock arrived.
  Our process: 310 ms of processor time and a wake lock held 18 times for
  219 ms in all (the system's battery statistics). Whether a knock wakes a
  *suspended* phone stays open — the run needs an unplugged phone without
  adb.

## Findings so far (12 §13.3)

- The events live in the core's store (../core/README.md), SQLite bundled
  (3.55.0, public domain), one engine on the host and on both ABIs. The
  core's eight test entries run on the baseline device, the store test in a file too.
- **The session's closing handshake had a race.** Both sides used to send a
  last empty message before closing, and the other's last send could arrive
  at a socket already closed: over the loopback every session failed after
  all its events had moved, and on the devices it was a matter of timing.
  Now an empty message is answered only by a side that has not spoken yet
  (the caller's hello needs the responder's clock); afterwards, having
  nothing to send means closing, and the peer reads the end of the stream.
  `test_session` covers an empty session, one side holding, both holding, a
  second session moving nothing, and several pages.
- **A page can outgrow a message.** Cut at a group boundary after its byte
  budget, a page of two 700-event groups came to 266 KB, past the 256 KB a
  message holds, and the encoder refused it without a word. The page now
  also stops at the hard bound, and a group larger than a message travels
  in several (the fold does not wait for a group to be complete).
- **Two paths were quadratic**, and the host did not show them until a
  session moved 3,500 events in 3.3 s: listing the events to fold was a join
  with the log ordered by the log's order, which let the engine scan the
  whole log for every event written (the cost of a write grew from 0.6 to
  3.1 ms between 500 and 5,000 events); and a page asked where each event's
  group ends through the log's index on `grp` alone, walking the whole group
  each time (12.7 s to page 3,500 events of one group; 39 ms after).
- Storage on the baseline device (Android 7, armeabi-v7a), from
  `tmp/bench` of the working copy, not committed: an own event in a
  transaction of its own **1.0 ms** in memory and **4.5 ms** in a file (each
  commit appends a leaf of every one of the log's 19 indexes to the
  write-ahead log); an event received **0.48 ms**; the fold alone (a full
  rebuild) **0.28 ms** an event; the file **1.29 KB** an event, indexes
  included — the growth model assumed 0.7 (10 §2), and partial indexes, one
  per event type, are the way back to it.
- The APK with the engine and the store: **2.54 MB** armeabi-v7a, 2.79 MB
  arm64-v8a (1.72 and 1.90 before).
- **The two devices, 2026-12-18.** The baseline phone and the Android 16
  guest, both on the store: each wrote a group at start (500 and 300 notes)
  and found the other; the first session took **717 ms** on the phone (in
  300, out 500) and 610 ms on the guest, the empty sessions after it 21–52
  ms. Then the guest took three groups of a thousand more, and the phone
  received each in **819–876 ms**, folded and with no event refused. At the
  end both held **3,800 events, 53 sessions, none failed**.
- **The bundle** (../core/README.md): on the baseline phone 301 events are
  written in **1,220 ms** and read back in **1,317 ms**; the file carries no
  clear text of the household, and a wrong passphrase, a changed byte, a
  truncated file or something after the end refuse it with nothing applied.
- **The drill: exported, cleared, restored — and the sequence that must not
  come back.** A phone restored from an older bundle has lost the events it
  wrote since: its next event must not take a `dev:seq` its peers hold with
  other content (13 §4). The first drill on the host showed exactly that
  hole — after the wipe the device went on at 301, the numbers 301–320 being
  ones a peer could hold — and a second one showed the floor's bookkeeping
  put in a function the headless run never calls. Now the device's highest
  own sequence is kept in `device.seq` by the net thread and given to the
  store as a floor: on the phone, 301 events exported at sequence 901, fifty
  more written (951), the store wiped and read back — and the next event is
  **952**.
- **The hole a restore leaves, and the loop it caused.** The vector clock is
  a contiguous prefix per device (06 §5.2), so it cannot say that a phone
  holds 601..902 when 501..600 are lost for good. When the two devices next
  met, each kept sending the other the events above the hole: two thousand
  rounds in one session, 170 ms a round, and no end (the first seven seconds
  had moved everything there was to move). A message now carries the ranges
  its sender holds above its holes (core/README.md), and a session ends
  after two rounds that bring no event new to either side. On the devices
  with the fix: twelve sessions in fifty seconds, all done, and not one
  round carrying only what the other holds. `test_session` holds a restored
  phone against its peer: the 900 it lacks come, the 100 above the hole are
  never sent, and the next session moves nothing.
- **TLS and the signed handshake are on every session** (12 §7.6). mbed TLS
  4.1.1, vendored under the GPL option (`third_party/PIN`), TLS 1.2 with
  one cipher suite; each device a self-signed certificate of its own,
  nothing verified against a chain. The handshake of the core
  (`../core/src/hc_handshake.h`) runs first inside the channel: both hellos
  signed with the devices' Ed25519 keys, the client end checking the
  certificate hash it was told against the one it saw before it signs. A
  peer is trusted by the `device` table of the fold and by nothing else;
  the net thread writes the device's own record, with its public key, at
  its first start (`device.upsert`, once). Before the pairing every
  session between the baseline phone and the Android 16 guest was refused
  ("the device is in no directory"); after it every one is "known from the
  directory".
- **The first pairing.** The phone offered, the guest asked with the code,
  both logs showed the same safety number, a confirmation on each ended the
  session in 2.8 s on the phone and 17.8 s on the guest, the household key
  handed over; 500 events then arrived on the phone in **599 ms** over TLS.
  An empty session costs **139–266 ms** (21–52 ms on plain TCP; 413–441 ms
  before the library's fast arithmetic was switched on). The APK: 2.71 MB
  armeabi-v7a, 2.97 MB arm64-v8a, 170 KB more.
- **What the devices found.** The offering phone's own outgoing sessions
  wiped the offer: the code sat in the one authentication block both roles
  share, and the caller cleared it. And a confirmation by intent did not
  reach the running activity — the standard launch mode makes another
  instance, which now answers in its own `onResume` and finishes.
- **The handshake's buffer.** `recv_frame` appends to the buffer it is
  given, as the session's loop relies on; the handshake read the second
  signature into the buffer that still held the first, and no signature
  held. Each read starts from an empty buffer now. `send` on the TLS socket
  carries `MSG_NOSIGNAL`: a refused session closed the channel under the
  peer's next write, and the signal killed the test.
- **Sessions off the net thread.** Accepted connections and initiated
  sessions run on one worker thread under a store mutex; the net thread
  stays free for announcements, knocks, status and commands. The handshake
  has a long socket timeout only while people compare a safety number.
- **Pairing screens** (the code, the safety number, the two buttons, the
  request's fields) were added at the bottom of the Sync tab after the spike;
  the original flow ran through the switches and the number read from each log.
  The session worker handles the wait, leaving the net thread responsive.
- **Clock skew and recovery (D62).** The signed handshake carries each
  device's wall clock and refuses a difference over 30 minutes on both sides;
  the store refuses future-stamped events and bundles beyond the same bound.
  The Sync tab warns which clock is ahead, a button opens the
  Android time settings, and Repair re-signs this device's future-stamped
  events once the clock is fixed; `test_session` covers the handshake refusal
  and its opposite offsets.
- **Device acceptance (2026-12-20).** Fresh APKs of this build were
  installed on the baseline phone and the Android 16 guest. The Stock
  tab's blank first paint on Android was a buried lab switch: the
  manifest's `SDL_ENV.HC_AUTOSCROLL=0` reaches the process as a non-NULL
  environment value `"0"`, and the old presence test started the
  three-second autoscroll timer on every Android start, scrolling the page
  to empty space at once. The switches now test the value; the eight tabs
  also share a 10 px tab font with clipped labels so their names fit the
  360-pixel bar. The first pairing of two fresh installs then matched
  safety numbers but the handshake refused the peer signature: `run()`
  zeroed `hc_wire` and never stored the socket in `w.fd`, so the long
  pairing timeout was set on fd 0 and the socket kept its ordinary 15 s
  timeout; whichever side confirmed first timed out waiting for the other,
  and one combined error branch blamed signature verification. The socket
  is kept now, I/O failures have their own refusals, and `test_session`
  covers a 16 s gap between the two confirmations. A side that already
  knows the other's key from a restored bundle also shows and confirms the
  safety number now; before, only the unknown side did. The guest's LAN
  interface lost its static address across a reboot because the VM ran in
  its dual-NIC mode; the single LAN NIC (DHCP) is the working rig
  configuration. Exercised on the two devices end to end: a three-line
  basket purchase and its weekly what-if preview; a late order created,
  paid into in-transit and delivered in part and then whole; a single-line
  partial delivery without a line id (the core now takes the sole
  outstanding line when there is exactly one and still refuses an
  ambiguous partial delivery); a stock count and a one-item purchase on
  the Entry tab; an SVG location label written to the state directory; a
  manual export opened the share sheet with the `content://` URI granted
  to Drive; enabling Daily backup wrote `backup-2026-12-20.hcb` into the
  app's external files folder; and an exported bundle restored on a fresh
  installation of the guest (108 events read in 815 ms; the store held 109
  with its own record), which then paired and synced. Stock, Money, Orders
  and the counts agreed on both devices after sync.
- **ICU4C in the Android build (2026-12-20).** `third_party/icu.sh` builds
  the host and both Android ABIs cleanly; the cross build's shell variables
  no longer collide with the host install prefix. The linked and signed
  APKs grow from the 2.7/3.0 MB of spike 3 to **17.4 MB** armeabi-v7a and
  **17.8 MB** arm64-v8a (16.6/16.9 MiB): `libicudata.a` (33 MB) is linked
  statically into `libmain.so` (stripped 39/41 MB; the APK compresses it),
  as D55 chose. The host build links the same ICU4C from `tmp/icu/host`.
- **Backup controls on the Sync tab.** The Backup section takes a file name
  (defaulting to `backup-YYYY-MM-DD.hcb`) and a masked passphrase, with
  Export and Import buttons calling the net thread's bundle path; the
  passphrase field clears after the request and the result lands in the
  log. A bare name goes to the state directory and a name with a slash is
  taken as it is. A successful manual export on Android opens the share
  sheet with a `content://` URI of the file (`BackupProvider`, read grant
  only) so the user chooses a place outside the application. The Daily
  backup button stores the passphrase in the app's private preferences and
  the listener's alarm writes `backup-YYYY-MM-DD.hcb` into the app's
  external files folder once a day (no storage permission needed); the host
  refuses to enable it.
- **The interface reads the store (14 §6).** The Money tab shows the open
  accounts and their balances from `hc_view_accounts`, the newest
  transactions from `hc_view_transactions` and the newest orders from
  `hc_view_orders` (date, supplier, status, total and received when it
  differs), formatted in each currency's exponent and refreshed when the
  event count moves. The Wishes tab takes a
  kind, a quantity and an optional needed-by date and adds a wanted item
  through `hc_action_wish_add`, listing the wishes from `hc_view_wishes`
  with status, kind name and date. The Stock tab's placeholder
  rows are gone: it shows the live kinds from `hc_view_kinds` (Russian name
  with English fallback, base unit, stock on hand summed over locations;
  units counted for unit-tracked kinds), a window of 64 rows at a time,
  refilled as the list scrolls and reloaded when the event count moves.
  Tapping a row reads `hc_view_stock` and shows below the list the kind's
  places: location code and name, quantity and lot batch/expiry for stock
  levels, or serial and status for units; up to eight rows are shown and
  the rest counted. The Entry tab's fields resolve the typed kind name and
  place codes through `hc_view_find_kind`/`hc_view_find_location` and
  record a count, a stock receipt, a write-off or a put-away move through
  `hc_action_count`, `hc_action_stock_in`, `hc_action_stock_out` or
  `hc_action_move` as one signed event; the operation picks the fields and
  the reason list (the event's enum, without `purchase` for a manual
  receipt); an optional lot resolves by batch code or id through
  `hc_view_find_lot`. Move unit resolves the unit by serial or id
  (`hc_view_find_unit`) and moves it to a place; Open lot resolves a lot
  and opens it on today's date. Purchase resolves the paying and expense
  accounts by name (`hc_view_find_account`), parses a major-unit price with
  the paying account's currency exponent, falls back to the inbox
  (`hc_view_inbox`) when no place is typed, and records the whole order,
  payment, delivery and stock receipt through `hc_action_purchase` as one
  group; Transform takes an input kind, place, quantity and optional lot
  plus an output kind, quantity and optional place (blank means the input
  place) and records one input to one output through `hc_action_transform`,
  which creates an explicit lot for a lot-tracked output. The status line
  says what happened. Count and Purchase were exercised on the baseline
  device on 2026-12-20; the host run against a store folded from the `tiny`
  profile (247 events) painted the list and the host builds the
  eight-operation form, and `core/tests/test_view` covers the read side and
  every action's checks, including purchase refusals and rollback, lot
  opening, unit moves and transforms.

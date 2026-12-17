# housecraft client

The native Android client in C23: LVGL on SDL3 (D36). This directory holds
the spikes of `docs/design/12-native-client.md` §13 — the interface (§13.1)
and two phones finding each other and synchronising with no hub (§13.2) —
and grows into the app afterwards.

## Layout

- `CMakeLists.txt` — one build for the host (a Linux SDL3 window) and for
  Android (libmain.so + a signed APK without Gradle). The APK machinery is
  SDL's own (`third_party/SDL/cmake/android/`): aapt2, javac, d8, zip,
  zipalign, apksigner as CMake custom commands.
- `app/src/` — the C sources: `main.c` (SDL3 main callbacks), `bridge.c`
  (the SDL3 glue LVGL does not ship: window, the GLES2 renderer texture
  the flush uploads into, input, filesystem, fonts), `screens.c` (the
  spike screens, the fourth being the Sync tab); and the net code of spike 2:
  `net.c` (one thread: the listener, the announcement, the knock, the two
  searches; `net.h` carries the ports and the group address), `session.c`
  (one synchronisation session over TCP, 06 §5.3), `store.c` (the stand-in
  for the core's log until spike 3: events in a JSON-lines file, peers in a
  text file), `platform.c` (the clock, the directory, the log, the two
  Android locks), `jni.c` (the door the Java shims come through).
- `java/org/housecraft/client/` — four small classes (D40): the
  `SDLActivity` subclass, `NetBridge` (the locks and the files directory the
  net thread calls), `ListenerService` (the foreground service of type
  connectedDevice, the quarter-hour alarm, the network callback),
  `BootReceiver`.
- `android/` — manifest (the permissions of spike 2, the service, the
  receiver), resources, assets (the placeholder photo and the DejaVu font
  with its licence).
- `lv_conf.h` — the LVGL configuration; `cmake/lvgl.cmake` builds the
  vendored LVGL sources directly (its own CMake wants Python and
  FetchContent at configure time).
- `third_party/` — what only the client links (SDL, LVGL), with `PIN`.
  The core (`../core`, with its libsodium from `../third_party`) is added
  as a subproject: the client links `hc_core`.

## Build

```
./build.sh host              # a window on Linux
./build.sh android           # APKs for armeabi-v7a and arm64-v8a
./build.sh android armeabi-v7a
```

Requirements: cmake ≥ 3.21, ninja, a JDK (javac), the autotools and make
(libsodium, built by `../third_party/libsodium.sh`, which `build.sh` runs
for its target); for android: the NDK (28.2.13676358) and the SDK with
build-tools 36 and a plain platform such as `platforms;android-36` — SDL's
platform finder needs a directory named `android-N`, so the extension-named
`android-37.0`/`37.1` do not match. `SDL_ANDROID_HOME` points at the SDK (set
by `build.sh`).

Arguments of the net code (spike 2), on the host on the command line and on
Android in the launch intent's `args` extra
(`am start -n org.housecraft.client/.HousecraftActivity --es args "…"`):

- `--hc-key <passphrase>` — the lab provision: one key for every device
  given the same phrase (a plain hash; replaced by pairing in spike 3).
  Without it a key is made at random.
- `--hc-skip a.b.c.d[,…]` — addresses no search ever asks (a fragile device
  on the network).
- `--hc-quiet` — nothing announced in front; knocks and searches only.
- `--hc-trace` — the session step logs what each side holds.

`HC_NET_DIR` (host) is the directory of the state: the key, the device id,
`events.jsonl`, `peers.txt`, `contacts.log`; on Android the application's
files directory.

`HC_AUTOSCROLL=1` scrolls the list under load for three seconds, for a
reproducible frame-time measurement; frame intervals are logged once a
second. On Android these switches travel as `SDL_ENV.*` meta-data
entries in `android/AndroidManifest.xml` (SDL reads them into the
process environment at startup); `HC_RENDER` selects the render path
("texture" is the default, "blit" is the old surface path) for the
on-device A/B.

## Third-party sources (PIN)

| Name | Upstream | Tag | Upstream commit | Licence |
| --- | --- | --- | --- | --- |
| SDL | https://github.com/libsdl-org/SDL | release-3.4.20 | `f00dc919ca35b9756316e86c4777392de442f9b2` | zlib |
| lvgl | https://github.com/lvgl/lvgl | v9.6.1 | `a57f5f6880774798fed780267f0c7f7ed28e4973` | MIT |
| DejaVuSans.ttf | /usr/share/fonts (ttf-dejavu) | — | — | Bitstream Vera + public domain, see `android/assets/DEJAVU-LICENSE.txt` |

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

One patch rides on the vendored SDL tree: `android-project/app/src/main/java/org/libsdl/app/SDLActivity.java`
defers `InputMethodManager.showSoftInput` by one main-loop pass past
`requestFocus` (upstream issue 9068; unfixed in 3.4.x and master — the
synchronous call is dropped, and the Android keyboard never rises).
Re-apply it after `third_party/update.sh SDL …`.

## Findings so far (12 §13.1)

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
- The device renders at 1080×1704; LVGL draws at the design's logical
  360×640 and the flush scales the blit — nine times fewer pixels.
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
- *The GLES2 renderer round of 2026-12-17.* The flush uploads each area
  into a persistent 360×640 ARGB8888 streaming texture and the last
  flush of a frame presents it stretched over the window — the GPU
  scales, the 7.4 MB window-surface update is gone. The old blit path
  stays selectable (`HC_RENDER=blit`). Channel mapping verified
  byte-exact through the texture path with the HC_BARS probe on the
  host and the device — the mangling once seen on the dev VM did not
  reproduce with the explicit `SDL_PIXELFORMAT_ARGB8888` texture.
  On-device A/B under HC_AUTOSCROLL, both after the font fix below:
  texture 35 ms avg / 39 max; blit 50 ms avg / 54 max. Texture is the
  default.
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
- Lab scaffolding, to go with spike 3: the passphrase key, the skip list,
  the quiet switch, the JSON-lines store, plain TCP between the devices
  (TLS and the signed handshake come with pairing).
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

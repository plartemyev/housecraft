# Native client in C

Status: draft v6 (2026-12-20). The owner's decisions of 2026-12-16 are in
§12; what remains to check is at the end of it. The owner started the first
two spikes on 2026-12-17 and the third on 2026-12-18; their records are in
§13. Related decisions: D1,
D2, D6, D18, D20, D35–D55. The research
that led here is in 11; the shared core and the optional hub are in 13.

## 1. Direction

The owner's direction of 2026-12-16:

- The web client is parked; the client is a native Android app.
- No web technologies in the interface; C, in its 2023 revision, wherever
  possible.
- Phones only for now. They synchronise with each other directly. The hub is
  parked and stays optional when it returns (13).

## 2. What a native app removes

| Limit of the browser client (11) | Native |
| --- | --- |
| A page cannot be found or waited for; an introduction by hand for every connection | A socket that listens, and service discovery on the network (§7) |
| Nothing runs while the page is closed | A job scheduled by the system (§7) |
| No SIMD on the baseline device; about a hundredth of a desktop core per core | NEON on every supported device (below) |
| An engine that stops at Gecko 143 on the floor device | No browser in the path |
| Installation through a browser menu | An installed package |

The compute, measured on the baseline device with the same int8 dot-product
kernel as 11 §5, compiled with the NDK (r28c, clang 19, `-O2`); the three ways
give the same sums:

| Baseline device | Browser, Gecko 143 | Native C |
| --- | --- | --- |
| One core | 0.108 GMAC/s (scalar WebAssembly) | 0.50 in plain C, **1.49 with NEON** |
| All eight cores | 0.228 GMAC/s | **7.19** |

Native code is about 14 times faster on one core and 31 times faster with all
of them, and the eight cores reach about two-thirds of one desktop core's SIMD
WebAssembly (10.7, 11 §5). Building with the NDK's default flags gave the same
numbers: NEON is on by default for `armeabi-v7a`.

## 3. What does not change

- The principles (01 §3) and the domain model (02).
- The event log and its merge rules (02 §10–11): vector clocks, groups,
  snapshots, idempotent delivery. The messages are the same over any
  transport; the web client's encoding of them (06 §5.3) is the starting point.
- The external API and approvals (08), for when the hub returns.
- The growth model (10).
- The security model (D6): the network is treated as public; keys per device.
- One definition, many uses (D18): `schema.sql`, `projections.sql` and the
  message catalogs are consumed by the C core on every device, the hub
  included when it exists. What produces them changes (13 §5).

## 4. What changes

| Area | Web client (parked) | Native client |
| --- | --- | --- |
| Language and runtime | JavaScript, SQLite-WASM, the browser | C23, bundled SQLite, the NDK; Java only for shims (§5) |
| Interface | HTML and CSS | LVGL on SDL3, in C (§6) |
| Storage (D3) | SQLite-WASM over OPFS | SQLite through its C API; the operating system's copy is not a public interface, so the library is bundled |
| Finding devices (D4) | WebRTC data channel, descriptions by hand | Discovery on the network, Wi-Fi Aware, an explicit introduction (§7) |
| While closed | Nothing | A job scheduled by the system (§7) |
| Device to device security | DTLS and a fingerprint in the description | TLS and a handshake signed with the device keys (§7.6) |
| Formats and plurals (09) | `Intl` | ICU4C for locale rules and formats; message catalogs ours (§8) |
| The hub (D5) | Python | Parked; C23 on the same core when it returns (13) |
| Installation and updates | Installed from the browser | A package; updates signed by the project |
| Support floor (D34) | Android 7 with Gecko 143 | Android 7; the NDK goes down to API 21 |
| Desktop and laptops | A browser client | Parked (D41) |
| Coding rules (D20) | An ideal for JavaScript | The rules were written for C; they apply directly (§11) |

## 5. C for everything except the keyboard

Checked in the installed NDK r28c, and with the compilers on the host.

C23, in the NDK's clang 19 for Android and in the host's clang 23 and GCC 16:
`constexpr`, enumerations with a fixed type, `typeof` and `typeof_unqual`,
inferred object types, `_BitInt`, `nullptr`, attributes, a label before a
declaration. The NDK's clang 19 does not accept `#embed`; until it does,
embedded data goes through a generated C array or the assembler.

In C, through the NDK:

- The activity and its glue (`android_native_app_glue` is a C file), the
  window and the surface, the frame clock, configuration, assets, shared
  memory, hardware buffers, sensors, sockets.
- The camera from API 24, system font matching from 29, image decoding from 30,
  runtime permissions from 31; the neural networks API.

Not in C:

- **Text input.** The public input API has key, motion, focus, capture and drag
  events, and nothing for text or input methods. Every character typed crosses
  a platform-side bridge to the keyboard. SDL3 brings the activity classes and
  starts text input with `SDL_StartTextInput()`.
- **A scheduled job.** A job is a platform class, a few lines that call into C.
- **Small system calls.** The multicast lock, the share sheet, a file picker,
  Wi-Fi Aware.

The owner's rule (D40, revised the same day): the logic in C; the shims in
Java, none in Kotlin, as little as necessary, each of a screenful. The reason
is the licence (§8): Kotlin code runs on the Kotlin runtime, which is
Apache-2.0 and does not mix with GPL-2.0-only; Java against the platform's own
interfaces needs no runtime library. SDL3's Android classes are Java in any
case.

## 6. The interface

Decided on 2026-12-16 (D36): **LVGL (MIT) for the widgets on SDL3 (zlib
licence) for the platform**, written in C. LVGL ships an SDL driver, so on
Android it would draw into the window of SDL's activity; the first spike shows
it. The system keyboard comes in through SDL's text input. LVGL's core stays
MIT, but parts have moved to paid tiers, so the widgets and drivers we need
are to be checked against the core.

The alternatives, kept as the record:

- **Our own toolkit on the native activity** (with rawdrawandroid, or from
  scratch): nothing of ours outside C, and every widget and the keyboard bridge
  ours to write.
- **The platform's interface in Kotlin, C underneath**: the native keyboard,
  the screen reader and the platform's look, for a second language.

The price of the decision, stated once: no screen reader was found for a
C-drawn interface. Reading the screen aloud is not available to this client.

## 7. Devices finding each other and synchronising

### 7.1 Three ways to meet

1. **A shared network.** Devices on one wireless network, or on one phone's
   hotspot, find each other with a discovery of our own (D46): a small sealed
   announcement (§7.2), sent to the multicast address where the network
   carries it and to the local broadcast otherwise. Where the network filters
   both (isolation between clients), the last resort is the slow search of
   §7.3, one address at a time. The connection between them is plain: there
   is no address translation on one network, so no WebRTC, no descriptions and
   no relay.
2. **Wi-Fi Aware.** Where the hardware and Android 8.0 or later have it,
   devices find each other with no network at all: on a trip, in a vehicle, in
   a cellar. The owner's addition of 2026-12-16; §7.4.
3. **An explicit introduction.** A code of our own encoding on one screen and
   the system camera on the other, or a code typed; the way in for a new device
   and the fallback wherever discovery yields nothing.

Android filters multicast and broadcast frames unless the app holds the
multicast lock, which a browser page cannot take. The baseline device received
no broadcast in the browser round (06 §3.4), so the lock is the first thing the
second spike measures.

### 7.2 Discretion, on every network (D37, D46)

Decided: discovery runs on every network, not only on ones marked trusted; it
is discreet; the application looks unremarkable; and it is our own
implementation, which takes the ideas of other software and none of their
mechanisms.

What a stranger on that network can learn is only what the announcement says,
so:

- The announcement names nothing: a random label for the instance, no device
  name, no user name, no household name.
- Its payload is sealed under the household's key. Only a device already paired
  can tell who is there; to everybody else it is opaque bytes.
- An announcement that *can* be read by a newcomer is made only while the
  pairing screen is open, which is the user's deliberate act.
- The rate is low and falls when nobody answers.
- Nothing is announced over a cellular link, where there is nobody to find, and
  no synchronisation traffic crosses it without a relay or a VPN tunnel (D51).
- Whoever is found still has to prove a key in the device directory before a
  single event moves (§7.6).
- Between meetings there is nothing to see at all: the phones keep each other's
  addresses from the last contact, and in a pocket the only traffic is an
  occasional short encrypted connection between two of them (§7.3), the kind
  every messaging application makes, until a peer goes missing and the slow
  search asks addresses one after another.

Not done, by the owner's decision: advertising under the service type of a
known product (its applications would list a device that is not theirs), and
carrying over another program's discovery protocol. What is taken from other
software is the ideas: announcements that fall silent when nobody answers, and
a way to meet again when addresses change. The announcement format is private
to our implementation (D46); its multicast address and port are chosen in the
second spike, unremarkable by the rules above.

### 7.3 While the app is closed (D38, D45)

Decided (D38): synchronisation must not tax the device. The owner's requirement
of the fifth round: two phones in pockets on one network, synchronised at least
every thirty minutes, reliably, and the battery kept. Decided in the sixth
round (D45, D51): the listener below, and a knock every fifteen minutes.

**What the platform does to a phone in a pocket.**

- With the screen off, still and unplugged, the system goes into doze after a
  while: no application has the network, wake locks are ignored, jobs and
  ordinary alarms wait for a maintenance window.
- An application the user has exempted from battery optimisation keeps the
  network and may hold wake locks in doze; its jobs and ordinary alarms still
  wait.
- Alarms of the kind allowed in doze (`setAndAllowWhileIdle`) fire there, at
  most once in nine minutes per application. Exact alarms are denied by default
  since Android 14.
- A scheduled job has a shortest period of 15 minutes and no fixed moment.
- A foreground service runs for as long as the application lives. Of its
  types, `connectedDevice` has no time limit; `dataSync` has six hours in
  twenty-four.

So a job alone cannot keep the half hour: it has no fixed moment, and in doze
it waits. It remains the fallback.

**Decided (D45): a listener that is always there and never awake.**

1. A foreground service of type `connectedDevice` keeps the listening socket.
   It is started when the application is first set up and after every boot.
   While nothing happens it holds no wake lock and no multicast lock. Its
   notice is never shown (below).
2. The user exempts the application from battery optimisation once: the
   application asks with the system's own dialog and shows whether it got it.
3. Every phone knocks every 15 minutes (D51), with a doze-tolerant alarm,
   whenever it has a local network or an active VPN interface. A knock goes to
   the addresses each peer reported for that network; it is one datagram sealed
   under the household key.
4. The phone that is knocked wakes: its network chip wakes the processor for a
   packet meant for it. It answers, and both synchronise over TLS, each
   holding a wake lock for those seconds only. Then both sleep.
5. Nothing is broadcast in a pocket. Addresses come from the last contact; an
   announcement or a sweep of the subnet happens only while the application is
   in front.

All phones are equal in this (D47): each keeps a listener and each knocks.

**Over a VPN interface (D51).** The knock goes through the tunnel to the
addresses peers reported while on that VPN, and to nothing else as long as
one of them answers; when none does, the last searches below take over. Two
phones that share a VPN then meet from two different networks, and the VPN's
server is all it takes. It routes packets and holds nothing, so it is not a
hub, and it stays optional. Two conditions are the owner's rather than ours:
the VPN application has to stay alive, which takes its own exemption from
battery optimisation; and a synchronisation through the tunnel may use mobile
data, about a megabyte a week (10 §4).

**Meeting over a VPN after days apart.** Nothing is broadcast through a VPN,
so there the phones do not discover each other; they remember each other. Each
phone keeps, for every peer, the addresses that peer last reported on that
VPN, and on most VPNs a phone keeps its address from one connection to the
next. Then:

1. When a VPN interface appears, the phone knocks at once, without waiting for
   its quarter of an hour; after that every 15 minutes as always.
2. Whichever phone connects second finds the first within seconds: the first
   one's listener is on, and the knock wakes it through the tunnel.
3. If a remembered address has gone stale, the knock is not answered. The
   other direction repairs it: each knock carries the sender's current
   addresses, signed, so one direction is enough to correct the address book.
4. Days of events are small: about 0.15 MB of compressed events a day, about
   1 MB a week (10 §4), and a snapshot instead past 50,000 events (06 §5.5).
   A synchronisation takes seconds.

**The last searches (D53).** A peer is *missing* when it has not answered for
a day while this phone had a network. Nobody has to tell the application which
VPNs are the household's: both searches run on any VPN, within limits.

- **The slow search**, on any VPN or local network, at most once in twelve
  hours for all the missing peers together, and only while one is missing. It
  asks one address at a time, one every two seconds, starting from the
  phone's own address on that network and widening in both directions, because two phones of one
  household usually have neighbouring addresses. It stops when a peer answers,
  when the 256 nearest addresses have been asked (about eight and a half
  minutes), or when the VPN goes away. Each knock is sealed like any other
  (§7.2), so to the network it is a trickle of small datagrams.
- **The aggressive search**, only on request. A button appears only while a
  peer is missing. It warns that it is to be used on a network of one's own,
  because it asks every address in range, and it asks for a confirmation.
  On a local network it makes one broadcast announcement (§7.1) and asks every
  address of the subnet; on a VPN, where nothing can be broadcast, it asks the
  4,096 addresses nearest to the phone's own, about twenty-five a second. It
  runs once per press.

The slow search runs by itself on a local network too, by the owner's
decision of the next day: a stranger on that network can watch it ask
addresses one after another, and that is accepted. Both searches are for the
IPv4 range of the network; on a network that has only IPv6 the phones rely on
the addresses they remember. The two numbers, two seconds and 256, are
defaults for the second spike to confirm.

The listener has to be up before any of this. It is started when the phone
boots, which Android 15 forbids for some types of service and not for
`connectedDevice`, and the alarm of every 15 minutes brings it back if it was
stopped.

**The notice (D45, the owner's note).** Once the user has given the exemption,
the listener shows no persistent notice. A foreground service is always
*started with* a notification; when the user has switched the application's
notifications off, the system shows none of it and the service runs on. The
owner's experience agrees: applications without Google services on Android 8
delivered from the background for years with their notifications switched off
and the exemption given. Three cases:

- From Android 13 on, the application does not ask for the notification
  permission on behalf of the listener. Without it the notification is not
  shown, and the system's own list of running applications is the only trace.
- From Android 8 to 12 the listener's notification sits on a channel of its
  own. At set-up the application offers to open the system's setting for that
  channel once; switched off there, it is never shown.
- Android 7 has no channels: switching the listener's notice off means
  blocking every notification of the application. The baseline device is of
  that kind.

**What it costs.** Estimates, not measurements; the second spike measures them
with the phones unplugged.

| What stays on | Over a day |
| --- | --- |
| The listener alone: a process blocked in `accept`, no wake lock, no multicast lock | Nothing measurable by itself |
| Being woken about four times an hour for a few seconds of radio and processor | On the order of 1–3 % of a charge |
| A wake lock held all the time: the processor never sleeps | On the order of 1–3 % an hour, so much of a charge; Google calls two hours of wake lock a day "excessive" |
| A multicast lock held all the time: every broadcast and multicast frame on the network wakes the processor | "Noticeable" by the documentation; a fifth of the charge an hour has been reported on a busy network |

The second row is arithmetic from a few seconds at a few hundred milliamperes a
few times an hour, and assumes one peer knocking; with more phones a listener
wakes more often. Two phones are enough for the first measurement; more are
measured later if needed. The tail of each wake, the moment the system stays up
afterwards, can double it.

**What can go wrong, and the answer.**

- *A phone's network chip does not wake it for a knock.* One peer-to-peer
  messenger reports that incoming traffic wakes a sleeping phone, on wireless
  and on cellular networks, once the application is exempt; whether every
  phone does it is to be measured. Where one does not: a wake lock on that
  phone (the third row), or its Bluetooth chip as the doorbell.
- *The exemption is not given.* The listener is deaf in doze. The application
  shows that the exemption is missing, and keeps the job as the fallback.
- *A vendor's battery manager stops the service.* The application shows when
  its listener was last seen alive, from what the other phones report.
- *Alarms slip.* A knock every 15 minutes keeps the worst case under half an
  hour; the spike measures the time between contacts.

### 7.4 Wi-Fi Aware

- **What it adds.** Discovery and data paths between devices in range with no
  access point in between, by the Wi-Fi chip itself.
- **What it needs.** Android 8.0 (API 26) and hardware that has it; whether it
  is there is a call (`WifiAwareManager.isAvailable()`). Fine location up to
  Android 12; `NEARBY_WIFI_DEVICES` from Android 13. The interface is a
  platform one, so it is a Java shim. Limits on concurrent sessions are set by
  the device and are not published.
- **Where it is not.** The baseline device (Android 7) has no Wi-Fi Aware, so
  it is never the only way to meet: §7.1 keeps the other two.
- **Cost.** It is built for continuous discovery, and one comparison puts its
  consumption medium against low energy Bluetooth; it is used inside the same
  short windows as everything else, not left running.
- **Security.** The platform can seal a data path with a passphrase; our TLS
  and signed handshake run over it regardless (§7.6).

It is tried in the second spike, on two telephones that have it.

### 7.5 Away from home without the hub

Phones that share an active VPN meet through it from different networks
(§7.3). Phones that do not cannot see each other: that needs a relay (11 §3),
which returns with the hub as an option, or not at all. Until then a bundle
carried by hand is the way.

### 7.6 Security between devices

TLS, and a handshake that each side signs with its device key; every event is
signed by its authoring device as well (`sig`, 02 §10.1, D60), and the keys and
their revocation are in the synchronised device directory; a safety code at the
first pairing, compared by the people holding the phones. This replaces DTLS
and the fingerprint of the web design (06 §6.3, §7). Pairing itself needs no
hub (13 §4). The signed hello also carries the wall clock: a difference over
30 minutes refuses the session and warns, and this device's future-stamped
events can be repaired after the clock is corrected (D62, 06 §5.2).

## 8. Libraries and the licence

Decided (D39): the project is **GPL-2.0-only**. A library may be linked only
under a licence that mixes with it: MIT, BSD, ISC, zlib, LGPL-2.1, GPL-2.0,
public domain, or Apache-2.0 *not* at all (by the Free Software Foundation's
reading; the Apache Software Foundation notes that its licence was written for
GPL version 3).

Candidates, to be confirmed one by one before adoption:

| Need | Candidate | Licence | With GPL-2.0-only |
| --- | --- | --- | --- |
| Storage | SQLite | Public domain | Yes |
| TLS | mbed TLS | Apache-2.0 or GPL-2.0-or-later, to choose | Yes, under the GPL option |
| HTTP to the hub | libcurl | Its own, MIT-like | Yes |
| Keys, signatures, sealed bundles | libsodium | ISC | Yes |
| Compression | zstd | BSD or GPL-2.0, to choose | Yes |
| Platform layer | SDL3 | zlib | Yes |
| Widgets | LVGL | MIT | Yes |
| Text and formats | FreeType (fonts); HarfBuzz (shaping); ICU4C (locale data, formats, collation, plurals, bidi) | FTL or GPL-2.0; MIT-like; Unicode License v3 | Yes |
| Discovery | Our own code (D37, D46); a private announcement format | — | Yes |
| Inference (parked, D42) | ncnn; ONNX Runtime | BSD-3-Clause; MIT | The engines yes; their C++ runtime (below) is to be checked |

Excluded by the licence: TensorFlow Lite, MNN, OpenCV 4, OpenSSL 3, AndroidX,
and the Kotlin runtime, which is why there are no Kotlin shims (D40).

**C++ in foreign code (D48).** Accepted: a library may be C++ inside, consumed
through its C interface. ncnn, ONNX Runtime and HarfBuzz are such, and they
bring a C++ runtime that is Apache-2.0 with an exception; whether that
exception satisfies GPL-2.0 is to be checked before the first of them is
linked.

**Locale data and formats (D55).** ICU4C supplies CLDR plural rules, number,
currency and date formats, relative time, collation, normalization and bidi;
message catalogs and their layout stay ours (09 §3). Since ICU 58 its licence is
the Unicode License v3, permissive and GPL-compatible. It has C APIs over a C++
implementation with minimal C++ runtime dependencies; that runtime is checked
with the other third-party engines (D48). The system's ICU is not available to
the NDK below API 31, so ICU4C is bundled statically with its data subset to the
chosen locales and features; package size is measured in the first spike.

## 9. Receipts

Parked (D42). A purchase is entered by hand, one item or a basket (07 §4); no
photograph is captured while parked. When the work resumes there are two routes:
on the device, where the eight cores of the baseline device do 7.19 GMAC/s
(§2) and the expectation is seconds, and on the hub, when there is one (13).

## 10. Build, distribution, floor

- CMake and the NDK. The SDK's build tools on their own can assemble a package
  (`aapt2`, `d8`, `apksigner`, `zipalign`), and `javac` is on the host;
  building without Gradle is exercised in the first spike.
- Two processor variants: 32-bit ARM with NEON, which is the floor, and 64-bit.
  Kernels are written in the forms that exist in both, as the baseline device
  is 32-bit.
- The NDK has a flag for devices with 16 KB memory pages
  (`ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES`); which current devices need it is to
  be checked.
- Distributed as APK files in the plain public repository, with a manifest in
  the same repository for in-app updates; no shop or separate site is needed
  for a household.
- To check on the floor device: that a bundled TLS library is trusted for the
  certificates the household's other devices present, and vice versa.

## 11. Coding rules

The owner's "Power of Ten" rules were written for C (D20). With the client in
C they apply directly: simple control flow, bounded loops, functions of one
screen, assertions, data in the smallest scope. The libraries allocate on
their own; the rule against allocation after initialisation is kept as the
ideal it was.

## 12. Decisions and open questions

### 12.1 Decisions of 2026-12-16

| # | Decision | Where |
| --- | --- | --- |
| D35 | The web client is parked; the next client is a native Android app in C | 11, §1 |
| D36 | Interface: LVGL on SDL3, in C | §6 |
| D37 | Devices find each other on every network, discreetly: a shared network, Wi-Fi Aware where it exists, an explicit introduction; a plain connection with TLS and a signed handshake | §7 |
| D38 | While closed: a job scheduled by the system, periodically, light on the battery; its last clause (no service in the foreground) is taken back by D45 | §7.3 |
| D39 | Licence: GPL-2.0-only | §8 |
| D40 | Shims in Java only, none in Kotlin, as little as necessary: the Kotlin runtime is Apache-2.0 | §5, §8 |
| D41 | Desktop and laptops: the C application and the web client are parked | §4 |
| D42 | Receipts read on the device are parked | §9 |
| D43, D44 | The hub is in C23 on the same core and is parked; phones only; the hub stays optional | 13 |
| D46 | Discretion: look unremarkable; our own implementation, which takes the ideas of other software and none of their mechanisms | §7.2 |
| D47 | All phones are equal, and each keeps the full archive | §7.3, 13 §4 |
| D45 | A listener kept by a foreground service that holds no wake lock while idle; the user exempts the application from battery optimisation, and then the listener shows no persistent notice wherever the platform allows none. It takes the last clause of D38 back | §7.3 |
| D48 | C++ inside third-party code is acceptable, through its C interface | §8 |
| D49 | One definition, many uses, without Python: `schema.sql` for the tables and JSON Schema files for the event payloads are the source; a generator in C23 derives the C structures, the codecs and the validation, and the physical diagrams. D18 and D21 are revised by it | 13 §5 |
| D50 | Messages between devices are JSON, as the API's are | 13 §2 |
| D51 | Every phone knocks every 15 minutes, whenever it has a local network or an active VPN interface | §7.3 |
| D52 | Each phone keeps the full archive until its database passes 1 GB or a tenth of the free storage, whichever is smaller; then pruning begins. D30 is revised by it | 13 §4 |
| D53 | When a peer is missing: a slow search on any VPN or local network, at most once in twelve hours, one address at a time from the phone's own address outward in both directions; and a button, shown only while a peer is missing, for a broadcast or an aggressive search behind a warning and a confirmation. No list of the household's VPNs | §7.3 |

### 12.2 What remains

No decision is open for the owner. What remains are checks, which the spikes
and the first linking of each library settle:

1. Whether each phone's network chip wakes it for a knock, and what the listener
   costs: the second spike, with the phones unplugged (§7.3). Half answered
   (§13.2): the alarm fires in doze and the knocks are answered in light
   doze, at a cost of milliseconds; but the phone never suspended in that
   run, so deep sleep, other phones and a run on a real battery remain.
2. The multicast address and the port of the private announcement (§7.2):
   chosen in the second spike (§13.2).
3. The C++ runtime that third-party engines bring against GPL-2.0-only
   (§8): ICU4C is settled as built on 2026-12-19 (static libc++ / host
   libstdc++ runtime exception); ncnn and ONNX Runtime stay parked with
   receipts (D42).
4. The hub's libraries, when it returns (13 §6).

## 13. Spikes, in order

Each is time-boxed and ends in measured numbers, on the baseline device where it
applies (the second spike also needs a second, current telephone). The owner
started the first and the second on 2026-12-17 and the third on 2026-12-18.

1. **Interface.** On the baseline device: build, install, a list of five
   thousand rows scrolling, a text field with the system keyboard in two
   languages, a photograph beside a form; frame time, package size, and the
   build without Gradle.

   *Record of the first spike (2026-12-17, host and the baseline device —
   the baseline device, Android 7, armeabi-v7a). Code: `client/`.*

   - LVGL 9.6.0 has no SDL3 driver: its shipped driver speaks SDL2 only,
     and none is in the making upstream (the often-quoted lvgl/lvgl#6957
     is about CMake linking, closed stale 2024-11). The SDL3 glue is
     ours, in `client/app/src/bridge.c`; D36 stands — LVGL renders, SDL3
     carries it. Window, input, text input, filesystem and fonts take
     about 380 lines.
   - The build without Gradle works through the machinery inside SDL
     itself (`SDL/cmake/android/`): aapt2, javac, d8, zip, zipalign and
     apksigner as CMake custom commands. The toolchain needs a plain
     platform (`android-36`); SDL's finder does not match extension
     names (`android-37.0`).
   - Package size, stripped at packaging with symbols kept in the build
     tree: **1.72 MB** armeabi-v7a, 1.90 MB arm64-v8a.
   - `LV_USE_PERF_MONITOR` in 9.6.0 poisons measurement (continuous
     re-render); frame time is logged from the present intervals instead.
   - `lv_table` cannot hold a 5,000-row list: filling it re-measures every
     cell (2.2 s on the host, tens of seconds projected on the device).
     The list is a **virtualized pool** of 40 rows over a scrollable
     spacer, refilled on scroll; building it takes 9 ms on the host,
     622 ms on the device.
   - Pixel formats: LVGL's ARGB8888 byte layout (blue, green, red, alpha)
     is what SDL calls `SDL_PIXELFORMAT_ARGB8888` on a little-endian
     host — SDL names packed formats by the packed value, which LE memory
     stores reversed. Getting this wrong shifts every channel.
   - The Android action bar overlays the top of the SDL surface; the
     manifest now sets `Theme.Material.NoActionBar`, and the surface
     starts under the status bar.
   - The device renders at 1080×1704; LVGL draws at the design's logical
     360×640 and SDL scales the flush onto the window surface (nine times
     fewer pixels).
   - Host numbers (x86_64, -O3): first paint 0.7 s; frames under
     continuous scroll ~34 ms average.
   - Device numbers (baseline, 1 GHz A53 effective): first paint ~26 s,
     of which the photograph's PNG decode ~4.9 s and the first full
     render ~11.7 s; a scrolled frame 170–450 ms average ~290 ms;
     touch scroll, tab switching and the photograph all work.
   - *The IME on focus, resolved 2026-12-17 on the device.* The cause sat
     in SDL's Java glue: `ShowTextInputTask` calls `showSoftInput` in the
     same main-loop pass as `requestFocus`, before the input method
     manager promotes the view to its served one; the request is dropped
     silently (libsdl-org/SDL issue 9068, unfixed in 3.4.x and master).
     A tap on the field that already holds focus fires no FOCUSED, so no
     show was requested at all. The vendored `SDLActivity.java` now
     defers the show by one main-loop pass and reports success by its
     return value; the client raises the keyboard also on a CLICKED of
     the focused field. The keyboard rises on every field on the
     baseline device; typed text reaches the textareas.
   - *The GLES2 renderer round of 2026-12-17 (on the device; parked
     2026-12-20, D66).* The flush uploaded into a persistent 360×640
     ARGB8888 streaming texture (`SDL_UpdateTexture` per area) and the
     last flush of a frame presented the whole texture stretched over the
     window: the GPU (SDL's `opengles2` renderer on Android) scaled, and
     the 7.4 MB window-surface update was gone. The old surface-blit path
     stayed selectable with `HC_RENDER=blit`. The channel mapping was
     verified byte-exact with the color-bars probe through the texture
     path on the host and on the device — the mangling once seen on the
     dev VM did not reproduce with the explicit
     `SDL_PIXELFORMAT_ARGB8888` texture. A/B under the instrumented
     scroll, both after the font fix below: texture **35 ms avg, 39 max**;
     blit 50 ms avg, 54 max. The texture path was the default until
     D66: the low-resolution render with a scaled texture looked washed
     and did not scale with the display. LVGL now renders at the window's
     pixel resolution (1080×1704 on the baseline device), with layout and
     fonts multiplied by the display density
     (`SDL_GetDisplayContentScale`: 3 on the phone, 1 on the mdpi guest),
     and the flush blits 1:1 onto the window surface; `HC_RENDER` is
     gone. The numbers above stay as the record of the parked experiment.
   - *First paint round of 2026-12-17 — the "5 s PNG decode" was
     misattributed.* Step timing showed `lv_image_set_src` at 1 ms and
     the decode of the spike's photograph (640×480, 14.5 kB PNG) at
     ~18 ms with lodepng on the device; the seconds sat in the **font**.
     tiny_ttf in file mode keeps the TTF as an `lv_fs` stream and
     seeks and reads through it on every glyph query; over the Android
     asset stream each `stbtt_FindGlyphIndex` measured 6–8 ms and each
     `stbtt_GetGlyphBitmapBox` 15–19 ms — about 30 ms per character of
     every string measured for the first time. The first forced layout
     of the form tab paid ~4.5 s of such queries, which the spike's
     log had attributed to the photograph. The client now reads
     DejaVuSans.ttf (741 kB) whole into RAM once and creates the fonts
     from the data (`lv_tiny_ttf_create_data`). Numbers, baseline
     device: first paint (SDL main to first present) 26 s → **~0.25 s**;
     `build_list` 620 → 27 ms; `build_form` 4975 → 8 ms; a scrolled
     frame ~290 → 35 ms avg, max 39.
     *Patch to propose upstream (LVGL)*: `lv_tiny_ttf_create_file`
     should read the whole file into memory and take the existing data
     path instead of streaming through `lv_fs` per glyph query (the
     evidence above; the data path already exists in the same file).
   - *Image decoder bench of 2026-12-17 (on the device; the harness and
     the pinned upstreams live in `client/tmp/bench`, not committed).*
     Decode to RGBA, min–avg–max over 10 runs, armeabi-v7a `-O2`:

     | Image | lodepng | stb_image | libspng+zlib | libjpeg-turbo |
     | --- | --- | --- | --- | --- |
     | photo.png 640×480, 14.5 kB | 13.9–18.4–27.6 ms | 6.5–6.7–7.3 | 8.7–8.8–8.8 | — |
     | photo.jpg 640×480, 15 kB | — | 17.5–23.9–34.6 | — | **4.0–4.1–4.2** |
     | 4000×3000 PNG, 384 kB | 769–807–874 | 550–578–632 | 491–506–529 | — |
     | 4000×3000 JPEG, 153 kB | — | 601–626–664 | — | **124–137–163** |

     Reading: at interface scale every PNG decoder is acceptable; at
     camera scale a photograph stored as PNG costs half a second or
     more with any of them, while JPEG with NEON libjpeg-turbo (IJG and
     BSD-3, both mix with GPL-2.0-only) decodes in ~0.14 s at a quarter
     of the bytes. *Proposed for when photographs return (D42)*:
     photographs are stored as JPEG and decoded with libjpeg-turbo;
     PNG stays for interface graphics, lodepng kept for it in the
     spike. Nothing is wired in while photographs are parked.
2. **Two phones in pockets.** Discovery, a connection and a synchronisation
   with no hub in existence; then the WAN unplugged with mobile data on and
   off; then a hotspot; then Wi-Fi Aware on two telephones that have it; then
   two telephones on different networks with one VPN active on both. Then the
   listener of §7.3: both phones unplugged and left for some hours with their
   screens off, and read from the system's battery statistics: how often they
   met, the longest gap, and what the listener and the knocks cost; the same on
   the baseline device and on a current telephone. This needs a second
   telephone; two are enough for the first measurement.

   *Record of the second spike (2026-12-17, the baseline device and an
   Android 16 guest). Code: `client/` (the net thread and its Java shims),
   `core/` (the identity and synchronisation pieces), `third_party/`
   (libsodium).*

   - **The second device.** No second telephone was at hand. A guest of
     Android 16 (arm64, a virtual guest on a Linux host)
     stood in for a current telephone, with a network interface of its own
     on the LAN. It runs on mains and never dozes, so it is the peer that is
     always awake; its battery says nothing. Its rig is not part of the
     repository.
   - **What ran.** The baseline phone and the guest found each other with
     the private announcement, answered knocks, connected on the listener
     port and synchronised events with no hub in existence; a device whose
     store was wiped took everything back from its peer.
   - **Chosen here** (§7.2, §12.2): the announcement goes to UDP 47831 and
     the listener takes TCP 47832, both unassigned at the time and outside
     the ephemeral range; the group is 239.192.99.37, of organisation-local
     scope. The datagram is 82 bytes for one address: 24 of nonce, 16 of
     authenticator, 42 of plaintext (version, kind, port, a random label,
     the device id, the clock, one address). It names nothing, and to
     everybody but the household it is opaque.
   - **libsodium** entered under §8: release 1.0.22, vendored from the
     signed tarball (SHA-256 equal to the digest GitHub lists; a good PGP
     signature of the maintainer's key, whose fingerprint Arch Linux's own
     recipe names). Built out of tree for the host and both ABIs; ISC mixes
     with GPL-2.0-only.
   - **On the wire** (a capture on the LAN): an announcement was answered
     in **8 ms**; a session with nothing to exchange takes 5–40 ms end to
     end. **500 events (about 95 kB)** went from the guest to the baseline
     phone in **198 ms**, checked against their codecs and stored; 510 the
     other way took 38–66 ms on the guest; the wiped guest took all
     **1,020 events back in 198 ms**.
   - **What the baseline phone receives.** With the multicast lock held,
     announcements arrived **by the group — and never by broadcast** (the
     first count: 7 by the group, 0 by broadcast, 10 unicast). It is the
     phone that received no broadcast in the browser round (06 §3.4). The
     announcement therefore goes to a group the receivers join; the
     broadcast copy stays for networks that carry no multicast. In the
     background, without the lock, one run received an announcement and
     another did not — nothing relies on it (§7.3).
   - **The knock and the search.** A unicast knock reaches a phone whose
     application is in the background. The slow search of D53 asks one
     address every two seconds from the phone's own outward and found a
     peer three addresses away on its fifth ask, after **8.05 s**: the two
     numbers stand.
   - **The long run** (3 h 21 min; the framework told the phone it is
     unplugged, the cable stayed in for adb; the guest always awake). With
     its screen off the phone stayed in **light doze** — 97 % of the time,
     deep doze never began. The two met **18 times, every session well**:
     the gaps ran from 1 m 33 s to **23 m 21 s**, the sessions took 8–20 ms
     on the phone. The phone's own alarm, of the kind doze allows, fired
     **11 times, 15 to 25 minutes apart**; the guest's fired every
     **26 m 15 s** — fifteen minutes asked, plus a window as long again,
     for the alarm is inexact by up to its own window. Each of the peer's
     seven knocks was answered in 49–205 ms as the guest measured it, and
     the phone's session was over 24–34 ms after the knock arrived.
   - **What it cost**, from the system's battery statistics over the run
     (estimated, the level itself never moved on the cable): our process
     used **310 ms of processor time in 3 h 23 min** and held its wake lock
     **18 times, 219 ms in all** — about 12 ms per meeting; 0.006 mAh
     against a computed 251 mAh for the whole system. The listener, blocked
     in its poll, did no measurable work.
   - **What the run does not show.** The phone never slept: its uptime
     equalled the real time, because Google Play services held a wake lock
     for 2 h 54 min of the run. Whether a knock wakes a *suspended* phone
     is therefore still open; it needs the phone unplugged, without adb,
     and on a real battery. And with the alarm late by up to its window, a
     fifteen-minute knock lands at twenty-six minutes: two phones
     interleaving kept the gap under the half hour, but one phone's knocks
     alone would not — a question for D51's number, which is the owner's.
   - **Defects the devices found**, none of them visible on the host: the
     core's arena handed out misaligned blocks (a bus error on 32-bit ARM;
     fixed, and the core's tests now run on the phone too); the message
     decoder kept one parse tree per event and 510 events exhausted it on
     a 64-bit device (fixed: each event is checked in an arena of its own);
     the client's build did not re-run its dex step when the Java changed,
     so an APK shipped the old classes (fixed); a `PendingIntent` needs the
     immutable flag from target SDK 31 on.
   - **Android as met.** The foreground service of type `connectedDevice`
     runs on Android 7.1.1 and on Android 16, and `START_STICKY` brought it
     back after a crash by itself. The system's exemption dialog pauses the
     application while it is up. One Java shim is the net thread's door:
     the wake lock for a woken listener, the multicast lock in front, and
     the files directory.
   - **Not exercised on this rig:** a hotspot (the guest is on a wire), Wi-Fi
     Aware (neither device has it), two networks with one VPN, the WAN
     unplugged (the LAN is shared), mobile data on (the phone's SIM brings
     up no data connection in either switch position — the runs were with
     cellular data absent and sync did not notice), and the battery of a
     current telephone.
   - **Scaffolding to go with spike 3:** the passphrase that gives two lab
     devices one key (pairing replaces it), the skip list of the searches,
     the quiet switch, the stand-in store (events in a file; the log and
     the fold in SQLite replace it), and plain TCP between the devices —
     TLS and the signed handshake come with pairing. *(All gone or replaced
     with spike 3 but the passphrase, which now only starts a lab device.)*

3. **Storage and pairing.** Bundled SQLite with the schema and projections;
   two devices pairing with the signed handshake and the safety code, with no
   hub; a bundle exported, cleared, and restored.

   *Record of the third spike (2026-12-18, the host, the baseline device and
   the Android 16 guest: storage, the bundle, the mock data generator and
   pairing). Code: `core/` (the generator's SQL, `projections.sql`, the
   store, the bundle, the device identity and the handshake, `tools/mockgen`),
   `client/` (the net thread, TLS, the session and the bundle's and pairing's
   switches on the store), `third_party/` (SQLite), `client/third_party/`
   (mbed TLS).*

   - **The store** (13 §2, `core/README.md`). SQLite 3.55.0, public domain,
     is vendored from the amalgamation (two digests equal to the ones
     sqlite.org lists, `third_party/PIN`) and built with the core for the
     host and both ABIs: one engine everywhere. The generator derives the
     record tables' projections from the column bindings it already checked,
     embeds the schema and both projections as text (the NDK's compiler
     takes no `#embed`), and prepares every statement on the schema at
     generation time — a statement the engine refuses fails the build, not a
     phone.
   - **The fold is order-independent.** Each statement recomputes what an
     event touches from the whole log — a record's row from its events, a
     stock key's level from its counts and changes — so nothing is carried
     from one event to the next. A log delivered shuffled, partitioned and
     duplicated folds to the same tables as one delivered in order and as a
     full rebuild (`test_store`: one scenario of a hundred events on three
     stores); 02 §11 falls out of it, and the worked case of 06 §5.4 is a
     test. This settles what 06 §4 left to the first spike: every projection
     stays pure SQL, the recompute after a late count included. The cost the
     owner is asked to look at: nothing in the fold waits for a group to be
     complete (a group larger than a message is split, 02 §10.2, D61), and
     an event whose row cannot be written yet — a unit before the delivery
     line that makes it — is kept, counted and written by the later event
     that completes it.
   - **What the definitions needed.** Soft delete is the domain model's
     (02 §1) and the schema had no column for it: record tables end in
     `deleted_at`, the stamp of the tombstone; link and key-value tables keep
     a row while its latest event is an upsert. Three payload schemas
     disagreed with their tables and were brought in line, which the
     generator now refuses to let happen again: `order_line.received_qty` is
     nullable as its event says; `location.is_inbox` and the wish item's
     kind, quantity and status are required as their NOT NULL columns say; a
     rule's frequency, next date and indexation may not be unset. Foreign
     keys are declared and checked, not enforced: an empty key column means
     "none" and events arrive in any order. Deferred, stored and not folded:
     `kind.merge` (its redirects need a table the schema has not) and
     `conflict.resolve`.
   - **What the devices found.** The session's closing handshake had a race
     that only the loopback showed on every run: each side sent a last empty
     message before closing, and the other's could land on a closed socket;
     now only a side that has not spoken answers an empty message. A page
     cut at a group boundary could outgrow a message (two 700-event groups
     are 266 KB); it now stops at the message's bound too. And two paths
     were quadratic — listing the events to fold walked the whole log, and a
     page asked where each event's group ends through an index on the group
     alone: 3,500 events in 3.3 s became 0.6 s on the host.
   - **Numbers.** Host (x86_64): an own event about 0.5 ms in memory and
     3.3 ms in a file; a fold statement 60–90 µs; 3,500 events between two
     stores over the loopback in 0.6–0.7 s. Baseline device: an own event
     **1.0 ms** in memory and **4.5 ms** in a file, an event received
     **0.48 ms**, the fold alone **0.28 ms** an event, the file **1.29 KB**
     an event with the log's 19 indexes (the growth model assumed 0.7:
     10 §2). The core's eight test entries run on it. The APK: **2.54 MB**
     armeabi-v7a, 2.79 MB arm64-v8a.
   - **The two devices.** The phone and the guest, both on the store, each
     wrote a group at start and found the other: the first session took
     **717 ms** on the phone (in 300, out 500), the empty ones after it
     21–52 ms; the phone then took three groups of a thousand in
     **819–876 ms** each, folded and with none refused. Both ended with
     **3,800 events, 53 sessions, none failed**.
   - **The bundle.** The log in one file under a passphrase: Argon2id for
     the key, a stream with a final tag for the content, the events as the
     JSON of the wire, a head with the count and the clock; read twice on
     import, so nothing is applied before the whole has proved intact.
     Refused with nothing applied: another passphrase, a changed byte, a
     truncated file, something after the end. On the baseline phone 301
     events are written in **1,220 ms** and read back in **1,317 ms**; the
     file gives no clear text away.
   - **Cleared and restored — and the sequence that must not come back.** A
     phone restored from an older bundle has lost the events it wrote since,
     and must not write a new one under a `dev:seq` its peers hold with other
     content (13 §4). The device's highest own sequence is now kept beside
     the store and given to it as a floor: on the phone, 301 events exported
     at sequence 901, fifty more written, the store wiped and read back —
     and the next event is **952**, not 902. The first drill on the host
     had the device go on at 301: the floor is not decoration.
   - **The hole a restore leaves.** The vector clock is a contiguous prefix
     per device (06 §5.2), so it cannot say that a phone holds 601..902 when
     501..600 are gone for good — and 06 assumed holes are brief, the missing
     events arriving with the next message. When the two devices next met,
     each kept sending the other the events above the hole: two thousand
     rounds in one session and no end, after the first seven seconds had
     moved everything there was. A message now carries the ranges its sender
     holds above its holes (`hc_vc.h`; the session's belt ends a session
     after two rounds without a new event). This is a change to the message
     of 06 §5.3, made optional — a replica without holes sends what it sent.
     The owner is asked to look at it: it is the one place this spike
     extended the protocol rather than the implementation.
   - **The mock data generator** (14, `core/tools/mockgen`). One engine for
     the profiles of 14 §6 — `tiny` 231 events, `merge` 574, `week` about
     7,300, `year` 368,000, `ten-year` 3.6 million — each built on the
     generated codecs' structs and checked as an arriving event is before it
     is written; every mock event is signed by its device's deterministic
     Ed25519 key; the same seed gives byte-identical files on the host and
     on the baseline device. A household is set up as three proposals of the
     module's that the scripted user approves; they are appended on the
     module's behalf with `approved_by`, as 08 §3.2 says, by the user's
     phone — the hub that 08 names for it is parked. The weeks follow the
     rules of 10 §2–3. `test_mock` folds the `merge` profile on three
     replicas — in the order made, a device's stream at a time, and shuffled,
     partitioned and duplicated — to the same tables, and checks the overlaps
     of 14 §5: the pack both phones set is the later edit's while the other
     phone's specifications stand, ten lots both phones emptied are below
     zero, and eight counts over another phone's older consumption stand at
     the counted level.
   - **What a week showed** — three defects a hundred-event scenario could
     not. (1) The store refused any event larger than 8 KiB, the arena of its
     check holding one small event: a proposal of many items (D26 allows a
     thousand) was dropped; the arena is sized by the event now. (2) The
     fold's carriers were TEXT columns: compared with the expression of an
     index, that makes the engine seek the index by its first column alone —
     every event of the type, for every field — so a delivery line cost
     9.3 ms and grew with the log; the carriers take no affinity now.
     (3) The stock level summed its changes over a view of all of them, and
     the engine scanned every stock event of the log for each level, 8 ms an
     event; the key's constraints stand in every arm of the union now, and
     `test_plans` pins that both seek by the whole key. The week — 7,325
     events, a thousand lines — folds in **1.7 s** on the host and **6.1 s**
     on the baseline device, 0.84 ms an event; before, 62 s on the host.
   - **A line is seven events, not eight.** At the rules of 10 §2–3 the
     generator counts 7.1 events a line: the model's "lot created" has no
     event of its own, for a delivery line makes the lot (02 §7.2). The
     owner is asked to look at 10 §3.
   - **The channel and the handshake.** Every session between devices is
     TLS now: mbed TLS 4.1.1, vendored from its official release file under
     the GPL option (`client/third_party/PIN`), built from exactly the
     sources one small configuration names — TLS 1.2, one cipher suite (an
     ephemeral Diffie-Hellman over P-256, ECDSA, AES-128-GCM), no sockets
     or files of the library's own, and none of its three drivers that are
     Apache-2.0 only. Each device makes itself a certificate at its first
     start, self-signed; no chain verifies the peer's, for a household has
     no authority. What authenticates a session is the signed handshake of
     the core (`hc_handshake.h`) over the channel: each side sends its
     device id, its public key, a nonce and the hash of its certificate,
     and both sign the two hellos with their Ed25519 device keys
     (`hc_identity.h`: made once, never leaving the device). The signatures
     cover the nonces and both hashes. The client end checks the hash it
     was told against the certificate it saw and signs only then; the
     server end, which sees no certificate of the client's, proceeds only
     on the client's signature. A peer is trusted by the key the device
     directory holds for its id — the `device` table of the fold, each
     device's row its own `device.upsert`, the public key as base64 — and
     by nothing else: a device in no directory, or one the directory holds
     as revoked, is refused before any event moves.
   - **The first pairing.** Two phones, a code, and a safety number (13
     §4). One offers — a six-digit code on its screen, good for five
     minutes and for one device — and the other asks with it; the request
     carries a proof of the code, so nothing is answered without the offer.
     Both then show the safety number, twelve groups of five digits computed
     from the two public keys, the same on both screens in whatever order,
     and only when the people holding the phones confirm on both does each
     side sign. The session that follows is the pairing's: the two devices
     exchange their records, each checks that the directory now holds the
     other under the key the number stood for, and the offering device
     hands over the household key, with which the announcement is sealed.
   - **On the two devices.** The baseline phone offered, the Android 16
     guest asked, both showed the same number, and after a confirmation on
     each the pairing session was done — 2.8 s on the phone and 17.8 s on
     the guest, most of it the wait for the confirmation — with the
     household key handed over; every session since reads "known from the
     directory". Before the pairing, each session between the two was
     refused, as it must be. An empty session costs **139–266 ms** on the
     phone with TLS and the handshake, against 21–52 ms on plain TCP; 500
     events arrive in **599 ms** (198 ms before). The first build, without
     the library's fast arithmetic, took 413–441 ms for an empty session.
     The APK grew by **170 KB**: 2.71 MB armeabi-v7a, 2.97 MB arm64-v8a.
     What the devices found: the offering phone's own outgoing sessions
     wiped the offer — the code sat in a field both roles clear — and a
     confirmation could not reach the running activity by intent, the
     standard launch mode making another instance.
   - **Readings the owner is asked to look at.** (1) A session is
     authenticated by the signed handshake inside the channel, not by TLS
     itself: an Ed25519 key cannot sign in TLS 1.2, and TLS 1.3 was not
     taken for one handshake. (2) The server end cannot bind the channel to
     a certificate of the client's, for TLS carries none; the protocol is
     sound because the client binds first and signs last — a man in the
     middle fails the client's check and never gets the client's signature
     — but it rests on that order. (3) A device is trusted by whatever its
     row in the directory says, and events were not signed one by one: a
     device relaying a forged `device.upsert` of a third one would change
     the key trusted for it. Decided 2026-12-18: every event is signed by
     its authoring device (D60, 02 §10.1). (4)
     While the people compare the numbers the net thread waits, up to five
     minutes: no announcement, knock or answer meanwhile. (5) A meeting
     costs four to eight times what it did; if that weighs on the battery,
     resuming a TLS session between paired devices is the next thing to
     measure.
   - **Clock skew and recovery (D62).** The handshake hello carries the wall
     clock and is signed; hellos more than 30 minutes apart are refused on both
     sides. The store's `hc_store_apply_at` refuses future-stamped events
     beyond the same bound (the session and bundle import pass the wall
     clock). `hc_store_future_events` counts this device's future-stamped
     events and `hc_store_repair_future` re-signs them at `now` keeping
     `dev:seq`, payload and order; the Sync tab warns, offer the
     system time settings (Android `NetBridge.openTimeSettings`) and a Repair
     button. `test_store` covers the refusal and the repair; `test_session`
     covers the handshake refusal and the two sides' offsets.
   - **The interface reads the store (14 §6).** The core's read side
     (`hc_view.h`) lists live kinds in pages ordered by the name the caller's
     locales pick (then English, then any translation, then the id), with
     stock levels summed, units counted for unit-tracked kinds and the number
     of places holding some; locations come in code order; lookups resolve a
     typed kind name, alias or place code ignoring ASCII and Cyrillic case.
     `hc_view_stock` answers where a kind is — its non-zero stock levels
     per lot and location with batch and expiry, and its live units with
     serial and status, in location code order; open accounts come with
     their type, currency, exponent and balance (their live splits sum),
     transactions come newest first with date, payee or origin and positive
     total, orders come newest first with status, supplier, ordered and
     received totals and line count, wishes list kind names in
     wanted/ordered/received/cancelled order, lookups resolve account names,
     lots by batch code or id and
     units by serial or id, and the inbox is the first live inbox
     location. `hc_action_count`,
     `hc_action_stock_in`, `hc_action_stock_out` and `hc_action_move`
     check the kind, places, optional lot, reason and quantity and emit
     one signed event; `hc_action_lot_open` opens a live lot and
     `hc_action_unit_move` moves a live unit to a place with an optional
     live holder and unit status; `hc_action_wish_add` adds a wanted wish
     and `hc_action_wish_status` changes its status while leaving optional
     fields alone; `hc_action_transform` converts bulk/lot inputs to outputs
     with a `lot.upsert` per lot output in one group. `hc_action_purchase`
     writes a one-item
     purchase as one group and one transaction: order, line, transaction
     and two splits, payment link, delivery and line, the lot or unit the
     line creates, and `stock.in` with reason `purchase` for a bulk or lot
     kind; its checks refuse wrong or closed accounts, mixed currencies or
     a mixed tracking field, and a failure rolls the group back. The
     client's Stock tab reads 64-row windows of `hc_view_kinds` and
     reloads when the event count moves; tapping a row shows that kind's
     places below the list; its Money tab shows the account balances, the
     newest transactions and orders in each currency's exponent; its Wishes
     tab adds wanted items and lists them. Its Entry tab resolves the typed
     kind, places, accounts, lots and units and records a count, a receipt,
     a write-off, a put-away move, a unit move, a lot opening, a purchase
     or a transform, choosing the reason from the event's enum; a purchase
     price is typed in major units and converted with the paying account's
     currency exponent. `test_view` covers the read side, every action, a
     purchase group, wishes and transforms; the host ran the tabs on a
     store folded from the `tiny` profile (232 events) and the device
     acceptance below exercised Stock, Entry (count and purchase), Basket,
     Orders, the Catalog label and Sync.
   - **Lots and units (D63, D64).** `stock.transform` output items carry an
     optional `lot` id created by explicit `lot.upsert`/`lot.delete` events
     in the same group; the projection keys output stock by that lot and
     merges its metadata with delivery-line lots. Lots and units follow their
     latest creator line: reassignment or deletion touches both old and new
     ids, soft-deletes the entity via `deleted_at` when no active creator,
     and revives it on a later creator. `test_store` covers both lifecycles.
   - **Signed events (D60).** Every envelope now carries `sig`, an Ed25519
     signature over the domain `housecraft-event-v1` and the length-prefixed
     fields `dev`, `seq`, `hlc`, `grp`, `t`, `v`, `p` and `approved_by`
     (02 §10.1). The store verifies the signature before keeping an event,
     under this device's identity, the directory key or a self-signed
     `device.upsert` that enrolls a new device; old events stay valid after
     revocation, which is enforced when a session opens. The bundle version
     is 2, and mockgen signs its events with deterministic per-device keys
     whose public keys its device records carry. `test_store` covers
     tampered signatures and self-enrollment.
   - **Pairing screens:** written after the spike (the code, the safety
     number, the two buttons, the request's fields) at the bottom of the
     Sync tab; the original flow ran through the lab's switches and intents,
     the number read from each device's log. The section also shows the local
     addresses to type on the other device when offering a pairing.
   - **ICU4C in the Android build (2026-12-20):** the host build and both
     Android ABIs build through `third_party/icu.sh` (its cross build no
     longer lets the host build overwrite the cross install prefix); the
     signed APKs link both: 17.4 MB armeabi-v7a, 17.8 MB arm64-v8a (16.6
     and 16.9 MiB, up from 2.7 and 3.0 MB at spike 3), because the 33 MB
     static `libicudata.a` is linked into `libmain.so` (stripped 39/41 MB;
     the APK compresses it), as §8 chose. D55's package-size measurement
     is therefore on record; a smaller data subset would be the way down.
   - **Backup controls:** the Sync tab's Backup section exports or imports a
     bundle from the state directory (or a typed path), with a file name
     defaulting to `backup-YYYY-MM-DD.hcb` and a masked passphrase cleared
     after the request; the result is in the log. A successful manual export
     on Android opens the share sheet with a `content://` URI from the app's
     own read-only `BackupProvider` (a target-31 app cannot hand out
     `file://` URIs), so the user chooses a place outside the application.
     The Daily backup button keeps the passphrase in the app's private
     preferences; the listener's alarm exports `backup-YYYY-MM-DD.hcb` into
     the app's external files folder once a day (no storage permission).
     The host refuses to enable the schedule.
   - **Device acceptance and the defects it found (2026-12-20).** On
     the baseline phone and the Android 16 guest: pairing, a three-line
     basket purchase and its weekly what-if preview, a late order created,
     paid, partly and then wholly delivered, a stock count and a one-item
     purchase on the Entry tab, an SVG location label, the share sheet (the
     `content://` bundle offered to Drive), the daily copy writing
     `backup-YYYY-MM-DD.hcb` to the app's external folder, and a bundle
     restored on a fresh installation of the guest (108 events read in
     815 ms; 109 held with its own record), which then paired and synced.
     The first pairing of two fresh installs had matched safety numbers and
     then failed as "the peer's signature does not hold": `hc_wire.fd` was
     left zero, so the long pairing timeout went to fd 0 and the socket
     kept its ordinary 15 s timeout, and the combined error path blamed
     verification for the timeout. The socket is kept now, I/O failures
     have their own refusals, and `test_session` covers a 16 s gap between
     the two confirmations; a side that already knows the other's key from
     a restored bundle now shows and confirms the safety number too. A
     partial delivery of a one-line order takes the sole outstanding line
     without a line id (a multi-line order still names one), so the Orders
     tab can deliver in part; `test_orders` covers both.
   - **Not exercised:** a third device joining through one of the two; a
     revocation by a real event (the test's only); a man in the middle on
     the wire.
4. **A receipt on the device.** Parked with D42.

## 14. Sources

- LVGL: the licence (<https://lvgl.io/docs/open/introduction/license>,
  <https://github.com/lvgl/lvgl>) and the SDL driver
  (<https://lvgl.io/docs/open/9.5/integration/pc/sdl>).
- SDL3: the Android port, API 21 and up, on the framework's native activity
  (<https://wiki.libsdl.org/SDL3/README-android>); text input, off by default
  (<https://wiki.libsdl.org/SDL3/SDL_StartTextInputWithProperties>).
- rawdrawandroid: <https://github.com/cnlohr/rawdrawandroid>. A package without
  Gradle: <https://www.joelotter.com/posts/2022/10/android-ndk-without-gradle>
  (a blog post, to be reproduced).
- Android: Wi-Fi Aware
  (<https://developer.android.com/develop/connectivity/wifi/wifi-aware>,
  <https://developer.android.com/reference/android/net/wifi/aware/WifiAwareManager>);
  doze and its exemptions
  (<https://developer.android.com/training/monitoring-device-state/doze-standby>);
  alarms in doze, once in nine minutes
  (<https://developer.android.com/reference/android/app/AlarmManager>); the
  multicast lock and its cost
  (<https://developer.android.com/reference/android/net/wifi/WifiManager.MulticastLock>);
  an excess of wake lock
  (<https://developer.android.com/google/play/vitals/excessive-wakelock>);
  the period of a scheduled job
  (<https://developer.android.com/develop/background-work/background-tasks/persistent/getting-started/define-work>);
  exact alarms denied by default
  (<https://developer.android.com/about/versions/14/changes/schedule-exact-alarms>);
  the notification of a foreground service
  (<https://developer.android.com/develop/background-work/services/fgs>,
  <https://developer.android.com/about/versions/13/behavior-changes-13>,
  <https://developer.android.com/about/versions/15/behavior-changes-15>); a
  switched-off channel leaves the service running
  (<https://stackoverflow.com/questions/59976518/if-a-user-hides-a-notification-channel-can-an-associated-foreground-service-sti>);
  GameTextInput
  (<https://developer.android.com/games/agdk/add-support-for-text-input>).
- A messenger that reports waking on incoming traffic once exempt from battery
  optimisation: Briar, issue 821
  (<https://code.briarproject.org/briar/briar/-/issues/821>).
- mbed TLS, licence: <https://github.com/Mbed-TLS/mbedtls/blob/development/LICENSE>.
- ncnn: <https://github.com/Tencent/ncnn>; ONNX Runtime, the C API:
  <https://onnxruntime.ai/docs/get-started/with-c.html>.
- Licences: the Kotlin runtime, Apache-2.0
  (<https://central.sonatype.com/artifact/org.jetbrains.kotlin/kotlin-stdlib>),
  AndroidX, Apache-2.0
  (<https://github.com/androidx/androidx/blob/androidx-main/LICENSE.txt>), and
  the GNU licence list, which finds Apache-2.0 incompatible with GPL
  version 2 (<https://www.gnu.org/licenses/license-list.en.html>); the Apache
  Software Foundation's note (<https://www.apache.org/licenses/GPL-compatibility.html>).

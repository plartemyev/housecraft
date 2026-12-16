# The web client: research of 2026-12-16

Status: record v1 (2026-12-16). Related decisions: D35 (the web client is
parked). This document keeps what was found when the owner asked, after the
device round (06 §3.4), whether phones could synchronise on one wireless
network without the hub, whether a public relay would help, whether the app
could be installed from a public page without any server of its own, and
whether a receipt could be read on the phone itself. The findings are why the
client moves to a native app (12). They are recorded so that they are not
derived a second time.

Everything marked *measured* was run on the baseline device (06 §3.4) on
2026-12-16. Facts taken from the web were read at the source, by this session
or by a research thread that reported the page it had read; where neither
managed to read the source, the text says so.

## 1. Summary

- A page in a browser cannot be found by another device and cannot wait for
  one: every connection between two pages needs an introduction carried by
  hand, and only while both pages are open (§2). No server on the path, or a
  manual step on every synchronisation.
- A public relay removes the manual step between two devices that are away
  from home, at the price of a server on the internet that sees addresses and
  volumes (§3).
- An installation without a hub is possible, but it is a manual-synchronisation
  mode (§4).
- The baseline device has no WebAssembly SIMD in its browser and computes at
  about a hundredth of a desktop core (§5); reading a receipt there takes
  minutes (§6).

## 2. Two devices on one network, hub unreachable

### 2.1 Two limits of the browser platform

1. **A page cannot be found or waited for.** It cannot listen on a port, send a
   broadcast, or offer a service on the network. A connection between two pages
   exists only after they have exchanged a session description, and that
   exchange is fresh for every connection; it cannot be done once at pairing.
   What is established once is trust (keys, the safety code); what is repeated
   is the handshake.
2. **Nothing runs while the page is closed.** Firefox has no background sync,
   so both pages have to be open at the same moment, whatever else provides
   the introduction.

The channel itself is sound once it is up: 5–8 ms round trip and 1 MiB in
0.4 s, measured (06 §3.4). The weak part is setting it up.

The least manual work with no rendezvous point is one description each way.
As designed in 06 §6.3 that is copy, paste and send through a messenger, about
six actions. With a code shown on each screen it is two taps and two scans;
that needs a code encoder and decoder of our own, because Firefox for Android
has no `BarcodeDetector`, and the decoder is unmeasured on the baseline device.

### 2.2 What the device round had measured, and what not

The recorded connection was phone to desktop Chromium across a network
address translation, both on one local network (06 §3.4). Chromium, the side
that could not be reached, made the offer, and its offer carried its address
hidden behind an mDNS name (`.local`). The phone's answer carried its local
address in the clear. The phone reported the other side as a peer-reflexive
candidate: it learnt the address from the packets that arrived. Phone to phone
was not measured.

### 2.3 Finding: Firefox for Android hides local addresses since version 149

Firefox for Android left local addresses in the clear in its release builds
until Firefox 148. From Firefox 149 on, every platform hides them behind mDNS
names by default (Bugzilla 1581947, fixed in the 149 branch). Mozilla's note on
the enabling change: support "may not be the case on all devices especially
older ones" (Bugzilla 2011711). This explains the recorded descriptions: the
baseline phone runs Gecko 143, below the change.

It splits the local-network case in three:

| Pair | What each side puts in its description | Expected |
| --- | --- | --- |
| Two baseline devices (Gecko 143) | Addresses in the clear | Connects |
| Baseline device and a current engine | One side in the clear | Connects: the current side sends first, the other answers, the same shape as the measured run (reading, not a measurement) |
| Two current engines | mDNS names on both sides | Depends on each resolving the other's name over the wireless network; unmeasured, and the case Mozilla flags |

### 2.4 What removes the manual step

Only an always-on rendezvous point, and every one of them is a server:

| Rendezvous point | Manual work per synchronisation | Requires |
| --- | --- | --- |
| None | A description carried by hand, each way | Both pages open |
| The hub | None | The hub reachable |
| A mailbox on the household's router | None | Router firmware under the household's control and an HTTPS name |
| A public relay or mailbox | None | Internet |

A row that holds for all of them: both pages open at the same time, unless the
mailbox also keeps the messages themselves.

### 2.5 Standing limits

- Client isolation between wireless clients sends the devices to a hotspot;
  that case is unmeasured.
- With the internet down and mobile data on, the operating system may route a
  phone over the cellular network, which would affect both a connection to a
  local device and reaching the hub by name. Nothing verified was found on
  this; it belongs in a drill (mobile data off at home in a blackout).

## 3. A public relay (STUN and TURN)

- **What it carries.** A TURN relay forwards DTLS-encrypted traffic and sees
  addresses and volumes, nothing else. Syncthing documents the same model for
  its relays: the relay "only retransmits the encrypted data much like a
  router".
- **TURN is the part that matters.** Two phones on mobile data sit behind the
  carrier's address translation, where a STUN server alone usually fails. The
  mechanism is standard; no verified statistic was found.
- **The flow.** One device makes an offer that includes its relay candidates
  (about 1–2 kB of text) and sends it by any messenger; the other answers with
  a second description; the channel goes through the relay; synchronisation
  runs the same messages as with the hub. Merging is order-independent, so a
  device that comes home later synchronises with the hub and everything meets.
- **Credentials without a call to the server.** The TURN REST scheme makes the
  username a timestamp and the password an HMAC of that username under a
  shared secret. A device that holds the secret as a synchronised setting can
  compute both offline, so it works in a blackout. A relay open to every
  household would hand out short-lived credentials anonymously, with quotas.
- **Volume.** About 1 MB of compressed events a week and a snapshot of about
  25 MB at one year (10 §4); the smallest server is enough. coturn (BSD) is
  packaged in Arch Linux's `extra` repository.
- **Not verified.** Whether each target browser accepts `turns:` (TURN over
  TLS). Chrome's Local Network Access permission did not gate WebRTC at the
  time of Chrome's post of June 2025 and was planned to; a permission prompt for
  local peers may appear in Chromium later.

## 4. An installation without a hub

Possible, and it is a manual-synchronisation mode. What it takes:

1. **Hosting.** The same static files; installing needs HTTPS, a manifest and a
   service worker, and the offline start is measured. The address is the
   identity of a household's browser storage, so it has to be fixed before the
  link is published and never changed.
2. **"No central server" is almost true.** The browser fetches the
   service-worker script again on every navigation by default, so the host
   sees addresses and launch times while a device is online, and never any
  household data. `updateViaCache: 'all'` with long cache headers makes the
   check roughly weekly. Updates should be signed.
3. **Trust without a hub.** The first device is the registrar. A device is
   already a synchronised record (02 §8.3); creating one becomes an event by an
   administrator's device; tokens do not exist; revocation is `revoked_at`.
4. **Gaps in the design of 06.** Blobs travel only over HTTP, so photos need a
   path between devices. "The hub keeps the full log" leaves nobody holding the
   archive, so a device has to be designated. The hub's other work is absent:
   receipt jobs, label rendering, exchange-rate refresh, external modules,
   sensors, nightly backups. A week of work then survives only if the devices
   meet at least weekly, and the interface has to say so.
5. **Introductions.** After the first pairing, a description can be signed with
   the sender's device key and checked against the device directory, which
   removes the safety-code comparison and lets a description travel through
   any channel. RxDB's WebRTC replication verifies peers the same way.
6. **Never two sources for one household.** A page served from a public
   address that also called a hub would trigger Chrome's Local Network Access
   prompt, and with one hostname for both the hub's bearer tokens would reach
   the public server. Adding a hub later is a bundle import and a token
   pairing.

## 5. Compute in the browser on the baseline device

Measured with a probe page served from the device: hand-assembled WebAssembly
modules running an int8 dot-product kernel (16 multiply-accumulates on each
pair of 16-byte vectors), in JavaScript, in scalar WebAssembly, and with
128-bit SIMD instructions where the engine has them.

| | Baseline device, Gecko 143 | Desktop, Chromium 159 (for scale) |
| --- | --- | --- |
| WebAssembly SIMD (128-bit) | **No**: a `v128` instruction does not validate | Yes |
| Threads (`SharedArrayBuffer` under COOP and COEP) | Yes | Yes |
| JavaScript, one core | 0.042 GMAC/s | 0.46 |
| Scalar WebAssembly, one core | 0.108 GMAC/s | 0.99 |
| SIMD WebAssembly, one core | — | 10.7 |
| Scalar WebAssembly, 4 and 8 workers | 0.215 and 0.228 GMAC/s | — |
| WebAssembly memory | Reserves a maximum of 4 GiB; commits 64 MiB in 60–100 ms | — |

The device has eight cores; all eight together give 2.1 times one core. Memory
is not the limit; arithmetic is.

## 6. Reading a receipt in the browser

- **The route.** A PaddleOCR mobile detector and recogniser in ONNX form run
  through ONNX Runtime Web; PaddleOCR ships a browser package on that runtime.
  Cyrillic needs the multilingual Russian recogniser or a Cyrillic fine-tune of
  a later model. About 6–9 MB of models and a 14 MB runtime, by one vendor's
  guide; models Apache-2.0, runtime MIT. Threads only under COOP and COEP.
- **Speed.** 0.59–0.61 s for a 22-line receipt, single-threaded WebAssembly
  with SIMD, on a laptop; about 0.22 s on WebGPU (one vendor's guide).
- **Quality.** On 361 English receipts the character error rate is 20.5 % for
  PaddleOCR against 33.5 % for Tesseract. Extracting fields by regular
  expressions peaked at 32.5 % F1 with not one receipt fully correct, and a
  model for the wrong language collapses to a 90–95 % error rate (a vendor's
  benchmark; read by the research thread). No benchmark of receipts in
  Cyrillic was found.
- **No language model with vision.** WebGPU is off by default in Firefox for
  Android; there are no measured figures for such a model in a phone browser.
- **Verdict on the baseline device.** No SIMD, about a hundredth of a desktop
  core per core and 2.1 times that with all cores: on the order of a minute for
  a short receipt, by estimate from the laptop figure, and several minutes for
  a long one. Whether the runtime runs at all on a 32-bit engine without SIMD
  was not tried.
- **Verdict on a current phone.** Very likely within seconds: ARM64 has SIMD
  and the cores are an order of magnitude faster. Not measured.

What holds for any client: the text is good enough only behind a confirmation
screen, and only if the structuring step is more than regular expressions (a
layout learned per shop and the confirmation screen). The draft needs a
producer, whether the hub's job or the device.

## 7. Sources

- Bugzilla 1581947, mDNS hostname obfuscation on Android, and Bugzilla 2011711,
  the preference enabled in Nightly:
  <https://bugzilla.mozilla.org/show_bug.cgi?id=1581947>,
  <https://bugzilla.mozilla.org/show_bug.cgi?id=2011711>.
- Chrome for Developers, "New permission prompt for Local Network Access"
  (June 2025): <https://developer.chrome.com/blog/local-network-access>.
- Chrome for Developers, "Fresher service workers, by default", and MDN,
  `ServiceWorkerRegistration.updateViaCache`:
  <https://developer.chrome.com/blog/fresher-sw>,
  <https://developer.mozilla.org/en-US/docs/Web/API/ServiceWorkerRegistration/updateViaCache>.
- J. Uberti, "A REST API For Access To TURN Services":
  <https://datatracker.ietf.org/doc/html/draft-uberti-behave-turn-rest-00>.
- Syncthing, "Relaying": <https://docs.syncthing.net/users/relaying.html>.
- RxDB, "WebRTC P2P Replication": <https://rxdb.info/replication-webrtc.html>.
- GitHub Docs, "Configuring a custom domain for your GitHub Pages site":
  <https://docs.github.com/en/pages/configuring-a-custom-domain-for-your-github-pages-site>.
- gpuweb, "Implementation Status" (WebGPU per browser and platform):
  <https://github.com/gpuweb/gpuweb/wiki/Implementation-Status>.
- `@paddleocr/paddleocr-js`, the browser package:
  <https://www.npmjs.com/package/@paddleocr/paddleocr-js>.
- Receipt benchmark, Tesseract against PaddleOCR (361 receipts):
  <https://www.imagetotable.ai/references/tesseract-vs-paddleocr-receipt-benchmark>.
- Emscripten, "Porting SIMD": <https://emscripten.org/docs/porting/simd.html>.

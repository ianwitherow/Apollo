# Upstream changes

This fork follows two upstreams. The `/update-from-upstream` Claude Code skill reads and updates
this file; it's also readable by hand.

| Source | Remote | How we take changes |
|---|---|---|
| [ClassicOldSong/Apollo](https://github.com/ClassicOldSong/Apollo) `master` | `upstream` | `git merge` into `overhaul`. Our rewritten web UI wins conflicts; anything functional upstream adds to its UI gets ported into ours. |
| [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) `master` | `sunshine` | Reviewed commit by commit. Windows and shared fixes, security fixes and worthwhile features are cherry-picked (`-x`) or ported by hand. Linux/macOS-only, web UI, CI, docs and dependency bumps are skipped. |

`master` on our fork mirrors `upstream/master` (fast-forward only). Our work lives on `overhaul`.

## Where we are

<!-- The skill moves these markers forward after each review. Commits after a marker are unreviewed. -->
- Apollo: merged through `adc5c5a0` (2026-05-21, the last upstream commit as of 2026-12-17).
- Sunshine: reviewed through `30662b32` (2026-12-17).
- Sunshine security advisories: reviewed through 2026-09-15 (`GHSA-fp6g-27w5-489j`).

## Log

Newest first. One section per review: what was taken (with our commit), what was skipped and why,
and anything waiting on a decision.

### 2026-12-17: Sunshine `1a96d135..30662b32`, advisories through 2026-09-15

Apollo upstream had nothing new. Sunshine had 1,076 commits since Apollo's last merge; 364 touch
`src`, `tools`, `cmake`, `third-party` or Windows packaging, and those were reviewed one by one.

**Security advisories**

| Advisory | Fix | Ours |
|---|---|---|
| GHSA-26q2-58j6-qmvv, GHSA-6w33-pjh7-p77c (input packet validation) | `1583e7c4` | `eeb093ed`, ported |
| GHSA-c428-87f8-rrv5 (short ENet control packet) | `82bccdf6` | `360ff9d6`, ported; also bounds the encrypted and input-data control handlers, which Sunshine still trusts |
| GHSA-36ff-frg7-492f (PIN applied to the wrong session) | `ccf97e38` + `c33f3b46`, `ffd12121` | `bbec7566`, ported onto Apollo's pairing; also fixes use-after-free in Apollo's `pin()` and `clientpairingsecret`; new web UI pairing box and `apollo pair` |
| GHSA-6jvv-jqr7-m6m3 (derived client certificate) | `4d768847` | `f4026a50`, ported (exact-certificate check); the canonical PEM and client-auth mutex parts were not needed |
| GHSA-ph75-mgxh-mv57 | `888a6bb0` | already in Apollo (`adc5c5a0`) |
| GHSA-fp6g-27w5-489j (Linux capabilities) | `c553565b` | not applicable (Linux); its shared `thread_safe.h` change is used only by Linux capture |

`scripts/pairing-test/pairtest.mjs` exercises the pairing and certificate fixes against the test
instance.

**Taken** (cherry-picked with `-x`, or ported by hand where marked)

| Sunshine | What | Ours |
|---|---|---|
| `d3af56d6` | Windows: memory leak enumerating adapters | `fbe7adab` |
| `852dee0a` | Launch failures from exceptions in `child.wait` / `split_unix` | `262082b9` |
| `5bacfd59` | NVENC: bitstream restrictions in H.264/HEVC SPS (lower decode latency) | `681b7d86` |
| `fd2bfaac` | Windows: cursor disappearing after a KVM switch | `7ba03c73` |
| `e22c5c9e` | Logging stops for good after one backend error | `b25fc43e` |
| `0db9f73e` | NVENC: H.264 intra refresh; recovery-point SEI | `a5f2bc68` |
| `07317293` + `fbf12d01` | Right-Alt mapped to Win no longer also sends Alt; the new field's default (without it every later input default shifted) | `dbf5553a`, `f4a9fc79` (port) |
| `7ecd0286` | Use-after-free during video reinit | `81e7e102` |
| `86a25385` | Null deref tearing down an FFmpeg encode session | `5d552f76` |
| `e40d355f` | Video freezing after capture re-init | `3b29c751` |
| `2c8825ad` | Boolean config values were never lower-cased ("True" read as false) | `7bcd3611` |
| `dca3e8ba` | ExternalIP in serverinfo when `external_ip` is set | `7a62ea9f` (port) |
| `3cf736e5` | X2 mouse button; in our tree it was ignored outright | `c1193369` (port) |
| `8952d44b` | 7.1 surround channel mapping | `c4b23184` (port) |
| `10383ad0` | Cover downloads saved HTTP error pages as images | `818cc738` (port) |
| `9ddaadcd` | curl host check given the URL length as flags | `e43e71c9` (port) |
| `2a770e78` | `creds` carried on after printing help | `e5a9c187` (port) |
| `aa21069b` | Control peer used ENet's 5 s timeout, not `ping_timeout` | `1a4beb67` (port) |
| `c1012508` | Audio and video receives shared one sender endpoint | `68105fc3` (port) |
| `f86c4c9c`, `127b4948` | `from_hex` overflow and odd-digit over-read | `eb2a4539`, `30ac0d27` (port) |
| `c59469b7` | Fall back to SDR when the encoder can't do HDR | `8e7451ad` (port; uses DYNAMIC_RANGE for 4:4:4 too) |
| `6dc8051f` | FFmpeg encoder options leaked after `avcodec_open2` | `b54b104a` (port; AV1 tile mapping left out) |
| `bc188c2c` | UPnP rejected "not connected" IGDs with MiniUPnPc 2.2.8+ | `318daa2a` (port, without the enum) |
| `c8ea783c` | Opening the web UI with a Store-app default browser | `ad7d5e01`, `5b1a3f1f` (our UTF-8 helpers) |
| `b7a0b686` | ENet bind on `::` without an IPv6 address; null host crash | `013401c9` (port) |
| `c7e585c6` | Desktop access after a prep command is denied before sign-in | `f651e66e` (port) |
| `13ca613c` | Proper 404/500 for missing or unreadable cover art | `f59276fb` (port; Apollo's permission check kept) |
| `0daeb0e3` | Re-pairing the same certificate left a stale duplicate | `d8cbef7d` (port, see below) |
| `48f63b4a` | Software capture of rotated displays; `delete` vs `delete[]` | `aa31a8eb` (port) |
| `f111d6a4` | Capture the assigned sink, not whatever is the default device | `3e3e785a` (port, see below) |
| `9f7daa5e` | Per-side Shift/Ctrl/Alt tracking; remapped modifiers released on disconnect | `861d3fe1` (port) |

Where the port differs on purpose:
- `0daeb0e3`: Apollo keeps permissions, display mode and commands per device, so re-pairing the
  same certificate renames the existing record (same UUID and settings) instead of replacing it.
  `pairtest.mjs` checks this.
- `f111d6a4`: if the requested sink can't be resolved, capture falls back to the default device
  with a warning, instead of failing the stream with no audio.

**Not taken yet** (fixes that need a dependency update)
- `e9b24114` (keep the saved display layout when an undocked display returns): needs
  libdisplaydevice moved forward 127 commits (160 files).
- `f1f9e755` + `676d331b` (tray waits for events instead of polling every 50 ms): needs the tray
  library update, whose Windows text-encoding change clashes with Apollo's `utf8ToAcp` workaround,
  and Apollo reworked the tray thread.

**Features taken after asking Dave** (same day)
- `6ed0c7a8` + `8836db5d` + `7228c255`: exact fractional frame rates (59.94, 23.976) when Moonlight
  asks. Whole rates such as 6000 are ignored, so capture can still match a 59.94 Hz host display;
  `framerateX100` is the last field of `video::config_t`; `encodingFramerate` follows it.
- `7df8c62e`: keep 5 rotated logs. The rotation is in `src/log_rotation.h`, shared with the service.

**Waiting for Dave** (features and behaviour changes)
- `3a69acef`: `packetsize` option to cap video packet size (VPN / low-MTU links).
- `0ddc73d4`: option to turn off DSCP/QoS tagging.
- `82b22c71`: `fec_percentage = 0` turns error correction off; maximum drops to 100.
- `43b74505`: `max_stream_resolution` cap on encode resolution.
- `fd45d2dd`: `external_audio`: capture one fixed device without switching Windows defaults.
- `31da0d8d`: `fp16_sdr_gamma_encoded` for washed-out SDR captured as FP16.
- `820700cb`: pick up hand edits to apps.json without a restart (Apollo's refresh ends the running app, so it needs care).
- `a84735d1`: don't open the web UI when started from the Start-menu shortcut.
- `fbcf2116`: continuous (silent) audio for clients that ask for it (webOS app).
- `9874dfa5`: Undo/Cut/Copy/Paste keys from client keyboards.
- `0aa7e3fd` + `3d849168`: `bind_address` to listen on one interface.
- `f04f6a2b` + `24b66fed` + `31b85802`: CSRF tokens on the web UI API.
- `e836354e`: file/folder browse dialog in the app editor.
- `7e286b90`: ViGEmBus driver version and one-click install in the web UI.
- `687e12d0` (+ `6aece1b8`, `d3c5e2c8`, `05b49f0d`, `c75d5d76`, `f7e550d4`, `db1e08d5`, `2435fb42`):
  libvirtualhid instead of ViGEm (Xbox Series, DualSense, Switch Pro pads with motion, touchpad and
  LEDs); a large rewrite plus a separate driver.
- `a5af7907`: NVENC split-frame encoding (GPUs with 2+ encoders; needs SDK 13 and driver 570+).
- `fb3d85cf`: build NVENC against SDK 11/12/13 and pick at runtime.
- `674b084a`: serve the web UI under a path prefix for reverse proxies.
- `f0ad7cde`: AMD-only `amd_max_au_size`.
- `5f7d08e8`: MPEG-2 / H.263+ encoding for custom clients.

**Skipped**
- 199 by rule without opening them: 113 dependency bumps, 44 Linux, 21 macOS, 2 Homebrew and one
  each Arch, FreeBSD, Flatpak, Vulkan and VAAPI, 3 docs, 2 style, 2 tests, 1 CI, and the 6 security
  merges handled above.
- 103 after review. Windows or shared ones worth naming:
  - Already in our tree or done differently: `adb443f0` (WGC 60 fps cap), `8294ab23`, `d6bc76e3`,
    `76b3a859`, `ffd12121` and `c33f3b46` (in the pairing port), `1582fffb` (10-bit probe),
    `9051ae84` (our AV1/HEVC probe branches are correct), `3494b23e`, `10177802` (tray bugs not in
    Apollo's tray), `f53f0f90` (Apollo sets `APOLLO_CLIENT_NAME`).
  - Not needed: `1ff40762` and `2c59b2e6` (we already build against OpenSSL 4.1.1), `c8325cbd`
    (AMD H.264 profile; AMD-only and mostly already in), `36722546`, `4ad69aaa`, `71323d38`,
    `4126fbef` (build fixes we don't need or already made).
  - For code Apollo doesn't have: `9124e77f`, `3a196379`, `d0333469` (Sunshine's bind address and
    per-client enable switch), `72faa710` and `aa92000d` (Sunshine's pairing flow), `cf644a90` (its
    web UI's app save), `293c1ed3` and `5f8dab09` (regressions from refactors we didn't take),
    `2cd7ba35`, the libvirtualhid follow-ups (`7fa08df4`, `2efa60fb`, `65371350`, `acde255e`).
  - The rest: Sonar and other refactors with no behaviour change, Sunshine's web UI, installers
    and packaging (NSIS/WiX/ARM64), and Linux/macOS-only effects in shared files.

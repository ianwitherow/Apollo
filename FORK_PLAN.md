# Apollo fork: plan

Fork of [ClassicOldSong/Apollo](https://github.com/ClassicOldSong/Apollo) (GPL-3.0, itself a fork of
LizardByte/Sunshine). Work happens on the `overhaul` branch. `upstream` tracks the original.

Goal: a streaming host that just works for a handful of home devices (Apple TV, iPhone, Steam Deck,
handhelds) without a password, the web UI, or hand-edited state files for everyday jobs.

## 0. Build environment

- MSYS2 UCRT64 toolchain (Sunshine's documented Windows build), installed to `D:\msys64`.
- Web UI: Vue 3 + Vite. Needs Node 22 (`nvm use 22.17.1`), not the default 12.
- Build out of tree to `D:\Source\Apollo\build`. Keep the installed `C:\Program Files\Apollo` as the
  fallback until the fork has been used for real.

## 1. Fixes for problems hit in real use

| # | Problem | Where | Fix |
|---|---------|-------|-----|
| 1 | Only the first paired device gets full permissions. Later ones get list+view (`PERM::_default`) and launches fail with a bare "Permission denied". | `src/nvhttp.cpp` (pairing), `src/crypto.h` | Configurable default permissions for new devices (`new_client_perm`, default = launch + all inputs). The launch refusal names the missing permission in the log and the reply. |
| 2 | "Enforce Virtual Display Primary" is broken on Win11 24H2+. The legacy `ChangeDisplaySettingsEx(CDS_SET_PRIMARY)` is refused for the SudoVDA display. | virtual display code in `src/platform/windows` | Use the CCD API: `QueryDisplayConfig`, shift the source-mode positions so the virtual display is at (0,0), then `SetDisplayConfig`. Proven in a PowerShell prep command. Restore the old primary when the stream ends. |
| 3 | The HTTPS port (47984) handler can stop serving. Connections pile up in CloseWait, and every paired client times out until a restart. Seen with a high-latency Wi-Fi client. | `src/nvhttp.cpp` server setup, Simple-Web-Server | Handshake/read timeouts on the HTTPS server, a log line when a handshake stalls, and a watchdog. |
| 4 | Running as a SYSTEM service, apps launch into the console session. After an RDP disconnect the console is empty, and launches fail with "Permission denied". | `src/platform/windows/misc.cpp` (process launch) | If the console session has no user, launch into the user's active or disconnected session, or reconnect it to the console first (`WTSConnectSession`). Log which happened. |
| 5 | Clients get the game's own fallback resolution unless the app is told the stream size. | `src/process.cpp` | Already passes `SUNSHINE_CLIENT_WIDTH/HEIGHT`. Document it in the app editor, and add `{width}`/`{height}`/`{fps}` placeholders in app commands. |

## 2. Optional passwords and a CLI

- **Web UI auth modes** (`web_ui_auth`): `password` (today's behaviour), `lan` (no login from the
  local network, password from elsewhere), `off`. The first-run welcome page offers a "no password"
  choice instead of forcing one. `origin_web_ui_allowed` still applies.
- **Local API token** for tools: a random token written to `config\api_token` (readable by
  Administrators and SYSTEM only), accepted as `Authorization: Bearer …` from localhost. The CLI never
  needs the web password.
- **`apollo` CLI** (C++, built alongside the host, using the same JSON and HTTP libraries). It talks to
  the running host's API, falling back to editing state when the host is stopped:
  - `apollo status`: host, sessions, clients connected, the virtual display, the console session
  - `apollo pair <PIN> [--name N]` and `apollo otp`
  - `apollo clients [ls | perm <name> <full|launch|view|...> | rename | unpair | disconnect]`
  - `apollo apps [ls | add | edit | rm | launch | close | cover <file>]`
  - `apollo config [get | set <key> <value>]`
  - `apollo logs [-f] [--grep re]`
  - `apollo restart`, `apollo doctor` (ports, the WSL port block, the session, SudoVDA, ViGEm, firewall)

## 3. Web UI overhaul

Today it's several separate pages (`index`, `apps`, `config`, `pin`, `password`, `troubleshooting`, …)
with a long settings form. Proposal, to agree before building:
- One-page app with a sidebar: **Overview** (status, live sessions, quick actions), **Devices** (pair
  inline, permission presets instead of a bitmask grid, last seen), **Apps** (cards with art, drag
  order, art search), **Settings** (grouped, searchable, only what differs from the defaults
  highlighted), **Logs** (live tail, filter).
- Pairing as a first-class flow: "Pair a device" shows the PIN box, and new devices get a permission
  preset picker.
- Plain-language errors for the failure modes above.

## Status

- [x] Fork + clone, `overhaul` branch
- [x] Build environment: MSYS2 UCRT64 in `D:\msys64` (GCC 16, CMake 4.5, OpenSSL 4), Node 22 from
  nvm. `scripts/build-fork.sh`. Needed three fixes to build on current packages: Boost.Locale vs
  CMake 4.5, OpenSSL 4 const/opaque types, and an upstream commit reading a nonexistent
  `config_t::profile`.
- [x] 1.1 `new_client_perm` = full (default since 2026-12-17; was play) | play | view; refusals logged with the fix
- [x] 1.1b Pairing requests on Telegram (`src/telegram.cpp`, Devices page): reply with the PIN to pair. One bot per PC; its token is in `telegram.json` next to the config, never in the repo, the config or the web API. CLI: `apollo telegram` (the token comes from a hidden prompt or a pipe, never an argument). Tests: `scripts/pairing-test/telegramtest.mjs` and `telegramclitest.mjs`
- [x] 1.2 CCD primary display; `virtual_display_primary` (default on) makes it primary for the
  stream and restores the old primary before the virtual display goes. *Needs a real stream to test.*
- [x] 1.3 Watchdog on the pairing/launch servers: if a server's thread stops running queued work for
  2 minutes, log which request it was stuck in and restart Apollo. (Not multi-threading the servers:
  the handlers share state and were written for one thread.) Tested: no false trigger over
  2.5 minutes; it did fire (and restarted) when a server really wasn't running its thread.
- [x] 1.4 The service moves a session that Remote Desktop left behind back to the console when
  nobody is signed in there (`rdp_reattach_console`, default on). "Switch user" sessions are left
  alone. *Needs the fork's service installed to test.*
- [x] 1.5 `$(APOLLO_CLIENT_WIDTH)` and the other per-stream variables now work in app commands:
  they were expanded when the app list loaded, before any stream existed. Tested.
- [x] Also: a custom `file_apps` path gets seeded with the default list.
- [x] 2 `web_ui_auth` = lan (default: no login and no welcome page from this PC or the LAN) |
  password (always ask). No `off`: the internet always needs the password;
  "Don't use a password" on the welcome page; `/api/auth-mode`; `api_token` (SYSTEM, Admins,
  interactive users) accepted from this PC only.
- [x] 2 `apollo` CLI: status, pair, otp, clients (set/allow/deny/rename/disconnect/unpair), apps
  (launch/close), config, auth, logs -f, restart, doctor, service. Not yet: `apps add/edit/rm/cover`.
- [ ] Install the fork in place of the stock Apollo (then remove the PowerShell primary-display
  prep command and the reconnect scheduled task, which the fork replaces)
- [x] 3 Web UI overhaul, from the approved mockup: one sidebar shell on every page, dark teal look,
  fonts bundled (works offline). Still separate pages (the server serves them by path), sharing
  `shell/` (layout, API helper, toasts and confirm dialogs, permission presets).
  - **Overview**: what's streaming to whom (resolution, fps, codec), disconnect / quit, inline PIN
    pairing, Health (pairing servers answering, who's at the console / stuck in Remote Desktop,
    virtual display driver, devices that can't play), Recently (in-memory events).
  - **Devices**: Full / Play / View / Custom per device, saved on click; Custom opens the switches
    plus per-device display and connect/disconnect commands; passphrase (OTP) pairing tucked away.
  - **Apps**: cover grid, drag (or ◀ ▶) to reorder, side editor with variable chips, online art
    search, per-app "make primary" (Yes / No / global), unsaved-changes guard, everything else under
    More options.
  - **Settings**: the existing option tabs, restyled, with a sticky Save / Save and restart.
  - **Logs**: levels coloured, Warnings / Errors filters, find with highlight, follow, copy,
    download; the fix-it actions below.
  - **Password and sign-in**: choose lan / password, set or change the password.
  - Server side: `/api/status`, `/api/apps/image`, `src/events.h`, per-app
    `virtual-display-primary`, session details from `stream::session::describe`.
  - Dropped: upstream's update check (it pointed at upstream releases), the theme toggle (dark
    only), and "remember me" on the login page (it kept the password in localStorage in plain text).
  - New pages are English only; the Settings tabs keep their translations.
  - Tested on the test instance at 1440 px and 390 px with headless Edge, plus fake devices and a
    fake stream through intercepted API calls. Not yet seen during a real stream.

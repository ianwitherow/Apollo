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
- [ ] Build environment (waiting on the go-ahead to install MSYS2)
- [ ] Section 1 fixes
- [ ] Section 2 auth + CLI
- [ ] Section 3 UI (design first)

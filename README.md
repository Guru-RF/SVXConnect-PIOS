# SVXConnect-PIOS

A **GTK3 desktop client + panel widget** for **SvxLink reflectors** (protocol v3
— mTLS, AES-GCM, Opus), built for **Raspberry Pi OS (Wayland / labwc /
wf-panel-pi)**. It is the graphical sibling of
[SVXConnect-CLI](https://github.com/Guru-RF/SVXConnect-CLI): the same reflector
engine, the same configuration and the same certificate, in a small window plus
a status/PTT widget that lives in the Pi panel — the way the macOS app lives in
the menu bar.

```
┌ SVXConnect ─────────────────────────────────────────────────────────┐
│ ● connected  reflector.be.svx.link:5300  id 8886  nodes 68  cert ok  │
│ Talkgroups         │  Active                                         │
│  ▸ 8   ++   ● 12s  │   8   ON4XYZ   12s                              │
│    1745 +   2m     │  Recent                                         │
│  Audio             │   8   ON4ZZZ   0:42  1m ago                     │
│  MIC ▁▃▅  SPK ▁▂    │                                                 │
│  VOL ────●──  80%   │                                                 │
│ [ TRANSMIT (hold / Space) ]        [Lock]  [Reconnect]               │
└─────────────────────────────────────────────────────────────────────┘
                                             panel:  … 15:31  ● TG 8
```

> **Raspberry Pi only, by design.** It targets the Pi's default Wayland desktop
> (labwc + `wf-panel-pi`). It is not built for other Linux compositors.

## How it fits together

- **The CLI is mandatory.** SVXConnect-PIOS **links the CLI's core** (reflector
  client, audio, crypto, talkgroup manager, control FIFO) and **reuses the CLI's
  configuration and PKI verbatim** — one identity, one enrolment. Install and
  enrol with the CLI first; the GUI refuses to start otherwise.
- **The CLI and the GUI cannot run at the same time.** Only one client may hold
  the reflector connection (same certificate, same node id), so both take a
  shared lock (`~/.local/state/svxconnect/svxconnect.lock`). Start one while the
  other is up and it refuses, naming who is in the way.
- **The panel widget is a companion, not a client.** It never connects itself.
  It *reads* the running client's status snapshot
  (`~/.local/state/svxconnect/status`) to show connection / talkgroup / PTT, and
  *controls* it by writing the existing control-FIFO vocabulary
  (`~/.local/state/svxconnect/ctl`). Click it with nothing running and it
  launches the window. This is the same split the macOS app uses.

## Requirements

- Raspberry Pi OS (Bookworm/Trixie) with the **Wayland** session — labwc +
  `wf-panel-pi`.
- **[SVXConnect-CLI](https://github.com/Guru-RF/SVXConnect-CLI) installed and
  enrolled** (`svxconnect --enroll`). The GUI shares its
  `~/.config/svxconnect/svxconnect.conf` and `~/.config/svxconnect/pki/`.
- Build: `sudo apt install build-essential pkg-config libgtk-3-dev libssl-dev libopus-dev`
- Panel widget (optional): `sudo apt install wf-panel-pi-dev libgtkmm-3.0-dev libglibmm-2.4-dev libglm-dev`

## Build & install

The GUI compiles the CLI core from `third_party/svxconnect-cli` (a git
submodule). During development you can point at a sibling checkout instead.

```sh
git clone https://github.com/Guru-RF/SVXConnect-PIOS
cd SVXConnect-PIOS
git submodule update --init          # brings in the CLI core

make                                 # -> build/svxconnect-gui
sudo make install                    # svxconnect-gui + the .desktop entry

# during development, against a sibling CLI working tree:
#   make CLI_DIR=../SVXConnect-CLI
```

> The CLI core must include the shared **run lock** and **status export**
> (`common/lock.*`, `common/status.*`). These ship in SVXConnect-CLI.

### The panel widget

```sh
make panel                           # -> panel/libsvxconnect.so
sudo make install-panel              # into /usr/lib/<triplet>/wf-panel-pi/
```

Then enable it: add `svxconnect` to `widgets_left` or `widgets_right` in
`~/.config/wf-panel-pi/wf-panel-pi.ini` and restart the panel
(`pkill wf-panel-pi` — the session respawns it). For example:

```ini
[panel]
widgets_right=tray power ejecter updater spacing2 connect spacing2 bluetooth spacing2 netman spacing2 volumepulse spacing2 clock spacing2 batt spacing2 squeek spacing2 svxconnect
```

## Using it

**Window**

| Control | Action |
|---|---|
| Click a talkgroup | switch to it |
| **PTT button — press & hold (mouse)** | transmit; release to stop (true hold-to-talk) |
| **Space** | transmit toggle · **Esc** stops |
| Lock | stop automatic talkgroup switching |
| VOL slider | output volume · Reconnect re-dials |

Push-to-talk is a genuine hold on the mouse button — the thing a terminal could
not offer. The spacebar stays a safe toggle (key auto-repeat under Wayland makes
keyboard hold unreliable); for a foot switch or GPIO pin, use the control FIFO
as with the CLI (`echo "ptt on" > ~/.local/state/svxconnect/ctl`), optionally
bound to a labwc keybinding.

**Panel widget** — a dot + `TG n` that is green when connected, red while
transmitting, amber while (re)connecting, grey when nothing is running. Click it:

- nothing running → launches the SVXConnect window;
- a client running → a menu: transmit (toggle), next / previous talkgroup, lock
  (toggle), quit.

## Configuration

There is none of its own: it reads the CLI's
`~/.config/svxconnect/svxconnect.conf` (see the CLI's `example.conf`). Two keys
matter here and default sensibly:

```ini
lock_file   = ~/.local/state/svxconnect/svxconnect.lock   # the shared run lock
status_file = ~/.local/state/svxconnect/status            # what the panel reads
```

## Architecture

```
                shared lock  ┌──────────────────────────┐
   svxconnect  (TUI) ────────┤ exactly one owner at a    │
   svxconnect --headless ────┤ time holds the reflector  │──▶ reflector (mTLS/UDP)
   svxconnect-gui  (this) ───┤ connection + writes status│
                            └──────────┬───────────────┘
                                        │ status file        ctl FIFO
                                        ▼                        ▲
                              wf-panel-pi widget  ───────────────┘
                              (libsvxconnect.so: monitor + control)
```

`src/gui/appsource.c` folds the CLI core's `poll()` model
(`app_poll_fds` / `app_next_timeout_ms` / `app_service`) into the GLib main loop
as a `GSource`; `src/gui/window.c` renders the same state the ncurses UI does.
Nothing about the protocol, config format or PKI layout is duplicated.

## Licence

MIT — see [LICENSE](LICENSE). Copyright (c) 2026 Joeri Van Dooren, ON6URE.

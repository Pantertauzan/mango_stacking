# mango_stacking

> **Disclaimer:** This is an unofficial fan fork of [MangoWM](https://github.com/mangowm/mango), **built with AI**. It is not affiliated with, endorsed by, or maintained by the upstream MangoWM project.

## What This Fork Changes

Built on top of upstream MangoWM (`wlroots 0.20` + `scenefx`, XWayland enabled), tailored for **Linux / Arch-based distros**:

- **`stacking` layout & mouse edge snapping** — floating/cascaded windows by default, persistent per-app window position/size memory across close/reopen and restarts, and Windows 11-style left/right/top edge snap preview with drag-away size restore.
- **Windows 11 arrow-key snapping (`snap_window`)** — snap floating/stacking windows to halves, quarters, maximize, restore, or across monitors (no hidden minimize on `Down`); automatically falls back to `exchange_client` (swap) when tiled.
- **Server-side titlebars (SSD)** — Cairo/Pango header bars with Minimize, Maximize/Restore, and Close buttons, active/inactive colors, hover states, Motif hint respect + XWayland Y-offset alignment, and optional auto-hide when tiled.
- **Dual middle-click scrolling** — Windows-style wheel autoscroll (`wheel`) with Cairo anchor indicator and refresh-rate independent timer, alongside MangoWM's native `hold` mode.
- **Quickshell live JSON IPC** — NDJSON event & command socket at `$XDG_RUNTIME_DIR/mango-qs.sock` (`MANGO_QS_SOCKET`), plus `wlr-layer-shell`, `wlr-foreign-toplevel-management`, `ext-session-lock`, and screencopy protocols.
- **Dedicated config directory** — reads `$XDG_CONFIG_HOME/mango_conf/config.conf` (default `~/.config/mango_conf/config.conf`) with `source = ./cfg/name.conf` and `inotify` hot-reload, never reading or modifying `~/.config/mango/`.
- **Side-by-side install & Linux/Arch optimization** — installs as `mango_stacking` with `mango_stacking.desktop`, drops non-Linux (`kqueue`, `shm_open`, fallback input codes) and Guix packaging, and lets Meson release builds compile with `-O3`.

## Installation (Arch Linux)

### One-script install

```bash
curl -fsSL https://raw.githubusercontent.com/Pantertauzan/mango_stacking/main/install.sh | bash
```

Or from a local clone:

```bash
git clone https://github.com/Pantertauzan/mango_stacking.git
cd mango_stacking
./install.sh
```

`install.sh` installs the required Arch packages via `pacman`, compiles a release build (`build-release`, XWayland enabled, no ASan), installs `/usr/local/bin/mango_stacking`, links `/usr/share/wayland-sessions/mango_stacking.desktop` for display managers, and copies a starter config to `~/.config/mango_conf/config.conf` if you don't already have one.

> Note: `ninja install` also places `mmsg`, `mangonag`, `mango-portals.conf`, and `mango-session.target` under `/usr/local`, which does not overwrite `/usr` files from stock `mangowm` but will take precedence over `/usr/bin/{mmsg,mangonag}` if `/usr/local/bin` precedes `/usr/bin` in `PATH`.

### Updating

Pull the latest commits from GitHub, rebuild the release binary, install, and automatically restart the running session:

```bash
mango_stacking --update
# or: mango_stacking -u
# or: mango_stacking-update [--force] [--no-restart]
```

*(Note: restarting a Wayland compositor closes open Wayland client windows because wlroots cannot hot-swap underneath live clients. Override the source checkout path with `MANGO_STACKING_SRC=/path/to/repo` if needed.)*

### Nested Wayland test (without installing)

```bash
meson setup build-release -Dxwayland=enabled --buildtype=release --sysconfdir=/etc
ninja -C build-release
WLR_BACKENDS=wayland ./build-release/mango_stacking -c ./test-config.conf
```

## Configuration (All Added Features as Config Rules)

Default path: `~/.config/mango_conf/config.conf` (`$XDG_CONFIG_HOME/mango_conf/config.conf`). Native `source = ./cfg/name.conf`, `source_optional = ./cfg/name.conf`, `-c <path>`, and live `inotify` hot-reload are preserved.

```ini
# --- Dedicated Config Includes ---
# Relative paths resolve inside ~/.config/mango_conf/
# source = ./cfg/titlebars.conf
# source_optional = ./cfg/local.conf

# --- Stacking Layout & Mouse Edge Snapping ---
# Default layout for tags without a tag_rule override
default_layout=stacking
# Optional layout cycle list including stacking (switch_layout applies to all tags on all monitors)
circle_layout=grid,scroller,tile,stacking
# Drag floating/stacking window to left/right/top edge to snap (0 = off, 1 = on)
edge_snap_enable=1
# Distance in pixels from the monitor work-area edge to trigger snap preview
edge_snap_threshold=8
# Remember last floating/stacking window position & size per app_id across reopens/restarts (0 = off, 1 = on)
# Stored in $XDG_STATE_HOME/mango_stacking/window_positions.json
remember_window_position=1

# --- Windows 11 Arrow-Key Window Snapping ---
# In stacking/floating: snaps to halves, quarters, maximize, restore, minimize, or next monitor.
# In tiling layouts: falls back to exchange_client (swaps tiled windows).
bind=SUPER+SHIFT,Left,snap_window,left
bind=SUPER+SHIFT,Right,snap_window,right
bind=SUPER+SHIFT,Up,snap_window,up
bind=SUPER+SHIFT,Down,snap_window,down

# --- Server-Side Titlebars (SSD) ---
titlebar_enable=1
titlebar_height=32
# 1 = hide titlebar on tiled windows, 0 = keep visible on tiled windows too
titlebar_hide_when_tiled=1
titlebar_font=Sans 10
titlebar_bg_active=0x1e1e2eff
titlebar_bg_inactive=0x181825ff
titlebar_fg_active=0xcdd6f4ff
titlebar_fg_inactive=0x6c7086ff

# --- Dual Middle-Click Scrolling ---
# Options: off, hold (MangoWM native libinput on-button scroll), wheel (Windows autoscroll)
autoscroll_mode=wheel
# Scroll speed multiplier (0.1 - 20.0)
autoscroll_speed=1.5
# Deadzone radius in pixels around the anchor icon (0 - 200)
autoscroll_deadzone=12
# Hold duration in ms to distinguish quick middle-click paste from autoscroll (0 - 1000)
autoscroll_threshold_ms=180

# --- Minimize / Unminimize Slide Direction ---
# Direction windows slide out when minimized and slide in from when restored.
# Options: up (default), down, left, right, auto (closest monitor edge)
animation_direction_minimize=down
animation_direction_unminimize=down

# --- Quickshell Live JSON IPC ---
# Enable NDJSON socket at $XDG_RUNTIME_DIR/mango-qs.sock (exports MANGO_QS_SOCKET)
qs_ipc_enable=1
# exec_once=quickshell
```

### `snap_window` Arrow-Key Transitions

| Current State | `Left` | `Right` | `Up` | `Down` |
| --- | --- | --- | --- | --- |
| Normal / Floating | Left half | Right half | Maximize | Stay visible (no minimize) |
| Maximized | Left half | Right half | Maximize | Restore |
| Left half | Move to left monitor (right half) | Restore | Top-left quarter | Bottom-left quarter |
| Right half | Restore | Move to right monitor (left half) | Top-right quarter | Bottom-right quarter |
| Top-left quarter | Move to left monitor (right half) | Restore | Maximize | Left half |
| Top-right quarter | Restore | Move to right monitor (left half) | Maximize | Right half |
| Bottom-left quarter | Move to left monitor (right half) | Restore | Left half | Restore |
| Bottom-right quarter | Restore | Move to right monitor (left half) | Right half | Restore |

### Quickshell IPC Socket Commands (`$XDG_RUNTIME_DIR/mango-qs.sock`)

Send one JSON object per line:

- `{"cmd":"get_state"}` — snapshot of monitors, tags, layouts, windows, focus, and autoscroll state
- `{"cmd":"set_layout","layout":"stacking"}` — switch active layout
- `{"cmd":"focus_window","id":42}` — focus a window by id
- `{"cmd":"toggle_floating","id":42}` — toggle floating state for a window by id

Live events pushed on the same socket: `workspace`, `window_focus`, `autoscroll`.

## Credits & License

- Agent / Quickshell integration reference: [docs/agent-reference.md](docs/agent-reference.md)
- `mmsg` IPC reference: [docs/ipc.md](docs/ipc.md)

Based on [MangoWM](https://github.com/mangowm/mango). Licensed under GPL-3.0 — see [LICENSE](LICENSE).

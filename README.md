# mango_stacking

> **Disclaimer:** This is an unofficial fan fork of [MangoWM](https://github.com/mangowm/mango), **built with AI**. It is not affiliated with, endorsed by, or maintained by the upstream MangoWM project.

## What This Fork Changes

Built on top of upstream MangoWM (`wlroots 0.20` + `scenefx`, XWayland enabled), this fork adds:

- **`stacking` layout & edge snapping** — floating/cascaded windows by default, with Windows 11-style left/right/top edge snap preview and drag-away size restore.
- **Server-side titlebars** — Cairo/Pango header bars with Minimize, Maximize/Restore, and Close buttons, active/inactive styling, Motif hint respect + XWayland Y-offset alignment, and automatic hiding when tiled.
- **Dual middle-click scrolling** — Windows-style wheel autoscroll (`autoscroll_mode=wheel`) alongside MangoWM's native `hold` mode.
- **Quickshell live JSON IPC** — NDJSON event & command socket at `$XDG_RUNTIME_DIR/mango-qs.sock` (`MANGO_QS_SOCKET`), plus `wlr-layer-shell`, `wlr-foreign-toplevel-management`, `ext-session-lock`, and screencopy protocols.
- **Dedicated config directory** — reads `$XDG_CONFIG_HOME/mango_conf/config.conf` (default `~/.config/mango_conf/config.conf`) with `source = ./cfg/name.conf` and live hot-reload, never reading or modifying `~/.config/mango/`.
- **Side-by-side install** — installs as `mango_stacking` with `mango_stacking.desktop` so it can coexist alongside stock `mangowm`.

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

### Nested Wayland test (without installing)

```bash
meson setup build-release -Dxwayland=enabled --buildtype=release --sysconfdir=/etc
ninja -C build-release
WLR_BACKENDS=wayland ./build-release/mango_stacking -c ./test-config.conf
```

## Configuration

Default path: `~/.config/mango_conf/config.conf` (`$XDG_CONFIG_HOME/mango_conf/config.conf`). Native `source = ./cfg/name.conf` and automatic hot-reload are preserved.

Fork-specific options:

```ini
# source = ./cfg/titlebars.conf

# Quickshell IPC
# exec_once=quickshell
qs_ipc_enable=1

# Stacking & edge snapping
default_layout=stacking
edge_snap_enable=1
edge_snap_threshold=8

# Server-side titlebars
titlebar_enable=1
titlebar_height=32
titlebar_hide_when_tiled=1
titlebar_font=Sans 10
titlebar_bg_active=0x1e1e2eff
titlebar_bg_inactive=0x181825ff
titlebar_fg_active=0xcdd6f4ff
titlebar_fg_inactive=0x6c7086ff

# Middle-click scrolling (off, hold, wheel)
autoscroll_mode=wheel
autoscroll_speed=1.5
autoscroll_deadzone=12
```

## Credits & License

Based on [MangoWM](https://github.com/mangowm/mango). Licensed under GPL-3.0 — see [LICENSE](LICENSE).

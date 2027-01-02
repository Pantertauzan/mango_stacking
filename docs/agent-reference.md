# mango_stacking — Agent & Quickshell Integration Reference

Technical reference for AI agents and UI authors (e.g. Quickshell QML) building bars, docks, taskbars, launchers, lockscreens, or automation against `mango_stacking`.

> `mango_stacking` is an unofficial, AI-built Arch Linux fork of [MangoWM](https://github.com/mangowm/mango) (`wlroots-0.20` + `scenefx-0.5`, XWayland enabled).

---

## 1. Environment & Paths

| Item | Value |
| --- | --- |
| Binary | `/usr/local/bin/mango_stacking` (side-by-side with stock `/usr/bin/mango`) |
| Updater | `/usr/local/bin/mango_stacking-update` (also `mango_stacking -u` / `--update [--force] [--no-restart]`; compares installed `-v` commit hash against git `HEAD` and auto-restarts) |
| CLI IPC tool | `mmsg` (`MANGO_INSTANCE_SIGNATURE`) |
| Wayland session | `/usr/share/wayland-sessions/mango_stacking.desktop` (`DesktopNames=mango;wlroots`) |
| `XDG_CURRENT_DESKTOP` | `mango` (preserves Arch `xdg-desktop-portal` via `mango-portals.conf`) |
| User config | `$XDG_CONFIG_HOME/mango_conf/config.conf` (fallback `~/.config/mango_conf/config.conf`; also `.toml`) |
| System fallback config | `/etc/mango_conf/config.conf` (or `.toml`) |
| Window position state | `$XDG_STATE_HOME/mango_stacking/window_positions.json` (fallback `~/.local/state/mango_stacking/window_positions.json`) |
| Never touched | `~/.config/mango/` |
| Quickshell live socket | `$MANGO_QS_SOCKET` (default `$XDG_RUNTIME_DIR/mango-qs.sock`; falls back to `mango-qs-<pid>.sock` if another compositor owns the default) |
| `mmsg` socket | `$MANGO_INSTANCE_SIGNATURE` (`$XDG_RUNTIME_DIR/mango-<pid>.sock`) |

---

## 2. Active Wayland Protocols (for Quickshell)

| Protocol | Version | Purpose |
| --- | --- | --- |
| `zwlr_layer_shell_v1` | v4 | Bars, docks, overlays, wallpapers, exclusive zones (`scenefx` blur/animations supported) |
| `zwlr_foreign_toplevel_management_v1` | v3 | Window list, activate/focus, minimize/restore, close |
| `ext_session_lock_manager_v1` | v1 | Lockscreen |
| `zwlr_screencopy_manager_v1` | v3 | Screenshots & window/output capture |
| `ext_image_copy_capture_manager_v1` | v1 | Live taskbar window thumbnails |
| `zxdg_decoration_manager_v1` | v1 | Server-side / client-side decoration negotiation |
| `ext_workspace_manager_v1` | v1 | Workspace/tag exposure |
| XWayland | enabled | Full X11 client support with Motif hints & titlebar Y-offset |

---

## 3. Live NDJSON IPC Socket (`$MANGO_QS_SOCKET`)

Connect over Unix stream socket (`AF_UNIX`, `SOCK_STREAM`). Every message (event, request, response) is a single UTF-8 JSON object terminated by `\n`. Enabled when `qs_ipc_enable=1` (default).

### Pushed Events (no polling needed)

- **`workspace`** (emitted when active tag, occupied tags, or layout changes on a monitor):
  ```json
  {"event":"workspace","monitor":"WL-1","active_tag":1,"occupied_tags":[1,2],"layout":"stacking"}
  ```
- **`window_focus`** (emitted on focus/state changes; `id`/`app_id`/`title` are `null` when nothing is focused):
  ```json
  {"event":"window_focus","id":1,"app_id":"Alacritty","title":"fish","floating":true,"maximized":false,"xwayland":false}
  ```
- **`autoscroll`** (emitted when wheel autoscroll toggles):
  ```json
  {"event":"autoscroll","active":true}
  ```

### Commands (send one line, receive one JSON response line)

| Command | Request JSON | Response JSON |
| --- | --- | --- |
| Initial snapshot | `{"cmd":"get_state"}` | `{"event":"state","monitors":[...],"layouts":[...],"windows":[...],"focused_window_id":1,"autoscroll":false}` |
| Set layout | `{"cmd":"set_layout","layout":"stacking"}` *(optional `"monitor":"DP-1"`)* | `{"ok":true,"cmd":"set_layout","layout":"stacking"}` |
| Focus window (unminimizes & switches tag if needed) | `{"cmd":"focus_window","id":42}` | `{"ok":true,"cmd":"focus_window","id":42}` |
| Toggle floating | `{"cmd":"toggle_floating","id":42}` *(id optional; defaults to focused)* | `{"ok":true,"cmd":"toggle_floating","id":42,"floating":true}` |

Errors return `{"ok":false,"error":"<message>"}`.

### `get_state` Field Details

- **`monitors[]`**: `name`, `active`, `x`, `y`, `width`, `height`, `scale`, `active_tag`, `occupied_tags[]`, `layout`, `tags[]` (`index`, `is_active`, `is_urgent`, `layout` short symbol, `client_count`).
- **`layouts[]`**: `tile`, `scroller`, `grid`, `monocle`, `deck`, `center_tile`, `right_tile`, `vertical_scroller`, `vertical_tile`, `vertical_grid`, `vertical_deck`, `dwindle`, `fair`, `vertical_fair`, `stacking`.
- **`windows[]`**: `id`, `app_id`, `title`, `monitor`, `tags[]`, `focused`, `floating`, `maximized`, `minimized`, `fullscreen`, `xwayland`, `x`, `y`, `width`, `height`.

---

## 4. `mmsg` IPC (Complementary CLI)

See [ipc.md](ipc.md) for the full `mmsg` reference (`get`, `watch`, `dispatch`). Key fork-specific dispatchers usable with `mmsg dispatch <name>[,arg] [client,<id>]` or `bind=` rules:

| Dispatcher | Behavior |
| --- | --- |
| `snap_window,<left\|right\|up\|down>` | Windows 11-style snapping for floating/stacking windows (halves, quarters, maximize, restore, cross-monitor transfer keeping focus and re-centering pre-snap geometry on the target monitor). Never minimizes on `down`. Falls back to `exchange_client` when tiled. |
| `switch_layout` | Cycles `circle_layout` (or all `layouts[]`) across **all tags on all enabled monitors**. |
| `restart` | Terminates cleanly and `execv`s `/usr/local/bin/mango_stacking` (closes Wayland clients). |
| `minimized` / `restore_minimized` | Sends window to/from minimized scratchpad (`tags=0`). |
| `togglefloating`, `togglemaximizescreen`, `togglefullscreen` | Standard window state toggles. |

---

## 5. Fork-Specific Config Options (`~/.config/mango_conf/config.conf`)

Native `source = ./cfg/name.conf`, `source_optional = ./cfg/name.conf`, `-c <path>`, and Linux `inotify` hot-reload apply to all options below.

```ini
# Quickshell IPC
qs_ipc_enable=1              # 0 | 1

# Stacking & edge snapping
default_layout=stacking      # any layout name from layouts[]
circle_layout=grid,scroller,tile,stacking
edge_snap_enable=1           # 0 | 1
edge_snap_threshold=8        # px (1..200)
remember_window_position=1   # 0 | 1 (per app_id, persisted in window_positions.json)

# Server-side titlebars (SSD)
titlebar_enable=1            # 0 | 1
titlebar_height=32           # px (16..128)
titlebar_hide_when_tiled=1   # 0 | 1
titlebar_font=Sans 10
titlebar_bg_active=0x1e1e2eff
titlebar_bg_inactive=0x181825ff
titlebar_fg_active=0xcdd6f4ff
titlebar_fg_inactive=0x6c7086ff

# Per-app CSD / hide WM titlebar (for Electron/Chrome/Discord apps with own titlebars)
# window_rule=allow_csd:1,app_id:^chromium$
# window_rule=allow_csd:1,app_id:^discord$

# Single-window visuals (work in both tiling and stacking layouts)
smart_gaps=1                 # 0 | 1 (removes outer gaps on a single maximized stacking window)
no_border_when_single=0      # 0 | 1 (hides border when only 1 normal window is visible)
no_radius_when_single=0      # 0 | 1 (disables corner radius when only 1 normal window is visible)

# Blur & transparency
# blur_optimized=1 blurs only the cached wallpaper behind translucent windows (faster, hides windows behind them).
# blur_optimized=0 runs real multi-pass blur so windows behind translucent apps (e.g. Chrome behind Alacritty) remain visible.
# Border colors (relevant default distinction!)
# focus_color default:            0xc66b25ff (orange — used when tiled or normal floating)
# maximized_screen_color default: 0x89aa61ff (green  — used when ismaximizescreen=1)

# Minimize / unminimize slide direction
animation_direction_minimize=up    # up | down | left | right | auto (closest edge)
animation_direction_unminimize=up  # up | down | left | right | auto (closest edge)

# Middle-click scrolling
autoscroll_mode=wheel        # off | hold | wheel
autoscroll_speed=1.5         # 0.1..20.0
autoscroll_deadzone=12       # px (0..200)
autoscroll_threshold_ms=180  # ms (0..1000)
```

---

## 6. Known Behaviors & Gotchas for Integrators

- **CSD vs SSD detection:** XWayland windows honor `_MOTIF_WM_HINTS` automatically. Wayland apps that draw their own titlebars (Electron, Chrome, Discord) currently need `window_rule=allow_csd:1,app_id:<regex>` because `handle_xdg_decoration_mode_request()` forces `SERVER_SIDE` whenever `allow_csd` is `0`.
- **Single window in `stacking` mode:** Opens floating at `2/3` of the work area (not auto-maximized) unless a remembered position exists in `window_positions.json`. Maximizing sets `ismaximizescreen=1`, switches border color to `maximized_screen_color` (green by default), respects `smart_gaps=1` (0 outer gaps when alone), and switches the titlebar maximize button to the two-square restore icon (`⧉`). Exiting fullscreen restores the exact pre-fullscreen floating geometry, snap zone, or maximized state.
- **Window position persistence:** Floating/stacking windows save `(x, y, width, height, monitor, maximized)` per `app_id` on close and compositor exit, clamping into the target monitor work area on restore and staggering `+32,+32` if another instance is already at that exact position. Explicit `window_rule` `monitor:` / `offset_x` / `offset_y` / `width` / `height` take precedence.
- **Blur behind translucent windows:** Set `blur_optimized=0` to see windows behind translucent apps (e.g. Chrome behind Alacritty); `blur_optimized=1` intentionally samples the cached wallpaper only.
- **Minimized windows & taskbars:** `set_minimized()` sets `tags=0` and `minimized=true` in `get_state` and slides the window out toward `animation_direction_minimize` (`up`|`down`|`left`|`right`|`auto`, default `up`). Calling `{"cmd":"focus_window","id":<id>}` over `mango-qs.sock`, `wlr-foreign-toplevel` `unset_minimized`/`activate`, `restore_minimized`, or `toggle_scratchpad` slides it back in from `animation_direction_unminimize` (default `up`). Hot-reloadable via `inotify` or `setoption`.
- **Hot-reload:** Editing any sourced file under `~/.config/mango_conf/` triggers `inotify` reload automatically; `titlebar_*`, `autoscroll_*`, `edge_snap_*`, and `qs_ipc_enable` reapply live.
- **CLI flags:** `-v` version, `-u`/`--update` pull+rebuild+install+restart, `-c <file>` custom config, `-p` validate config, `-d` debug log, `-s <cmd>` startup command, `-r <fd>` readiness notification.

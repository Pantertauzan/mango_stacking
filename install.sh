#!/usr/bin/env bash
set -euo pipefail

REPO_URL="https://github.com/Pantertauzan/mango_stacking.git"

if [ "${EUID:-$(id -u)}" -eq 0 ]; then
	echo "Run this script as your normal user (sudo will be prompted when needed)." >&2
	exit 1
fi

if ! command -v pacman >/dev/null 2>&1; then
	echo "This installer targets Arch Linux (pacman not found)." >&2
	exit 1
fi

echo "==> Installing Arch build and runtime dependencies..."
sudo pacman -S --needed --noconfirm \
	base-devel git meson ninja pkgconf wayland wayland-protocols \
	wlroots0.20 scenefx xorg-xwayland libxcb xcb-util-wm \
	cairo pango cjson libxkbcommon libinput pixman pcre2 libdrm

TMPDIR_CLONE=""
cleanup() {
	if [ -n "$TMPDIR_CLONE" ] && [ -d "$TMPDIR_CLONE" ]; then
		rm -rf "$TMPDIR_CLONE"
	fi
}
trap cleanup EXIT

if [ -f "meson.build" ] && grep -q "project('mango_stacking'" meson.build; then
	SRC_DIR="$PWD"
else
	TMPDIR_CLONE="$(mktemp -d)"
	echo "==> Cloning mango_stacking..."
	git clone --depth 1 "$REPO_URL" "$TMPDIR_CLONE/mango_stacking"
	SRC_DIR="$TMPDIR_CLONE/mango_stacking"
fi

BUILD_DIR="$SRC_DIR/build-release"

echo "==> Building mango_stacking (release, XWayland enabled)..."
if [ -f "$BUILD_DIR/build.ninja" ]; then
	meson setup --reconfigure "$BUILD_DIR" "$SRC_DIR" \
		-Dxwayland=enabled --buildtype=release --sysconfdir=/etc
else
	meson setup "$BUILD_DIR" "$SRC_DIR" \
		-Dxwayland=enabled --buildtype=release --sysconfdir=/etc
fi
ninja -C "$BUILD_DIR"

echo "==> Installing mango_stacking side-by-side..."
sudo ninja -C "$BUILD_DIR" install
sudo install -d /usr/share/wayland-sessions
sudo ln -sf /usr/local/share/wayland-sessions/mango_stacking.desktop \
	/usr/share/wayland-sessions/mango_stacking.desktop

CONFIG_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/mango_conf"
if [ ! -f "$CONFIG_DIR/config.conf" ] && [ ! -f "$CONFIG_DIR/config.toml" ]; then
	mkdir -p "$CONFIG_DIR"
	cp "$SRC_DIR/assets/config.conf" "$CONFIG_DIR/config.conf"
	echo "==> Created starter config at $CONFIG_DIR/config.conf"
else
	echo "==> Keeping existing config in $CONFIG_DIR"
fi

echo
echo "Done! Installed:"
echo "  Binary:  /usr/local/bin/mango_stacking"
echo "  Session: /usr/share/wayland-sessions/mango_stacking.desktop"
echo "  Config:  $CONFIG_DIR/config.conf"

#!/usr/bin/env bash
set -euo pipefail

REPO_URL="https://github.com/Pantertauzan/mango_stacking.git"
DEFAULT_FALLBACK_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/mango_stacking/repo"
FORCE=0
NO_RESTART=0

for arg in "$@"; do
	case "$arg" in
	--force | -f) FORCE=1 ;;
	--no-restart) NO_RESTART=1 ;;
	--help | -h)
		echo "Usage: mango_stacking-update [--force] [--no-restart]"
		exit 0
		;;
	*)
		echo "Unknown option: $arg" >&2
		exit 1
		;;
	esac
done

if [ "${EUID:-$(id -u)}" -eq 0 ]; then
	echo "Run this command as your normal user (sudo will be prompted when needed)." >&2
	exit 1
fi

SRC_DIR="${MANGO_STACKING_SRC:-}"
if [ -z "$SRC_DIR" ] || [ ! -d "$SRC_DIR/.git" ]; then
	if [ -f "meson.build" ] && [ -d ".git" ] && grep -q "project('mango_stacking'" meson.build; then
		SRC_DIR="$PWD"
	elif [ -d "$DEFAULT_FALLBACK_DIR/.git" ]; then
		SRC_DIR="$DEFAULT_FALLBACK_DIR"
	else
		mkdir -p "$(dirname "$DEFAULT_FALLBACK_DIR")"
		echo "==> Cloning mango_stacking into $DEFAULT_FALLBACK_DIR..."
		git clone --depth 1 "$REPO_URL" "$DEFAULT_FALLBACK_DIR"
		SRC_DIR="$DEFAULT_FALLBACK_DIR"
	fi
fi

echo "==> Checking updates in $SRC_DIR..."
if [ -n "$(git -C "$SRC_DIR" status --porcelain --untracked-files=no)" ]; then
	echo "Error: local uncommitted changes in $SRC_DIR. Commit or stash them before updating." >&2
	exit 1
fi

OLD_HEAD="$(git -C "$SRC_DIR" rev-parse HEAD)"
git -C "$SRC_DIR" pull --ff-only origin main
NEW_HEAD="$(git -C "$SRC_DIR" rev-parse HEAD)"
NEW_SHORT="$(git -C "$SRC_DIR" rev-parse --short HEAD)"

INSTALLED_HASH=""
if command -v mango_stacking >/dev/null 2>&1; then
	INSTALLED_HASH="$(mango_stacking -v 2>/dev/null | sed -n 's/.*(\([^)]*\)).*/\1/p' || true)"
fi

if [ "$OLD_HEAD" = "$NEW_HEAD" ] && [ "$INSTALLED_HASH" = "$NEW_SHORT" ] && [ "$FORCE" -eq 0 ]; then
	echo "==> Already up to date ($NEW_SHORT)."
	exit 0
fi

BUILD_DIR="$SRC_DIR/build-release"
echo "==> Building mango_stacking (release)..."
if [ -f "$BUILD_DIR/build.ninja" ]; then
	meson setup --reconfigure "$BUILD_DIR" "$SRC_DIR" \
		-Dxwayland=enabled --buildtype=release --sysconfdir=/etc
else
	meson setup "$BUILD_DIR" "$SRC_DIR" \
		-Dxwayland=enabled --buildtype=release --sysconfdir=/etc
fi
ninja -C "$BUILD_DIR"

echo "==> Installing updated binary..."
sudo ninja -C "$BUILD_DIR" install
sudo install -d /usr/share/wayland-sessions
sudo ln -sf /usr/local/share/wayland-sessions/mango_stacking.desktop \
	/usr/share/wayland-sessions/mango_stacking.desktop

echo "==> Updated ${INSTALLED_HASH:-unknown} -> $NEW_SHORT"

if [ "$NO_RESTART" -eq 0 ] && [ -n "${MANGO_INSTANCE_SIGNATURE:-}" ] && command -v mmsg >/dev/null 2>&1; then
	echo "==> Restarting running mango_stacking session..."
	mmsg dispatch restart
else
	echo "==> Log out and back in to start the updated session."
fi

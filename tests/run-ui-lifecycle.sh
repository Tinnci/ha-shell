#!/bin/sh
set -eu
BIN="$1"
PHOC_INI="$2"

if [ -n "${WAYLAND_DISPLAY:-}" ]; then
  exec env G_DEBUG=fatal-criticals "$BIN"
fi

if command -v phoc >/dev/null 2>&1; then
  exec env WLR_BACKENDS=headless WLR_RENDERER=pixman LIBGL_ALWAYS_SOFTWARE=1 \
    phoc -C "$PHOC_INI" -E "env G_DEBUG=fatal-criticals GDK_RENDERER=cairo $BIN"
fi

exit 77

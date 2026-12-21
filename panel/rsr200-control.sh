#!/bin/sh
# Opens the RSR200 control panel in its own small window (Chromium, Chrome,
# Edge or Brave in app mode). The pin button in the panel keeps it on top of
# other windows.
#   rsr200-control.sh [port]        (default port 55590)
PORT="${1:-55590}"
URL="http://127.0.0.1:${PORT}/"
if [ "$(uname -s)" = Darwin ]; then
    exec open "$URL"
fi
for b in chromium chromium-browser google-chrome google-chrome-stable microsoft-edge microsoft-edge-stable brave-browser; do
    if command -v "$b" >/dev/null 2>&1; then
        exec "$b" --app="$URL" --window-size=420,820 >/dev/null 2>&1
    fi
done
# Flatpak Chromium
if command -v flatpak >/dev/null 2>&1 && flatpak info org.chromium.Chromium >/dev/null 2>&1; then
    exec flatpak run org.chromium.Chromium --app="$URL" --window-size=420,820 >/dev/null 2>&1
fi
# Firefox and others work too, but cannot keep the panel on top.
exec xdg-open "$URL"

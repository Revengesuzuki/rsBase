#!/bin/sh
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Puts rsBase into the program menu of this user and offers it for .pgn files.
# Run it again after moving the folder. "add-to-menu.sh --remove" takes the entry away.
set -e
here=$(cd "$(dirname "$0")" && pwd)
apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
entry="$apps/rsBase.desktop"   # the name has to match the window's app id, or Wayland shows no icon
if [ "$1" = "--remove" ]; then
  rm -f "$entry"
  echo "Removed $entry"
  exit 0
fi
[ -x "$here/rsbase" ] || { echo "rsbase is not in $here" >&2; exit 1; }
# inside the quotes of an Exec line, these characters need a backslash, which the file format doubles
quoted=$(printf '%s' "$here" | sed -e 's/[\\"`$]/\\\\&/g' -e 's/%/%%/g')
mkdir -p "$apps"
cat > "$entry" <<EOF
[Desktop Entry]
Type=Application
Name=rsBase
Comment=Chess analysis, databases and training
Exec="$quoted/rsbase" %f
Icon=$here/rsbase.png
Terminal=false
Categories=Game;BoardGame;
MimeType=application/x-chess-pgn;application/vnd.chess-pgn;
StartupWMClass=rsBase
EOF
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$apps" || true
echo "rsBase is in the program menu ($entry)"
# started from the menu, a missing library gives no message
libs=$(PATH="$PATH:/sbin:/usr/sbin" ldconfig -p 2>/dev/null || true)
if [ -n "$libs" ]; then
  for l in libasound.so.2 libEGL.so.1 libGL.so.1 libxkbcommon-x11.so.0 libXi.so.6 libXcursor.so.1 libX11-xcb.so.1; do
    case "$libs" in *"$l "*) ;; *) echo "Missing library: $l (the README lists the packages)" ;; esac
  done
fi

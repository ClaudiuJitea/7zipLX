#!/usr/bin/env bash
# Add 7zipLX to the right-click menus of the current user's file managers.
#
# The .deb already installs the menus that work for every user.  Run this when
# 7zipLX was not installed from the package (an AppImage or a local build), or
# for what can only live in your home folder:
#   * "Scripts > 7zipLX" on the GNOME desktop, in Files and in Caja
#   * Thunar's custom actions and Nemo's 7-Zip submenu
#
# The same choices are in 7zipLX under Tools > Options > Integration.
#
# Usage: install-file-manager-actions.sh [--remove]
#        PROGRAM=/path/to/7zipLX.AppImage install-file-manager-actions.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}"
PROGRAM="${PROGRAM:-$(command -v 7ziplx || true)}"
EXTENSION="$DATA_DIR/nautilus-python/extensions/7ziplx.py"

if [[ ${EUID:-$(id -u)} -eq 0 ]]; then
  echo "Run this as your desktop user, not as root." >&2
  exit 1
fi
if [[ -z "$PROGRAM" ]]; then
  echo "7ziplx is not on PATH; install the package or set PROGRAM=/path/to/7ziplx." >&2
  exit 1
fi

if [[ "${1:-}" == "--remove" ]]; then
  "$PROGRAM" --remove-menus
  rm -f "$EXTENSION"
  echo "Done. Restart the file manager to update its menu."
  exit 0
fi

"$PROGRAM" --install-menus

# GNOME Files: the package brings a menu of its own.  Otherwise the Python
# version works, once python3-nautilus is there to load it.
if ! compgen -G "/usr/lib/*/nautilus/extensions-4/lib7ziplx-nautilus.so" >/dev/null \
   && [[ ! -e /usr/share/nautilus-python/extensions/7ziplx.py \
         && -f "$ROOT/packaging/nautilus/7ziplx.py" ]]; then
  install -D -m 0644 "$ROOT/packaging/nautilus/7ziplx.py" "$EXTENSION"
  echo "Installed $EXTENSION"
  if ! compgen -G "/usr/lib/*/nautilus/extensions-4/libnautilus-python.so" >/dev/null; then
    echo "Tip: install python3-nautilus for the 7-Zip menu inside GNOME Files windows."
  fi
fi
echo "Done. Restart the file manager (for GNOME Files: nautilus -q) to see the new menu."

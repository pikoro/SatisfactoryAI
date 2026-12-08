#!/usr/bin/env bash
set -euo pipefail

# Extract downloaded UnrealEngine-CSS-Editor-Linux.tar.zst.* parts from ~/Downloads
# into /home/anderson/bin/Unreal Engine/5.6.1-CSS and register the engine.

DOWNLOAD_DIR="${1:-$HOME/Downloads}"
UE_DEST="${UE_DIR:-$HOME/bin/Unreal Engine/5.6.1-CSS}"

shopt -s nullglob
PARTS=("$DOWNLOAD_DIR"/UnrealEngine-CSS-Editor-Linux.tar.zst.*)
if [[ ${#PARTS[@]} -eq 0 ]]; then
  echo "ERROR: No UnrealEngine-CSS-Editor-Linux.tar.zst.* files found in $DOWNLOAD_DIR" >&2
  exit 1
fi

echo "[install_ue_css] Found ${#PARTS[@]} archive part(s) in $DOWNLOAD_DIR"
mkdir -p "$UE_DEST"
echo "[install_ue_css] Extracting to $UE_DEST ..."
cat "${PARTS[@]}" | zstd -d | tar -xf - -C "$UE_DEST"

if [[ -x "$UE_DEST/Engine/Binaries/Linux/UnrealVersionSelector" ]]; then
  echo "[install_ue_css] Registering Unreal Engine 5.6.1-CSS ..."
  "$UE_DEST/Engine/Binaries/Linux/UnrealVersionSelector" -register || true
fi

echo "[install_ue_css] Done! Ready to build with:"
echo "  UE_DIR=\"$UE_DEST\" ./scripts/build_mod_linux.sh LinuxServer"

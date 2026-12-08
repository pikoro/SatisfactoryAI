#!/usr/bin/env bash
set -euo pipefail

# Build and package the SatisfactoryAI SML mod on Linux using RunUAT.sh.
# Defaults to the local Unreal Engine install at /home/anderson/bin/Unreal Engine/5.8.0.
#
# Usage:
#   ./scripts/build_mod_linux.sh [LinuxServer|Win64|Both]
#
# Optional environment variables:
#   UE_DIR   - Path to Unreal Engine root (note: Satisfactory requires the CSS fork matching SML/FactoryGame.uproject)
#   SML_DIR  - Path to SatisfactoryModLoader checkout (cloned automatically if missing)
#   SML_REF  - Branch/tag of SatisfactoryModLoader to clone (default: master)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
export PATH="$REPO_ROOT/tools:$PATH"

TARGET="${1:-LinuxServer}"
UE_DIR="${UE_DIR:-$HOME/bin/UnrealEngine-5.6.1-CSS}"
SML_DIR="${SML_DIR:-$HOME/Projects/SatisfactoryModLoader}"
SML_REF="${SML_REF:-master}"

RUN_UAT="$UE_DIR/Engine/Build/BatchFiles/RunUAT.sh"
if [[ ! -x "$RUN_UAT" ]]; then
  echo "ERROR: RunUAT.sh not found or not executable at: $RUN_UAT" >&2
  echo "Set UE_DIR to your Unreal Engine root directory." >&2
  exit 1
fi

if [[ ! -d "$SML_DIR" ]]; then
  echo "[build_mod] Cloning SatisfactoryModLoader ($SML_REF) into $SML_DIR ..."
  git clone --depth 1 --branch "$SML_REF" \
    https://github.com/satisfactorymodding/SatisfactoryModLoader.git "$SML_DIR"
fi

UPROJECT="$SML_DIR/FactoryGame.uproject"
if [[ ! -f "$UPROJECT" ]]; then
  echo "ERROR: FactoryGame.uproject not found at: $UPROJECT" >&2
  exit 1
fi

MOD_SRC="$REPO_ROOT/mod/SatisfactoryAI"
MOD_DEST="$SML_DIR/Mods/SatisfactoryAI"
mkdir -p "$SML_DIR/Mods"
rm -rf "$MOD_DEST"
cp -r "$MOD_SRC" "$MOD_DEST"

echo "[build_mod] Synced $MOD_SRC -> $MOD_DEST"
echo "[build_mod] UE_DIR:  $UE_DIR"
echo "[build_mod] SML_DIR: $SML_DIR"
echo "[build_mod] Target:  $TARGET"

# Avoid Zen/UAT file-descriptor limit errors on Linux
ulimit -n 1048576 2>/dev/null || true

EXTRA_ARGS=()
case "$TARGET" in
  LinuxServer)
    EXTRA_ARGS+=(-server -noclient -serverconfig=Shipping -serverplatform=Linux -Target=FactoryServer)
    ;;
  Win64)
    EXTRA_ARGS+=(-clientconfig=Shipping -platform=Win64 -Target=FactoryGameSteam)
    ;;
  Both)
    EXTRA_ARGS+=(-server -clientconfig=Shipping -serverconfig=Shipping -platform=Win64 -serverplatform=Linux)
    ;;
  *)
    echo "ERROR: Unknown target '$TARGET'. Use LinuxServer, Win64, or Both." >&2
    exit 1
    ;;
esac

"$RUN_UAT" \
  -ScriptsForProject="$UPROJECT" \
  PackagePlugin \
  -Project="$UPROJECT" \
  -dlcname=SatisfactoryAI \
  -merge \
  -build \
  "${EXTRA_ARGS[@]}" \
  -nocompileeditor \
  -installed

OUT_DIR="$REPO_ROOT/out/$TARGET"
mkdir -p "$OUT_DIR"
if [[ -d "$SML_DIR/Saved/ArchivedPlugins/SatisfactoryAI" ]]; then
  cp -r "$SML_DIR/Saved/ArchivedPlugins/SatisfactoryAI"/* "$OUT_DIR/"
  echo "[build_mod] Packaged mod copied to: $OUT_DIR"
else
  echo "[build_mod] Build finished; check $SML_DIR/Saved/ArchivedPlugins/SatisfactoryAI"
fi

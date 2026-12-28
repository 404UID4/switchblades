#!/usr/bin/env bash
# Build native Windows 11 x64 Switchblade (switchblade.exe + switchblade.com CLI shim + icons).
#
# Usage:
#   scripts/build-windows.sh [--release] [--fast|--skip-tests] [-o OUT_EXE]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

RELEASE_MODE=0
FAST_MODE=0
OUT="$ROOT/.build/win/switchblade.exe"
while [ $# -gt 0 ]; do
  case "$1" in
    --release) RELEASE_MODE=1; shift ;;
    --fast|--skip-tests) FAST_MODE=1; shift ;;
    -o)
      [ $# -ge 2 ] || { echo "usage: scripts/build-windows.sh [--release] [--fast] [-o OUT_EXE]" >&2; exit 2; }
      OUT="$2"
      shift 2
      ;;
    *)
      echo "usage: scripts/build-windows.sh [--release] [--fast] [-o OUT_EXE]" >&2
      exit 2
      ;;
  esac
done

. "$ROOT/scripts/toolchain.sh"
if [ ! -f "$BLOOD" ]; then
  echo "build-windows.sh: missing Windows Blood compiler ($BLOOD). Run ./scripts/install-toolchain.sh windows-x86_64." >&2
  exit 1
fi
ensure_std_store || { echo "build-windows.sh: stdlib setup failed." >&2; exit 1; }

if [ -z "${BLOOD_CC:-}" ]; then
  if command -v clang >/dev/null 2>&1; then
    BLOOD_CC="$(command -v clang)"
  elif [ -f "/c/Program Files/LLVM/bin/clang.exe" ]; then
    BLOOD_CC="C:\\Program Files\\LLVM\\bin\\clang.exe"
  else
    echo "build-windows.sh: clang not found; set BLOOD_CC or install LLVM." >&2
    exit 1
  fi
fi
export BLOOD_CC
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1700000000}"

# Keep BLOOD_CACHE_DIR outside the checkout on Windows.
if [ -z "${BLOOD_CACHE_DIR:-}" ]; then
  TMP_BASE="${RUNNER_TEMP:-${TEMP:-${TMP:-/tmp}}}"
  export BLOOD_CACHE_DIR="$TMP_BASE/switchblade-blood-cache"
fi
mkdir -p "$BLOOD_CACHE_DIR"

DB="${BLOOD_DB:-$ROOT/.blood/store}"

if [ "$FAST_MODE" != "1" ]; then
  "$ROOT/scripts/style-lint.sh"
  sh "$ROOT/libs/ui/win/build-dxil.sh" --check
fi

DEFAULT_VER="0.1.0"
if [ -f "$ROOT/VERSION" ]; then
  DEFAULT_VER="$(tr -d '[:space:]' < "$ROOT/VERSION")"
fi
BUNDLE_VER="${SWITCHBLADE_VERSION:-$DEFAULT_VER}"
BUNDLE_CHANNEL="${SWITCHBLADE_BUILD_CHANNEL:-local}"
"$ROOT/scripts/write-build-info.sh" "$BUNDLE_VER" "$BUNDLE_CHANNEL"

# Evict cached FFI C objects when native Windows host sources or headers change.
C_STAMP="$DB/objs/.c-stamp-win"
if [ -d "$DB/objs" ]; then
  if [ ! -f "$C_STAMP" ] || [ -n "$(find "$ROOT/libs/ui/win" "$ROOT/libs/switchblade_host/win" -type f \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) -newer "$C_STAMP" -print -quit 2>/dev/null)" ]; then
    rm -f "$DB/objs/"c*.o "$DB/objs/"c*.obj
  fi
fi

if [ -z "${SWITCHBLADE_RUN_TESTS:-}" ]; then
  case "${CI:-}:${GITHUB_ACTIONS:-}" in
    *true*) SWITCHBLADE_RUN_TESTS=1 ;;
    *) SWITCHBLADE_RUN_TESTS=0 ;;
  esac
fi
if [ "$FAST_MODE" != "1" ] && [ "$SWITCHBLADE_RUN_TESTS" = "1" ]; then
  "$ROOT/scripts/test-win-host.sh"
  "$ROOT/scripts/test.sh"
fi

OUT_DIR="$(dirname "$OUT")"
mkdir -p "$OUT_DIR"
BUILD_FLAGS=()
if [ "$RELEASE_MODE" = "0" ] && [ "${SWITCHBLADE_DEV_BUILD:-0}" = "1" ]; then
  BUILD_FLAGS+=(--dev)
fi
"$BLOOD" --db "$DB" build "${BUILD_FLAGS[@]}" switchblade.main -o "$OUT"
if [ -d "$DB/objs" ]; then touch "$C_STAMP"; fi
rm -f "$OUT.publish.lock"

# Build the console-subsystem companion shim (.com) beside the /SUBSYSTEM:WINDOWS .exe
# so terminals get stdout/stderr, stdin, Ctrl+C, and exact exit codes.
OUT_COM="${OUT%.exe}.com"
"$BLOOD_CC" -std=c11 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE \
  -D_CRT_SECURE_NO_WARNINGS -Wall -Wextra -Werror -fuse-ld=lld -fms-runtime-lib=static \
  "$ROOT/tools/win/cli_shim.c" -o "$OUT_COM"

# Stage bundled app icons beside switchblade.exe for App Icon Studio and the tray icon.
if [ -d "$ROOT/assets/icons" ]; then
  mkdir -p "$OUT_DIR/icons"
  for ic in "$ROOT/assets/icons/"*.png; do
    [ -f "$ic" ] && cp -f "$ic" "$OUT_DIR/icons/$(basename "$ic")"
  done
fi

# Bundle app-local vcruntime140.dll when packaging a release and MSVC redist is present.
if [ "$RELEASE_MODE" = "1" ] && [ -f "/c/Windows/System32/vcruntime140.dll" ]; then
  cp -f "/c/Windows/System32/vcruntime140.dll" "$OUT_DIR/vcruntime140.dll"
fi

if [ "$FAST_MODE" != "1" ]; then
  BUILT_VER="$("$OUT_COM" --version | tr -d '\r')"
  if [ "$BUILT_VER" != "switchblade $BUNDLE_VER ($BUNDLE_CHANNEL)" ]; then
    echo "build-windows.sh: version mismatch: binary reports '$BUILT_VER', expected 'switchblade $BUNDLE_VER ($BUNDLE_CHANNEL)'" >&2
    exit 1
  fi
fi
ls -lh "$OUT" "$OUT_COM"

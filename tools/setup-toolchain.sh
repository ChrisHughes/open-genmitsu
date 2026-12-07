#!/usr/bin/env bash
#
# tools/setup-toolchain.sh — fetch the Arm GNU Toolchain (with newlib) into a
# project-local toolchain/ directory so open-genmitsu builds reproducibly.
#
# Why: homebrew's arm-none-eabi-gcc ships WITHOUT newlib (no stdint.h / libc),
# so it cannot build firmware. The Arm GNU Toolchain includes newlib + the
# newlib-nano (--specs=nano.specs) we build with. See docs/spike_grblhal_size.md §2.
#
# Usage:
#   ./tools/setup-toolchain.sh [VERSION]     # VERSION defaults to 14.3.rel1
#
# Idempotent: if a toolchain/arm-gnu-toolchain-* is already present and verifies,
# it is kept and the download is skipped. Safe to re-run. The Makefile
# auto-detects toolchain/ (see ARM_TC_DIR), so no PATH changes are needed.
#
set -euo pipefail

VERSION="${1:-14.3.rel1}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TC_DIR="$ROOT/toolchain"
BASE_URL="https://developer.arm.com/-/media/Files/downloads/gnu/${VERSION}/binrel"

# --- detect platform -> Arm toolchain suffix ---
case "$(uname -s)" in
  Darwin)
    case "$(uname -m)" in
      arm64)  SUFFIX="darwin-arm64" ;;
      x86_64) SUFFIX="darwin-x64" ;;
      *) echo "error: unsupported macOS arch '$(uname -m)'" >&2; exit 1 ;;
    esac ;;
  Linux)
    case "$(uname -m)" in
      x86_64) SUFFIX="x86_64" ;;
      *) echo "error: unsupported Linux arch '$(uname -m)' (Arm publishes x86_64 Linux hosts)" >&2; exit 1 ;;
    esac ;;
  *)
    echo "error: unsupported OS '$(uname -s)'" >&2; exit 1 ;;
esac

NAME="arm-gnu-toolchain-${VERSION}-${SUFFIX}-arm-none-eabi"
TARBALL="${NAME}.tar.xz"
DEST="$TC_DIR/$NAME"

# --- already present (exact or any patch version)? keep it, skip download ---
if [ ! -d "$DEST" ]; then
  EXISTING="$(find "$TC_DIR" -maxdepth 1 -type d -name 'arm-gnu-toolchain-*' 2>/dev/null | head -1 || true)"
  if [ -n "$EXISTING" ]; then
    DEST="$EXISTING"
  fi
fi

if [ -d "$DEST" ]; then
  echo "toolchain already present: $DEST (skipping download)"
else
  mkdir -p "$TC_DIR"
  URL="$BASE_URL/$TARBALL"
  echo "downloading $URL"
  echo "  -> $TC_DIR/$TARBALL (~150 MB; extracts to ~1.2 GB)"
  curl -fL --retry 3 -o "$TC_DIR/$TARBALL" "$URL"
  echo "extracting ..."
  tar -xf "$TC_DIR/$TARBALL" -C "$TC_DIR"
  rm -f "$TC_DIR/$TARBALL"
  DEST="$TC_DIR/$NAME"
fi

# --- verify: gcc runs + newlib (nano.specs) present ---
GCC="$DEST/bin/arm-none-eabi-gcc"
if [ ! -x "$GCC" ]; then
  echo "error: $GCC not found/executable after setup" >&2
  exit 1
fi
"$GCC" --version | head -1
if ! find "$DEST" -name 'nano.specs' | grep -q .; then
  echo "error: newlib (nano.specs) not found in $DEST — toolchain incomplete" >&2
  exit 1
fi
echo "newlib-nano verified (nano.specs present)."
echo
echo "OK. The Makefile auto-detects this toolchain. Try:"
echo "  make test     # host unit tests (no toolchain needed)"
echo "  make size     # ARM core size probe"
#!/bin/bash
# Build + install riscv-pk (proxy kernel) using brew's riscv64-elf-gcc.
# Works around pk's expectation of riscv64-unknown-elf-* via symlinks.
# Usage: ./scripts/build-pk.sh [prefix=$HOME/riscv]
set -e
PREFIX="${1:-$HOME/riscv}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/third_party/riscv-pk"
BLD="$SRC/build"
LOG="$ROOT/lab/build/pk-build.log"
mkdir -p "$ROOT/lab/build" "$BLD"

# Find a real toolchain
if command -v riscv64-elf-gcc >/dev/null 2>&1; then REAL_PREFIX="riscv64-elf";
elif command -v riscv64-unknown-elf-gcc >/dev/null 2>&1; then REAL_PREFIX="riscv64-unknown-elf";
else echo "ERROR: no riscv gcc found (brew install riscv64-elf-gcc)" >&2; exit 1; fi
echo "[pk] real toolchain prefix: $REAL_PREFIX" | tee "$LOG"

# Shim riscv64-unknown-elf-* -> real tools if needed
SHIM="$ROOT/lab/build/shim-bin"
mkdir -p "$SHIM"
if [ "$REAL_PREFIX" = "riscv64-elf" ]; then
  for t in gcc g++ objdump objcopy ar as ld ranlib readelf nm strip strings; do
    src="$(command -v riscv64-elf-$t || true)"
    if [ -n "$src" ]; then ln -sf "$src" "$SHIM/riscv64-unknown-elf-$t"; fi
  done
  echo "[pk] shims created in $SHIM" | tee -a "$LOG"
  ls "$SHIM" | tee -a "$LOG"
fi
export PATH="$SHIM:$PREFIX/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"

cd "$BLD"
if [ ! -f Makefile ]; then
  echo "[pk] configuring..." | tee -a "$LOG"
  ../configure --prefix="$PREFIX" --host=riscv64-unknown-elf 2>&1 | tee -a "$LOG"
fi
echo "[pk] building..." | tee -a "$LOG"
make -j"$(sysctl -n hw.ncpu)" 2>&1 | tee -a "$LOG"
echo "[pk] installing..." | tee -a "$LOG"
make install 2>&1 | tee -a "$LOG"
echo "[pk] done." | tee -a "$LOG"
find "$PREFIX" -name pk -type f 2>/dev/null | tee -a "$LOG"

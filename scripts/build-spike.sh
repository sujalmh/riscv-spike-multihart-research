#!/bin/bash
# Build + install Spike (riscv-isa-sim) from third_party source.
# Usage: ./scripts/build-spike.sh [prefix=$HOME/riscv]
# Requires: dtc, boost, Xcode CLT. Logs to lab/build/spike-build.log
set -e
PREFIX="${1:-$HOME/riscv}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/third_party/riscv-isa-sim"
BLD="$SRC/build"
LOG="$ROOT/lab/build/spike-build.log"
mkdir -p "$ROOT/lab/build" "$BLD"
echo "[spike] prefix=$PREFIX src=$SRC" | tee "$LOG"
echo "[spike] dtc: $(command -v dtc || echo MISSING)" | tee -a "$LOG"
echo "[spike] boost: $(ls -d /opt/homebrew/opt/boost* 2>/dev/null | head -n 2)" | tee -a "$LOG"
cd "$BLD"
if [ ! -f Makefile ]; then
  echo "[spike] configuring..." | tee -a "$LOG"
  ../configure --prefix="$PREFIX" 2>&1 | tee -a "$LOG"
fi
echo "[spike] building (nproc=$(sysctl -n hw.ncpu))..." | tee -a "$LOG"
make -j"$(sysctl -n hw.ncpu)" 2>&1 | tee -a "$LOG"
echo "[spike] installing..." | tee -a "$LOG"
make install 2>&1 | tee -a "$LOG"
echo "[spike] done. spike=$(command -v spike || echo "$PREFIX/bin/spike")" | tee -a "$LOG"
"$PREFIX/bin/spike" --help 2>&1 | head -n 15 | tee -a "$LOG"

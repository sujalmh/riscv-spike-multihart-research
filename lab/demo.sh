#!/bin/bash
# demo.sh — present the 4-hart lab: 7 experiments, 8 runs, in narrative order.
#
# Usage:
#   ./demo.sh           run straight through
#   ./demo.sh --pause   wait for Enter between experiments (for presenting)
#
# Experiment 1 (hosted baseline, single hart proves the toolchain works)
# Experiment 1b (same binary on 4 harts: pk still runs hart 0 only)
# Experiment 2 (main result: 4 independent workloads, hart 0 collects)
# Experiment 3 (all harts print, ordered by a turn flag, no locks)
# Experiment 4 (one matrix job shared by 4 harts behind barriers)
# Experiment 5 (finale: the same work done in U-mode, privilege proven)
# Experiment 6 (parallel MD5: each hart hashes its own 4 KiB quarter)
# Experiment 7 (parallel SHA-256: each hart hashes its own 4 KiB quarter)
set -u

PAUSE=0
if [ "${1:-}" = "--pause" ]; then PAUSE=1; fi

export PATH="$HOME/riscv/bin:$HOME/riscv/riscv64-unknown-elf/bin:$PATH"
cd "$(dirname "$0")"

PASS=0
FAIL=0

pause() {
  if [ "$PAUSE" = 1 ]; then
    read -r -p "--- press Enter for the next experiment ---"
  fi
}

run() {
  local story="$1"; shift
  echo "================================================================"
  echo " $story"
  echo " \$ $*"
  echo "----------------------------------------------------------------"
  "$@"
  local rc=$?
  echo "----------------------------------------------------------------"
  if [ "$rc" = 0 ]; then
    echo "[ok] exit 0"
    PASS=$((PASS + 1))
  else
    echo "[FAIL] exit $rc"
    FAIL=$((FAIL + 1))
  fi
  echo ""
  pause
}

echo "Building all lab images..."
make all > /tmp/demo-build.log 2>&1 || { echo "BUILD FAILED (see /tmp/demo-build.log)"; exit 1; }
echo "Build ok."
echo ""

run "Exp 1: hosted baseline, one hart (toolchain works)" \
  spike pk build/01-hello-single

run "Exp 1b: same binary, four harts (pk still runs hart 0 only)" \
  spike -p4 pk build/01-hello-single

run "Exp 2: MAIN RESULT — 4 independent workloads, hart 0 collects" \
  spike -p4 build/02-four-harts-independent

run "Exp 3: all harts print, ordered by a turn flag" \
  spike -p4 build/03-hello-each-hart

run "Exp 4: one matrix job shared by 4 harts behind barriers" \
  spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp

run "Exp 5: FINALE — same work in U-mode, privilege proven (mcause 8/2)" \
  spike -p4 build/05-four-harts-user-mode

run "Exp 6: parallel MD5, each hart hashes its own 4 KiB quarter" \
  spike -p4 build/06-md5-parallel

run "Exp 7: parallel SHA-256, each hart hashes its own 4 KiB quarter" \
  spike -p4 build/07-sha256-parallel

echo "================================================================"
echo " Demo complete: $PASS passed, $FAIL failed."
echo "================================================================"
[ "$FAIL" = 0 ]

#!/bin/bash
# run-demo.sh — live demo: 4 independent RISC-V harts, no sim_t.
# Builds the standalone-hart driver if needed, then runs the three
# bare-metal demos, showing each hart's independent work.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export LD_LIBRARY_PATH="$HOME/riscv-env/boost/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"

say() { printf '\n=== %s ===\n' "$1"; }

say "build driver"
make -C "$ROOT/standalone-hart" >/dev/null
DRIVER="$ROOT/standalone-hart/build/driver"
LAB="$ROOT/4-hart-implementation/lab/build"

say "selftest (PhysBusIf forwarding + Hart API)"
"$DRIVER" --selftest

say "demo 1 — 4 harts, 4 different workloads (sum / factorial / fib / primes)"
"$DRIVER" "$LAB/02-four-harts-independent"

say "demo 2 — every hart prints its own hello, in hartid order"
"$DRIVER" "$LAB/03-hello-each-hart"

say "demo 3 — parallel double-precision DGEMM, 16 rows per hart"
"$DRIVER" "$LAB/04-matmul-fp"

say "demo 4 — workers compute partial sums, hart 0 processes and displays"
"$DRIVER" "$LAB/05-reduce-display"

say "DONE — all harts ran outside sim_t, all PASS"

# standalone-hart — harts outside sim_t

Implementation of the standalone-Hart plan
(`../research/spike/spike-hart-architecture-and-standalone-plan.md` §16–19).
The driver constructs `processor_t` harts from `HartConfig` plus
`PhysBusIf`/`IrqIf`/`DebugIf`; no `sim_t` owns the harts. `MinimalBus`
provides flat DRAM and the UART byte port, and `SimIfAdapter` keeps a
`simif_t`-backed path for the adapter self-test.

## Files

| File | Role |
|---|---|
| `sim_if_adapter.h/.cc` | `PhysBusIf` forwarder to `simif_t` (adapter self-test) |
| `minimal_bus.h/.cc` | `PhysBusIf` + `IrqIf` + `DebugIf`: flat DRAM, UART, TLB shootdown fan-out |
| `elf_loader.h/.cc` | ELF64 loader: `PT_LOAD`, BSS zero-fill, `tohost` lookup |
| `driver.cc` | Builds N harts, loads the ELF, steps round-robin, exits on `tohost` |
| `patches/standalone-hart.patch` | Spike-side changes for the standalone Hart API |
| `Makefile` | `make`, `make selftest`, `make check`, `make clean` |

## Requirements

- Spike source at `../third_party/riscv-isa-sim` (v1.1.1-dev @`0bff121`),
  configured and built, with `patches/standalone-hart.patch` applied.
- Boost system and regex shared libraries. The Makefile assumes the lab
  environment at `$HOME/riscv-env`; adjust `SPIKE` and `BOOSTLIB` as needed.
- Lab ELFs in `../lab/build` (rebuild with `cd ../lab && make all`).

## Build and run

```sh
cd standalone-hart
make
make selftest
make check
./build/driver --harts=4 ../lab/build/02-four-harts-independent
```

`make check` covers lab programs 02–07 and must end with
`CHECK PASS: 02 + 03 + 04 + 05 + 06 + 07`. The driver exit code follows the
HTIF convention (`tohost >> 1`; 0 = pass).

## Patch

The patch is applied from the Spike source root:

```sh
cd third_party/riscv-isa-sim
git apply ../../standalone-hart/patches/standalone-hart.patch
```

It changes 14 files (+297/−172): adds `riscv/hart_if.h`, moves `mmu_t` to
`PhysBusIf`, changes `processor_t` to take `HartConfig` and the IRQ/debug/logger
interfaces, removes `sim`/`cfg`/`FILE*` coupling, and updates `sim_t`,
CLINT/PLIC, the debug module, and the log parser for the new API.

## Status

- Spike-side Steps 2–7 are implemented by the patch; the in-tree build and
  stock `spike` regression were recorded before the outer driver migration.
- The driver now uses `HartConfig`/`PhysBusIf`; the old `fesvr` include that
  caused the `SYS_futex` build failure has been removed.
- Re-run `make check` after rebuilding the patched Spike tree. Expected lab
  output is recorded in `../docs/results.md`.
- No upstream Spike changes are proposed here; the standalone boundary is a
  local patch series.

## Environment notes

- Toolchain used for the lab ELFs: `$HOME/riscv-env`
  (`riscv64-unknown-elf-gcc` 10.2.0, `dtc` 1.6.1).
- Boost development libraries:
  `$HOME/riscv-env/boost/usr/lib/x86_64-linux-gnu`.
- Spike `make install` can fail on softfloat headers; copying `spike`,
  `spike-dasm`, `spike-log-parser`, and `elf2hex` manually is sufficient.

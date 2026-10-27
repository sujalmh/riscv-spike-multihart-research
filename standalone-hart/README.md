# standalone-hart — Step 1: Harts outside sim_t

Step 1 of the standalone-Hart plan
(`../research/spike/spike-hart-architecture-and-standalone-plan.md` §16–19).
`processor_t`/`state_t`/per-hart `mmu_t` run with **no `sim_t`**: the driver owns
a `MinimalSim` (flat DRAM + UART MMIO behind `simif_t`) and steps N harts
round-robin. Zero Spike source changes (nested tree is clean).

## Files

| File | What it is |
|---|---|
| `hart_if.h` | Future narrow seam: `PhysBusIf` / `IrqIf` / `DebugIf` / `LoggerIf` (Step 2+ target) |
| `sim_if_adapter.h/.cc` | `SimIfAdapter : PhysBusIf` → `simif_t` forwarder (smoked by `--selftest`) |
| `minimal_sim.h/.cc` | `MinimalSim : simif_t` — DRAM, UART TX at `0x10000000`, empty hart map, `get_symbol` → null |
| `elf_loader.h/.cc` | Minimal ELF64 loader (PT_LOAD by `p_vaddr`, bss zero-fill, `tohost` symbol lookup) |
| `driver.cc` | Builds cfg + sim + N `processor_t`, loads ELF, sets `pc` = entry, steps to `tohost` |
| `Makefile` | `make`, `make selftest`, `make check`, `make clean` |

## Build / run

Spike source must be at `../third_party/riscv-isa-sim` (v1.1.1-dev @`0bff121`),
configured + built (`make -j` in its `build/` dir). Boost shared libs on
`LD_LIBRARY_PATH` (see `docs/` Linux notes).

```
make check   # selftest + 02/03/04/05/06/07 lab ELFs, all must PASS
./build/driver --harts=4 ../lab/build/02-four-harts-independent
```

Exit code follows the HTIF convention (`tohost>>1`; 0 = pass).
`make check` output lands in `build/out{02,03,04}.txt` (git-ignored).

## Status

- 02, 03: output byte-identical to stock `spike -p4`.
- 06, 07: digests cross-checked against Python `hashlib` (see file headers).
- 04: checksums identical, speedup 3.999 (cycles 1876637/469180, same as the
  stock-Spike Linux run; +2 vs the macOS/GCC-16 reference from codegen).
- Not yet done (Steps 2+): replace `simif_t*` inside `mmu_t`/`processor_t`
  with `PhysBusIf`, value-type `HartConfig`, owned extensions.

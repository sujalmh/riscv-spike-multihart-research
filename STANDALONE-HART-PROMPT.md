# Standalone Hart — what was supposed to be done + task prompt

## What was supposed to be done

The research in `hart-research/spike/spike-hart-architecture-and-standalone-plan.md`
(§16–19) specifies extracting a **StandaloneHart** from Spike
(`riscv-isa-sim`): `processor_t + state_t + per-hart mmu + CSR file + VU + triggers`,
with `simif_t*` replaced by narrow `PhysBusIf / IrqIf / DebugIf` interfaces plus a
value-type `HartConfig` — so the Hart runs against your own memory model instead of
`sim_t` (bus, DRAM, CLINT/PLIC, DTB, HTIF).

What was built instead: `4-hart-implementation/` runs **stock `spike -p4`** on
unmodified Spike. All harts still live inside `sim_t`. It proves 4 harts execute
independent workloads; it does **not** extract `processor_t`/`state_t` and leaves
`simif_t` untouched. That extraction is the missing work below.

## Prompt (copy-paste to an agent)

> In `/home/sujal/Documents/risc-v`, implement Step 1 of the standalone-Hart plan
> (`hart-research/spike/spike-hart-architecture-and-standalone-plan.md` §16–19):
> introduce `hart_if.h` (`PhysBusIf`/`IrqIf`/`DebugIf`) plus a `SimIfAdapter`
> forwarding to the existing `simif_t`, and a minimal C++ driver that constructs
> one `processor_t` outside `sim_t` and steps it — no Hart logic changes.
>
> Constraints: clone `riscv-software-src/riscv-isa-sim` yourself (v1.1.1-dev);
> build with GCC 10 (no `_zicsr` arch suffix — use `rv64imac`/`rv64imafdc`).
> Acceptance: the driver runs `4-hart-implementation/lab/build/02-` and `03-`
> bare-metal ELFs (rebuild via `make ARCH=rv64imac ARCH_FP=rv64imafdc bare hello`
> if needed) and reproduces their exact PASS output; `processor.h`/`mmu.h`
> includes unchanged.

# 4 Independent RISC-V Harts on Spike: Implementation and Results

## Setup

- Host: macOS 26.7, Apple Silicon (arm64), Homebrew
- Toolchain: `riscv64-elf-gcc 16.2.0`, `riscv64-elf-binutils 2.47`, `dtc 1.8.1` (brew)
- Simulator: Spike (riscv-isa-sim @ `5f2a1d4`, v1.1.1-dev), built from source to `~/riscv`
- C library: newlib 4.5.0.20241231 + libgloss, installed into the gcc Cellar prefix (brew's gcc ships `--without-headers`, so even `<stdint.h>` is absent without this)
- Proxy kernel: riscv-pk, built against the above, installed to `~/riscv/riscv64-unknown-elf/bin/pk`

## Implementation

Four C programs in `lab/`, all built with `make all`:

| Program | Mode | What it does |
|---|---|---|
| `01-hello-single.c` | Hosted (newlib, runs under `pk`) | `printf` hello, exit 0 |
| `02-four-harts-independent.c` | Bare metal (`-nostdlib`, custom `link.ld`, DRAM base `0x80000000`) | Each hart branches on `csrr mhartid` to its own workload: hart0 sum 1..100, hart1 10!, hart2 fib(20), hart3 primes<=50. Private stacks (`0x80020000 + hartid*4K`), one shared mailbox slot per hart, hart0 collects, prints via UART MMIO (`0x10000000`), exits via HTIF `tohost=1` |
| `03-hello-each-hart.c` | Bare metal | Each hart prints its own hello line in hartid order (shared `turn` flag), hart3 signals pass |
| `04-matmul-fp.c` | Bare metal, `-march=rv64imafdc_zicsr_zifencei -mabi=lp64d` | N=64 double DGEMM. Hart0 times a single-threaded reference; sense-reversing `amoadd` barrier; each hart computes 16 rows timed by `cycle` CSR; hart0 reports worst-hart cycles, speedup, checksums. `_start` sets `mstatus.FS` |

Reproduce:

```
export PATH="$HOME/riscv/bin:$HOME/riscv/riscv64-unknown-elf/bin:$PATH"
cd lab && make all
spike pk build/01-hello-single
spike -p4 pk build/01-hello-single
spike -p4 build/02-four-harts-independent
spike -p4 build/03-hello-each-hart
spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp
```

## Results

`spike pk build/01-hello-single` (exit 0):

```
hello from RISC-V (single-hart test)
```

`spike -p4 pk build/01-hello-single` (exit 0) — identical single line. pk runs the user program on hart 0 only; harts 1-3 park in `boot_other_hart()` (`pk/pk.c:252`, `while(1) wfi()`).

`spike -p4 build/02-four-harts-independent` (exit 0):

```
hart0: sum 1..100 = 5050 (expect 5050)
hart1: 10! = 3628800 (expect 3628800)
hart2: fib(20) = 6765 (expect 6765)
hart3: primes<=50 = 15 (expect 15)
PASS: all 4 independent harts completed
0x00000000000013ba 0x0000000000375f00 0x0000000000001a6d 0x000000000000000f
```

`spike -p4 build/03-hello-each-hart` (exit 0):

```
hello from hart 0 of 4 (independent hart running C)
hello from hart 1 of 4 (independent hart running C)
hello from hart 2 of 4 (independent hart running C)
hello from hart 3 of 4 (independent hart running C)
all harts said hello: PASS
```

`spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp` (exit 0):

```
DGEMM N=64 double, FLOP=524288
single-hart : cycles=1876635 checksum=-281444352.000
hart0 rows 0-15: cycles=469178
hart1 rows 16-31: cycles=469178
hart2 rows 32-47: cycles=469178
hart3 rows 48-63: cycles=469178
parallel  : worst-hart cycles=469178 checksum=-281444352.000
speedup (single/worst) = 3.999
FLOP per cycle (parallel) = 1.117
PASS: checksums match, 4-hart FP matmul OK
```

Supporting evidence:

- DTB contains 4 CPU nodes (`cpu@0..cpu@3`).
- `spike -l` log: per-hart `core N:` streams; core 1 first appears at line 5003 (round-robin quantum `INTERLEAVE=5000`); retired counts differ per workload (6770/68/137/656 for program 02).
- Negative controls: `spike -p1` on program 02 prints nothing and hangs (hart0 waits for `done[1..3]` that never arrive); `spike -p2` on program 03 prints harts 0-1 then hangs. Missing harts never check in.
- Matmul outputs are bit-identical across runs (deterministic simulator).

## Findings

1. `spike -p4` = 4 harts with private registers/PC/CSRs/TLB, shared DRAM/bus/devices, on one host thread. Functionally a 4-core machine; not timing-accurate.
2. pk = easy `printf` but single-hart by design. All-hart execution requires bare metal with own UART/`tohost` plumbing.
3. Overriding `--isa` drops whatever is omitted: first matmul attempt hung because the custom string lacked `Zicntr` (in the default `rv64imafdc_zicntr_zihpm`), making `rdcycle` trap illegal and killing hart 0. Always diff against `DEFAULT_ISA` (`riscv/platform.h:7`).
4. Spike `mcycle`/`cycle` counts retired instructions (CPI=1), so "cycles" and "speedup" here measure work distribution, not silicon timing. Near-perfect 4.0x scaling is expected, not a hardware claim.
5. GCC 16 requires explicit `zicsr` in `-march` for CSR instructions; RISC-V ld scripts accept only `/* */` comments and `ALIGN()`, not `.align`.

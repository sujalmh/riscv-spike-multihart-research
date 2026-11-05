# 4 Independent RISC-V Harts on Spike: Implementation and Results

## Setup

- Host: macOS 26.7, Apple Silicon (arm64), Homebrew
- Toolchain: `riscv64-elf-gcc 16.2.0`, `riscv64-elf-binutils 2.47`, `dtc 1.8.1` (brew)
- Simulator: Spike (riscv-isa-sim @ `5f2a1d4`, v1.1.1-dev), built from source to `~/riscv`
- C library: newlib 4.5.0.20241231 + libgloss, installed into the gcc Cellar prefix (brew's gcc ships `--without-headers`, so even `<stdint.h>` is absent without this)
- Proxy kernel: riscv-pk, built against the above, installed to `~/riscv/riscv64-unknown-elf/bin/pk`

## Implementation

Eight C programs in `lab/`, all built with `make all`:

| Program | Mode | What it does |
|---|---|---|
| `01-hello-single.c` | Hosted (newlib, runs under `pk`) | `printf` hello, exit 0 |
| `02-four-harts-independent.c` | Bare metal (`-nostdlib`, custom `link.ld`, DRAM base `0x80000000`) | Each hart branches on `csrr mhartid` to its own workload: hart0 sum 1..100, hart1 10!, hart2 fib(20), hart3 primes<=50. Private stacks (`0x80020000 + hartid*4K`), one shared mailbox slot per hart, hart0 collects, prints via UART MMIO (`0x10000000`), exits via HTIF `tohost=1` |
| `03-hello-each-hart.c` | Bare metal | Each hart prints its own hello line in hartid order (shared `turn` flag), hart3 signals pass |
| `04-matmul-fp.c` | Bare metal, `-march=rv64imafdc_zicsr_zifencei -mabi=lp64d` | N=64 double DGEMM. Hart0 times a single-threaded reference; sense-reversing `amoadd` barrier; each hart computes 16 rows timed by `cycle` CSR; hart0 reports worst-hart cycles, speedup, checksums. `_start` sets `mstatus.FS` |
| `05-four-harts-user-mode.c` | Bare metal, M-mode setup + U-mode work | Each hart drops to U-mode via `mret` (PMP window); U-mode computes, M-mode serves print/park/exit ecalls; M-mode-only CSR probe from U-mode traps as proof |
| `05-reduce-display.c` | Bare metal | Workers sum 100-element slices; hart 0 reduces (total + max) and displays |
| `06-md5-parallel.c` | Bare metal, integer only | Parallel MD5 (RFC 1321, self-contained): `md5("abc")` vector check, single-threaded 16 KiB reference, then each hart hashes its own 4 KiB quarter timed by `cycle`; hart 0 re-hashes each quarter and requires bit-identical digests |
| `07-sha256-parallel.c` | Bare metal, integer only | Parallel SHA-256 (FIPS 180-4, self-contained): same structure as MD5 — vector check, reference, 4 KiB quarters per hart, re-hash verification |

Reproduce:

```
export PATH="$HOME/riscv/bin:$HOME/riscv/riscv64-unknown-elf/bin:$PATH"
cd lab && make all
spike pk build/01-hello-single
spike -p4 pk build/01-hello-single
spike -p4 build/02-four-harts-independent
spike -p4 build/03-hello-each-hart
spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp
spike -p4 build/05-four-harts-user-mode
spike -p4 build/06-md5-parallel
spike -p4 build/07-sha256-parallel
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

`spike -p4 build/06-md5-parallel` (exit 0). Measured on Spike
(`riscv-unknown-elf-gcc 15.3.0`, WSL/kali — cycle counts are
toolchain-dependent; digests are deterministic and must match exactly).
Cross-checked against Python `hashlib`:

```
MD5 4-hart: NBUF=16384 bytes, 4096 bytes/hart
vector md5("abc") = 900150983cd24fb0d6963f7d28e17f72: OK
single-hart : cycles=602022 digest=07cd50ca9f32c58dbbc564e26d4cfbc9
hart0 slice 0-4095: cycles=152552 digest=48cb6233f3e5f7c5f0ff30a6fe7168f7 match
hart1 slice 4096-8191: cycles=152552 digest=095ec3ef5232b377076fc798a16653d0 match
hart2 slice 8192-12287: cycles=152552 digest=1b881ca780870e2725ea7f41dab9dd30 match
hart3 slice 12288-16383: cycles=152552 digest=e3429cc6b28dac7102c4ad10aa83ad93 match
parallel  : worst-hart cycles=152552
speedup (single/worst) = 3.946 (257 blocks single vs 65 per hart — padding
  adds one length block per message, so not exactly 4x)
bytes per cycle (parallel) = 0.107
PASS: 4-hart MD5 OK
```
Output is bit-identical across runs (deterministic simulator).

`spike -p4 build/07-sha256-parallel` (exit 0). Same notes as MD5
(cycles toolchain-dependent, digests exact):

```
SHA-256 4-hart: NBUF=16384 bytes, 4096 bytes/hart
vector sha256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad: OK
single-hart : cycles=1323471 digest=ca57c315ae72eaa3372d85cccec38ea19ec5276fecc9fb467bedbe3cb92172a4
hart0 slice 0-4095: cycles=335057 digest=42d2ff15471fc822b79f63a01d7168754fadc4571be8e9200ed1aaab64156af6 match
hart1 slice 4096-8191: cycles=335057 digest=a2c64ce0b5298759cfee63949302e8d35c8c9053f5455da2aecca73c3cb23a8d match
hart2 slice 8192-12287: cycles=335057 digest=aa13b01b0495435e5506c399014a632d76e05b8303baf375052ae315c8781735 match
hart3 slice 12288-16383: cycles=335057 digest=ae7783d6c2ceb17e0e6785a63c1515d2549251cc4daed109120e47733f0b34ea match
parallel  : worst-hart cycles=335057
speedup (single/worst) = 3.949
bytes per cycle (parallel) = 0.048
PASS: 4-hart SHA-256 OK
```
Output is bit-identical across runs (deterministic simulator).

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

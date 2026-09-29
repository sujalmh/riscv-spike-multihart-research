# Spike 4-Hart Lab — Step-by-step Log

**Goal:** Use Spike with 4 independent harts and run C programs.
**Machine:** macOS 26.7 arm64 (Apple Silicon), Homebrew 6.0.18
**Date started (UTC):** 2026-09-25T15:37:29Z
**Workdir:** `/Users/sujal/Projects/riscv-spike-hart-docs`

> This file records EVERY step, command, output, and result. Commands are run
> verbatim; outputs are pasted or summarized with exit codes.

## Conventions
- `STEP N` = one user-visible action.
- Each step lists: command(s), output (truncated where noted, full saved), result.
- C sources live in `lab/`; binaries in `lab/build/`.

## STEP 0 — Environment snapshot
- `uname -a`: Darwin Sujals-MacBook-Air.local 25.6.0 arm64
- `sw_vers`: macOS 26.7 (25G229)
- `brew --version`: 6.0.18-98-g4f6e4df
- `which spike`: NOT FOUND
- `which riscv64-unknown-elf-gcc`: NOT FOUND
- `which riscv64-elf-gcc`: NOT FOUND (brew formula exists: riscv64-elf-gcc 16.2.0)
- `which dtc`: NOT FOUND (brew formula exists: dtc 1.8.1)
- `brew info riscv-isa-sim`: No available formula → must build Spike from source.
- Interpretation: clean machine, need full toolchain + Spike + Proxy Kernel.

## STEP 1 — Install RISC-V toolchain + device-tree-compiler (brew)
Command:
```
brew install riscv64-elf-gcc dtc
```
Status: COMPLETE (BREW_EXIT:0). Homebrew auto-updated 6.0.18→7.0.6 first (slow part),
then poured `riscv64-elf-binutils 2.47` (113 files, 20.3MB),
`riscv64-elf-gcc 16.2.0` (718 files, 376.8MB), `dtc 1.8.1` (19 files, 588KB).
Verified:
- `riscv64-elf-gcc --version` → `riscv64-elf-gcc (GCC) 16.2.0`
- `dtc --version` → `Version: DTC 1.8.1`
- `boost` present in /opt/homebrew/opt (Spike dep).

## STEP 1b — (folded into STEP 1 above; install verified OK)

## STEP 2 — Clone Spike source (riscv-isa-sim)
Command:
```
cd third_party && git clone --depth=1 https://github.com/riscv-software-src/riscv-isa-sim.git
```
Output:
```
Cloning into 'riscv-isa-sim'...
CLONE_EXIT:0
5f2a1d4 Merge pull request #2443 from aap-sc/aap-sc/cbo_fixup
```
Result: OK. 1-commit shallow clone at 5f2a1d4.

Verified from source (evidence for hart design):
- `spike_main/spike.cc:32`: `-p<n>  Simulate <n> processors [default 1]` → 4 harts = `-p4`.
- `riscv/platform.h:24`: `NS16550_BASE 0x10000000` → UART TX base used by bare-metal demo.
- `riscv/platform.h:30`: `DRAM_BASE 0x80000000` → link base in `lab/link.ld`.
- `riscv/sim.cc:109-111,215-217`: `-p4` creates 4× `processor_t`, one per hartid in `harts[]`.
- `riscv/sim.cc:445-478`: all harts start at same reset-vector boot ROM; ROM passes
  `a0=mhartid, a1=dtb` then jumps to payload. So "independent" = same entry point,
  branch on `csrr mhartid` to per-hart workload (exactly what `lab/02-*.c` does).
- `README.md:104-118`: build = `mkdir build; ../configure --prefix=$RISCV; make; make install`
  + deps `dtc libboost-{regex,system}-dev` (brew: `dtc`, `boost`).

## STEP 3 — Clone Proxy Kernel (riscv-pk, for C `printf` demos)
Command:
```
cd third_party && git clone --depth=1 https://github.com/riscv-software-src/riscv-pk.git
```
Result: OK.
```
Cloning into 'riscv-pk'...
PK_CLONE_EXIT:0
```
pk/ bbl/ machine/ present.

## STEP 3b — KEY FINDING: pk parks harts 1..N (evidence)
- `pk/pk.c:252-256` `boot_other_hart()` = `while(1) wfi();` — "stall all harts besides hart 0".
- `machine/minit.c:219,226`: hart 0 → `boot_loader(dtb)` (runs user ELF); others → `init_other_hart` → `boot_other_hart`.
- `machine/mentry.S:280-299+`: `csrr mhartid`; `bnez → .LmultiHartInit` (secondaries wait for IPI, then park).
- Consequence for the lab:
  - `spike -p4 pk <prog>` runs the C program ONLY on hart 0 (confirmed in STEP 10).
  - TRUE 4-independent-hart execution (4 different workloads at once) requires
    BARE METAL: all harts enter the ELF payload's `_start`, branch on `csrr mhartid`.
    That is `lab/02-four-harts-independent.c` (STEPs 6–8).

## STEP 4 — Write lab C programs + build scripts (no toolchain needed)
Files created:
- `lab/01-hello-single.c` — `printf` hello under pk (single-hart sanity).
- `lab/02-four-harts-independent.c` — bare-metal 4-hart demo: `csrr mhartid` branch,
  private stacks (`0x80020000 + hartid*4K`), per-hart workload
  (hart0 sum 1..100=5050, hart1 10!=3628800, hart2 fib20=6765, hart3 primes≤50=15),
  shared `results[]/done[]` mailbox (single-writer slots), hart0 collects, prints via
  UART MMIO `0x10000000`, exits via HTIF `tohost=1`.
- `lab/link.ld` — DRAM base `0x80000000`, `ENTRY(_start)`, `.tohost/.fromhost` sections.
- `lab/Makefile` — `make pk` / `make bare` / `make hello` / `make matmul` (later: `hello`, `matmul` targets added in STEPs 8/11), auto-detects `riscv64-elf-gcc`.
- `scripts/build-spike.sh` — configure/make/install Spike to `$HOME/riscv`.
- `scripts/build-pk.sh` — builds pk with `riscv64-unknown-elf-*` shims → brew tools.
Status (21:15 local): brew now DOWNLOADING bottles
(`riscv64-elf-gcc--16.2.0...incomplete.download.lock`,
`riscv64-elf-binutils--2.47...lock` present) — install proceeding after auto-update.

## STEP 4b — Pre-flight verification of bare-metal design (source-checked, no toolchain needed)
- UART: `platform.h:24-27` → `NS16550_BASE 0x10000000, SIZE 0x100, REG_SHIFT 0, REG_IO_WIDTH 1`;
  `ns16550.cc:234-262` byte store (`len==1`) to `addr&7==UART_TX(0)` → `tx_byte()` →
  stdout. So `*(volatile uint8_t*)0x10000000 = c` prints one char. CONFIRMED.
- HTIF exit: `fesvr/htif.cc:203-207` discovers `tohost`/`fromhost` ELF symbols (our
  `link.ld` provides both); `htif.h:32 + htif.cc:343-345` exit code = value>>1, so
  `tohost=1` = pass/exit-0 (riscv-tests convention). CONFIRMED.
- Boot: all harts enter payload `_start` with `a0=mhartid` (`sim.cc:445-478` reset vector).
  Our `_start` re-reads `mhartid` and assigns private stacks — robust either way. CONFIRMED.

## STEP 5 — Build Spike (riscv-isa-sim)
Command: `./scripts/build-spike.sh "$HOME/riscv"`
(full log: `lab/build/spike-build.log`)
Output (tail):
```
../scripts/mk-install-dirs.sh /Users/sujal/riscv/bin
for file in elf2hex spike spike-log-parser xspike termios-xspike spike-dasm; ...
[spike] done. spike=/Users/sujal/riscv/bin/spike
Spike RISC-V ISA Simulator 1.1.1-dev
  -p<n>   Simulate <n> processors [default 1]
  ...
SPIKE_BUILD_EXIT:0
```
Result: OK. Installed to `$HOME/riscv/bin/spike` (v1.1.1-dev). Added to PATH for all runs below.

## STEP 6 — Compile bare-metal C programs (3 toolchain fixes needed)
Failures encountered (all recorded, all fixed):
1. `pk` configure failed first: `riscv64-elf-ld: cannot find crt0.o / -lc / -lgloss` —
   brew's `riscv64-elf-gcc` is `--without-headers`, no newlib. Decision: go freestanding
   for the hart demos (no libc at all); build newlib separately for the pk path (STEP 10).
2. `stdint.h: No such file or directory` (freestanding headers chain to missing newlib).
   Fix: `lab/02-*.c` defines `uint64_t/uint32_t/uint8_t` manually (LP64).
3. `Error: unrecognized opcode 'csrr a0,mhartid', extension 'zicsr' required` —
   GCC 16 is strict: `-march=rv64imac` lacks Zicsr. Fix: `-march=rv64imac_zicsr_zifencei`
   (also updated in `lab/Makefile` `ARCH`).
4. `link.ld:1: syntax error` — `//` comments illegal in ld scripts → `/* */`.
5. `link.ld:15: syntax error` — `.align 8;` is not ld syntax → `. = ALIGN(8);`.
Command: `cd lab && make bare hello`
Result: OK (`BARE_BUILD_EXIT:0`; only benign `RWX LOAD segment` warning).
ELF check (`riscv64-elf-readelf/objdump/nm`):
- `Entry point 0x80000000` = `_start` ✓; `tohost @0x80000498`, `fromhost @0x80004a0` ✓
- `.text.init` (16 B) + `.text` + `.rodata` + `.tohost/.fromhost` + `.data`, RV64 ELF ✓

## STEP 7 — HEADLINE: 4 independent harts run 4 different C workloads
Command: `spike -p4 lab/build/02-four-harts-independent`
Output (verbatim):
```
hart0: sum 1..100 = 5050 (expect 5050)
hart1: 10! = 3628800 (expect 3628800)
hart2: fib(20) = 6765 (expect 6765)
hart3: primes<=50 = 15 (expect 15)
PASS: all 4 independent harts completed
0x00000000000013ba 0x0000000000375f00 0x0000000000001a6d 0x000000000000000f
SPIKE_EXIT:0
```
Result: PASS. Hex cross-check: 0x13ba=5050 ✓, 0x375f00=3628800 ✓, 0x1a6d=6765 ✓, 0x0f=15 ✓.
Repeat with explicit ISA — `spike --isa=rv64imac_zicsr_zifencei -p4 ...` → identical PASS.

## STEP 8 — Evidence the 4 harts are real, separate contexts
a) Device tree: `spike -p4 --dump-dts ... | grep cpu@` → `cpu@0..cpu@3` (4 CPU nodes).
b) Execution log: `spike -p4 -l --log=/tmp/spike-4hart.log ...` (7631 lines, `LOG_EXIT:0`):
   - every line tagged `core N:`; core 1 first appears at line 5003 (= INTERLEAVE
     quantum 5000, `sim.h:77` round-robin — matches the architecture docs).
   - reset ROM visible: `0x1000: auipc/csrr mhartid/ld/jr`, then payload
     `0x80000000: csrr a0, mhartid` (our `_start`), per hart.
   - retired-insn counts differ per workload — core 0: 6770 (collector+print),
     core 1: 68 (factorial), core 2: 137 (fib), core 3: 656 (prime sieve).
   - tail: hart0 `sd a5,468(a4)` (a5=1 → `tohost=1`) then `wfi`. Exit 0.
e) `_start` disassembly (`riscv64-elf-objdump -d`): `0x80000000: csrr a0,mhartid`,
   `lui/addiw/slli` builds `0x80020000`, `slli a1,a0,12; add sp,t0,a1`
   (private stack per hart), `j hart_main` — exactly as designed.
c) Negative control: `spike -p1 lab/build/02-four-harts-independent` → NO output, hangs
   (killed after 8 s timeout). Hart 0 blocks on `done[1..3]` that never arrive —
   proves workers are genuinely required / independent.
d) Second C program: `spike -p4 lab/build/03-hello-each-hart` →
```
hello from hart 0 of 4 (independent hart running C)
hello from hart 1 of 4 (independent hart running C)
hello from hart 2 of 4 (independent hart running C)
hello from hart 3 of 4 (independent hart running C)
all harts said hello: PASS
HELLO_EXIT:0
```
   Ordered via shared `turn` flag. Negative control: `spike -p2 ...` prints hart 0,1
   lines then hangs (harts 2,3 absent) — again proving separate hart contexts.

## STEP 9 — newlib + pk + hosted `printf` demo
- Correct tarball found via directory listing: `newlib-4.5.0.20241231.tar.gz` (9.0 MB,
  first attempt `newlib-4.5.0.tar.gz` was a 196-byte 404 page). Download OK (gzip verified).
- Configure OK (`NEWLIB_CFG_EXIT:0`): `--target=riscv64-elf
  --prefix=/opt/homebrew/Cellar/riscv64-elf-gcc/16.2.0 --disable-nls`.
- `all/install-target-newlib` OK: headers + `libc.a/libm.a` installed for all multilibs
  incl. `rv64imac/lp64` (verified in `$prefix/riscv64-elf/{include,lib/...}`).
- `all-target-libgloss` initially FAILED — root cause: `doc/porting.info` needs `makeinfo`
  (Error 127), NOT a code problem (`crt0.o`, syscall stubs built fine). Earlier
  `multi-do Error 1` was the same doc issue. Fix: `brew install texinfo 7.3_1`.
- libgloss rebuild+install re-running in background (shell sh_0d9438246001GbgNkgZq0aNVev).
  Result: `LIBGLOSS_BUILD_EXIT:0`, `LIBGLOSS_INSTALL_EXIT:0` —
  `crt0.o libgloss.a libnosys.a libsemihost.a ...` present in
  `$prefix/riscv64-elf/lib/rv64imac/lp64/`.
- pk rebuild: `rm -rf third_party/riscv-pk/build && ./scripts/build-pk.sh ~/riscv` → OK,
  installed `$HOME/riscv/riscv64-unknown-elf/bin/{pk,bbl,...}` (+ `libpk.a` etc.).

## STEP 10 — Hosted `printf` demos via pk (final verification from clean rebuild)
Command: `cd lab && make clean && make all` → all 3 binaries build, zero warnings
(only benign ld `RWX LOAD segment` notes on bare-metal links).
- `spike pk build/01-hello-single` → `hello from RISC-V (single-hart test)`, EXIT 0.
- `spike -p4 pk build/01-hello-single` → SAME single line, EXIT 0.
  Confirms STEP 3b prediction from source: pk runs the user program on hart 0 only;
  harts 1–3 park in `boot_other_hart()` WFI. (If you need printf on ALL harts, use
  bare metal + per-hart UART, i.e. STEP 8d — pk is single-hart by design.)
- `spike -p4 build/02-four-harts-independent` → full PASS block (STEP 7), EXIT 0.
- `spike -p4 build/03-hello-each-hart` → 4 ordered hello lines + PASS, EXIT 0.

## STEP 11 — FP benchmark: parallel DGEMM (N=64 double) on 4 harts
File: `lab/04-matmul-fp.c` (freestanding, `-march=rv64imafdc_zicsr_zifencei -mabi=lp64d`,
Makefile target `matmul`). Design: hart0 inits A/B (`A=i+0.5j, B=0.25i-j`), times a
single-threaded reference; sense-reversing barrier over `amoadd` (Zaamo); each hart
computes 16 rows timed by `cycle` CSR; hart0 reports worst-hart cycles, speedup,
checksums. `_start` sets `mstatus.FS` (FP needs it in M-mode bare metal).
Run: `spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp`
Output (verbatim, identical on re-run — deterministic simulator):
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
MATMUL_EXIT:0
```
Result: PASS, near-perfect 4.0× scaling (1876635/469178 = 3.999) — expected: Spike models
no contention/shared-resource timing, so partitioning work 4 ways divides instruction
count by 4 exactly (per-hart counts bit-identical).
Debugging trail (recorded because it matters):
- First attempt with `--isa=rv64imafdc_zicsr_zifencei` HUNG with zero output (5-min timeout).
  Bounded 25-s run with `-l` produced a 57M-line log: hart0 at 53K insns, hart1 at 19M —
  spinning in the barrier because hart0 never arrived.
- Log showed `core 0: exception trap_illegal_instruction, epc 0x80000676` → disassembly:
  `0x80000676: c0002973  rdcycle s2`. Root cause: overriding the default ISA dropped
  `Zicntr` (default is `rv64imafdc_zicntr_zihpm`, `platform.h:7`), and without Zicntr the
  `cycle` CSR read traps. Fix: append `_zicntr` to `--isa`. Lesson: override `--isa`
  withholds whatever you omit — always diff against DEFAULT_ISA.
- Honesty note (also in source header): Spike `mcycle` = retired-insn count (CPI=1), so
  "cycles"/"speedup" here = work distribution, not silicon timing.

## SUMMARY — what "4 independent harts" means in Spike (all verified above)
1. `spike -p4` = 4× `processor_t` (own regs/PC/CSRs/TLB/icache), shared DRAM+bus+CLINT/PLIC,
   round-robin `INTERLEAVE=5000` on one host thread (`sim.cc:364-383`).
2. All harts boot the same payload with `a0=mhartid` → C code branches on `csrr mhartid`
   into per-hart workloads with private stacks; shares only explicit mailbox slots.
3. pk path = easy `printf`, but single-hart (hart 0). Bare-metal path = all 4 harts,
   needs own UART/`tohost` plumbing (provided in `lab/`).
4. Reproduce anytime: `export PATH="$HOME/riscv/bin:$HOME/riscv/riscv64-unknown-elf/bin:$PATH"`,
   `cd lab && make all`, then the four `spike ...` commands in STEP 10.
   New shells also need the PATH (or add it to `~/.zshrc`).

## VERIFICATION (2026-09-29) — full re-check, everything reproduces
- `cd lab && make clean && make all` → all 4 binaries build, zero errors/warnings
  (only benign ld `RWX LOAD segment` notes).
- All 5 runs reproduce logged outputs exactly (matmul cycle counts bit-identical:
  single=1876635, per-hart=469178, speedup 3.999).
- Log structure checked: STEPs 0–11 + SUMMARY in chronological order; STEP 3b moved
  back after STEP 3; stale cross-refs (STEP 7→10, Makefile targets) fixed.

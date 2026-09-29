# HANDOFF — standalone Hart (Steps 2–7 code-complete, driver rebuild pending)

## State

- `third_party/riscv-isa-sim` (@`0bff121`, v1.1.1-dev) carries local
  modifications implementing plan §16–19 Steps 2–7. Full in-tree `make -j`
  passes; stock `spike` runs 02/03/04 with reference-identical output;
  `--log-commits` smoke-tested OK. Nested `git diff` saved at
  `standalone-hart/patches/standalone-hart.patch` (14 files, +297/−172).
  **Re-apply with:** `git -C third_party/riscv-isa-sim apply
  ../standalone-hart/patches/standalone-hart.patch` on a fresh @`0bff121`
  checkout (note: patch was taken with `git diff`, paths are `riscv/...`;
  apply from the `third_party/riscv-isa-sim` dir).
- What changed in-tree: new `riscv/hart_if.h` (`HartConfig`, `PhysBusIf`,
  `IrqIf`, `DebugIf`, `LoggerIf`, `FileLoggerIf`, `StreamLoggerIf`);
  `mmu_t` takes `PhysBusIf*` (+ scalars, no `sim.h`/`cfg.h` includes);
  `processor_t` takes `(HartConfig, PhysBusIf*, IrqIf*, DebugIf*,
  LoggerIf*)`, no `sim`/`cfg` members, no `abstract_device` base, no
  `FILE*`/`sout_`, `unique_ptr` mmu/disassembler/extensions, `raise_irq`/
  `clear_irq`/`tick_time`/`msip`, `request_debug_halt`, `get_symbol`→null;
  `execute.cc` halt block + commit printer (ostringstream→`LoggerIf`);
  `wfi.h` uses `get_config().wfiAsNop`; `csr_init.cc` uses
  `get_config().triggers`; `clint.cc`/`plic.cc` use the new IRQ API
  (friendship removed); `sim_t` implements `PhysBusIf` (+`tlb_shootdown`
  fan-out, per-Hart `HartConfig`, `proc_logger`); `debug_module.cc` uses
  `request_debug_halt`; `spike-log-parser.cc` uses the new ctor;
  `dts.h` includes `cfg.h` directly; `mmu.h` gained public
  `flush_tlb_ppn`.
- Outer `standalone-hart/` migrated to the new API (`MinimalBus`,
  `HartConfig`, extended `--selftest`) but **does not build yet** (see
  blocker). `make check` not yet re-run after migration.

## Blocker and fix (do this first)

`standalone-hart` build fails with `SYS_futex was not declared` because
`-I third_party/riscv-isa-sim/fesvr` lets `fesvr/syscall.h` shadow the
system `<syscall.h>` pulled in by libstdc++ `<memory>` (C++20).
Nothing outer needs fesvr headers anymore (`processor.h` dropped its
`memif.h` include), so: **remove `-I$(SPIKE)/fesvr` from
`standalone-hart/Makefile`**, then:

```
cd standalone-hart && make clean && make check
```

`make check` must print SELFTEST PASS + `CHECK PASS: 02 + 03 + 04`, with
02/03 output byte-identical to `4-hart-implementation/*results.md`
(04: cycles 1876637/469180, speedup 3.999).

## Then finish

1. Re-verify stock `third_party/.../build/spike -p4` on the three lab ELFs.
2. Regenerate the patch (`git -C third_party/riscv-isa-sim diff >
   standalone-hart/patches/standalone-hart.patch`).
3. Update `standalone-hart/README.md` status + this file (or delete it),
   and mark `STANDALONE-HART-PROMPT.md` complete.

## Environment (all user-space, no sudo)

- Toolchain: `$HOME/riscv-env` (`riscv64-unknown-elf-gcc` 10.2.0,
  `dtc` 1.6.1; `toolbin/as`, `toolbin/ld` symlinks for the GCC-10 driver).
- Boost dev libs: `$HOME/riscv-env/boost/usr/lib/x86_64-linux-gnu`
  (export `LD_LIBRARY_PATH` + `LDFLAGS=-L...` + `--with-boost-libdir=...`).
- Lab ELFs: `4-hart-implementation/lab/build/` (git-ignored; rebuild with
  `make ARCH=rv64imac ARCH_FP=rv64imafdc bare hello matmul` under the
  cross `PATH`).
- Known quirk: `third_party/.../build` `make install` fails on softfloat
  headers — copy `spike`/`spike-dasm`/`spike-log-parser`/`elf2hex` manually.

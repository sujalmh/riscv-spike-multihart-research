# Spike Hart Architecture — Complete Findings and Standalone (Plug-and-Play) Plan
### For reuse as an independent CPU Hart in a custom Non-Volatile Memory simulator

> Repository analyzed: `riscv-software-src/riscv-isa-sim` @ `1e05dda` (`VERSION 1.1.1-dev`).
> Implementation citations re-verified line-by-line against `1e05dda` (15 Sep 2026).
> Analysis method: source-level tracing of constructors, ownership (`new`/`delete`), references, and per-instruction call paths. No assumption that `processor_t` is the Hart boundary.
> Prior scratch notes: `whiteboard.md` in this folder.
> Evidence notation: **[V]** verified in this repo version (`file:line` given) · **[S]** RISC-V specification fact · **[I]** architectural interpretation.

---

## Table of contents

1. [What Spike is](#1-what-spike-is)
2. [What a Spike Hart actually is](#2-what-a-spike-hart-actually-is)
3. [Hart internal architecture](#3-hart-internal-architecture)
4. [Block diagram](#4-block-diagram)
5. [Instruction execution path](#5-instruction-execution-path)
6. [Architectural state](#6-architectural-state)
7. [Memory subsystem](#7-memory-subsystem)
8. [ISA and specification coverage (this version)](#8-isa-and-specification-coverage-this-version)
9. [Control, traps, interrupts, debug](#9-control-traps-interrupts-debug)
10. [Multi-Hart architecture](#10-multi-hart-architecture)
11. [Machine vs Hart boundary](#11-machine-vs-hart-boundary)
12. [Interfaces](#12-interfaces)
13. [Lifecycle](#13-lifecycle)
14. [Specification sheet](#14-specification-sheet)
15. [What prevents plug-and-play today](#15-what-prevents-plug-and-play-today)
16. [Standalone Hart plan — what must be done](#16-standalone-hart-plan--what-must-be-done)
17. [NVM-simulator integration guide](#17-nvm-simulator-integration-guide)
18. [Key source files](#18-key-source-files)
19. [Recommended standalone interface (copy-paste starting point)](#19-recommended-standalone-interface-copy-paste-starting-point)

---

## 1. What Spike is

**[V]** `README.md:1-10`: "Spike, the RISC-V ISA Simulator, implements a functional model of one or more RISC-V harts."

- **Purpose [V+I]:** golden ISA reference, software bring-up target, compliance testing. It boots ELF/BBL/Linux through HTIF and runs RISC-V code correctly at the architectural level.
- **Level of simulation [V]:**
  - Functional/architectural, not cycle-accurate, not timed. `processor_t::step(n)` executes *n instructions* (`riscv/execute.cc:206-360`). `state.minstret/mcycle.bump(instret)` models CPI = 1 (`execute.cc:353-356`).
  - Memory is functionally coherent host DRAM plus *simulator-performance* TLB/icache memoization (`riscv/mmu.h:402-417`). There is no modeled cache hierarchy, interconnect timing, or coherence protocol.
  - Single host thread, round-robin Hart interleaving with quantum `INTERLEAVE = 5000` (`riscv/sim.h:77`, `riscv/sim.cc:364-383`).
  - Sequentially consistent by construction (`README`: conformance to RVWMO and RVTSO because it is sequentially consistent).
- **Machine model [V]:** `class sim_t : public htif_t, public simif_t` (`riscv/sim.h:30`) owns Harts + bus + DRAM + CLINT/PLIC/UART/boot-ROM + debug module + HTIF/fesvr + DTB/DTS + `cfg_t`. `spike_main/spike.cc:493-586` parses CLI, builds memories, constructs `sim_t`, calls `run()` → `htif_t::run()` poll loop → `sim_t::idle()` → `step(INTERLEAVE)`.

**Takeaway [I]:** Spike answers "what does the program do architecturally?" It cannot answer "how many cycles, what stalls, what NVM latency effects?" Any timing/persistence modeling must be added by your simulator outside the Hart.

---

## 2. What a Spike Hart actually is

**[S]** A RISC-V Hart is a hardware thread: independent fetch/execute unit with its own registers, PC, CSRs, privilege state, sharing physical memory and interrupt fabric.

**[V] Do not equate Hart with `processor_t`.** `riscv/processor.h:234-436` defines `processor_t`, but its constructor proves it is only the hub (see `riscv/processor.cc:33-86`):

```cpp
processor_t(isa_str, priv_str, cfg, sim, id, halt_on_reset, log_file, sout_)
  : isa(...), cfg(cfg), sim(sim), ... TM(cfg->trigger_count)
{
  VU.p = this; TM.proc = this;                                 // :45-46
  // HAVE_INT128 gate: V, and Zacas on RV64, abort without __int128 (:48-58)
  VU.VLEN/ELEN/TE/vlenb = isa.*;                               // :60-64
  mmu = new mmu_t(sim, cfg->endianness, this, cfg->cache_blocksz); // :66 owned
  set_pmp_granularity/num(cfg->*); set_max_vaddr_bits(0);      // :68-71
  set_impl(IMPL_MMU_ASID/VMID, true);                          // :72-73
  if (Smaia/Ssaia) imsic = make_shared<imsic_t>(...);          // :76-77 per-Hart
  reset();                        // :79 — self-reset BEFORE tables exist
  register_base_instructions();   // :81
  disassembler = new disassembler_t(&isa);                     // :83 owned
  for (X in isa) register_extension(find_extension(X)());      // :84-85
}
```

**True single-Hart unit [V+I]:**

```
processor_t
+ state_t                      (processor.h:79-231, member :380)
+ mmu_t per-Hart instance      (mmu.h:394-422, new'd processor.cc:66)
+ CSR file (~100 shared_ptr)   (csr_init.cc:23-641, csrs.h:30-1105)
+ vectorUnit_t VU              (vector_unit.h:87-327, processor.h:431)
+ triggers::module_t TM        (triggers.h, processor.h:432)
+ disassembler_t*              (disasm/disasm.cc, processor.cc:83)
+ imsic_t (iff Smaia/Ssaia)    (processor.cc:76-77, processor.h:435)
+ extension_t* plugins         (extension.h, processor.h:378)
+ entropy_source es (Zkr)      (processor.h:425)
+ icache/TLB/pte-cache inside mmu (mmu.h:402-417)
```

`processor_t` alone cannot fetch, translate, decode, trap, or tick without `simif_t* sim` (`processor.h:376`), `const cfg_t* cfg` (`:374`), `isa_parser_t isa` (`:373`), and `mmu_t* mmu` (`:377`). Every `step()` dereferences `mmu → sim->addr_to_mem / mmio_*`.

---

## 3. Hart internal architecture

### 3.1 Subsystems and responsibilities [V]

| Subsystem | Source | Responsibility |
|---|---|---|
| `processor_t` control | `processor.h:234-436`, `processor.cc`, `execute.cc` | Owns/coordinates everything; `step(n)`, `take_trap (:405-551)`/`take_interrupt (:290-337)`, `decode_insn (:678-687)`/`build_opcode_map (:696-722)`, `put/get_csr`, `halt_request` (`:350-354`), MMIO-slave MSIP (`load :805-819`, `store :821-833`, `size=PGSIZE :836-839`) |
| `state_t` | `processor.h:79-231` | `pc, XPR, FPR, prv/prev_prv/v/prev_v, in_wfi, debug_mode, single_step, serialized, elp, critical_error, csrmap + ~80 typed handles, minstret/mcycle/time, commit logs` |
| `mmu_t` + TLB/icache | `mmu.h:96-640`, `mmu.cc` | Fetch/load/store/AMO, Sv32/39/48/57 + stage-2, PMP/sPMP, TLB-256×3 + icache-4096 + pte-cache-251 (simulator perf only) |
| CSR file | `csrs.h`, `csrs.cc` (2613 lines), `csr_init.cc` | ~40 `csr_t` subclasses with `proc/state` back-pointers; permission/priv/virtualization masking |
| Decode + execute | `decode.h`, `decode_macros.h`, `encoding.h`, `opcodes.h`, `insn_template.cc`, `insns/*.h` (1588 files), `riscv.mk.in` | `insn_t` extractors, `MATCH/MASK` tables, generated `fast/logged × rv32/64 × i/e` functions, `WRITE_RD/RS1/require_*` semantics |
| Vector unit | `vector_unit.h/.cc`, `v_ext_macros.h`, `insns/v*.h` | `VLEN/ELEN/TE, vl/vtype/vlenb/vxrm/vstart`, regfile, `set_vl`, matrix `zvt*` |
| FPU | `insns/f*.h` + `softfloat/*` (272 files) | Berkeley SoftFloat `f16/32/64/128/bf16`, `fflags/frm/fcsr` |
| Triggers | `triggers.h/.cc`, `debug_defines.h` | Sdtrig `mcontrol/icount/itrigger/etrigger/mcontrol6` × `trigger_count` (default 4, `cfg.cc:48`) |
| IMSIC files | `imsic.h/.cc`, `processor.h:435` | Per-Hart interrupt files iff `Smaia/Ssaia` |
| Extensions | `extension.h`, `extensions.cc`, `rocc.h/.cc`, `customext/` | `register_extension/find_extension` (dlopen), RoCC `custom0-3`, custom CSRs/insns |
| Disassembler | `riscv/disasm.h`, `disasm/disasm.cc`, `disasm/isa_parser.cc` | ISA-gated disassembly; owns `isa_parser_t` truth |
| Entropy | `entropy_source.h`, `processor.h:425` | `Zkr` seed source |
| Config/identity | `isa`, `cfg*`, `sim*`, `id/xlen/max_vaddr_bits/n_pmp` | Borrowed machine/ISA context; `hartid` identity |

### 3.2 Ownership and dependencies [V]

- `spike.cc` owns `sim_t` (stack), `mems` (`new mem_t`/`delete`), `jtag_dtm`, caches (`spike_main/spike.cc:493-586`).
- `sim_t` owns `procs[]` (`new`/`delete`, `sim.cc:107-112,214-217,345-348`), `debug_mmu` (`new`/`delete`, `sim.cc:103,349`, `proc=NULL`), `devices[]` (`shared_ptr` via `dev_ptr`, `sim.cc:307-336,388-391`; factories must run after Harts, `:306`), `debug_module` (value, deliberately after `procs`, `sim.h:175-178`), `bus` (value, raw-pointer registry with overlap/overflow validation, `devices.cc:23-47`). It borrows `cfg`, `mems` (freed by `spike.cc:588-589`), `remote_bitbang` (unique_ptr in `spike.cc:557-563`), `socketif` (raw `new`, `sim.cc:78-81` under `HAVE_BOOST_ASIO`, never deleted — leak).
- `processor_t` owns `mmu`, `disassembler` (`delete processor.cc:101-102`); embeds `state/VU/TM` (back-pointers `VU.p/TM.proc :45-46`); shares `imsic`; **leaks** `custom_extensions*` (`:88-103`, never deleted — plugin lifetime = process); borrows `sim/cfg`.
- `csr_t(proc,addr)` holds `processor_t* + state_t*` back-pointers (`csrs.h:30-75`); `mmu_t(sim,proc)` borrows both (`mmu.h:395-396`).
- Encapsulation is broken by design: `friend mmu_t, clint_t, plic_t, extension_t` (`processor.h:413-416`) — devices backdoor-write Hart `mip` directly (CLINT MSIP/MTIP at `clint.cc:85,115-118`, PLIC MEIP/SEIP at `plic.cc:128-134`, APLIC at `aplic.cc:99-113`, IMSIC at `imsic.cc:81-93`, UART at `ns16550.cc:115-127`, all via `backdoor_write_with_mask`, `csrs.h:396`/`csrs.cc:970-972`).

---

## 4. Block diagram

```
┌──────────────────────── SPIKE HART COMPLEX ────────────────────────┐
│ processor_t (control: step/trap/decode/halt_request)               │
│ ┌───────────┐ ┌──────────────┐ ┌──────────────┐ ┌────────────────┐  │
│ │ EXECUTION │ │ ARCH STATE   │ │ MEMORY (per- │ │ ISA / CONFIG   │  │
│ │ decode_   │ │ state_t: pc, │ │ Hart)        │ │ isa_parser_t,  │  │
│ │ insn,     │ │ XPR/FPR, prv │ │ mmu_t: icache│ │ cfg*, misa,    │  │
│ │ opcode_map│ │ /v, CSRs,    │ │ TLB×3, pte$  │ │ xlen, vaddr_   │  │
│ │ insns/*.h │ │ mip/mie,time │ │ walk/s2xlate │ │ bits, n_pmp    │  │
│ └───────────┘ └──────────────┘ └──────────────┘ └────────────────┘  │
│ ┌───────────┐ ┌──────────────┐ ┌──────────────┐ ┌────────────────┐  │
│ │ FP/VECTOR │ │ DEBUG/TRIG   │ │ EXTENSIONS   │ │ OBSERVE / LOG  │  │
│ │ softfloat │ │ TM,dcsr/dpc, │ │ extension_t* │ │ disassembler,  │  │
│ │ VU, fflags│ │ single_step, │ │ rocc, imsic, │ │ log_file,      │  │
│ │ /frm      │ │ halt_request │ │ es (Zkr)     │ │ commit logs    │  │
│ └───────────┘ └──────────────┘ └──────────────┘ └────────────────┘  │
└──────────────────────────────┬─────────────────────────────────────┘
                               │ simif_t narrow waist (simif.h:14-38)
         ┌─────────────────────▼──────────────────────────────────┐
         │ MACHINE (sim_t): bus, DRAM, CLINT/PLIC/APLIC/UART,     │
         │ boot-ROM, debug_module + debug_mmu, HTIF, DTB, cfg     │
         └────────────────────────────────────────────────────────┘
```

---

## 5. Instruction execution path

Traced path: `sim_t::step → processor_t::step(n)` (`execute.cc:206-360`) → `mmu_t::fetch` → `decode_insn` → `insn_func` → `mmu::load/store + csr::read/write` → `take_trap/take_interrupt` → `advance_pc/serialize`.

1. **Reset/boot.** `state_t::reset (`processor.cc:105-133`: pc = DEFAULT_RSTVEC 0x1000, prv=M, elp=NO_LP_EXPECTED) + `processor_t::reset (`:155-178`: flush, conditional VU reset, PMP-allow, guarded `sim->proc_reset` at `:176-177`). `sim_t::reset` itself only installs the ROM when a device tree is enabled (`sim.cc:512-516`); Hart resetting happens in the constructor (`:79`) and on the device-tree path (`sim.cc:253`). `sim::set_rom (:443-486)` plants an 8-word `reset_vec` (`auipc/addi/csrr mhartid/lw-or-ld/jr` + start-pc words + DTB, 4K-aligned) as an owned `rom_device_t` (`:484-485`); start PC = `cfg.start_pc[0]` else ELF entry (`:447`).
2. **Halt poll.** `!debug_mode && halt_request == REGULAR/GROUP/halt_on_reset → enter_debug_mode` (`execute.cc:210-219`; `processor.cc:383-393`: `debug_mode, prv=M, dpc=pc, pc=DEBUG_ROM_ENTRY 0x800`); `halt_on_reset` is consumed (cleared) on use (`:216`).
3. **Interrupt poll.** `take_pending_interrupt() = take_interrupt(mip & mie)` (`processor.h:402`) with M→HS→VS priority (order MEI,MSI,MTI,SEI,SSI,STI,SGEI,VSEI,VSSI,VSTI,LCOF, nonstandard highest; `select_an_interrupt_with_default_priority :258-288`), `mideleg/hideleg` with `hsdeleg` ORing in `nonvirtual_sip`, AIA `vstopi`; VS level only when `v` (`:323-328`); `check_if_lpad_required` (Zicfilp, `:581-588`).
4. **Fetch + translate.** Slow path: `mmu->load_insn(pc)`, which always refills (`mmu.h:353-355`). Fast path: `_mmu->access_icache(pc)` (`:343-351`: `tag==addr` else `refill_icache = fetch_insn + decode_insn`, `:323-341`). `fetch_insn (:536-566)` + `fetch_slow_path (mmu.cc:105-141)`: TLB → `translate (:71-91) → walk (:689-808) → s2xlate (:565-658)` on miss → `sim->addr_to_mem` (`memcpy`) or `sim->mmio_fetch` else fault → trigger check.
5. **Decode.** `decode_insn (processor.cc:678-687)` linear `(bits & mask) == match` over `opcode_map[bits % 128]` (128 buckets, `:397`), relying on the catch-all illegal instruction (`:799-800`); overlap-first registration (`:776-796`) + `insn_template.cc:6-98` (8 variants per insn: `fast/logged × rv32/64 × i/e`; E variants constrain registers `<16` via `CHECK_REG`, `:55-56`).
6. **Execute.** `execute_insn_fast (:161-163)` / `logged (:164-197)` → `insns/*.h` body via `decode_macros.h` (`WRITE_RD :24`, `require_extension :180`, `set_pc` macro `:242-259`). Template `PROLOGUE` computes `sext_xlen(pc+len)` with a `Zca` assumption (`insn_template.cc:8-10`); `EPILOGUE` traces and returns (`:12-14`). FP → SoftFloat; vector → `v_ext_macros` + `vector_unit.cc`. Mid-vector faults print only if a vector write was logged (`:180-190`).
7. **Retire/update.** Regfile (`NXPR=32`, `decode.h:22`, x0 hardwired), FPR/VRF, CSR (`csrs.cc` + commit log), memory (`load/store_slow_path`, `mmu.cc:240-413`: PMP, misalign split at page boundary, `log_mem_read/write`, tracer hooks; shadow-stack violations fault as access faults), `advance_pc` (`execute.cc:228-240`: `invalid_pc`, `PC_SERIALIZE_BEFORE/AFTER`, else `state.pc=pc`).
8. **Trap/interrupt/debug.** `catch(trap_t) → take_trap (:315-338)`: debug redirect (`DEBUG_ROM_ENTRY/TVEC`), VS/HS/M delegation (`hsdeleg` ORs in `nonvirtual_sip :439`, `SDT` via handler's own `sstatus :446-455`, `HVICTL/VTI` gated on SSAIA+H `:456-463`, VS cause remap + dual-`DTE` gate `:464-482`, HS `hstatus` H-guarded `:483-510`, M `RNMI→0` + `DOUBLE_TRAP/mtval2` + `mstatush/tcontrol :511-550`). `critical_error` → debug entry (`CETRIG ? EXTCAUSE_CRITERR : HALT`, `:320-329`); trigger-before-step priority (`:330-337`); `catch(matched_t)` → `take_trigger_action(action,address,pc,gva)` with no-retire rule (`:339-346`); `catch(trap_debug_mode)` → `SWBP` (`:347-350`). WFI (`insns/wfi.h`, `in_wfi`) returns from `step` entirely (`:274-275`), wakes on any pending interrupt (`processor.cc:310-311`).
9. **Counters.** `serialize (:352-358)`: `minstret/mcycle.bump(instret)` unless `MCOUNTINHIBIT_IR/CY` — with the source comment "Model a hart whose CPI is 1" (`:355`); `n -= instret`.

**Why two paths [V+I]:** fast (`:295-313`) chains `icache.next` with in-place next-pointer fixup (`execute.cc:303-304`), skipping per-insn `load_insn/disasm/trigger/counter` checks — host-speed optimization. Slow (`:251-293`) is taken when `slow_path():199-203` (`debug || single_step != STEP_NONE || debug_mode || log_commits || histogram || in_wfi || icount-trigger`) and is the only observably correct path for debugging, tracing, triggers, and WFI. `refill_tlb` also refuses to cache when `in_mprv() || !pmp_homogeneous(base,PGSIZE) || (proc && log_commits)` (`mmu.cc:452-455`); `register_memtracer` likewise flushes (`mmu.cc:810-814`).

---

## 6. Architectural state

| Category | State [V] | Architectural vs simulator [I] |
|---|---|---|
| PC + control | `state.pc (:85)`, `serialized (:208)`, `single_step STEP_NONE/STEPPING/STEPPED (:212-216)` | PC arch; others sim/debug machinery |
| Integer | `XPR regfile<NXPR=32> (:86)` — 31 writable regs, 15 if RV32E (E variants enforce `reg < 16` via `CHECK_REG`, `insn_template.cc:55-56`); x0 hardwired | Arch |
| Priv/virt | `prv/prev_prv (:91-92)`, `prv_changed/v_changed`, `v/prev_v (:95-96)`, `elp (:225, Zicfilp)` | Arch |
| Interrupt | `mip/mie` + proxies, `mideleg/medeleg`, `in_wfi (:97)`, `mvien/mvip/hvictl/vstopi` | Arch; `in_wfi` microarchitecturally visible |
| CSRs | `csrmap (:90)` + ~80 typed handles (`misa/mstatus/mepc/mtvec/mcause/minstret/mcycle/satp/dpc/dcsr/tselect/mseccfg/pmpaddr/menvcfg/mstateen/time/stimecmp/ssp/mireg…`) | Arch (see §8) |
| FP/vector | `FPR (:87)`, `fflags/frm (:177-178)`, `vxsat (:180)`, `VU (VLEN/ELEN/TE/vl/vtype/vlenb/vxrm/vstart/regfile)` | Arch |
| Translation | `satp/vsatp/hgatp`, PMP cfg/addr **plus sim-only** `mmu.icache/TLB/pte_cache/reverse_tags/load_reservation (mmu.h:398-422)` | CSRs arch; caches/reservation sim |
| Counters/time | `minstret/mcycle`, `mevent[29]`, `mcountinhibit/mcounteren/scounteren`, `time/time_proxy` | Arch |
| Debug | `debug_mode (:167)`, `dpc/dcsr/tdata/tcontrol/scontext/mcontext`, `halt_request (:350-354)`, `TM` | `dcsr/dpc/t*` arch (Sdext/Sdtrig); `halt_request/TM.proc` sim |
| Commit log | `log_reg_write/log_mem_read-write/last_inst_priv-xlen-flen (:218-223)`, `log_commits_enabled (:385)` | Pure sim (co-simulation) |
| Diagnostics | `pc_histogram (:400)`, `last_pc/bits/executions`, `histogram_enabled/debug/log_file/sout_` | Pure sim |

---

## 7. Memory subsystem

- **Golden rule [V]:** "main memory is always accessed via the mmu" (`processor.h:377` comment). Instruction bodies call `MMU.load/store/amo/fetch` (`decode_macros.h:14-26`).
- **MMU [V]:** `mmu_t` (`mmu.h:96-592`): `load<T>/store<T>`, guest/shadow, acquire/release, AMO/CAS, `cbo`, LR/SC reservation (`:269-304`), `fetch_insn/load_insn/access_icache/refill_icache`, `translate/walk/s2xlate/pte_load-store`.
- **TLB/caches [V+I]:** `ICACHE 4096` (`mmu.h:306`), `TLB 256×3` (`:405,412-414`, flags `CHECK_TRIGGERS/TRACER/MMIO :408-411`), `PTE$ 251` (`:416-417`), `reverse_tags` bloom (`:419-421`), per-access tracer hooks (`mmu.h:372,397`) — **memoization for host speed, not modeled hardware**. Refill skipped if `in_mprv || !pmp_homogeneous || log_commits`. Flushed on reset, `sfence/hfence/sinval`, CSR writes.
- **Virtual memory [V]:** `decode_vm_info (mmu.h:602-638)` over `SATP_MODE_*/HGATP_MODE_*`: `Sv32` (RV32), `Sv39/48/57/64` (RV64), `Sv32x4/39x4/48x4/57x4` stage-2; `walk (mmu.cc:689-808)`: `readvirt satp` (`:697`), shadow-stack access handling (`:700-706`), bare passthrough (`:708-709`), `svukte_fault()` gate (`:711-713`), `SUM/MXR` with MXR ORed across virt states (`:715-717`), non-canonical demoted to zero levels → fault (`:719-724`), per-level `s2xlate` PTE addressing (`:732`), `PBMTE/ADUE/SSE` from `menvcfg` vs `henvcfg` (`:735-737`), `RSVD/SVRSW60T59B/SVNAPOT/PBMT` gates (`:741-749`), table discipline (`:751-754`), U/SUM/validity incl. shadow-stack pages (`:755-772`), NAPOT placement + PPN alignment (`:763-766`), permission with MXR/SSE (`:776-779`), `A/D` via `ADUE` with second-stage D propagation (`:781-794`), fake-leaf synthesis (`:796-803`) + final `s2xlate`, else fault (`:807`).
- **PMP [V]:** `max_pmp = 64` (`processor.h:172`), 16 regions by default (`cfg.cc:42`; device-tree path uses the FDT value, defaulting to 0, `sim.cc:219-223`); `TOR/NA4/NAPOT`; `mseccfg (RBL/MML/MMWP)`; ePMP/sPMP/deleg. Checked in `pmp_ok/spmp_ok (mmu.cc:515/536)`, looked up in `pmp_lookup (:487)`; PTE loads PMP-checked; debug-module region gated by `is_debug_module_access`.
- **Physical + MMIO + bus [V]:** `sim_t::addr_to_mem (sim.cc:488-503)`: page-granular, `addr_to_mem_cache`, `bus.find_device(page, PGSIZE)` (full containment required, `devices.cc:70-97`) + `dynamic_cast<abstract_mem_t*>` (`devices.h:48-54`) → `contents()` else `NULL` = MMIO; unmatched addresses fall to the bus fallback device (`devices.h:21-22,34`). `mmio_load/store (:429-441`, overflow-guarded `:431)` → `bus.load/store (devices.cc:49-61)`. `mem_t` (`devices.h:56-73`) is a sparse `map<ppn,char*>` with `calloc`-on-touch (`devices.cc:137-144`); `rom_device_t` (`devices.h:37-46`) is a byte vector. Fixed map `platform.h:9-32`: `DEBUG 0x0/0x1000, CLINT 0x2000000, PLIC 0xc000000, UART 0x10000000, DRAM 0x80000000`.
- **Hart↔machine [V]:** Hart never touches DRAM/devices directly — always `sim->addr_to_mem` fast `memcpy` or `sim->mmio_*` bus route.

---

## 8. ISA and specification coverage (this version)

Spec versions are as claimed by `README.md:12-86` **[V]**; behavior verified in `disasm/isa_parser.cc:82-245` (singles `:83-94`, combos `:247-252`, post-checks `:404-452`, priv `:454-470`), `csr_init.cc:23-641`, `insns/` (1588 files, 473 `v*`) **[V]**; semantics are **[S]**.

| Capability | Repo truth | Implementation |
|---|---|---|
| RV32I/RV64I v2.1, RV32E/RV64E v1.9 | [V] | `isa_parser.cc`, `insn_template` rv32/64×i/e |
| Priv M/S/U (v1.11), H v1.0, Sdext/Sdtrig v1.0-STABLE, Smrnmi | [V] | `platform.h:8`, `isa_parser.cc:454-470`, `processor.cc:339-361,405-551` |
| M v2.0, A v2.1 (`A→zaamo+zalrsc`) | [V] | `insns/m*.h/a*.h/amo*.h/lr-sc.h` |
| F/D/Q v2.2, Zfh/min v1.0, Zfa, Zfinx | [V] | `insns/f*.h` + `softfloat/*` (272 files) |
| C v2.0 (`C→zca`) + Zca/cb/cd/ce/cf/cmp/cmt/cmop | [V] | `pc_alignment_mask (processor.h:315-318)`; overlaps at registration (`processor.cc:776-796`, `overlap_list.h`, 84 entries: `c_f*/ZCF`, `cm_*/ZCMP/ZCMT`, `c_ebreak/jalr/ZCA`, `lpad/ZICFILP`, `ss*/ZICFISS`, `c_mop/ZCMOP`, RV64 `P`) |
| B v1.0, Zbkb/bkc/bkx, Zknd/ne/nh/sed/sh, Zkr | [V] | `insns/z*.h`, `entropy_source.h`, `seed CSR` |
| V v1.0 (**requires 64-bit host**, `README:26`), Zve*/Zvl*, Zvfh/fbfa/crypto, Zvt* matrix | [V] | `vector_unit.h/.cc`, `insns/v*.h` (473 files), `processor.cc:60-64`; without `__int128` the constructor aborts on V (and on Zacas/RV64) (`processor.cc:48-58`) |
| P v0.9.2 (0.x = pre-freeze numbering) [I] | [V] | `insns/p*.h`, `p_ext_macros.h` |
| Zaamo/Zalrsc/Zabha/Zacas/Zawrs/Za64rs/Za128rs/Zmmul | [V] | `isa_parser.cc:113-121` |
| Zicfiss/Zicfilp (`ssp`, `elp`, `lpad`) | [V] | `processor.cc:367-368,581-596`, `csr_init.cc:432-435`, `encoding.h:1363 (MASK_LPAD)` + `:4882 (lpad)` |
| Zicbom/bop/boz (`cbo.*`) | [V] | `cbo.clean/flush` require `ZICBOM` + `menvcfg.CBCFE`, `cbo.inval` + `CBIE`, `cbo.zero` requires `ZICBOZ` + `CBZE` (`insns/cbo_*.h:1-3`), via `mmu.h:237-267` |
| Svnapot/pbmt/inval/adu/ade, Svukte, Svinval | [V] | `mmu.cc:walk (:689-808)` / `s2xlate (:565-658)`, `*envcfg` PBMTE/ADUE/SSE selection (`mmu.cc:735-737`) |
| Smstateen, Smepmp/Smpmpmt/deleg, Sspmp, Smdbltrp/Ssdbltrp (`MDT` at `processor.cc:521-530`), Sscofpmf v0.5.2, Smaia/Ssaia, Ssqosid | [V] | `csrs.h`, `csr_init.cc:299-335,572-640`, `aplic/imsic/plic.cc`, `README:47-52` |
| Zifencei/Zicsr/Zicntr (empty `enables` — always-on/unmodeled) | [V] | `isa_parser.cc:102-107` |
| X-custom + RoCC `custom0-3` (`0x0b/0x2b/0x5b/0x7b`, `rocc.h:27-30,62-65`) + `REGISTER_EXTENSION` dlopen | [V] | `extension.h:28-31`, `extensions.cc:19-46` (`find_extension`), `rocc.h/.cc`, `customext/` (`cflush.cc`, `dummy_rocc.cc`) |

Caution **[V+I]**: symbols with empty `enables` (`Zkt :151`, `Zvkt :206`, `Svvptc :244`, `Ziccif :107`, `Zicbop :169`, `Ziccamoa :170`, `Ziccrse :172`, `Zve32x/…` via `implies` only, `isa_parser.cc:78-81`) impose no Hart behavior change in this version — do not claim them as supported. (`Zimop/Zcmop` are **not** in this class: they carry `EXT_ZIMOP/ZCMOP` at `:231-232`.) Note a real discrepancy: `README` claims `Zvkt` (`:76`) and `Zicbop` (`:36`) as v1.0, yet the parser gives them no enablement and (for `Zicbop`) no dedicated file — prefetch hints are implemented via `riscv/insns/ori.h` unconditionally (`ls riscv/insns/prefetch*.h` is empty) — accepted in `--isa` strings but unenforced. Enforcement is otherwise dual: decode-time overlap gating (`processor.cc:776-796`) and execute-time `require_extension(EXT_*)` (e.g. `insns/cbo_clean.h:1`); non-overlap insns are all registered (`:789-796`) and trap via `require` if ext off. New instructions: `insns/<name>.h` + `opcodes.h` + `riscv.mk.in` (`README:149-167`; `insn_list.h` rule at `riscv.mk.in:1859`; 1646 `DECLARE_INSN`s in `encoding.h`).

---

## 9. Control, traps, interrupts, debug

- **Privilege transitions [V]:** `legalize_privilege (:339-350`: no-U→M, HS/S-without-S→U), `set_privilege (:352-361`: TLB flush `:354`, `v = virt && prv != M`), `get_privilege_string (:363-381)`; `take_trap (:405-551)` selects VS (`vstvec` + vectored `4×cause`, `vscause/vsepc/vstval`, cause remap `bit-1`, dual-`DTE` gate `:464-482`) vs HS (`nonvirtual_stvec/…/htval/htinst`, `hstatus` H-guarded `:483-510`) vs M (`mtvec[vectored]`, `DOUBLE_TRAP/mtval2` orig-cause, `mstatush/tcontrol`, `RNMI→0` note `:511-550`, Smdbtrp `MDT` → `critical_error` `:521-530`).
- **Exceptions [V]:** `trap.h` (125 lines: `trap_debug_mode :12-15`, `trap_t :17-41`, `insn/mem_trap :43-71`, macros `:73-101`, causes `:103-123`); cause constants `encoding.h:4352-4373` (misaligned, access, illegal, breakpoint, `ecall_U/S/VS/M`, page/guest-page, double-trap `0x10`, `sw_check`, `hw_error`, `virtual_insn`).
- **Interrupts [V]:** causes `encoding.h:495-506` (MSI/MTI/MEI, SSI/STI/SEI, VSI/VTI/VEI, U, gext/LCOF/RAS); `select_an_interrupt_with_default_priority (processor.cc:258-288)` (nonstandard `>LCOF` highest, then MEI,MSI,MTI,SEI,SSI,STI,SGEI,VSEI,VSSI,VSTI,LCOF); delegation with `hsdeleg` ORing in `nonvirtual_sip` (`:437-444`); VS level only when `v` (`:323-328`); `nmie` from `mnstatus` (`:331`); AIA `vstopi/stopi`. WFI wakes on *pending* even if disabled (`:310-311`).
- **WFI [V]:** `insns/wfi.h` (12 lines: `TW→M`, `VTW`/novirt checks, `in_wfi = !debug_mode`, `serialize()`); slow-path `return` out of `step` (`execute.cc:274-275`); cleared by any pending interrupt (`processor.cc:310-311`), reset (`:116`), debug entry (`:392`).
- **Debug entry [V]:** `enter_debug_mode(cause,extcause) (processor.cc:383-393)`: Zicfilp-aware, `dcsr.update_fields(cause,extcause,prv,v,elp)` (`csrs.h:729`), `elp` cleared, `priv=M`, `dpc=pc`, `pc=DEBUG_ROM_ENTRY (0x800; TVEC 0x808; debug_rom_defines.h:20-21)`; causes `encoding.h:118-124` + `debug_defines.h:422-445`; single-step `STEP_STEPPING→STEPPED→enter_debug_mode(STEP)` with break (`execute.cc:253-264`); trigger actions `ACTION_DEBUG_MODE→HWBP` / `ACTION_DEBUG_EXCEPTION→trap` (`processor.cc:553-574`); critical-error cause chosen by `CETRIG` (`:283-292,:320-329`).
- **External devices → Hart [V]:** CLINT store/load/tick → `backdoor MIP_MSIP/MTIP` (`clint.cc:50,85,115-118`; freq `CPU_HZ/INSNS_PER_RTC_TICK`, `:121-129`); PLIC `context_update → backdoor MEIP/SEIP` (`plic.cc:128-134`, via claim/complete/threshold/set_level `:146/:234/:284/:290`); APLIC (`:99-113`, MSI fan-out at `:115+`); IMSIC (`imsic.cc:81-93`); UART (`ns16550.cc:115-127`); `stimecmp` (`csrs.cc:1881-1885`), `hgeip` (`:2437-2461`); Hart→hart SW IPI via MSIP slave (`processor.cc:805-839`); debug → `halt_request` + ROM handshake (`debug_module.cc:1049-1075`: haltreq→`HR_REGULAR` `:1054-1055`, `ndmreset` resets all `:1071-1075`; `proc_reset :1195-1199`).

---

## 10. Multi-Hart architecture

- **Representation [V]:** `procs: vector<processor_t*>` (dense index) + `harts: map<hartid, processor_t*>` (architectural IDs, may be sparse; `sim.h:86-87`, `sim.cc:107-112,214-217`). IDs from `--hartids` (sorted, duplicates rejected, `spike.cc:288-318,406-408`, default `0..nprocs-1` at `:532-542`) or FDT `reg` (`sim.cc:206-212`); `cfg::{hartids,explicit_hartids,nprocs,max_hartid}` (`cfg.h:91-92,98-99`). PLIC contexts stay contiguous even if IDs are sparse — explicit source comment at `plic.cc:80`.
- **Scheduling [V]:** single-threaded round-robin `sim::step (:364-383)` with slices `min(remaining, INTERLEAVE-current_step)` (`:368`); `yield_load_reservation` on every Hart switch (`:375`); devices ticked **once per full round** with `rtc_ticks = INTERLEAVE/INSNS_PER_RTC_TICK = 50` (`:376-380`; `INSNS_PER_RTC_TICK=100, CPU_HZ=1GHz`, `sim.h:78-79`). `idle()` calls `step(INTERLEAVE)` with `instruction_limit` final-partial + `htif_exit(0)` and `remote_bitbang->tick()` (`sim.cc:518-541`).
- **IDs/boot [V]:** `processor_t::id` (`processor.h:381`), `mhartid` CSR (`csr_init.cc:351`), `reset_vec` reads `mhartid` (`sim.cc:452`), per-Hart `start_pc` override written directly to `state.pc` (`sim.cc:116-120,338-340`, restored in `proc_reset :563-571`).
- **Shared memory [V]:** functionally coherent host DRAM (`memcpy`); no timing model.
- **Synchronization [V]:** LR/SC reservation per-`mmu`, **yielded on every Hart switch** — correct only under Spike's interleaving.
- **Shootdowns — nuanced [V]:** `sfence_vma` (S/TVM/VTVM/novirt checks + `flush_tlb`) and `hfence_gvma/vvma` flush **only the executing Hart's** TLB (`fence` itself is only `flush_icache()`, `insns/fence.h`); software must IPI + remote `sfence`. Separately, **Ziccid** paths loop all Harts (`mmu.cc:129-135,339-345`: `flush_stlb_ppn`) + `reverse_tags`.
- **Cross-Hart IRQ/debug [V]:** any Hart's MMIO store mutates another Hart's `mip/mtimecmp`/`pending` (`clint.cc`, PLIC ctor loop `plic.cc:81`); Hart→hart SW IPI via MSIP slave (`processor.cc:805-839`); halt-groups fan out (`debug_module.cc:243-248`); `ndmreset` resets all (`:1071-1075`).

---

## 11. Machine vs Hart boundary

| Inside Hart | Outside Hart / Machine |
|---|---|
| `processor_t`, `state_t` (pc/XPR/FPR/prv/v/CSRs/counters/logs) | `sim_t`, `bus_t`, `cfg_t`, DTS/DTB |
| Per-Hart `mmu_t` + icache/TLB/pte-cache + `decode_insn/opcode_map` | DRAM `mem_t`, `addr_to_mem_cache`, `mmio_*` handlers |
| CSR file, `isa_parser`, `misa/xlen/vaddr_bits/pmp` snapshot | CLINT (`mtime` shared), PLIC/APLIC/IMSIC-MMIO, UART, boot-ROM, `reset_vec` |
| `VU`, `TM`, `imsic` files, `es`, `extension_t*`, `disassembler` | `debug_module`, `debug_mmu (proc=NULL)`, `jtag_dtm/remote_bitbang/socketif` |
| `take_trap/take_interrupt`, `step`, `halt_request`, `in_wfi`, commit logs | HTIF/fesvr (`tohost/fromhost`, syscall proxy, ELF loader), timers, log infra |

---

## 12. Interfaces

| Interface | Spike form [V] | Fundamental? [I] |
|---|---|---|
| Physical memory | `simif_t::addr_to_mem → char*\|NULL; reservable; mmio_fetch/load/store; is_debug_module_access` (`simif.h:17-24`) | Yes — keep, narrowed |
| Interrupts | Backdoor `mip` writes via `friend clint/plic` + `get_harts()` iteration | No — replace with `raise_irq(hart,cause)` push |
| Timers | `clint.tick(rtc_ticks)` (`clint.cc:102-119`) syncing `state.time` + `MTIP` per Hart (`:115-118`), driven once per full round from `sim::step` (`:376-380`); `INSNS_PER_RTC_TICK/CPU_HZ`; optional real-time mode | Yes — keep as `tick(mtime)` |
| Config | `cfg_t*` borrow + `isa/priv` strings + `platform.h` constants | No — replace with value `HartConfig` |
| Reset/boot | `reset()`, `sim->proc_reset(id)`, `reset_vec`/`start_pc`/DTB | Yes — keep `reset()` + vector, drop DTB |
| Debug | `halt_request` field, `debug_mode`, `debug_module↔proc` back-pointer, DMI/ROM | Yes — keep as `DebugIf`, hide DM internals |
| Inspect/control | `put/get_csr`, `set_privilege`, `get_state/mmu`, `set_pmp/max_vaddr/extension_enable` | Yes — keep |
| Symbols/logging | `sim->get_symbol`, `FILE* log_file/ostream sout_`, `enable_log_commits`, `memtracer`, `MMU_OBSERVE_*` | No — inject `LoggerIf/SymbolIf`, optional |
| Custom | `register_extension/find_extension` dlopen + RoCC | Yes — keep, but own lifetime (`unique_ptr`) |

---

## 13. Lifecycle

```
construction: spike.cc:552-556 sim_t s(...) (after parse_mem_layout :224, make_mems :261,
              hartids default/check :524-542) → sim.cc:44-71 → :107-112 / :214-217 new processor_t(...)
              → processor.cc:33-86 (VU.p/TM.proc, int128 gates, new mmu/disassembler,
                 imsic, reset, register_base, X-loop)
configuration: set_pmp_num/granularity (cfg defaults 16/1<<PMP_SHIFT; FDT values on DTB path),
               set_max_vaddr_bits (0/sv32/39/48/57/sbare from FDT, sim.cc:229-251),
               set_impl(IMPL_MMU_ASID/VMID), register_extension per --ext
               + memtracer per Hart (spike.cc:574-580),
               set_debug/configure_log/histogram (sim.cc:393-416)
reset: htif::start (:94-113: load_program + sim reset) → sim::reset = set_rom only,
       dtb-gated (sim.cc:512-516) → Hart reset at construction (:79) + DTB path (:253),
       each ending in guarded sim->proc_reset → sim.cc:563-571 + debug_module :1195-1199
boot: reset_vec @0x1000 → DTB/start_pc → first step
execution: sim.run (:352-362) → htif.run (fesvr/htif.cc:284-337: tohost==0 idle-spin,
           tohost/fromhost protocol + device tick, stop/exit) → idle (:518-541)
           → step(INTERLEAVE) (:364-383) → proc.step(n)
interrupt/debug: device store → mip/halt_request → take_interrupt/enter_debug_mode → take_trap → resume
shutdown: instruction_limit/htif_exit → ~sim_t (delete procs/debug_mmu, :345-350)
          → delete mems (spike.cc:588-589); ~processor_t histogram dump (:88-103)
```

Key paths: `sim.cc:44-343` machine build; `processor.cc:33-86` Hart build; `processor.cc:105-178` resets; `sim.cc:443-486` ROM; `sim.cc:352-383,512-541` run/step/reset/idle; `execute.cc:206-360` Hart step; `processor.cc:405-551` trap; `debug_module.cc:1049-1075` halt/reset; `spike.cc:552-589` main tail.

---

## 14. Specification sheet (this version)

| Item | Value [V] |
|---|---|
| Simulation | Functional ISA, CPI = 1, single-threaded RR, SC |
| Widths | RV32I/RV64I/RV32E/RV64E; `paddr_bits() = 56 (RV64) / 34 (RV32)` (`processor.h:259`) |
| Privilege | M/S/U + VS/VU + Debug + MN; full delegation |
| Registers | XPR 31 writable (15 if E, `CHECK_REG<16`), FPR 32, VRF `VLEN ≤ 4096` (`isa_parser.cc:450-452`), PC, `elp` |
| CSRs | Full `encoding.h` map (~100 instances, RV32H halves, virtualized pairs, AIA IREG, counters, PMP, debug, envcfg/stateen) |
| Virtual memory | Sv32/39/48/57/64 + stage-2 X4; Svnapot/pbmt/inval/adu/ade/ukte |
| PMP | 64 max / 16 default (cfg default; device-tree path uses FDT value, default 0), TOR/NA4/NAPOT, ePMP/sPMP/deleg, `mseccfg` |
| Interrupts | M/S/VS + U + gext/LCOF/RAS; CLINT/PLIC/APLIC/IMSIC; in-code priority (`processor.cc:258-288`) |
| Debug | Sdext/Sdtrig, DMI/abstract/SBA/progbuf, triggers × 4 default, single-step, halt-groups |
| Extensions | §8 table (README versions); X + RoCC custom (`0x0b/0x2b/0x5b/0x7b`) |
| Hart ID/config | `uint32 id` (`processor.h:381`), `mhartid`, sparse IDs allowed (sorted, deduped at parse) |
| Memory model | Host-backed sparse DRAM (`calloc`-on-touch) + bus MMIO with fallback device; page-granular fast path; no timing |
| Simulator limits | `ICACHE 4096`, `TLB 256×3`, `PTE$ 251`, `HPM 29`, `GEILEN 31` (`platform.h:11`), `INTERLEAVE 5000` (50 RTC ticks per full round) |

---

## 15. What prevents plug-and-play today

1. **Borrowed machine context.** Hart stores `simif_t* sim` + `const cfg_t* cfg` with no lifetime guarantee (`processor.h:374,376`). `cfg` must outlive every Hart; `sim` is dereferenced on every fetch/load/store.
2. **God-object bus view.** `simif_t` exposes `get_harts()` (whole-machine Hart map), `get_cfg()`, `get_symbol()`, `debug_mmu`. Ziccid shootdowns, CLINT ticks, PLIC construction, and debug reset all iterate *all* Harts (`mmu.cc:129-135,339-345`, `clint.cc:115-118`, `plic.cc:81`, `debug_module.cc:135,1049-1075`). A standalone Hart must not know about other Harts.
3. **Backdoor interrupts.** `clint_t/plic_t` are `friend`s that write `state.mip` directly instead of going through an IRQ-line interface.
4. **Debug coupling.** `halt_request` is a public mutable field polled inside `step()`; `debug_module` holds `simif_t*` and pokes Harts; DM address range comes from `platform.h`/`bus`, gated by `is_debug_module_access`.
5. **Host I/O coupling.** Constructor takes `FILE* log_file` + `std::ostream& sout_`; disassembly/symbol lookup calls `sim->get_symbol()`.
6. **Leaked lifetimes.** `custom_extensions*` never deleted (`processor.cc:88-103` deletes only `mmu`/`disassembler`); `socketif*` never deleted (`sim.cc:78-81,345-350`); IMSIC-MMIO objects added to `bus` without ownership (`sim.cc:259-280`). A reusable component must own or explicitly borrow with clear contracts.
7. **Hardcoded platform.** `platform.h` bases (`DEBUG/CLINT/PLIC/UART/DRAM`), `DEFAULT_RSTVEC/ISA/PRIV`, `GEILEN`, `paddr_bits()` are compile-time constants, not Hart configuration.
8. **Functional-only semantics.** No stall, no backpressure, no NVM timing/persistence hooks. `step(n)` always retires `n` instructions (modulo traps/WFI/debug). Your NVM timing must live outside the Hart.

---

## 16. Standalone Hart plan — what must be done

Work in this order. Each item is sized so it can be done and tested independently.

### Step 0 — Freeze the reuse set (no code change)

Keep verbatim: `processor.{h,cc}`, `state` inside it, `mmu.{h,cc}`, `csrs.{h,cc}`, `csr_init.cc`, `decode.h`, `decode_macros.h`, `encoding.h`, `opcodes.h`, `execute.cc`, `insn_template.*`, `insns/*`, `triggers.*`, `vector_unit.*`, `v_ext_macros.h` (+ crypto macro headers), `isa_parser.h` + `disasm/isa_parser.cc`, `disasm/disasm.cc`, `softfloat/*`, `extension.h`, `rocc.h/.cc`, `entropy_source.h`, `imsic.h/.cc` (per-Hart files only).

Treat as *example backend, not Hart code*: `sim.{h,cc}`, `devices.{h,cc}`, `clint.cc`, `plic.cc`, `aplic.cc`, `ns16550.cc`, `rom.cc`, `debug_module.*`, `jtag_dtm.*`, `remote_bitbang.*`, `socketif.*`, `dts/dtb_discovery.*`, `fesvr/*`, `spike_main/*`, `cachesim.*`, `interactive.cc`.

### Step 1 — Introduce narrow interfaces (new files, no behavior change)

Create `hart_if.h` with three pure interfaces (full proposal in §19):

- `PhysBusIf`: `fast_ptr(paddr)`, `io_read/io_write`, `tlb_shootdown(ppn)`.
- `IrqIf`: `raise(hartId, cause)`, `tick(mtime)`, plus `clear_wfi()`.
- `DebugIf`: `on_enter_debug(cause)`, `halt/resume/reset` requests.

Add a temporary adapter `SimIfAdapter : public PhysBusIf` that forwards to the existing `simif_t`. Wire one Hart through it and run `make check`-style smoke tests. No Hart logic changes yet.

### Step 2 — Replace `simif_t*` inside `mmu_t` and `processor_t`

- Change `mmu_t` members `simif_t* sim` → `PhysBusIf* bus` (`mmu.h:395`). Replace calls: `sim->addr_to_mem` → `bus->fast_ptr`; `sim->mmio_{fetch,load,store}` → `bus->io_*`; `sim->is_debug_module_access` → a `HartConfig::debug_range` check passed into `mmu_t`.
- Change `pte_load/store`, `fetch_slow_path`, `load/store_slow_path`, `perform_intrapage_*` accordingly (`mmu.cc`, `mmu.h:469-534`).
- Replace Ziccid global loop (`mmu.cc:129-135,339-345`: `for (auto& [_,p2] : sim->get_harts())`) with `bus->tlb_shootdown(ppn)`; your machine fans out.
- Replace `sim->proc_reset(id)` in `processor_t::reset (:176-177`, already guarded by `if (sim)`) with a `ResetIf` callback or make it a no-op observed by the machine (machine restores `start_pc` itself).
- Replace `sim->get_symbol()` in `processor.cc:576-579` (unguarded `sim` dereference) with optional `SymbolIf*` (nullable; disassembly works without symbols).

Acceptance: Hart compiles against `hart_if.h` only; `riscv/sim.h`, `devices.h`, `debug_module.h` no longer included from `processor.h`/`mmu.h`.

### Step 3 — Own configuration; delete `cfg_t`/`platform.h` dependency

- Define value type `HartConfig` (see §19): `isa, priv, hartId, resetVec, pmps, pmpGran, triggers, cacheBlockSz, bigEndian, debugRange, maxVaddrBits`.
- Change `processor_t` ctor from `(isa_str, priv_str, cfg, sim, id, halt_on_reset, log_file, sout_)` to `(HartConfig, PhysBusIf*, IrqIf*, DebugIf*, LoggerIf*)`.
- Move `set_pmp_num/granularity`, `set_max_vaddr_bits`, `VU.VLEN/ELEN`, `TM(trigger_count)`, `xlen`, `paddr_bits()` derivation into `HartConfig` parsing. Delete `platform.h` include from Hart headers; machine supplies `DEFAULT_RSTVEC`-equivalent as `resetVec`.
- `isa_parser_t` stays (it is Hart-local truth), but is constructed from `HartConfig::isa/priv`, not from global `cfg`.

### Step 4 — Push interrupts instead of backdoor writes

- Remove `friend clint_t, plic_t` from `processor.h:413-416`. Keep `friend mmu_t, extension_t` (Hart-internal).
- Add Hart methods: `raise_irq(unsigned cause)`, `clear_irq(unsigned cause)`, `tick_time(uint64_t mtime)`, `msip(bool)`. CLINT/PLIC become machine-side classes implementing `IrqIf` + `PhysBusIf::io_*` (MMIO), calling these methods.
- Move `INSNS_PER_RTC_TICK/CPU_HZ` policy to your machine; Hart only advances `minstret/mcycle` functionally.

### Step 5 — Decouple debug

- Replace public `halt_request` field polling with `DebugIf`: machine sets `debug_halt_pending`, Hart checks at `step()` entry (same place as today, `execute.cc:210-219`).
- Move `debug_module/jtag/remote_bitbang` fully to machine side. Hart keeps `enter_debug_mode`, `dcsr/dpc`, `single_step`, `TM` — these are architectural (Sdext/Sdtrig) and stay.
- Make the DM address range a `HartConfig::debugRange`, not `DEBUG_START/SIZE`.

### Step 6 — Own lifetimes and logging

- `unique_ptr<mmu_t>`, `unique_ptr<disassembler_t>`, `unique_ptr<extension_t>` (or `shared_ptr` with explicit registry). Fix the current leak (`processor.cc:88-103` only deletes `mmu`/`disassembler`).
- Replace `FILE* log_file` + `std::ostream sout_` with `LoggerIf { log_insn(...), log_mem(...), trace(...) }` (nullable). Commit-log state (`log_reg_write/log_mem_*`) stays — it is your co-simulation feed — but its sink is injected.
- Split `processor_t : public abstract_device_t` (MSIP-slave). Standalone Hart should expose `msip(bool)`; let your machine map it into its own bus.

### Step 7 — Single-Hart bring-up without DTB/HTIF

- Boot path: machine writes `resetVec` + optional payload into `PhysBusIf` memory, constructs `StandaloneHart`, calls `reset()`, then `step(n)`. No `set_rom`, no DTB, no HTIF `tohost/fromhost` unless you want syscall proxy (keep that in your machine, using a dedicated MMIO region + your own `write_chunk` equivalent).
- Multi-Hart later: instantiate N `StandaloneHart`s sharing one `PhysBusIf` implementation (your coherent NVM + bus), one `IrqIf` per Hart (or shared controller demuxing by `hartId`), and implement `tlb_shootdown` fan-out + LR/SC arbitration in your bus (see §17.4).

---

## 17. NVM-simulator integration guide

This section assumes your goal: **a CPU Hart driving a non-volatile main memory** (persistent, byte-addressable, possibly with asymmetric read/write latency, endurance, flush semantics, and a controller with MMIO registers + completion interrupts).

### 17.1 What the Hart fundamentally needs from your NVM sim

| Need | Why | How to provide |
|---|---|---|
| Instruction + data fetch/store by physical address | Every fetch/load/store/AMO/PTE access crosses `PhysBusIf` | Implement `fast_ptr` for DRAM-like fast regions; `io_read/io_write` for NVM/MMIO |
| Distinguish NVM from MMIO | Spike's rule is "whole page in `addr_to_mem` ⇒ memory, else MMIO" (`sim.cc:488-503`) | Your `fast_ptr` returns non-null only for truly directly-mapped NVM/DRAM pages; controller registers return null → `io_*` path |
| Durability ordering (fence/flush) | RISC-V `fence` is ordering-only in Spike (literally just `MMU.flush_icache()`, `insns/fence.h`); `cbo.clean/flush` require `ZICBOM` **and** `menvcfg.CBCFE` set (`insns/cbo_*.h:1-3`) — your NVM guest must enable the bit or the flush traps | Map `cbo.clean/flush` + a dedicated NVM-flush MMIO (or custom `X` insn) to your persist/flush routine; `fence` alone must not imply persistence |
| Completion interrupts | NVM controller signals done/error | `IrqIf::raise(SEI/MEI or custom cause)` → Hart `take_interrupt`; keep Spike's priority/delegation |
| Time | `time/stimecmp`, CLINT `mtime/mtimecmp` | Drive `IrqIf::tick(mtime)` from your sim clock, not instruction count |
| Reset image | Hart boots at `resetVec` | Preload ELF/payload into NVM model before `reset()`; pass `resetVec` in `HartConfig` |

### 17.2 Recommended NVM address map pattern

```
[resetVec .. payload]  NVM or SRAM boot region (fast_ptr or io_*, read-only after boot if desired)
[DRAM_BASE .. ]        volatile working memory (fast_ptr → host pointer, fast path)
[NVM_BASE  .. ]        persistent byte-addressable region (fast_ptr if directly mapped, else io_*)
[CTRL_BASE .. ]        NVM controller MMIO (fast_ptr = nullptr → io_read/io_write):
                       FLUSH addr/len, FENCE, STATUS, IRQ_CAUSE/ENABLE, WEAR/FAULT injection
[CLINT/PLIC .. ]       your timer/interrupt controller (reuse Spike's clint.cc/plic.cc as reference backend)
```

Keep PMP entries (`set_pmp_num/granularity`, `pmpaddr/cfg`) consistent with this map so guest PMP checks (`pmp_ok`, `mmu.cc`) do not fault legitimate NVM accesses.

### 17.3 Persistence semantics — what Spike does and does not give you

- **[V]** Spike's `fence`/`fence.i` and `cbo.*` execute functionally (`cbo` via `mmu.h:237-267` → `sim->reservable` checks); they do not model durability.
- **[I]** You must define and document: (a) what reaches persistence on `io_write` return vs on explicit FLUSH; (b) whether `fast_ptr` stores are immediately persistent (write-through) or staged (write-back + flush); (c) power-fail injection point (between `io_write` ack and media commit).
- Practical pattern: implement NVM data path through `io_write` (even for large regions) during bring-up so every store is observable/loggable; promote hot regions to `fast_ptr` later and add explicit `FLUSH` MMIO + `cbo.clean` mapping once commit-log comparison passes.
- Use Hart commit logs (`log_mem_write: (addr, value, size)`, `mmu.cc:406`, `vector_unit.cc:169`) as your persistence oracle during testing: every retired store appears there in order.

### 17.4 Concurrency, coherence, and multi-Hart with NVM

- Spike is single-threaded and sequentially consistent **[V]**. Your NVM sim inherits that unless you add threads.
- LR/SC: keep Spike's per-`mmu` reservation + yield-on-switch during bring-up; when you add NVM write latency or multiple Harts, move reservation ownership into your bus (compare-and-swap against media, fail SC on intervening NVM write to the reservation set).
- TLB shootdown: implement `PhysBusIf::tlb_shootdown(ppn)` fan-out to all `StandaloneHart`s (replaces `sim->get_harts()` loop).
- Controller locking: NVM FLUSH/wear-leveling routines must be atomic with respect to Hart `step()` quanta — process one MMIO command fully inside `io_write` before returning, or model completion via `raise(irq)` and require the guest to poll/wait (WFI).

### 17.5 Timing: where NVM latency lives

Spike Hart has no stall/backpressure **[V]**: `step(n)` retires `n` instructions barring traps/WFI/debug. Therefore:

- **Functional phase:** ignore latency; verify correctness via commit logs and signature tests.
- **Timing phase (your code):** wrap `StandaloneHart::step(quantum)` with your scheduler: charge NVM read/write/flush latencies to a virtual clock, advance `tick(mtime)`, deliver timer IRQs, and throttle quanta (`INTERLEAVE`-style slicing, cf. `sim.cc:364-383`). Do not try to make the Hart itself block inside `io_*` beyond returning success/failure — that preserves the functional/timing separation.
- Endurance/retention/fault injection belongs in your `io_*` implementation (return access-fault on injected media error → Hart takes `store/load_access_fault`, exactly like Spike MMIO failures today, `mmu.cc:perform_intrapage_*`).

### 17.6 Minimal bring-up checklist for one Hart + NVM

1. Implement `PhysBusIf` over your NVM + a small SRAM/DRAM (`fast_ptr` + `io_*` + `tlb_shootdown` no-op for one Hart).
2. Add NVM controller MMIO region (even if FLUSH is initially a no-op returning success) + `IrqIf` stub.
3. `HartConfig{isa="rv64imafdc_zicntr_zihpm", priv="MSU", hartId=0, resetVec=<payload>, pmps=16, triggers=0..4}`.
4. Load payload at `resetVec`, `reset()`, `step(1)` in a loop with commit-log on; compare against Spike `spike --log-commits` output for the same ELF.
5. Enable PMP entries covering NVM/CTRL; enable `Zicbom` (`cbo.*`) or custom flush; test `flush → power-cut → recover` using your persistence hooks.
6. Add timer (`tick` + `stimecmp`/`mtimecmp`) and controller completion IRQ; test WFI wake.
7. Only then: multi-Hart, custom `X` NVM insns via `ExtensionIf`, and timing/latency policies.

---

## 18. Key source files

| Area | Files |
|---|---|
| Hart control/state | `riscv/processor.h`, `riscv/processor.cc`, `riscv/execute.cc` |
| Memory/translation | `riscv/mmu.h`, `riscv/mmu.cc` |
| CSRs | `riscv/csrs.h`, `riscv/csrs.cc`, `riscv/csr_init.cc` |
| Decode/execute gen | `riscv/decode.h`, `riscv/decode_macros.h`, `riscv/encoding.h`, `riscv/opcodes.h`, `riscv/insn_template.*`, `riscv/insns/*`, `riscv/riscv.mk.in` |
| ISA truth/disasm | `riscv/isa_parser.h`, `disasm/isa_parser.cc`, `disasm/disasm.cc`, `riscv/disasm.h` |
| FP/vector | `softfloat/*`, `riscv/vector_unit.h/.cc`, `riscv/v_ext_macros.h`, `riscv/insns/f*.h`, `riscv/insns/v*.h` |
| Triggers/debug | `riscv/triggers.h/.cc`, `riscv/debug_defines.h`, `riscv/debug_rom_defines.h`, `riscv/debug_module.h/.cc`, `riscv/jtag_dtm.h/.cc`, `debug_rom/` |
| Interrupts | `riscv/devices.h`, `riscv/clint.cc`, `riscv/plic.cc`, `riscv/aplic.cc`, `riscv/imsic.h/.cc`, `riscv/trap.h` |
| Machine/sim | `riscv/sim.h`, `riscv/sim.cc`, `riscv/simif.h`, `riscv/cfg.h/.cc`, `riscv/platform.h`, `riscv/bus` in `devices.h/.cc` |
| Custom | `riscv/extension.h`, `riscv/extensions.cc`, `riscv/rocc.h/.cc`, `customext/` |
| Host/target | `fesvr/*` (htif, memif, syscall, elfloader), `spike_main/spike.cc` |
| Observability | `riscv/memtracer.h`, `riscv/tracer.h`, `riscv/log_file.h`, `riscv/cachesim.*`, `riscv/interactive.cc` |

---

## 19. Recommended standalone interface (copy-paste starting point)

```cpp
// hart_if.h — the only headers your NVM simulator includes to own a Hart.
#pragma once
#include <cstdint>
#include <string>
#include <memory>

// ---- configuration (replaces cfg_t + platform.h + isa/priv strings) ----
struct HartConfig {
  std::string isa  = "rv64imafdc_zicntr_zihpm";
  std::string priv = "MSU";
  uint32_t hartId = 0;
  uint64_t resetVec = 0x80000000;   // your NVM/SRAM payload entry
  unsigned pmps = 16, pmpGran = 0, triggers = 4, cacheBlockSz = 64;
  bool haltOnReset = false, bigEndian = false;
  unsigned maxVaddrBits = 39;       // 0 = bare-metal only
  uint64_t debugBase = 0, debugSize = 0; // empty = no DM range
};

// ---- physical bus (implemented by YOUR NVM simulator) ----
struct PhysBusIf {
  // Fast directly-mapped memory (DRAM or directly-mapped NVM). nullptr = MMIO path.
  virtual char* fast_ptr(uint64_t paddr) = 0;
  virtual bool  io_read (uint64_t paddr, size_t len, uint8_t* out) = 0;
  virtual bool  io_write(uint64_t paddr, size_t len, const uint8_t* in) = 0;
  virtual bool  reservable(uint64_t paddr) { return fast_ptr(paddr) != nullptr; }
  // Replaces sim->get_harts() Ziccid fan-out. No-op for a single Hart.
  virtual void  tlb_shootdown(uint64_t /*ppn*/) {}
  virtual ~PhysBusIf() = default;
};

// ---- interrupts + time (your CLINT/PLIC or NVM controller backend) ----
struct IrqIf {
  virtual void raise(unsigned cause) = 0;   // e.g. MEI/SEI/MTI for controller done
  virtual void clear(unsigned cause) = 0;
  virtual void tick(uint64_t mtime) = 0;    // advance time CSRs + timer compare
  virtual ~IrqIf() = default;
};

// ---- debug + logging (optional) ----
struct DebugIf {
  virtual void on_enter_debug(unsigned cause) = 0;
  virtual ~DebugIf() = default;
};
struct LoggerIf {
  virtual void log_insn(uint64_t pc, uint32_t bits, const char* disasm) = 0;
  virtual void log_mem(uint64_t addr, uint64_t val, uint8_t size, bool is_write) = 0;
  virtual ~LoggerIf() = default;
};

// ---- the reusable Hart (owns mmu + CSRs + VU + triggers + disassembler) ----
struct HartStateView {
  uint64_t pc; uint64_t xpr[32]; uint64_t prv; bool virt, debug_mode, in_wfi;
  uint64_t mip, mie, mstatus, satp, mcause, mepc, mtval;
};
class StandaloneHart {
 public:
  StandaloneHart(const HartConfig&, PhysBusIf*, IrqIf*, DebugIf* = nullptr, LoggerIf* = nullptr);
  ~StandaloneHart();
  void reset();
  void step(uint64_t n);                       // functional quanta; timing applied outside
  void put_csr(unsigned which, uint64_t val);
  uint64_t get_csr(unsigned which) const;
  const HartStateView& state() const;
  void raise_irq(unsigned cause);              // called by your IrqIf backend
  void msip(bool level);                       // replaces processor:abstract_device_t MSIP slave
  void enable_commit_log(bool);
};
```

**Migration mapping (Spike → standalone):** `simif_t::addr_to_mem → PhysBusIf::fast_ptr`; `mmio_* → io_*`; `get_harts()` loops → `tlb_shootdown` fan-out in your bus; `friend clint/plic backdoor mip` → `raise_irq/clear`; `halt_request` field → `DebugIf`; `cfg/platform/DTB/HTIF` → `HartConfig + resetVec + preloaded image`; `FILE*/sout_/get_symbol` → `LoggerIf` (nullable); `extension_t*` raw → `unique_ptr` registry.

---

*End of document. Generated from source-level analysis of `riscv-isa-sim @ 1e05dda` (citations re-verified 15 Sep 2026). Implementation claims cite files above; spec versions follow `README.md`; standalone/NVM guidance is architectural recommendation, not existing Spike behavior.*

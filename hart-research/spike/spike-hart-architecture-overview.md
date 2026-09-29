# Spike Hart Architecture — Presentation-Quality Technical Overview

> **Source of truth:** `riscv-software-src/riscv-isa-sim` @ `1e05dda` (`VERSION`: `SPIKE_VERSION "1.1.1-dev"`), cloned Sep 2026.
> **Method:** source-level tracing of constructors, `new`/`delete`, member init, `friend` access, and per-instruction call paths. No assumption that `processor_t` is the Hart.
> **Evidence notation:** **[V]** verified in this repo version (`file:line`) · **[S]** RISC-V architecture/spec fact · **[I]** architectural interpretation/inference.
> **Verification:** every implementation citation below was re-checked line-by-line against `1e05dda` (15 Sep 2026); ranges given are exact symbol locations, not approximations.

---

## 1. Spike overview

**[V]** `README.md:1-10`: *"Spike, the RISC-V ISA Simulator, implements a functional model of one or more RISC-V harts."*

| Question | Answer |
|---|---|
| What is Spike? | Golden ISA reference simulator, software bring-up target, compliance-test reference. Boots ELF/BBL/Linux via HTIF/fesvr and runs RISC-V code architecturally correctly. |
| Level of simulation **[V]** | **Functional/architectural, not cycle-accurate, not timed.** `processor_t::step(n)` executes *n instructions* (`riscv/execute.cc:206-360`). Counters do `minstret/mcycle.bump(instret)` — CPI=1 (`execute.cc:353-356`). |
| Timing/coherence **[V+I]** | Memory is functionally coherent host DRAM plus simulator-performance TLB/icache memoization (`riscv/mmu.h:402-417`). No modeled cache hierarchy, interconnect timing, or coherence protocol. Single host thread, round-robin Hart interleaving with quantum `INTERLEAVE=5000` (`riscv/sim.h:77`, `riscv/sim.cc:35,364-383`). Sequentially consistent by construction (`README`: conforms to RVWMO/RVTSO *because* SC). |
| Machine model **[V]** | `class sim_t : public htif_t, public simif_t` (`riscv/sim.h:30`) owns Harts + bus + DRAM + CLINT/PLIC/UART/boot-ROM + debug module + HTIF/fesvr + DTB/DTS + `cfg_t`. `spike_main/spike.cc:321-586` parses CLI, builds memories, constructs `sim_t`, calls `run()` → `htif_t::run()` poll loop → `sim_t::idle()` → `step(INTERLEAVE)`. |

**Takeaway [I]:** Spike answers *"what does the program do architecturally?"* It cannot answer *"how many cycles, what stalls, what NVM latency effects?"* Timing/persistence must be added **outside** the Hart by your simulator.

---

## 2. Hart overview — what a Hart is and is not

**[S]** A RISC-V Hart is a hardware thread: independent fetch/execute unit with its own registers, PC, CSRs, privilege state, sharing physical memory and interrupt fabric.

**[V] Do not equate Hart with `processor_t`.** `riscv/processor.h:234-436` defines `processor_t`, but its constructor proves it is only the hub:

```cpp
// riscv/processor.cc:33-86 (simplified order)
processor_t(isa_str, priv_str, cfg, sim, id, halt_on_reset, log_file, sout_)
  : isa(...), cfg(cfg), sim(sim), ... TM(cfg->trigger_count)   // :37-43
{
  VU.p = this; TM.proc = this;                                 // :45-46
  // HAVE_INT128 gate: V, and Zacas on RV64, abort without __int128 (:48-58)
  VU.VLEN/ELEN/TE/vlenb = isa.*;                               // :60-64
  mmu = new mmu_t(sim, cfg->endianness, this, cfg->cache_blocksz); // :66
  set_pmp_granularity/num(cfg->*); set_max_vaddr_bits(0);      // :68-71
  set_impl(IMPL_MMU_ASID/VMID, true);                          // :72-73
  if (Smaia/Ssaia) imsic = make_shared<imsic_t>(...);          // :76-77
  reset();                        // :79 — self-reset BEFORE tables exist
  register_base_instructions();   // :81
  disassembler = new disassembler_t(&isa);                     // :83
  for (X in isa) register_extension(find_extension(X)());      // :84-85
}
```

**True single-Hart complex [V+I]:**

```
processor_t (control hub)
+ state_t                       (processor.h:79-231, member :380)
+ mmu_t per-Hart instance       (mmu.h:394-422, new'd processor.cc:66)
+ CSR file (~100 shared_ptr)    (csr_init.cc:23-641, csrs.h:30-1105)
+ vectorUnit_t VU               (vector_unit.h:87-327, member processor.h:431)
+ triggers::module_t TM         (triggers.h:280-302, member processor.h:432)
+ disassembler_t*               (riscv/disasm.h, disasm/disasm.cc, new'd processor.cc:83)
+ imsic_t iff Smaia/Ssaia       (processor.cc:76-77, processor.h:435)
+ extension_t* plugins          (extension.h, processor.h:378)
+ entropy_source es (Zkr)       (entropy_source.h, processor.h:425-426)
+ icache/TLB/pte-cache inside mmu (mmu.h:306-421)
```

`processor_t` alone cannot fetch, translate, decode, trap, or tick without `simif_t* sim` (`processor.h:376`), `const cfg_t* cfg` (`:374`), `isa_parser_t isa` (`:373`), and `mmu_t* mmu` (`:377`). Every `step()` dereferences `mmu → sim->addr_to_mem / mmio_*` (`simif.h:17-24`, `mmu.cc:93-141,224-238,318-329`).

**Hart vs machine in one sentence [I]:** the Hart complex is *everything needed to fetch, decode, execute, trap, and hold per-thread architectural state*; the machine is *everything shared or board-level*: bus, DRAM, I/O devices, timer distribution, debug transport, boot image, configuration, and HTIF.

---

## 3. Hart architecture — subsystems, ownership, flow

### 3.1 Subsystems and responsibilities [V]

| Subsystem | Source | Responsibility |
|---|---|---|
| `processor_t` control | `processor.h:234-436`, `processor.cc`, `execute.cc` | Owns/coordinates everything; `step(n)`, `take_trap (:405-551)`/`take_interrupt (:290-337)`, `decode_insn (:678-687)`/`build_opcode_map (:696-722)`, `put/get_csr`, `halt_request` (`:350-354`), MMIO-slave MSIP (`load :805-819`, `store :821-833`, `size=PGSIZE :836-839`) |
| `state_t` | `processor.h:79-231` | `pc, XPR, FPR, prv/prev_prv/v/prev_v, in_wfi, debug_mode, single_step, serialized, elp, critical_error, csrmap + ~80 typed handles, minstret/mcycle/time, commit logs` |
| `mmu_t` + TLB/icache | `mmu.h:96-640`, `mmu.cc:1-866` | Fetch/load/store/AMO, Sv32/39/48/57/64 + stage-2 X4, PMP/sPMP, TLB-256×3 + icache-4096 + pte-cache-251 (simulator perf only) |
| CSR file | `csrs.h`, `csrs.cc` (2613 lines), `csr_init.cc:23-641` | ~40 `csr_t` subclasses with `proc/state` back-pointers; permission/priv/virtualization masking |
| Decode + execute | `decode.h`, `decode_macros.h`, `encoding.h`, `opcodes.h`, `insn_template.cc`, `insns/*.h` (1588 files, 473 `v*`), `riscv.mk.in` | `insn_t` extractors, `MATCH/MASK` tables, generated `fast/logged × rv32/64 × i/e` functions, `WRITE_RD/RS1/require_*` semantics |
| Vector unit | `vector_unit.h/.cc`, `v_ext_macros.h`, `insns/v*.h` | `VLEN/ELEN/TE, vl/vtype/vlenb/vxrm/vstart`, regfile, `set_vl`, matrix `zvt*` |
| FPU | `insns/f*.h` + `softfloat/*` | Berkeley SoftFloat `f16/32/64/128/bf16`, `fflags/frm/fcsr` |
| Triggers | `triggers.h/.cc`, `debug_defines.h` | Sdtrig `mcontrol/icount/itrigger/etrigger/mcontrol6` × `trigger_count` (default 4, `cfg.cc`) |
| IMSIC files | `imsic.h/.cc`, `processor.h:435` | Per-Hart interrupt files iff `Smaia/Ssaia` (`processor.cc:76-77`) |
| Extensions | `extension.h`, `extension.cc`, `extensions.cc`, `rocc.h/.cc`, `customext/` | `register_extension/find_extension` (dlopen), RoCC `custom0-3`, custom CSRs/insns |
| Disassembler | `riscv/disasm.h`, `disasm/disasm.cc`, `disasm/isa_parser.cc` | ISA-gated disassembly; owns `isa_parser_t` truth |
| Entropy | `entropy_source.h`, `processor.h:425` | `Zkr` seed source |
| Config/identity | `isa`, `cfg*`, `sim*`, `id/xlen/max_vaddr_bits/n_pmp` | Borrowed machine/ISA context; `hartid` identity (`processor.h:373-382`) |

### 3.2 Ownership and dependencies [V]

- `spike.cc` owns `sim_t` (stack), `mems` (`new mem_t`/`delete`, `spike_main/spike.cc:493-494,588-589`), `jtag_dtm`, caches (`:570-584`).
- `sim_t` owns `procs[]` (`new`/`delete`, `sim.cc:107-112,214-217,345-348`), `debug_mmu` (`new`/`delete`, `sim.cc:103,349`, `proc=NULL`), `devices[]` (`shared_ptr` via `dev_ptr`, `sim.cc:307-336,388-391`; factories must run after Harts, `:306`), `debug_module` (value, deliberately after `procs`, `sim.h:175-178`), `bus` (value, raw-pointer registry with overlap/overflow validation, `devices.cc:23-47`). It borrows `cfg`, `mems` (freed by `spike.cc:588-589`), `remote_bitbang` (unique_ptr in `spike.cc:557-563`), `socketif` (raw `new`, `sim.cc:78-81` under `HAVE_BOOST_ASIO`, never deleted — leak).
- `processor_t` owns `mmu`, `disassembler` (`delete processor.cc:101-102`); embeds `state/VU/TM` (back-pointers `VU.p/TM.proc`, `processor.cc:45-46`); shares `imsic`; **leaks** `custom_extensions*` (`processor.cc:88-103` deletes only mmu/disassembler; extension heap objects from `extensions.cc:19-46` factory `()` inserted at `processor.cc:732` are never deleted).
- `csr_t(proc,addr)` holds `processor_t* + state_t*` back-pointers (`csrs.h:30-75`); `mmu_t(sim,proc)` borrows both (`mmu.h:395-396`).
- Encapsulation is broken by design **[V]**: `friend mmu_t, clint_t, plic_t, extension_t` (`processor.h:413-416`). Devices backdoor-write Hart `mip` directly: CLINT MSIP/MTIP (`clint.cc:85,115-118` via `backdoor_write_with_mask`, `csrs.h:396`/`csrs.cc:970-972`), PLIC MEIP/SEIP (`plic.cc:128-134`), APlic via `set_interrupt_level` (`aplic.cc:99-113`), IMSIC SGEIP/mask (`imsic.cc:81-93`), UART via its controller (`ns16550.cc:115-127`); `mmu.h:249,264,571-573` reads `mstatus/mnstatus/dcsr`. `sim.h:162-163` reciprocally grants `processor_t/mmu_t` friendship into `sim_t` (unused today — overly broad).

---

## 4. Block-level architecture

Determined from allocation (`new`), membership, and call edges — not from names:

```
┌────────────────────── SPIKE HART COMPLEX ────────────────────────┐
│ processor_t (control: step/trap/decode/halt_request)              │
│ ┌───────────┐ ┌──────────────┐ ┌──────────────┐ ┌───────────────┐ │
│ │ EXECUTION │ │ ARCH STATE   │ │ MEMORY (per- │ │ ISA / CONFIG  │ │
│ │ decode_   │ │ state_t: pc, │ │ Hart)        │ │ isa_parser_t, │ │
│ │ insn,     │ │ XPR/FPR, prv │ │ mmu_t: icache│ │ cfg*, misa,   │ │
│ │ opcode_map│ │ /v, CSRs,    │ │ TLB×3,pte$   │ │ xlen, vaddr_  │ │
│ │ insns/*.h │ │ mip/mie,time │ │ walk/s2xlate │ │ bits, n_pmp   │ │
│ └───────────┘ └──────────────┘ └──────────────┘ └───────────────┘ │
│ ┌───────────┐ ┌──────────────┐ ┌──────────────┐ ┌───────────────┐ │
│ │ FP/VECTOR │ │ DEBUG/TRIG   │ │ EXTENSIONS   │ │ OBSERVE / LOG │ │
│ │ softfloat │ │ TM,dcsr/dpc, │ │ extension_t* │ │ disassembler, │ │
│ │ VU,fflags │ │ single_step, │ │ rocc, imsic, │ │ log_file,     │ │
│ │ /frm      │ │ halt_request │ │ es (Zkr)     │ │ commit logs   │ │
│ └───────────┘ └──────────────┘ └──────────────┘ └───────────────┘ │
└──────────────────────────────┬────────────────────────────────────┘
                               │ simif_t narrow waist (simif.h:14-38)
         ┌─────────────────────▼──────────────────────────────────┐
         │ MACHINE (sim_t): bus, DRAM, CLINT/PLIC/APLIC/UART,     │
         │ boot-ROM, debug_module + debug_mmu, HTIF, DTB, cfg     │
         └────────────────────────────────────────────────────────┘
```

Per-Hart vs shared **[V]**: per-Hart = `processor_t/state/mmu+TLB+icache/CSR file/VU/TM/disassembler/imsic-files/es/reservation`; shared = `bus/DRAM/devices/CLINT-mtime/debug_module/HTIF/DTB/cfg/addr_to_mem_cache`.

---

## 5. Instruction execution

Traced path: `sim_t::step → processor_t::step(n)` (`execute.cc:206-360`) → `mmu_t::fetch` → `decode_insn` → `insn_func` → `mmu::load/store + csr::read/write` → `take_trap/take_interrupt` → `advance_pc/serialize`.

| Step | What happens | Evidence |
|---|---|---|
| 1. Reset/boot | `state_t::reset` (`processor.cc:105-133`): `pc=DEFAULT_RSTVEC 0x1000` (`platform.h:6`), `prv=M`, `elp=NO_LP_EXPECTED`, logs cleared, then `csr_init`. `processor_t::reset` (`:155-178`): `mmu->flush_tlb`, conditional `VU.reset`, default-permissive PMP, extension re-attach, guarded `sim->proc_reset` (`:176-177`). `sim_t::reset` itself only installs the ROM when a device tree is enabled (`sim.cc:512-516`); Hart resetting happens in the constructor (`:79`) and on the device-tree path (`sim.cc:253`). `sim::set_rom` (`:443-486`) plants an 8-word `reset_vec` (`auipc/addi/csrr mhartid/lw-or-ld/jr` + start-pc words + DTB blob, 4K-aligned, `xlen`-dependent load, endian-adjusted) as an owned `rom_device_t` at `DEFAULT_RSTVEC` (`:484-485`). Start PC = `cfg.start_pc[0]` else ELF entry (`:447`). | `processor.cc:105-178`, `sim.cc:443-486,512-516` |
| 2. Halt poll | `!debug_mode && halt_request==REGULAR/GROUP/halt_on_reset → enter_debug_mode` (`debug_mode, prv=M, dpc=pc, pc=DEBUG_ROM_ENTRY 0x800`); `halt_on_reset` is consumed (cleared) on use | `execute.cc:210-219` (`:216`), `processor.cc:383-393`, `processor.h:350-354`, `debug_rom_defines.h:20-21` |
| 3. Interrupt poll | `take_pending_interrupt() = take_interrupt(mip & mie)` (`processor.h:402`) with M→HS→VS priority (`:290-337`; order MEI,MSI,MTI,SEI,SSI,STI,SGEI,VSEI,VSSI,VSTI,LCOF, nonstandard highest, `select_an_interrupt_with_default_priority :258-288`), `mideleg/hideleg`, AIA `vstopi`; VS level considered only when `v` is set (`:323-328`); `check_if_lpad_required` (Zicfilp, `processor.cc:581-588`) | `execute.cc:242-246`, `processor.cc:258-337` |
| 4. Fetch + translate | Slow: `mmu->load_insn(pc)`, which always refills (`mmu.h:353-355`). Fast: `_mmu->access_icache(pc)` (`:343-351`: `tag==addr` else `refill_icache = fetch_insn + decode_insn`, `:323-341`). `fetch_insn (:536-566)` + `fetch_slow_path (mmu.cc:105-141)`: TLB → `translate (:71-91) → walk (:689-808) → s2xlate (:565-658)` on miss → `sim->addr_to_mem` (`memcpy`) or `sim->mmio_fetch` else fault → trigger check | `execute.cc:277,295-313`, `mmu.h:306-356,536-566`, `mmu.cc:71-141` |
| 5. Decode | `decode_insn` (`processor.cc:678-687`) linear `(bits & mask)==match` over `opcode_map[bits % 128]` (128 buckets, `:397`), relying on the catch-all illegal instruction (`:799-800`) to terminate; tables from overlap-first registration (`:776-796`) + `insn_template.cc:6-98` (8 variants per insn: `fast/logged × rv32/64 × i/e`; E variants constrain registers `<16` via `CHECK_REG`, `:55-56`) | `processor.cc:678-722`, `processor.h:48-60` |
| 6. Execute | `execute_insn_fast (:161-163)` / `logged (:164-197)` → `insns/*.h` body via `decode_macros.h` (`WRITE_RD :24`, `MMU.*`, `get/put_csr`, `require_extension :180`, `set_pc macro :242-259`). Template `PROLOGUE` computes `sext_xlen(pc+len)` with a `Zca` assumption (`insn_template.cc:8-10`); `EPILOGUE` traces and returns (`:12-14`). FP → SoftFloat; vector → `v_ext_macros` + `vector_unit.cc`. Mid-vector faults print only if a vector write was logged (`:180-190`). | `execute.cc:161-197`, `decode_macros.h`, `insn_template.cc:6-98` |
| 7. Retire/update | Regfile (`decode.h`, `NXPR=32` at `decode.h:22`, x0 hardwired), FPR/VRF, CSR (`csrs.cc` + commit log), memory (`load/store_slow_path`, `mmu.cc:240-413`: PMP, misalign split at page boundary, `log_mem_read/write`, tracer hooks), `advance_pc` (`execute.cc:228-240`: `invalid_pc`, `PC_SERIALIZE_BEFORE/AFTER`, else `state.pc=pc`) | `execute.cc:228-240,280-281`, `mmu.cc:224-413` |
| 8. Trap/interrupt/debug | `catch(trap_t) → take_trap (:315-338)`: debug redirect (`DEBUG_ROM_ENTRY/TVEC`), VS/HS/M delegation (`medeleg/mideleg/hedeleg/hideleg`, `hsdeleg` ORs in `nonvirtual_sip :439`, `MSTATUS_SDT` double-trap via the handler's own `sstatus :446-455`, `HVICTL/VTI` gated on SSAIA+H `:456-463`, VS cause remap `bit-1` + dual-`DTE` gate `:464-482`, HS `hstatus` writes H-guarded `:483-510`, M `RNMI→0` note + `DOUBLE_TRAP/mtval2` + `mstatush/tcontrol` `:511-550`). `critical_error` → debug entry (`CETRIG ? EXTCAUSE_CRITERR : HALT`, `:320-329`); trigger-before-step priority (`:330-337`); `catch(matched_t)` → `take_trigger_action(action,address,pc,gva)` with no-retire rule (`:339-346`); `catch(trap_debug_mode)` → `SWBP` (`:347-350`). WFI (`insns/wfi.h`, `in_wfi`) returns from `step` entirely (`:274-275`), wakes on any pending interrupt (`processor.cc:310-311`). | `execute.cc:315-350`, `processor.cc:405-574` |
| 9. Counters | `serialize`: `minstret/mcycle.bump(instret)` unless `MCOUNTINHIBIT_IR/CY` — with the source comment "Model a hart whose CPI is 1"; `n -= instret` | `execute.cc:352-358` |

**Why two paths [V+I]:** `slow_path()` is true when `debug || single_step != STEP_NONE || debug_mode || log_commits || histogram || in_wfi || icount-trigger` (`execute.cc:199-203`, decl `processor.h:348`). Fast (`:295-313`) chains `icache.next` with in-place next-pointer fixup (`:303-304`), skipping per-insn `load_insn/disasm/trigger/counter` checks — host-speed optimization. Slow (`:251-293`) is the only observably correct path for debugging, tracing, triggers, WFI. `refill_tlb` also refuses to cache when `in_mprv() || !pmp_homogeneous(base,PGSIZE) || (proc && log_commits)` (`mmu.cc:452-455`). `register_memtracer` likewise flushes (`mmu.cc:810-814`).

---

## 6. Architectural state

| Category | State [V] | Architectural vs simulator [I] |
|---|---|---|
| PC + control | `state.pc (:85)`, `serialized (:208)`, `single_step STEP_NONE/STEPPING/STEPPED (:212-216)` | PC arch; others sim/debug machinery |
| Integer | `XPR regfile<NXPR=32> (:86)` — 31 writable regs, 15 if RV32E (E variants enforce `reg < 16` via `CHECK_REG`, `insn_template.cc:55-56`); x0 hardwired | Arch |
| Priv/virt | `prv/prev_prv (:91-92)`, `prv_changed/v_changed`, `v/prev_v (:95-96)`, `elp (:225, Zicfilp)` | Arch |
| Interrupt | `mip/mie` + proxies, `mideleg/medeleg`, `in_wfi (:97)`, `mvien/mvip/hvictl/vstopi` | Arch; `in_wfi` microarchitecturally visible |
| CSRs | `csrmap (:90)` + ~80 typed handles (`misa/mstatus/mepc/mtvec/mcause/minstret/mcycle/satp/dpc/dcsr/tselect/mseccfg/pmpaddr/menvcfg/mstateen/time/stimecmp/ssp/mireg…`, `processor.h:98-206`) | Arch (see §8) |
| FP/vector | `FPR (:87)`, `fflags/frm (:177-178)`, `vxsat (:180)`, `VU (VLEN/ELEN/TE/vl/vtype/vlenb/vxrm/vstart/regfile)` (`vector_unit.h:90-107`) | Arch |
| Translation | `satp/vsatp/hgatp`, PMP cfg/addr **plus sim-only** `mmu.icache/TLB/pte_cache/reverse_tags/load_reservation (mmu.h:398-422)` | CSRs arch; caches/reservation sim |
| Counters/time | `minstret/mcycle`, `mevent[29]`, `mcountinhibit/mcounteren/scounteren`, `time/time_proxy` | Arch |
| Debug | `debug_mode (:167)`, `dpc/dcsr/tdata/tcontrol/scontext/mcontext`, `halt_request (:350-354)`, `TM` | `dcsr/dpc/t*` arch (Sdext/Sdtrig); `halt_request/TM.proc` sim |
| Commit log | `log_reg_write/log_mem_read-write/last_inst_priv-xlen-flen (:218-223)`, `log_commits_enabled (:385)` | Pure sim (co-simulation) |
| Diagnostics | `pc_histogram (:400)`, `last_pc/bits/executions`, `histogram_enabled/debug/log_file/sout_` | Pure sim |

CSR file structure **[V]**: base `csr_t` (`csrs.h:30-73`); ~40 subclasses; `csr_init` (`csr_init.cc:23-641`) builds unconditional `misa/mstatus/mepc/…`, RV32 halves, virtualized S↔VS pairs, H-gated, AIA, PMP, float, `SEED` (Zkr), `stimecmp` (SSTC), `JVT` (Zcmt), `SSP` (Zicfiss), indirect (`Smcsrind/Sscsrind`), `Smpmpdeleg/Spmp`.

---

## 7. Memory subsystem

- **Golden rule [V]:** *"main memory is always accessed via the mmu"* (`processor.h:377` comment). Instruction bodies call `MMU.load/store/amo/fetch` (`decode_macros.h:14-26`).
- **MMU [V]:** `mmu_t` (`mmu.h:96-592`): `load<T>/store<T>`, guest/shadow, acquire/release, AMO/CAS, `cbo`, LR/SC reservation (`mmu.h:269-304`), `fetch_insn/load_insn/access_icache/refill_icache`, `translate/walk/s2xlate/pte_load-store`.
- **TLB/caches [V+I]:** `ICACHE 4096` (`mmu.h:306`, index `(addr/PC_ALIGN)%4096` at `:308-311`), `TLB 256×3` (`:405,412-414`, flags `CHECK_TRIGGERS/TRACER/MMIO :408-411`), `PTE$ 251` (`:416-417`), `reverse_tags` bloom for Ziccid (`:419-421`), per-access tracer hooks (`tracer.interested_in_range/trace`, e.g. `mmu.cc:224-238`, `mmu.h:372,397`) — **memoization for host speed, not modeled hardware**. Refill refused exactly when `in_mprv() || !pmp_homogeneous(base,PGSIZE) || (proc && log_commits)` (`mmu.cc:452-455`). Flushed on reset, `sfence/hfence/sinval`, CSR writes, privilege change (`processor.cc:354`), trigger updates (`:841-863`), and memtracer registration (`mmu.cc:810-814`).
- **Virtual memory [V]:** `decode_vm_info (mmu.h:602-638)` over `SATP_MODE_*/HGATP_MODE_*`: `Sv32` (RV32), `Sv39/48/57/64` (RV64), `Sv32x4/39x4/48x4/57x4` stage-2; `walk (mmu.cc:689-808)`: `readvirt satp` (`:697`), shadow-stack access handling (`:700-706`), bare passthrough via `s2xlate` (`:708-709`), `svukte_fault()` gate (`:711-713`), `SUM/MXR` with MXR ORed across virt states (`:715-717`), non-canonical addresses demoted to zero levels → page fault (`:719-724`), per-level `s2xlate` PTE addressing (`:732`), `PBMTE/ADUE/SSE` selected from `menvcfg` vs `henvcfg` (`:735-737`), `RSVD/SVRSW60T59B/SVNAPOT/PBMT` gates (`:741-749`), table-entry discipline (`:751-754`), U/SUM checks (`:755`), validity incl. shadow-stack pages (`:757-772`), NAPOT placement + PPN alignment (`:763-766`), permission with MXR/SSE (`:776-779`), `A/D` via `ADUE` else fault, with second-stage D-bit propagation (`:781-794`), superpage/NAPOT fake-leaf synthesis (`:796-803`) + final `s2xlate`, else `throw_page_fault_exception` (`:807`).
- **PMP [V]:** `max_pmp=64` (`processor.h:172`), **16 regions by default** (`cfg.cc:42`; the device-tree path instead uses the FDT value, defaulting to 0, `sim.cc:219-223`); `TOR/NA4/NAPOT`; `mseccfg (RBL/MML/MMWP)`; ePMP/sPMP/deleg. Checked in `pmp_ok/spmp_ok (mmu.cc:515/536)`, looked up in `pmp_lookup (:487)`; PTE loads PMP-checked (`mmu.h:490-511`); debug-module region gated by `is_debug_module_access` (`mmu.cc:520-521`; `sim.cc:424-427`).
- **Physical + MMIO + bus [V]:** `sim_t::addr_to_mem (sim.cc:488-503)`: page split, `addr_to_mem_cache`, `bus.find_device(page,PGSIZE)` (full containment required, `devices.cc:70-97`) + `dynamic_cast<abstract_mem_t*>` (`devices.h:48-54`) → `contents()` else `NULL` = MMIO; unmatched addresses fall to the bus fallback device (`devices.h:21-22,34`). `mmio_load/store (:429-441`, overflow-guarded `:431`) → `bus.load/store (devices.cc:49-61)`. `mem_t` (`devices.h:56-73`) is a sparse `map<ppn,char*>` with `calloc`-on-touch (`devices.cc:137-144`); `rom_device_t` (`devices.h:37-46`) is a byte vector. Fixed map `platform.h:9-32`: `DEBUG 0x0/0x1000, CLINT 0x2000000, PLIC 0xc000000, UART 0x10000000, DRAM 0x80000000`.
- **Hart↔machine [V]:** Hart never touches DRAM/devices directly — always `sim->addr_to_mem` fast `memcpy` or `sim->mmio_*` bus route (`mmu.cc:93-103,224-238,318-329`).

---

## 8. ISA and specification coverage (this version)

Spec versions as claimed by `README.md:11-86` **[V]**; behavior verified in `disasm/isa_parser.cc:82-492`, `csr_init.cc`, `insns/` (1588 files) **[V]**; semantics are **[S]**.

| Capability | Repo truth | Implementation |
|---|---|---|
| RV32I/RV64I v2.1, RV32E/RV64E v1.9 | [V] | `isa_parser.cc`, `insn_template` rv32/64×i/e |
| Priv M/S/U v1.11, H v1.0, Sdext/Sdtrig v1.0-STABLE, Smrnmi | [V] | `platform.h:8`, `isa_parser.cc:454-470`, `processor.cc:339-370,405-551` |
| M v2.0, A v2.1 (`A→zaamo+zalrsc`) | [V] | `insns/m*.h/a*.h/amo*.h/lr-sc.h`, `isa_parser.cc:247-252` |
| F/D/Q v2.2, Zfh/min v1.0, Zfa, Zfinx | [V] | `insns/f*.h` + `softfloat/*` (272 files) |
| C v2.0 (`C→zca`) + Zca/cb/cd/ce/cf/cmp/cmt/cmop | [V] | `pc_alignment_mask (processor.h:315-318)`; overlaps resolved at registration (`processor.cc:776-796`, `overlap_list.h`, 84 entries: `c_f*/ZCF`, `cm_*/ZCMP/ZCMT`, `c_ebreak/jalr/ZCA`, `lpad/ZICFILP :23-24`, `ss*/ZICFISS :27-33`, `c_mop/ZCMOP :34`, RV64 `P` :37+) |
| B v1.0, Zbkb/bkc/bkx, Zknd/ne/nh/sed/sh, Zkr | [V] | `insns/z*.h`, `entropy_source.h` (`processor.h:425`), `seed CSR` (`csr_init.cc:346`) |
| V v1.0 (**requires 64-bit host**, `README:26`), Zve*/Zvl*, Zvfh/fbfa/crypto, Zvt* matrix | [V] | `vector_unit.h/.cc`, `insns/v*.h` (473 files), `processor.cc:60-64`; without `__int128` the constructor aborts on V (and on Zacas/RV64) (`processor.cc:48-58`) |
| P v0.9.2 (0.x = pre-freeze numbering) [I] | [V] | `insns/p*.h`, `p_ext_macros.h` |
| Zaamo/Zalrsc/Zabha/Zacas/Zawrs/Za64rs/Za128rs/Zmmul | [V] | `isa_parser.cc` |
| Zicfiss/Zicfilp (`ssp`, `elp`, `lpad`) | [V] | `processor.cc:367-368,581-596`, `csr_init.cc:432-435`, `encoding.h:1363 (MASK_LPAD)` + `:4882 (lpad)` |
| Zicbom/bop/boz (`cbo.*`) | [V] | `cbo.clean/flush` require `ZICBOM` + `menvcfg.CBCFE`, `cbo.inval` + `CBIE`, `cbo.zero` requires `ZICBOZ` + `CBZE` (`insns/cbo_*.h:1-3`), via `mmu.h:237-267` |
| Svnapot/pbmt/inval/adu/ade, Svukte, Svinval | [V] | `mmu.cc:walk (:689-808)` / `s2xlate (:565-658)`, `*envcfg` PBMTE/ADUE/SSE selection (`mmu.cc:735-737`) |
| Smstateen, Smepmp/Smpmpmt/deleg, Sspmp, Smdbltrp/Ssdbltrp (`MDT` at `processor.cc:521-530`), Sscofpmf v0.5.2, Smaia/Ssaia, Ssqosid | [V] | `csrs.h`, `csr_init.cc:299-335,572-640`, `aplic/imsic/plic.cc`, `README:47-52` |
| Zifencei/Zicsr/Zicntr (empty `enables` — always-on/unmodeled) | [V] | `isa_parser.cc:102-107` (`:78-81` explains empty) |
| X-custom + RoCC `custom0-3` (`0x0b/0x2b/0x5b/0x7b`, `rocc.h:27-30,62-65`) + `REGISTER_EXTENSION` dlopen | [V] | `extension.h:28-31`, `extensions.cc:19-46` (`find_extension`), `rocc.h/.cc`, `customext/` (`cflush.cc`, `dummy_rocc.cc`) |

**Caution [V+I]:** symbols with empty `enables` (`Zkt :151`, `Zvkt :206`, `Svvptc :244`, `Ziccif :107`, `Zicbop :169`, `Ziccamoa :170`, `Ziccrse :172`, `Zve32x/…` via `implies` only, `isa_parser.cc`) impose no Hart behavior change in this version — do not claim them as supported. (`Zimop/Zcmop` are **not** in this class: they carry `EXT_ZIMOP/ZCMOP` at `:231-232`.) Note a real discrepancy: `README` claims `Zvkt` (`:76`) and `Zicbop` (`:36`) as v1.0, yet the parser gives them no enablement and (for `Zicbop`) no dedicated file — prefetch hints are implemented via `riscv/insns/ori.h` unconditionally (`ls riscv/insns/prefetch*.h` is empty) — accepted in `--isa` strings but unenforced. Enforcement is otherwise dual: decode-time overlap gating (`processor.cc:776-796`) and execute-time `require_extension(EXT_*)` inside insn bodies (e.g. `insns/cbo_clean.h:1`); non-overlap insns are all registered (`:789-796`) and trap via `require` if ext off. New instructions are added via `insns/<name>.h` + `opcodes.h` + `riscv.mk.in` (`README:149-167`; `insn_list.h` rule at `riscv.mk.in:1859`; 1646 `DECLARE_INSN`s in `encoding.h`).

---

## 9. Control, traps, interrupts, debug

- **Privilege transitions [V]:** `legalize_privilege (:339-350`: no-U→M, HS/S-without-S→U), `set_privilege (:352-361`: flushes TLB `:354`, saves prev, `v = virt && prv != M`), `get_privilege_string (:363-381`: D/VU/VS/U/S/M); `take_trap (:405-551)` selects VS (`vstvec` + vectored `4×cause`, `vscause/vsepc/vstval`, `SPIE/SPP/SIE/SPELP`, `SDT` only if `menvcfg.DTE && henvcfg.DTE :478-479`, cause remap `bit-1` for low VS interrupts `:466`) vs HS (`nonvirtual_stvec/…/htval/htinst`, `hstatus.SPVP/SPV/GVA` only if H enabled `:502-509`, `SDT` if `menvcfg.DTE`) vs M (`mtvec[vectored]`, `mepc/mcause` with `DOUBLE_TRAP` substitution, `mtval/mtval2` with orig-cause preservation, `mtinst`, `MPIE/MPP/MIE/MPV/GVA/MPELP`, `mstatush` mirror `:547`, `tcontrol MPTE` gate `:548`, RNMI modeled as trap-to-`0` with an explicit "not modeled" comment `:515-518,532`, Smdbtrp `MDT` → `critical_error` when `MDT && (!mnstatus || !nmie)` `:521-530`).
- **Exceptions [V]:** `trap.h` (125 lines: `trap_debug_mode :12-15`, `trap_t :17-41` with `cause()/has_gva/tval/tval2/tinst`, `insn/mem_trap :43-71`, throw macros `:73-101`, causes `:103-123`); cause constants `encoding.h:4352-4373` (misaligned, access, illegal, breakpoint, `ecall_U/S/VS/M`, page/guest-page, double-trap `0x10`, `sw_check`, `hw_error`, `virtual_insn`).
- **Interrupts [V]:** causes `encoding.h:495-506` (`MIP_*/IRQ_*`: MSI/MTI/MEI, SSI/STI/SEI, VSI/VTI/VEI, U, gext/LCOF/RAS); `select_an_interrupt_with_default_priority (processor.cc:258-288)` (nonstandard `>LCOF` highest, then MEI,MSI,MTI,SEI,SSI,STI,SGEI,VSEI,VSSI,VSTI,LCOF); delegation `mideleg`/`mideleg&hedeleg`/`hideleg` with `hsdeleg` ORing in `nonvirtual_sip` (`:437-444`); VS level entered only when `v` (`:323-328`); `nmie` from `mnstatus` (`:331`); AIA `vstopi/stopi`.
- **WFI [V]:** `insns/wfi.h` (12 lines: `TW→M`, `VTW`/novirt checks, `in_wfi = !debug_mode`, `serialize()`); slow-path `return` out of `step` (`execute.cc:274-275`); cleared by any pending interrupt (`processor.cc:310-311`), reset (`:116`), debug entry (`:392`).
- **Debug entry [V]:** `enter_debug_mode(cause,extcause) (processor.cc:383-393)`: Zicfilp-aware, `dcsr.update_fields(cause,extcause,prv,v,elp)` (`csrs.h:729`), `elp` cleared, `priv=M`, `dpc=pc`, `pc=DEBUG_ROM_ENTRY (0x800; TVEC 0x808; debug_rom_defines.h:20-21)`. Causes `encoding.h:118-124` (NONE/SWBP/HWBP/DEBUGINT/STEP/HALT/GROUP/EXTCAUSE) + `debug_defines.h:422-445`; single-step `dcsr.step` + `STEP_STEPPING→STEPPED→enter_debug_mode(STEP)` (`execute.cc:253-264`, break since `pc` changed `:257-258`). Trigger actions: `ACTION_DEBUG_MODE→HWBP`, `ACTION_DEBUG_EXCEPTION→breakpoint trap` (`processor.cc:553-574`).
- **External devices → Hart [V]:** CLINT store → `backdoor_write(MIP_MSIP/MTIP)` (`clint.cc:79-90,102-118`; timer freq `CPU_HZ/INSNS_PER_RTC_TICK` from FDT parse, `:121-129`; MSIP stride 4B/hart, `mtime` at `+0xbff8`); PLIC contexts (M + S-if-S, `plic.cc:76-88`) → `context_update → backdoor MEIP/SEIP` (`:128-134`, via claim/complete/threshold/set_level at `:146/:234/:284/:290`); APLIC (`:99-113`, MSI fan-out via `get_harts().find` at `:115+`); IMSIC (`imsic.cc:81-93`); UART (`ns16550.cc:115-127`); `stimecmp` (`csrs.cc:1881-1885`) and `hgeip` (`:2437-2461`) backdoors; Hart→hart SW IPI via the MSIP slave (`processor.cc:805-839`: `load` returns the bit at `:805-819`, `store` sets it via `write_with_mask` at `:821-833`, `size()=PGSIZE` at `:836-839`); debug → `halt_request` + ROM handshake (`debug_module.cc:1049-1075`: haltreq→`HR_REGULAR` `:1054-1055`, resumereq/hartreset handling, `ndmreset` resets all `:1071-1075`; reset path clears `HR_NONE` at `:135-136`; `proc_reset` sets `havereset/halted/haltgroup` at `:1195-1199`).

---

## 10. Multi-Hart architecture

- **Representation [V]:** `procs: vector<processor_t*>` (dense index) + `harts: map<hartid, processor_t*>` (architectural IDs, may be sparse; `sim.h:86-87`, `sim.cc:107-112,214-217`). IDs from `--hartids` (sorted, duplicates rejected, `spike.cc:288-318,406-408`) defaulting to `0..nprocs-1` (`:532-542`, consistency-checked `:524-531`), or from FDT `reg` (`sim.cc:206-212`); `cfg::{hartids,explicit_hartids,nprocs,max_hartid}` (`cfg.h:91-92,98-99`; defaults `hartids={0}`, `cfg.cc:45-46`); `mhartid = proc->get_id()` (`csr_init.cc:351`).
- **Scheduling [V]:** single-threaded round-robin `sim::step (:364-383)` with slices `min(remaining, INTERLEAVE-current_step)` (`:368`); `yield_load_reservation` on every Hart switch (`:375`); devices ticked **once per full round** (all-Hart wrap) with `rtc_ticks = INTERLEAVE/INSNS_PER_RTC_TICK = 50` (`:376-380`; `INSNS_PER_RTC_TICK=100, CPU_HZ=1GHz`, `sim.h:78-79`). `idle()` calls `step(INTERLEAVE)` (`sim.cc:518-541`, with `instruction_limit` final-partial + `htif_exit(0)` at `:526-535`, `remote_bitbang->tick()` at `:539-540`).
- **IDs/boot [V]:** `processor_t::id` (`processor.h:381`), `reset_vec` reads `mhartid` (`sim.cc:452`), per-Hart `start_pc` override written directly to `state.pc` (`sim.cc:116-120,338-340`, restored in `proc_reset :563-571`).
- **Shared memory [V]:** functionally coherent host DRAM (`memcpy`); no timing model.
- **Synchronization [V]:** LR/SC reservation per-`mmu` (`mmu.h:269-304`, set `mmu.cc:260`, cleared on switch `sim.cc:375`, after SC, on init), `SC` bodies (`insns/sc_w.h`, `sc_d.h`) — correct only under Spike's interleaving.
- **Shootdowns — nuanced [V]:** `sfence_vma` (`insns/sfence_vma.h`: S/TVM/VTVM/novirt checks + `MMU.flush_tlb()`) and `hfence_gvma/vvma` (H + `flush_tlb`) flush **only the executing Hart's** TLB; software must IPI + remote `sfence`. (`fence` itself is only `MMU.flush_icache()`, `insns/fence.h`; `fence.i` adds S/`has_mmu` checks.) Separately, **Ziccid** maintains I-fetch vs D-store exclusion by looping **all** Harts: `for (p2 : sim->get_harts()) p2->mmu->flush_stlb_ppn(...)` (`mmu.cc:129-135,339-345`) + `reverse_tags`.
- **Cross-Hart IRQ/debug [V]:** any Hart's MMIO store mutates another Hart's `mip/mtimecmp`/`pending` (`clint.cc`, PLIC ctor loop `plic.cc:81` — with the source comment "PLIC contexts are contiguous in memory even if harts are discontiguous" at `:80`); Hart→hart SW IPI fast path via `processor::load/store addr 0` MSIP (`processor.cc:805-839`); halt-groups fan out (`debug_module.cc:243-248`); `ndmreset` resets all (`:1071-1075`).

---

## 11. Machine vs Hart boundary

Determined from `new`/`delete`, membership, and `simif_t` call edges:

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
| Interrupts | Backdoor `mip` writes via `friend clint/plic` + `get_harts()` iteration (`clint.cc`, `plic.cc`, `csrs.h:396`) | No — replace with `raise_irq(hart,cause)` push |
| Timers | `clint.tick(rtc_ticks)` (`clint.cc:102-119`) syncing `state.time` + `MTIP` per Hart (`:115-118`), driven once per full round from `sim::step` (`:376-380`); `INSNS_PER_RTC_TICK/CPU_HZ`; optional real-time mode | Yes — keep as `tick(mtime)` |
| Config | `cfg_t*` borrow + `isa/priv` strings + `platform.h` constants | No — replace with value `HartConfig` |
| Reset/boot | `reset()`, `sim->proc_reset(id)` (`processor.cc:176-177` → `sim.cc:563-571`), `reset_vec`/`start_pc`/DTB | Yes — keep `reset()` + vector, drop DTB |
| Debug | `halt_request` field (`processor.h:350-354`), `debug_mode`, `debug_module↔proc` back-pointer, DMI/ROM | Yes — keep as `DebugIf`, hide DM internals |
| Inspect/control | `put/get_csr`, `set_privilege`, `get_state/mmu`, `set_pmp/max_vaddr/extension_enable` | Yes — keep |
| Symbols/logging | `sim->get_symbol` (`sim.cc:505-508`), `FILE* log_file/ostream sout_`, `enable_log_commits`, `memtracer`, `MMU_OBSERVE_*` | No — inject `LoggerIf/SymbolIf`, optional |
| Custom | `register_extension/find_extension` dlopen + RoCC (`extension.h`, `extensions.cc`, `rocc.h/.cc`) | Yes — keep, but own lifetime (`unique_ptr`) |

---

## 13. Lifecycle

```
construction: spike.cc:552-556 sim_t s(...) (after parse_mem_layout :224,
              make_mems :261, mems :493-494, hartids default/check :524-542,
              dtb guards :544-549) → sim.cc:44-71 (htif, bus+debug_module :76,
              debug_mmu=NULL-proc :103, endian gate :93-101)
              → sim.cc:107-112 / 214-217 new processor_t(...)
              → processor.cc:33-86 (VU.p/TM.proc, int128 gates, new
                 mmu/disassembler, imsic, reset, register_base, X-loop)
configuration: set_pmp_num/granularity (cfg defaults 16/1<<PMP_SHIFT,
               cfg.cc:42-43; FDT values on DTB path), set_max_vaddr_bits
               (0/sv32/39/48/57/sbare from FDT, sim.cc:229-251),
               set_impl(IMPL_MMU_ASID/VMID), register_extension per --ext
               + memtracer per Hart (spike.cc:574-580),
               set_debug/configure_log/histogram (sim.cc:393-416)
reset: htif::start (:94-113: load_program + sim reset, or empty symbols)
       → sim::reset = set_rom only, dtb-gated (sim.cc:512-516)
       → Hart reset at construction (processor.cc:79) + DTB path (:253),
          each ending in guarded sim->proc_reset → sim.cc:563-571 +
          debug_module.proc_reset :1195-1199
boot: reset_vec @0x1000 → DTB/start_pc → first step
execution: sim.run (352-362: set_expected_xlen :357) → htif.run
           (fesvr/htif.cc:284-337: start :285, tohost==0 idle-spin :293-296,
           tohost/fromhost protocol + device_list.tick :298-329, stop/exit :331-333)
           → idle (518-541) → step(INTERLEAVE) (364-383) → proc.step(n)
interrupt/debug: device store → mip/halt_request → take_interrupt/enter_debug_mode
                 → take_trap → resume
shutdown: instruction_limit/htif_exit → ~sim_t (delete procs/debug_mmu, 345-350)
          → delete mems (spike.cc:588-589); ~processor_t histogram dump (88-103)
```

---

## 14. Specification sheet (this version)

| Item | Value [V] |
|---|---|
| Simulation | Functional ISA, CPI=1, single-threaded RR, SC |
| Widths | RV32I/RV64I/RV32E/RV64E; `paddr_bits()=56 (RV64)/34 (RV32)` (`processor.h:259`) |
| Privilege | M/S/U + VS/VU + Debug + MN; full delegation |
| Registers | XPR 31 (15 if E), FPR 32, VRF `VLEN ≤ 4096` (`isa_parser.cc:450-452`), PC, `elp` |
| CSRs | Full `encoding.h` map (~100 instances, RV32H halves, virtualized pairs, AIA IREG, counters, PMP, debug, envcfg/stateen) |
| Virtual memory | Sv32/39/48/57/64 + stage-2 X4; Svnapot/pbmt/inval/adu/ade/ukte |
| PMP | 64 max / 16 default (cfg default; device-tree path uses FDT value, default 0), TOR/NA4/NAPOT, ePMP/sPMP/deleg, `mseccfg` |
| Interrupts | M/S/VS + U + gext/LCOF/RAS; CLINT/PLIC/APLIC/IMSIC; in-code priority (`processor.cc:258-288`) |
| Debug | Sdext/Sdtrig, DMI/abstract/SBA/progbuf, triggers × 4 default, single-step, halt-groups |
| Extensions | §8 table (README versions); X + RoCC custom (`0x0b/0x2b/0x5b/0x7b`) |
| Hart ID/config | `uint32 id` (`processor.h:381`), `mhartid`, sparse IDs allowed (sorted, deduped at parse) |
| Memory model | Host-backed sparse DRAM (`calloc`-on-touch) + bus MMIO with fallback device; page-granular fast path; no timing |
| Simulator limits | `ICACHE 4096`, `TLB 256×3`, `PTE$ 251`, `HPM 29`, `GEILEN 31`, `INTERLEAVE 5000` (50 RTC ticks per full round) |

---

## 15. Plug-and-play Hart assessment

### What can be reused directly [V]

`processor.{h,cc}`, `state` inside it, `mmu.{h,cc}`, `csrs.{h,cc}`, `csr_init.cc`, `decode.h`, `decode_macros.h`, `encoding.h`, `opcodes.h`, `execute.cc`, `insn_template.*`, `insns/*` (1588), `triggers.*`, `vector_unit.*`, `v_ext_macros.h` (+ crypto macros), `isa_parser.h` + `disasm/isa_parser.cc`, `disasm/disasm.cc`, `softfloat/*`, `extension.h`, `rocc.h/.cc`, `entropy_source.h`, `imsic.h/.cc` (per-Hart files only).

Treat as *example backend, not Hart code*: `sim.{h,cc}`, `devices.{h,cc}`, `clint.cc`, `plic.cc`, `aplic.cc`, `ns16550.cc`, `rom.cc`, `debug_module.*`, `jtag_dtm.*`, `remote_bitbang.*`, `socketif.*`, `dts/dtb_discovery.*`, `fesvr/*`, `spike_main/*`, `cachesim.*`, `interactive.cc`.

### What prevents `processor_t` from being standalone [V]

1. **Borrowed machine context.** `simif_t* sim` + `const cfg_t* cfg` with no lifetime guarantee (`processor.h:374,376`). `cfg` must outlive every Hart; `sim` dereferenced on every fetch/load/store.
2. **God-object bus view.** `simif_t` exposes `get_harts()` (whole-machine Hart map), `get_cfg()`, `get_symbol()`, `debug_mmu`. Ziccid exclusion (`mmu.cc:129-135,339-345`), CLINT tick (`clint.cc:115`), PLIC build (`plic.cc:81`), debug reset all iterate *all* Harts. A standalone Hart must not know about other Harts.
3. **Backdoor interrupts.** `clint_t/plic_t` are `friend`s writing `state.mip` directly instead of an IRQ-line interface.
4. **Debug coupling.** `halt_request` public mutable field polled inside `step()`; `debug_module` holds `simif_t*` and pokes Harts; DM range from `platform.h`/`bus`, gated by `is_debug_module_access`.
5. **Host I/O coupling.** Ctor takes `FILE* log_file` + `std::ostream& sout_`; disassembly/symbol lookup calls `sim->get_symbol()`.
6. **Leaked lifetimes.** `custom_extensions*` never deleted; `socketif*` never deleted; IMSIC-MMIO `new` handed to `bus` without ownership (`sim.cc:259-280`).
7. **Hardcoded platform.** `platform.h` bases, `DEFAULT_RSTVEC/ISA/PRIV`, `GEILEN`, `paddr_bits()` are compile-time constants, not Hart configuration.
8. **Functional-only semantics.** No stall, backpressure, or NVM timing/persistence hooks. `step(n)` always retires `n` instructions (modulo traps/WFI/debug).

### Clean standalone boundary [I] — ordered plan

0. Freeze reuse set (no code change).
1. Introduce narrow `hart_if.h` (`PhysBusIf`/`IrqIf`/`DebugIf`) + temporary `SimIfAdapter → simif_t`; smoke-test one Hart.
2. Replace `simif_t*` inside `mmu_t`/`processor_t`: `addr_to_mem→fast_ptr`, `mmio_*→io_*`, `is_debug_module_access→HartConfig::debug_range`, Ziccid `get_harts()` loop → `bus->tlb_shootdown(ppn)`, `proc_reset` → `ResetIf` callback, `get_symbol` → nullable `SymbolIf*`. Acceptance: `processor.h`/`mmu.h` no longer include `sim.h`/`devices.h`/`debug_module.h`.
3. Own configuration: value `HartConfig{isa,priv,hartId,resetVec,pmps,pmpGran,triggers,cacheBlockSz,bigEndian,debugRange,maxVaddrBits}`; ctor `(HartConfig, PhysBusIf*, IrqIf*, DebugIf*, LoggerIf*)`; delete `cfg_t`/`platform.h` include from Hart headers.
4. Push interrupts: remove `friend clint/plic`; add `raise_irq/clear_irq/tick_time/msip`; CLINT/PLIC become machine-side `IrqIf` + MMIO.
5. Decouple debug: `halt_request` field → `DebugIf` pending flag checked at same `step()` entry; DM fully machine-side; Hart keeps architectural `enter_debug_mode/dcsr/dpc/single_step/TM`.
6. Own lifetimes/logging: `unique_ptr<mmu/disassembler/extension>`; `LoggerIf{log_insn,log_mem}` nullable (commit-log state stays as co-sim feed); split `processor : abstract_device_t` MSIP-slave into explicit `msip(bool)`.
7. Single-Hart bring-up without DTB/HTIF: machine preloads `resetVec` payload into `PhysBusIf`, `reset()`, `step(n)`. Multi-Hart later: N `StandaloneHart`s sharing one `PhysBusIf` (coherent NVM+bus), per-Hart `IrqIf`, bus-owned `tlb_shootdown` fan-out + LR/SC arbitration.

---

## 16. Presentation-ready summary

### 1-slide executive overview

> Spike (`1.1.1-dev @1e05dda`) is a **functional, sequentially-consistent, single-threaded ISA reference** for 1+N RISC-V Harts. A Hart is **not** `processor_t` alone but a **Hart complex** (`processor_t + state_t + per-Hart mmu/TLB/icache + CSR file + VU + triggers + disassembler + optional IMSIC + extensions**) attached to a shared machine (`sim_t`+bus+DRAM+CLINT/PLIC+debug+HTIF) through the narrow `simif_t` waist. Execution is a **fast icache-chained path** plus a **slow observably-correct path**; memory is **host-backed functional** with page-granular MMIO fallback; control is **delegating traps + backdoor interrupts + ROM debug entry**. Reuse requires replacing `simif_t/cfg/friends/platform` with `PhysBusIf/IrqIf/DebugIf/HartConfig`.

### Block diagram

See §4.

### Hart-vs-machine diagram

```
Hart (per-thread)                    Machine (shared)
─────────────────                    ────────────────
pc/XPR/FPR/prv/v  ─── executes ──→   bus → DRAM (fast_ptr/memcpy)
CSRs/mip/mie      ←── backdoor ──   CLINT/PLIC/APLIC/IMSIC (raise)
mmu/TLB/icache    ─── translate ─→   addr_to_mem? memcpy : mmio_*
VU/FPU/TM/es      ─── tick ──────   mtime / tick(rtc_ticks)
halt_request      ←── debug ────   debug_module/DMI/ROM
isa/cfg snapshot  ←── config ───   cfg_t/DTB/platform.h
commit logs       ─── observe ──→   log_file/sout_/get_symbol
```

### Concise specification table

See §14.

### 5–10 step instruction-execution flow

1. Halt poll → 2. Interrupt poll → 3. Fast (`access_icache`) vs slow (`load_insn`) fetch+translate → 4. `decode_insn` (mask/match) → 5. `insn_func` (reg/CSR/mem) → 6. Retire (`advance_pc`, commit log) → 7. `take_trap`/`take_interrupt`/trigger/WFI handling → 8. `minstret/mcycle.bump` (CPI=1) → next instruction. (Details §5.)

### Key source files/classes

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
| Machine/sim | `riscv/sim.h`, `riscv/sim.cc`, `riscv/simif.h`, `riscv/cfg.h/.cc`, `riscv/platform.h`, `devices.h/.cc` |
| Custom | `riscv/extension.h`, `riscv/extension.cc`, `riscv/extensions.cc`, `riscv/rocc.h/.cc`, `customext/` |
| Host/target | `fesvr/*`, `spike_main/spike.cc` |
| Observability | `riscv/memtracer.h`, `riscv/tracer.h`, `riscv/log_file.h`, `riscv/cachesim.*`, `riscv/interactive.cc` |

### Recommended standalone Hart abstraction

```cpp
// hart_if.h — the only headers your custom simulator includes to own a Hart.
#pragma once
#include <cstdint>
#include <string>

struct HartConfig {
  std::string isa  = "rv64imafdc_zicntr_zihpm";
  std::string priv = "MSU";
  uint32_t hartId = 0;
  uint64_t resetVec = 0x80000000;
  unsigned pmps = 16, pmpGran = 0, triggers = 4, cacheBlockSz = 64;
  bool haltOnReset = false, bigEndian = false;
  unsigned maxVaddrBits = 39;
  uint64_t debugBase = 0, debugSize = 0;
};
struct PhysBusIf {
  virtual char* fast_ptr(uint64_t paddr) = 0;  // nullptr = MMIO path
  virtual bool  io_read (uint64_t paddr, size_t len, uint8_t* out) = 0;
  virtual bool  io_write(uint64_t paddr, size_t len, const uint8_t* in) = 0;
  virtual bool  reservable(uint64_t paddr) { return fast_ptr(paddr) != nullptr; }
  virtual void  tlb_shootdown(uint64_t /*ppn*/) {}
  virtual ~PhysBusIf() = default;
};
struct IrqIf {
  virtual void raise(unsigned cause) = 0;
  virtual void clear(unsigned cause) = 0;
  virtual void tick(uint64_t mtime) = 0;
  virtual ~IrqIf() = default;
};
struct DebugIf { virtual void on_enter_debug(unsigned cause) = 0; virtual ~DebugIf() = default; };
struct LoggerIf {
  virtual void log_insn(uint64_t pc, uint32_t bits, const char* disasm) = 0;
  virtual void log_mem(uint64_t addr, uint64_t val, uint8_t size, bool is_write) = 0;
  virtual ~LoggerIf() = default;
};
class StandaloneHart {
 public:
  StandaloneHart(const HartConfig&, PhysBusIf*, IrqIf*, DebugIf* = nullptr, LoggerIf* = nullptr);
  ~StandaloneHart();
  void reset();
  void step(uint64_t n);
  void put_csr(unsigned which, uint64_t val);
  uint64_t get_csr(unsigned which) const;
  void raise_irq(unsigned cause);
  void msip(bool level);
  void enable_commit_log(bool);
};
```

**Migration mapping (Spike → standalone):** `simif_t::addr_to_mem → PhysBusIf::fast_ptr`; `mmio_* → io_*`; `get_harts()` loops → `tlb_shootdown` fan-out in your bus; `friend clint/plic backdoor mip` → `raise_irq/clear`; `halt_request` field → `DebugIf`; `cfg/platform/DTB/HTIF` → `HartConfig + resetVec + preloaded image`; `FILE*/sout_/get_symbol` → `LoggerIf` (nullable); `extension_t*` raw → `unique_ptr` registry.

*End. Implementation claims cite files above for `1e05dda`; spec versions follow `README.md`; standalone guidance is architectural recommendation, not existing Spike behavior.*

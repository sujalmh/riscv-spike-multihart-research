# Independent RISC-V Hart Audit — ultraembedded/riscv (RV32IM Verilog + C++ ISS)

> **Target:** `github.com/ultraembedded/riscv` (depth-1 clone, Sep 2026; `riscv_core.v:1-10` header `V1.0.1`, BSD, 2014–2019).
> **Why this repo:** the request was "independent CPU hart implementation" after the Spike audit, clarified as "full risc v cpu hart". This is the best-fit *full, independent, self-contained hart*: pipelined RV32IM RTL hart + its own C++ golden ISS + two complete machine tops (TCM + cached AXI), U/S/M + basic MMU, single-hart, no Spike/QEMU dependency.
> **Method:** source-level audit of all of `core/riscv/*.v` (~6k lines), `isa_sim/*` (~4k lines), `top_tcm_axi/src_v/*`, `top_cache_axi/src_v/*`, `README.md`, `isa_sim/README.md`. Same evidence discipline as the Spike docs.
> **Evidence notation:** **[V]** verified in this clone (`file:line`) · **[S]** RISC-V spec fact · **[I]** interpretation/inference.
> **Companion:** `../spike/spike-hart-architecture-overview.md` (Spike `1.1.1-dev @1e05dda`, RV64-centric functional model). §14 contrasts the two harts directly.

---

## 1. Repo overview — what it is and is not

**[V]** `README.md:1-6`: *"A 32-bit RISC-V core written in Verilog and an instruction set simulator supporting RV32IM. This core has been tested against a co-simulation model and exercised on FPGA."*

| Question | Answer |
|---|---|
| What is it? | Complete **RV32IMZicsr** hard hart (synthesizable Verilog 2001, Verilator/FPGA friendly) **plus** its own RV32IM C++ ISS used as co-sim golden model, plus two example SoC tops. Independent of Spike/QEMU/Sail — own fetch/decode/issue/execute/LSU/CSR/MMU RTL and own ISS decoder. |
| Level of modeling **[V+I]** | **Cycle-level pipelined hardware** (stall/flush/bypass/FIFOs, 2-stage MUL, ~34-cycle DIV, cache FSMs), not a functional shortcut like Spike's `step(n)` with CPI=1. The ISS side is functional (zero-latency `SimpleMemory`, `memory.h:49-165`). |
| Machine model **[V]** | Hart RTL (`core/riscv/`, 18 files) + TCM top (64 KB DP-RAM + AXI4 slave preload + AXI4-Lite peripheral port, `riscv_tcm_top.v`) + cache top (16 KB 2-way I$ + 16 KB 2-way write-back D$, 2× AXI4 masters, `riscv_top.v`) + SystemC/Verilator TBs. No CLINT/PLIC/DRAM controller inside — interrupt is one wire, timer is an internal cycle counter. |
| Claim vs reality | `README.md:16-20` claims I+M+CSR, U/S/M, "basic MMU … booting Linux with atomics SW emulation", priv v1.11, RISCV-DV cosim vs C++ model, 2.94 CoreMark/MHz. RTL **defaults** are M-mode-only, MMU-off (`riscv_core.v:48-49` `SUPPORT_SUPER=0,SUPPORT_MMU=0`; both tops only override cache range, `riscv_top.v:198-202`, `riscv_tcm_top.v:167-171`). S/MMU exist in RTL but are opt-in params. In-repo TBs stub the lockstep compare (see §13). The RISCV-DV/exactstep link is external, not reproduced in-repo. |

**Takeaway [I]:** this is a *real hart you can synthesize*, whereas Spike is a *golden functional model you can boot Linux on*. Audit accordingly: timing/area/FPGA concerns here are first-class; ISA breadth is deliberately narrow (RV32IM, no C/A/F/D/V/H/debug/PMP).

---

## 2. Hart overview — boundary

**[S]** A RISC-V hart = independent fetch/execute unit with own regs/PC/CSRs/priv, sharing memory + interrupt fabric.

**True single-hart complex [V+I]:**

```
riscv_core (fetch/decode/issue/regfile/pipe_ctrl + exec/alu + mul + div + lsu + csr/csr_regfile + mmu)
+ I/D memory ports (fetch instruction port + load/store port, §7)
+ reset_vector_i / cpu_id_i / intr_i wires
```

**Hart vs machine in one sentence [I]:** the hart is everything inside `riscv_core.v:42-91` port boundary; the machine is everything outside it — SRAM/TCM, I$/D$, AXI bridges/muxes, preload/DMA slave, peripheral bus, external interrupt controller (not provided), reset splitter, TB/ELF loader.

Module inventory **[V]** (`core/riscv/`, `wc -l` in audit notes):

| Module | File | Role |
|---|---|---|
| `riscv_core` | `riscv_core.v:42-642` | Top: params, port boundary, all unit interconnect |
| `riscv_defs` | `riscv_defs.v:1-538` | Opcodes, ALU ops, CSR addresses/masks, priv/exception/IRQ codes |
| `riscv_fetch` | `riscv_fetch.v:1-267` | PC, branch accept, I-port handshake, skid buffer |
| `riscv_decode` + `riscv_decoder` | `riscv_decode.v:1-166`, `riscv_decoder.v:1-236` | Optional extra pipe register + combinational classifier/router |
| `riscv_issue` + `riscv_pipe_ctrl` + `riscv_regfile` | `riscv_issue.v:1-607`, `riscv_pipe_ctrl.v:1-476`, `riscv_regfile.v:1-407` | Issue gating, scoreboard/forwarding, E1/E2/WB tracking, GPRs |
| `riscv_exec` + `riscv_alu` | `riscv_exec.v:1-421`, `riscv_alu.v:1-207` | Immediates, ALU, branch resolution (registered + combinational) |
| `riscv_multiplier` / `riscv_divider` | `riscv_multiplier.v:1-161`, `riscv_divider.v:1-179` | 2-stage MUL, ~34-cycle restoring DIV |
| `riscv_lsu` | `riscv_lsu.v:1-527` | Align/byte-enable, depth-2 tag FIFO, misalign trap, fault priority, cache-op decode |
| `riscv_csr` + `riscv_csr_regfile` | `riscv_csr.v:1-353`, `riscv_csr_regfile.v:1-643` | CSR re-decode, priv checks, trap entry/exit, counters, interrupt latch |
| `riscv_mmu` | `riscv_mmu.v:1-570` | 1-entry ITLB/DTLB, 2-level Sv32 walker on D-port, permission checks |
| `riscv_trace_sim` | `riscv_trace_sim.v:1-276` | Verilator-only disassembly strings, no RTL effect |
| `riscv_xilinx_2r1w` | `riscv_xilinx_2r1w.v:1-156` | Optional Xilinx RAM16X1D regfile banks |

---

## 3. Hart architecture — subsystems, params, flow

### 3.1 Params = the configuration story [V]

`riscv_core.v:46-56`:

```verilog
SUPPORT_MULDIV=1, SUPPORT_SUPER=0, SUPPORT_MMU=0,
SUPPORT_LOAD_BYPASS=1, SUPPORT_MUL_BYPASS=1,
SUPPORT_REGFILE_XILINX=0, EXTRA_DECODE_STAGE=0,
MEM_CACHE_ADDR_MIN=0x80000000, MAX=0x8fffffff
```

Propagation **[V]**: `EXTRA_DECODE_STAGE,SUPPORT_MULDIV→u_decode` (`riscv_core.v:259-261`); `SUPPORT_MMU→u_mmu/u_fetch` (`:296`, `:608`); bypass/Xilinx/MULDIV→`u_issue` (`:500-504`); `SUPPORT_SUPER,MULDIV→u_csr` (`:408-409`); cache range→`u_mmu/u_lsu` (`:295`, `:364-365`). `README.md:30-40` documents all nine. `SUPPORT_DUAL_ISSUE` (`riscv_issue.v:48`, tied 1 at `riscv_core.v:504`) is **dead** — no other reference, Slot0 only (`riscv_issue.v:454-496`).

### 3.2 Ports = the hart boundary [V]

`riscv_core.v:62-90`: `clk_i, rst_i` (async-assert, e.g. `riscv_fetch.v:103,131,155,181`); D-port (`mem_d_addr_o/data_wr_o/rd_o/wr_o[3:0]/cacheable_o/req_tag_o[10:0]/invalidate_o/writeback_o/flush_o` out; `data_rd_i/accept_i/ack_i/error_i/resp_tag_i` in); I-port (`mem_i_rd_o/flush_o/invalidate_o/pc_o` out; `accept_i/valid_i/error_i/inst_i` in); `intr_i` (1 bit), `reset_vector_i[31:0]`, `cpu_id_i[31:0]`. No AXI/SRAM/CLINT/PLIC inside — those live in tops (§11).

### 3.3 Pipeline and control [V]

Organization `riscv_core.v:224-638`: `u_fetch → u_decode → u_issue (+regfile+pipe_ctrl) → parallel u_exec/u_lsu/u_mul/u_div/u_csr → converge in u_pipe_ctrl (E1/E2/WB)` (`u_issue.v:238-320`).

- **Fetch** (`riscv_fetch.v:174-263`): `pc_f_q/pc_d_q`, `+4` aligned (`:189,:226`), `icache_rd = active & accept & !busy` (`:225`), skid buffer on backpressure (`:236-263`). Stall = `!fetch_accept||busy||!icache_accept` (`:94`).
- **Decode register (optional)**: `EXTRA_DECODE_STAGE` (`riscv_decode.v:89-163`): `1` = 67-bit buffer with `squash_decode_i` clear (`:98-99`); `0` = straight-through (`:155-161`). Default 0.
- **Issue/commit tracking** (`riscv_pipe_ctrl.v:143-153` `PCINFO_*`; E1 `:157-214`, E2 `:232-308`, WB `:358-439`): E1 captures issue; E2 merges ALU/CSR/DIV (`:302-307`) then load/mul bypass mux (`:310-323`); WB merges mem/mul final (`:433-438`). Stall while `DIV_E1 & !complete` or `(LOAD||STORE)_E2 & !mem_complete` (`:332`); E1/E2/WB hold on stall (`:179-180,:260-261,:386-387`); `exec_hold/mul_hold=stall` freeze exec/mul (`riscv_issue.v:322-323`, `riscv_exec.v:264-265`, `riscv_multiplier.v:124-125,149-150`).
- **Flush/squash/kill**: fetch `squash_decode = branch_request` (`riscv_fetch.v:126`), response drop on `branch_w|branch_d_q` (`:213,:257`); issue `squash = pipe_squash_e1_e2` (`riscv_issue.v:362`), `opcode_valid = fetch_valid & ~squash & ~csr_branch` (`:178`); pipe `squash_e1_e2 = |exception_e2` (`riscv_pipe_ctrl.v:343,353`, held 1 extra cycle, clears E1/E2 `:263-276`); LSU regs cleared on E1 load/store fault (`riscv_lsu.v:279-294`); WB valid + RD-valid squashed on mem faults (`riscv_pipe_ctrl.v:404-415,421-424`).
- **Branches**: two exec paths (`riscv_exec.v:406-417`): registered `branch_request/taken/ntaken/source/pc/call/ret/jmp` (1 cycle after `opcode_valid :395-404`) + combinational direct `branch_d_request/pc`. Issue: `branch_request = csr_req|d_exec_req`, **CSR wins** (`riscv_issue.v:181-183`). Pipe records predicted target/NPC, raises `MISALIGNED_FETCH` if taken target `[1:0]!=0` (`riscv_pipe_ctrl.v:69-70,138,196,200-201`). `call` iff `JAL rd==1` (`:331`), `ret` iff `JALR rs1==1 & imm==0` (`:340`), else jmp; `Bxx` compare `:344-373` with helpers `:274-303`.
- **Forwarding/scoreboard** (`riscv_issue.v:335-409,464-496`; `riscv_pipe_ctrl.v:46-47,319-322,433-436`): operand mux order raw-regfile → WB → E2 → E1 (E1 last-wins, "newest wins" comment `:466`); `x0` forced 0 (`:489-492`). If bypass disabled, E2 hazards block (`:376-385`); E1 load/mul **always** block (`:388-389`); load/store in E1 blocks mul/div/csr next cycle (`:392-393`); RAW on rs1/rs2/rd blocks (`:399-402`); no issue while `lsu_stall|stall|div_pending|csr_pending` (`:396`).

---

## 4. Block-level architecture

Determined from instantiation, params, and port edges — not names:

```
┌────────────────── ULTRAEMBEDDED HART (riscv_core) ───────────────────┐
│ fetch (PC/skid) → decode(+opt reg) → issue+regfile+pipe_ctrl (E1/E2/WB)│
│ ┌────────┐ ┌────────┐ ┌────────┐ ┌────────┐ ┌───────────────────────┐ │
│ │ EXEC+  │ │ MUL    │ │ DIV    │ │ LSU    │ │ CSR+regfile+MMU       │ │
│ │ ALU    │ │ 2-stg  │ │ ~34cyc │ │ align, │ │ trap entry/exit,      │ │
│ │ branch │ │ hi/lo  │ │ restor.│ │ tagFIFO│ │ mideleg, counters,    │ │
│ │ resol. │ │ sign   │ │ abs/inv│ │ misaln │ │ Sv32 walk permission  │ │
│ └────────┘ └────────┘ └────────┘ └────────┘ └───────────────────────┘ │
│ regfile 1W2R (flop or Xilinx RAM16X1D), x0 hardwired, external bypass │
└──────────────┬───────────────────────────────┬────────────────────────┘
               │ I-port (rd/pc/flush/inv │ D-port (addr/wdata/rd/wr/
               │  + accept/valid/err)    │  cacheable/tag/maint + rd/
               │  + MMU I-translate      │  accept/ack/err + MMU D-xlte)
┌──────────────▼───────────────────────────▼────────────────────────────┐
│ MACHINE (tops): TCM SRAM / I$+D$ / AXI bridges+muxes / preload slave / │
│ peripheral port / reset splitter / TB+ELF loader / ext IRQ source     │
└────────────────────────────────────────────────────────────────────────┘
```

Per-hart vs shared **[V]**: per-hart = everything in `riscv_core` + its TLB entries + GPRs + CSRs; shared = SRAM/caches/AXI/TB/ELF image/`intr_i` source. Single-hart only: `cpu_id_i→MHARTID` (`riscv_csr_regfile.v:59,195`; `riscv_csr.v:73,178`; `riscv_core.v:75,432`), tied `CORE_ID=0` in both tops (`riscv_top.v:50,128,219`; `riscv_tcm_top.v:51,138,188`); `MHARTID_VALUE 0` in ISS (`riscv_isa.h:552`). No hart array, IPI, coherence, atomics bus path.

---

## 5. Instruction execution (RTL path)

`u_fetch → u_decode → u_issue → {u_exec,u_lsu,u_mul,u_div,u_csr} → u_pipe_ctrl E1/E2/WB → regfile/CSR/memory/PC`.

| Step | What happens | Evidence |
|---|---|---|
| 1. Reset/boot | `reset_q` forces 1-cycle branch to `reset_vector_i` (`riscv_csr.v:317-333`) → `branch_csr_request/pc_o` (`:340-341`) → highest-priority issue branch (`riscv_issue.v:181-183`) → fetch buffered branch (`riscv_fetch.v:99-124`). `fetch.active_q` resets 0 and sets only on branch (`:131-135`), so nothing fetches until reset-vector branch. Priv=M everywhere (`riscv_fetch.v:108,196`; `riscv_issue.v:170-171`; `riscv_csr_regfile.v:508,537`). TCM default `BOOT_VECTOR=0x2000` (`riscv_tcm_top.v:50,144,187`); cache top exposes `reset_vector_i` (`riscv_top.v:84,218`). | `riscv_csr.v:317-341`, `riscv_fetch.v:99-135`, tops |
| 2. Fetch | `pc_f/pc_d`, `+4`, accept/valid/error handshake + MMU I-translate gate (`riscv_mmu.v:347-355`). Faults substitute opcode 0 downstream. | `riscv_fetch.v:174-263`, `riscv_decode.v:92,134`, `riscv_issue.v:235-236` |
| 3. Decode/classify | Combinational `invalid = valid & ~all-known` (`riscv_decoder.v:61-120`); M gated by `enable_muldiv_i` (`:113-120,:209-219`); route exec/lsu/branch/mul/div/csr (`:168-234`); illegal + fetch-fault forced into CSR pipe (`:221-234`); CSR E1 raises `ILLEGAL_INSTRUCTION` (`riscv_csr.v:248-249`). | `riscv_decoder.v`, `riscv_defs.v:60-293` |
| 4. Issue | `opcode_valid = fetch_valid & ~squash & ~csr_branch`; operand fetch + forward mux; scoreboard/CSR-pending/DIV-pending/LSU-stall gating; broadcast same opcode/PC/idx/operands to all units, `csr_opcode_valid = issue & ~interrupt`. | `riscv_issue.v:178,335-360,396-425,464-533` |
| 5. Execute/M/MUL/DIV/CSR/LSU | ALU imm/RRR/shift/LUI/AUIPC/JAL(R)→PC+4 (`riscv_exec.v:89-96,105-241`; `riscv_alu.v:91-202`); MUL 2-stage signed/unsigned (`riscv_multiplier.v:69-158`); DIV restoring ~34c (`riscv_divider.v:78-166`, issue-blocked `:335-348`); CSR re-decode + priv check (`riscv_csr.v:104-148`); LSU align + tag FIFO + fault priority (`riscv_lsu.v:149-434`). | files as cited |
| 6. Retire/commit | E1→E2→WB convergence, bypass muxes, mem/mul final merge, WB CSR write (`riscv_csr.v:426-434` from `csr_writeback_*`), regfile write (x0 dropped), branch commit, trap branch commit. | `riscv_pipe_ctrl.v:157-439`, `riscv_regfile.v:93-231`, `riscv_csr_regfile.v:582-633` |
| 7. Trap/interrupt | CSR-regfile trap entry (M vs delegated-S), `mtvec/stvec` verbatim branch, `mepc/sepc`, `mcause/scause={int,cause[3:0]}`, `mtval/stval` = fault PC/addr/0; interrupt latched `take_interrupt`, injected as `EXCEPTION_INTERRUPT` at E2. | `riscv_csr_regfile.v:250-251,365-431,582-633`, `riscv_csr.v:280-288`, `riscv_pipe_ctrl.v:291-292` |

**Why this shape [I]:** single-issue in-order pipe with parallel functional units arbitrated at issue and re-converged by tag/valid tracking — classic small FPGA core. Contrast Spike: no pipeline at all, `step(n)` retires n instructions functionally with CPI=1.

---

## 6. Architectural state

| Category | State [V] | Arch vs implementation [I] |
|---|---|---|
| PC + control | `pc_f_q/pc_d_q` (`riscv_fetch.v:174-220`), `priv_x_q` (`riscv_issue.v:167-173`), `csr_mpriv_q` (`riscv_csr_regfile.v:102,216,264`) | PC/priv arch; F/D PC pair + shadow priv are pipeline copies |
| Integer | 31 flops `r1-r31` (`riscv_regfile.v:93-123`, reset 0 `:167-197`, writes `if(rd==n)` so x0 dropped `:201-231`); async reads `:237-313` + ABI aliases `:126-157`; Xilinx RAM16X1D option (`:46,:69-87`, `riscv_xilinx_2r1w.v:44-122`) | Arch (+ FPGA mapping option) |
| Priv/virt | `MSTATUS/MPP/MPIE/MIE/SPP/SPIE/SIE/SUM/MXR/MPRV` subset, no H/V | Arch subset; `SSTATUS` view omits MXR/MPRV (`riscv_defs.v:445`) though logic exists |
| Interrupt | `MIE/MIP/MIDELEG/MEDELEG/SIE/SIP`, `MTIMECMP`, internal `mcycle` timer | Arch subset; `MTIMECMP 0x7C0` non-standard (`riscv_defs.v:376-377`) |
| CSRs | §8 table; unknown CSR reads 0 / writes ignored (`riscv_csr_regfile.v:211,462-463` — deviation, no illegal trap) | Arch subset + sim hacks (`DSCRATCH/SIM_CTRL` under `verilator\|verilog_sim` only, `:559-576`) |
| Translation | `SATP` (PPN/ASID-ignored/MODE), 1-entry ITLB/DTLB (`riscv_mmu.v:287-289,361-363`) | CSR arch; TLB count pure implementation |
| Counters | `mcycle/mtime-alias/mtimeh/mtimecmp` only; no `minstret/hpm/counteren/inhibit/cycleh/instreth` | Minimal subset |
| Debug | None (only `DSCRATCH/SIM_CTRL` putc/exit/trace/printf sim hack; `RISCV_REGNO_*` constants `riscv_defs.v:532-538`) | Sim-only, not Sdext/Sdtrig |
| Trace | `riscv_trace_sim` disassembly strings under `` `verilator `` only (`:53,:115-273`); instantiated `:459-474` / `:540-604`; `get_register/set_register` Verilator hooks (`riscv_regfile.v:319-401`, set is no-op stub) | Pure sim |

CSR access rule **[V]** (`riscv_csr.v:137-148`): `priv=opcode[29:28]`, `readonly=(op[31:30]==3)`, fault only if `SUPPORT_SUPER` and (RO-write or `cur_priv<csr_priv`); with default `SUPER=0` **no priv/RO check at all**. Bad opcode saved for `xtval` (`:233-234`).

---

## 7. Memory subsystem

- **Golden rule [V+I]:** hart never touches SRAM/AXI directly — only I-port (`rd/pc/flush/invalidate` + `accept/valid/error/inst`) and D-port (`addr/wdata/rd/wr/cacheable/tag/invalidate/writeback/flush` + `data_rd/accept/ack/error/resp_tag`). Caches/AXI/TCM are machine-side.
- **LSU [V]** (`riscv_lsu.v:149-434`): `LB/LH/LW/LBU/LHU/LWU + SB/SH/SW`; addr `rs1+I/S-imm` (`:191,:193`); byte enables `:180-250`; unaligned `LW/SW` (`[1:0]!=0`) / `LH/SH` (`[0]!=0`) suppress mem req, set `mem_unaligned_e1`, stall, synthesize E2 fault, return fault addr as result (`:195-207,:307,:337,:356,:385-386,:417,:428-434`) — **trap, no multi-beat emulation**. Response align/extend by depth-2 tag FIFO (`addr/signed/half/byte/load :357-362`). Fault priority: `misalign-load/store > page-load/store (error&mmu_flag) > bus-load/store` (`:420-434`).
- **Cache hints [V]:** `MEM_CACHE_MIN<=addr<=MAX` in LSU (`:315-316`), recomputed post-translate in MMU (`riscv_mmu.v:459-468`); core default `0x80000000-0x8fffffff` (`riscv_core.v:54-55`); both tops override to full range (`riscv_top.v:51-52`; `riscv_tcm_top.v:53-54,169-170`); `dcache_mux` routes purely on `mem_cacheable_i` (`dcache_mux.v:102-157`).
- **D-cache maintenance [V]:** decoded as `CSRRW` to `0x3A0-3A2` (`riscv_lsu.v:253-255`) — i.e. the **PMP `pmpcfg0/1/2` addresses** (`riscv_defs.v:404-409`), force cacheable (`:315-316`) and emit `flush/writeback/invalidate` (`:320-322`). ISS models them as const-0 (`riscv.cpp:773-775`). PMP itself is absent.
- **MMU [V]** (`riscv_mmu.v`, `SUPPORT_MMU` param `:49`; bypass when 0, `:537-567`): Sv32 2-level walk (`riscv_defs.v:457-464`: 10-bit idx, 4 B PTE, 12-bit offset); `ptbr={satp[19:0],12b0}` (`:193`); L1/L2 addr `:234,:252`; leaf iff R|W|X (`:250`); superpage synth `:258`, 4 KB `:268`; `!PRESENT|bus_err` → permission fault (`:244-247,:266-276`). No A/D update/check, no superpage-misalign/reserved checks. `satp` (`defs.v:450-452`: PPN/ASID/MODE); `vm_enable=satp[31]` (`:192`); D-side gated on `priv!=M` (`:196,:202`); I-side on `fetch_priv!=M` (`:195,:201`) with `branch_csr_priv = satp[MODE]?cur:M` (`riscv_csr.v:342`) forcing M-fetch when bare. `MODE=1` = Sv32; ASID ignored. 1-entry I+DTLB (`:287-289,:361-363`), flush on `satp_write|sfence` (`riscv_csr.v:299`), D-miss beats I (`mmu.v:209-211`). PTE fetch multiplexed on D-port with tag `{0,3'b111,7'b0}` (`:530`, resp `:144-148`). Permission: I `:316-337` (S faults U-page/`!X`; U faults `!X|!U`); load `:388-409` (S faults U&!SUM else `!(R|(MXR&X))`; U `!R|!U`); store `:411-432` (S U&!SUM else `!R|!W`; U `!R|!W|!U` — note R required for stores). `SUM/MXR` from mstatus (`riscv_csr.v:350-351`); data priv `MPRV?MPP:cur` (`:347`). Fault plumbing: I `fetch_out_rd=(~vm&rd)|(hit&~fault)`, translated PC, `fetch_in_fault` (`:347,:348,:355`); D rd/wr gated `hit&~fault`, translated addr, accept incl `fault_r`, ack/error OR fault (`:449-451,:473-480`).
- **TCM machine [V]** (`top_tcm_axi/src_v/`): 64 KB DP-RAM (`tcm_mem_ram.v:67-108`, 16 K words, byte-strobe, registered read); `tcm_access = base<=addr<base+65536` (`dport_mux.v:113`) with TCM-vs-EXT steering + hold-on-switch (`:119-170`); AXI→pmem burst converter (`tcm_mem.v:117-161`); port-1 mux ext-priority (`:168-171`); I-fetch `accept=1`, valid delayed 1c (`:200-210`); D 1-cycle ack/tag (`:215-259`); Verilator backdoor (`:265-290`); `dport_axi` 1-outstanding bridge, 2-deep FIFOs (`dport_axi.v:89-231`). Map: `0x0000_0000-0x0000_ffff` TCM, boot `0x2000`, `0x8000_0000+` peripherals (`README.md:62-68`; note text says `RISCV_BOOT_ADDRESS` but RTL param is `BOOT_VECTOR`, `riscv_tcm_top.v:50,144,187`). Roles: `axi_t_*` full AXI4 slave for preload/DMA (`riscv_tcm_top.v:72-87,100-110`); `axi_i_*` AXI4-Lite master (`:64-71,:91-99`). Reset split `rst_i` (mem/AXI) vs `rst_cpu_i` (core, `:62-63,:176` vs `:215,:268,:328`) to preload before release (`README.md:60,74-76`).
- **Cache machine [V]** (`top_cache_axi/src_v/`): 16 KB 2-way I$ + 16 KB 2-way write-back allocate-on-write D$ (256 lines × 32 B/8 words: `icache.v:100-116`; `dcache_core.v:79-96,104-109,721-789`); I$ read-only (AXI write tied 0, `icache.v:531-540`), refill `ARADDR={lookup[31:5],5b0}`, `ARLEN=7` (`:543-548`); D$ `EVICT`-dirty-then-`REFILL`, hit-dirty mark (`dcache_core.v:307-342,372-398,721-765`), line `len=7` (`:928-933`); 2× full AXI4 masters (`riscv_top.v:61-118`, `u_dcache→axi_d`, `u_icache→axi_i` `:146-195,:238-281`; burst `INCR`, FIFOs, 2-outstanding `dcache_axi.v:102-251`); FSMs `RESET/FLUSH_ADDR/FLUSH/LOOKUP/READ/WRITE/REFILL/EVICT/...` (`dcache_core.v:132-144`; I$ `FLUSH/LOOKUP/REFILL/RELOOKUP`, `icache.v:158-162,433-488`); uncached path drops maint ops (`dcache_if_pmem.v:102-108,168-204`).

---

## 8. ISA and specification coverage (this clone)

Spec claims **[V]** `README.md:16,19`: RV32 I+M+CSR (`RV32IMZicsr`), U/S/M, basic MMU, base v2.1 + priv v1.11 (PDFs in `doc/`).

| Capability | Repo truth | Implementation |
|---|---|---|
| RV32I v2.1 (all R/I/S/B/U/J, shifts, LUI/AUIPC, JAL(R), 6 branches, 5 loads, 3 stores, FENCE, ECALL/EBREAK) | [V] | `riscv_decoder.v:60-120,168-234`, `riscv_defs.v:60-293`, `riscv_exec.v:89-241`, `riscv_alu.v:91-202`, ISS mirror `riscv.cpp:923-1299` |
| M v2.0 (`MUL/MULH/MULHSU/MULHU/DIV/DIVU/REM/REMU`), `SUPPORT_MULDIV` gate | [V] | decoder `:113-120,:209-219`; MUL 2-stage `:69-158`; DIV restoring ~34c `:78-166`; ISS div0/`INT32_MIN` semantics `riscv.cpp:1300-1383`; RTL MISA `RV32\|RVI(+RVM)` only (`riscv_csr.v:157-158`) |
| Zicsr (6×CSR + ERET + WFI + FENCE/SFENCE/FENCE.I plumbing) | [V] | `riscv_csr.v:104-117,219-275`, `riscv_decoder.v:221-234`; ISS `access_csr()` `riscv.cpp:657-799,1460-1501` |
| Priv M/S/U v1.11 subset, `medeleg/mideleg` 16-bit | [V] | §9; defaults off (`SUPER=0`); `misa` never advertises S/U (`RVS/RVU` defined `defs.v:340-347` but unused) |
| Sv32 basic (bare + Sv32, SUM/MXR/MPRV, `sfence`, ASID ignored, no A/D) | [V] | `riscv_mmu.v` (§7); `CONFIG_MMU` ISS `riscv.cpp:343-587`, makefile `MMU?=yes` (`makefile:9-18`) |
| `LWU` accepted on RV32 (deviation) | [V] | `riscv_defs.v:196-197`, `riscv_decoder.v:96,152,196`, `riscv_lsu.v:149-172`, ISS `riscv.cpp` loads incl `LWU` |
| Sim-only `DSCRATCH 0x7B2 / SIM_CTRL 0x8B2` (exit/putc/getc/trace/printf) | [V] | `riscv_defs.v:325-329`, `riscv_csr_regfile.v:559-576` (gated `verilator\|verilog_sim`), ISS `riscv_isa.h:511-519`, `riscv.cpp:688-743`, `isa_sim/README.md:38-57` |
| **Not implemented**: C/A/F/D/Q/V/H, PMP/sPMP/ePMP, debug Sdext/Sdtrig, perf `minstret/hpm/counteren`, `mvendor/arch/impid`, vectored `mtvec`, NMI, CLINT/PLIC, `URET`, `cycleh/instreth`, U-mode distinct counters | [V] | no decoder patterns (`riscv_decoder.v:60-120` only I/M/CSR); PC `+4` hard (`riscv_fetch.v:189,226`); branch-misalign trapped (`pipe_ctrl.v:196`); `0x3A0-2` are cache ops not PMP (`defs.v:404-409`); `mtvec/stvec` verbatim, MODE ignored (`regfile.v:594,616,622`); `timer_irq=0` (`csr.v:155`); `WFI/FENCE` NOP (`csr.v:114-115`, ISS `pc+=4`); ISS `MISA_VALUE=RV32\|I\|M\|S\|U` but no A/C/F/D (`isa.h:612`); "atomics SW emulation" is README-only, no LR/SC handler |

---

## 9. Control, traps, interrupts, debug

- **Privilege transitions [V]:** modes `U=0,S=1,M=3`, no H (`defs.v:298-300`); tracked `csr_mpriv_q` (`regfile.v:102,216,264`), forced/RESET M (`:537`, `:508`; issue `:170-171`; fetch `:108,:196-199`). `ECALL` cause `ECALL+priv` (`csr.v:239-240`; `defs.v:493-497,520-523`: U 8 / S 9 / M 11). `EBREAK→BREAKPOINT` (`:246-247`; `defs.v:486,514`). `ERET` mask `cfffffff` (`defs.v:220-221`); `eret_priv=op[29:28]` (`csr.v:107`); fault if `priv<eret_priv` (`:217→ILLEGAL :242-243`); MRET restores MPP/MPIE (`regfile.v:338-349`, `TODO :348`); U/S aliased to SRET (`:351-362`, branch `mepc/sepc :597-610`) — **URET never faults, handled as SRET**. `WFI`/`FENCE` decoded but architecturally NOP (`csr.v:114-115 → exception=0 :251-254`; ISS `pc+=4`: `riscv.cpp:1452-1459,1502-1507`). `SFENCE/FENCE.I/SATP-write → EXCEPTION_FENCE` flush to `PC+4` (`csr.v:251-252`; `:625-629`); `sfence|satp_write→tlb_flush` (`:299`); `ifence→ifence_o` (`:304-312`) → `fetch_invalidate` (`core.v:621`) → `icache_flush` (fetch `:228`).
- **Delegation/vectors [V]:** `medeleg/mideleg` 16-bit (`defs.v:349,351`); exception→S iff `SUPER & priv<=S & medeleg[subtype]` (`regfile.v:250-251`), saves SPIE/SPP + `sepc/stval/scause` (`:365-397`); else M (`:399-431`); `xtval` = PC (fetch/page-inst), addr (illegal/load/store/page), else 0 (`:381-393,:415-427`); `xcause={28b0,exc[3:0]}` (`:396,:430`, mask `8000000F` so causes ≥16 truncated). **Direct-only**: `mtvec/stvec` stored full-word, branched verbatim (`:594,:616,:622`); MODE/vectored ignored.
- **Interrupts [V]:** `mip&mie` (`:136,:146`); with SUPER: `m_enabled=(priv<M)|(M&MIE)`, `s_enabled=(priv<S)|(S&SIE)`, `m_intr=pend&~mideleg`, `s_intr=pend&mideleg`, M wins (`:137-142`); else `MIE?pend:0` (`:146-148`). Priority M `SOFT>TIMER>EXT` (`:301-306`), S likewise (`:326-331`); only causes 1,3,5,7,9,11 (`defs.v:305-313`). Latched `take_interrupt = |intr & ~inhibit` (`csr.v:280-288`); inhibits new CSR issue (`issue.v:416`), gates lsu/csr/fetch (`:412,:418,:425,:525,:533`); injected `EXCEPTION_INTERRUPT` at E2 (`pipe_ctrl.v:291-292`). Single-bit `intr_i` (`core.v:73`; `csr.v:57`): `ext→SEIP if mideleg[MEIP] else MEIP` (`regfile.v:469-470`); timer→STIP/MTIP (`:471-472`); internal `mtimecmp==cycle→STIP/MTIP` per `mideleg[MTIP]` (`:475-482`); `timer_irq` hard 0 (`csr.v:155`). No MSI/MTI external, no NMI, no vectored.
- **CSR file [V]:** addresses/masks `defs.v:334-409`; read `:178-213` (S gated SUPER `:202-210`; unknown→0 `:211`); write `:434-464` (S gated `:453-461`; unknown ignored `:462-463` — no illegal trap). `MISA` RO from `misa_i` (`:196`); `MCYCLE/MTIME` alias `mcycle_q` auto-inc (`:192-193,:266`), no write case (writes ignored); `MTIMEH` inc-on-overflow (`:194,:556-557`); `MHARTID` RO `cpu_id_i` (`:195`). `SSTATUS` mask = UIE/SIE/UPIE/SPIE/SPP/SUM only (`defs.v:382-383,445`); `SIP` aliased to `mip` (`:203,:460`).
- **External IRQ/debug posture [V]:** one-wire `intr_i` (TCM slices `[0:0]`, `riscv_tcm_top.v:186`; port is 32 b at `:88` — 31 bits wasted); timer is internal cycle compare; debug absent (see §6). Contrast Spike: CLINT/PLIC/APLIC/IMSIC backdoor `mip` writes + `halt_request` + DM/DMI/ROM.

---

## 10. Multi-hart

Single-hart only **[V]**: one `riscv_core` per top (`riscv_top.v:198`; `riscv_tcm_top.v:167`); `CORE_ID=0` (`riscv_top.v:50`; `riscv_tcm_top.v:51`); no hart array/IPI/coherence/atomic path; `SUPPORT_DUAL_ISSUE` dead (§3.1). Contrast Spike: `procs[]` + `harts{hartid→proc}` map, sparse IDs, RR `INTERLEAVE=5000`, LR/SC reservation per-mmu with switch-clear, Ziccid all-hart shootdown loop.

---

## 11. Machine vs hart boundary

Determined from ports, instantiation, and TB/ELF edges:

| Inside hart (`riscv_core`) | Outside hart / machine (tops + TB + ISS harness) |
|---|---|
| `fetch/decode/decoder/issue/regfile/pipe_ctrl/exec/alu/mul/div/lsu/csr/csr_regfile/mmu`, TLBs, GPRs, CSRs, `reset_vector/cpu_id` capture | SRAM (`tcm_mem_ram`), I$/D$ + tag/data RAMs, AXI bridges (`dport_axi`, `dcache_axi`), muxes (`dport_mux`, `dcache_mux`, `dcache_pmem_mux`), preload/DMA AXI4 slave, peripheral AXI4-Lite/AXI4 masters |
| `take_interrupt` latch, trap entry/exit, `tlb_flush/ifence` pulses, cacheable hint + maint ops | Reset splitter (`rst_i` vs `rst_cpu_i`), boot vector param, memory map, cacheable-range override, cache FSMs, external IRQ source, ELF loader, TB memory |
| Verilator-only `trace_sim`, `get/set_register` hooks, `DSCRATCH/SIM_CTRL` sim hack | ISS golden model (`Riscv` + `SimpleMemory` + `elf_load` + `cosim_api` + `riscv_inst_dump` + runners), cosim event compare harness |

---

## 12. Interfaces

| Interface | This repo form [V] | Fundamental? [I] |
|---|---|---|
| Instruction fetch | `mem_i_rd/pc/flush/invalidate` + `accept/valid/error/inst` (`core.v:64-72,87-90`) | Yes — keep, narrow |
| Data memory | `mem_d_addr/data_wr/rd/wr[3:0]/cacheable/req_tag/invalidate/writeback/flush` + `data_rd/accept/ack/error/resp_tag` (`:64-68,78-86`) | Yes — keep, narrow |
| Interrupts | Single `intr_i` wire + internal `mtimecmp` compare; no controller | No — replace with per-cause `raise/clear` + `tick(mtime)` for reuse |
| Timers | Internal `mcycle++`, `mtimecmp==cycle→MTIP/STIP`; no memory-mapped mtime | No — externalize like Spike CLINT split |
| Config | Verilog params (`SUPPORT_*`, `EXTRA_DECODE_STAGE`, cache range, `BOOT_VECTOR`, `CORE_ID`) | Yes — keep as value `HartConfig`, but add PMP/debug/cache-geometry knobs |
| Reset/boot | Async `rst_i` + `reset_vector_i` + split `rst_cpu_i` for preload | Yes — keep vector + split-release |
| Debug | None (sim hacks only) | Yes — add `DebugIf` (halt/step/dpc) if reuse needs it |
| Inspect/control | Verilator `get/set_register` (set = no-op stub), no CSR bus | No — add `put/get_csr`, GPR access, trap inject for co-sim |
| Symbols/logging | `trace_sim` strings (Verilator-only), cosim LOAD/STORE/PC/reg events | No — inject `LoggerIf`, keep event feed |
| Custom | None (no RoCC/PCPI/dlopens; contrast PicoRV32 PCPI, Spike `extension_t`) | Add only if needed |

---

## 13. Lifecycle + verification posture (with caveat)

```
params → riscv_core ports → u_fetch/u_decode/u_issue(+regfile+pipe_ctrl)
  → {exec/alu, mul, div, lsu, csr/csr_regfile, mmu} → E1/E2/WB → commit
reset: rst_i → reset_q 1-cycle branch reset_vector_i (priv=M, CSRs=0 incl
  mtvec/mepc/mcause/mtval/mie/mip/deleg/sepc/stvec/scause/stval/satp,
  mcycle_h=0, TLBs invalid) → fetch.active=0 until reset branch → first fetch
trap: exception/interrupt → CSR-regfile entry (M or delegated-S) → mtvec/stvec
  verbatim → mepc/sepc + cause + tval → resume; sfence/satp/ifence → flush path
boot: TCM BOOT_VECTOR=0x2000 (preloaded via AXI4 slave, cpu held in rst_cpu_i)
  │   cache-top reset_vector_i port; ISS loads ELF sections + resets pc=entry
run: RTL handshakes I/D ports vs SRAM/caches/AXI; ISS steps zero-latency mem
```

**Verification caveat [V]:** `README.md:20` claims RISCV-DV cosim vs C++ model (external exactstep link). In-repo reality: `cosim_api` defines LOAD/LOAD_RESULT/STORE + PC/reg compare (`cosim_api.h:12-189`; `cosim_api.cpp:109-160,165-335`); ISS pushes events (`riscv.cpp:603,613,637-642`); but shipped TBs **do not lockstep**: TCM TB stubs `get_pc=0/reg_valid=0/fault=false`, `step=wait()` (`top_tcm_axi/tb/testbench.h:48-54,95-145`); cache TB returns `complete_pc0` only on valid, regs still stubbed, `set_register` commented out (`top_cache_axi/tb/testbench.h:48-57,171-189`, probing `riscv_issue.v:551-560`). Do not cite in-repo TBs as proof of lockstep; treat RISCV-DV claim as external/unverified here. ISS itself boots `basic.elf` (M-only) and `linux.elf` (RV32IM 4.19, `isa_sim/README.md:35-36`, run `-b 0x80000000 -s 32M`: `:32`).

---

## 14. Specification sheet + Spike contrast

| Item | ultraembedded/riscv (this clone) [V] | Spike (`1.1.1-dev @1e05dda`) — from overview doc |
|---|---|---|
| Modeling | Cycle pipelined RTL hart + functional ISS twin | Functional ISA only, CPI=1, SC, single-thread RR |
| Widths | RV32 only (`uint32_t` ISS; `MISA_RV32` RTL) | RV32I/RV64I/RV32E/RV64E |
| ISA | RV32IMZicsr (+LWU quirk); no C/A/F/D/V | I/M/A/F/D/Q/C/B/V/P/crypto/CBO/priv/H/debug + X/RoCC |
| Priv | M/S/U subset, priv v1.11 claim; defaults M-only/MMU-off; 16-bit deleg; direct-only vectors; cause 4-bit truncated | M/S/U + VS/VU + Debug + MN, full delegation, vectored, dbl-trap, AIA |
| Registers | XPR 31, x0 hardwired, flop or Xilinx RAM banks | XPR 31 (15 if E), FPR 32, VRF ≤4096, PC, elp |
| CSRs | ~25 + sim hacks; no PMP/hpm/debug/vendor/vectored; unknown CSR silent | ~100 instances, halves, virtual pairs, AIA IREG, PMP, debug, envcfg/stateen |
| VM | Sv32 bare/Sv32, 1+1 TLB, SUM/MXR/MPRV, no A/D/ASID | Sv32/39/48/57/64 + S2 X4, napot/pbmt/inval/adu/ade/ukte, 256×3 TLB + 4K icache + 251 PTE$ |
| PMP | Absent (`0x3A0-2` = cache ops) | 64 max / 16 default, TOR/NA4/NAPOT, ePMP/sPMP/deleg, mseccfg |
| Interrupts | 1-wire + internal mtimecmp; M/S EXT/TIMER/SOFT only | M/S/VS + U + gext/LCOF/RAS; CLINT/PLIC/APLIC/IMSIC; coded priority |
| Debug | None (sim putc/exit/trace) | Sdext/Sdtrig, DMI/abstract/SBA/progbuf, ×4 triggers, single-step, halt-groups |
| Caches | Real: 16 KB 2-way I$ + 16 KB 2-way WB D$, line 32 B, AXI burst 8; or 64 KB TCM | Sim-only memoization (icache 4K, TLB 256×3, PTE$ 251); host DRAM `calloc`-on-touch + bus MMIO |
| Multi-hart | Single only (`CORE_ID=0`, `MHARTID=cpu_id_i`) | N harts, sparse IDs, `INTERLEAVE=5000`, LR/SC + Ziccid fan-out |
| Perf claim | 2.94 CoreMark/MHz, 1.25 DMIPS/MHz (README-only) | No perf claim (functional) |
| Custom | None | X + RoCC custom0-3 + dlopen registry (leaked lifetime) |
| Sim/verify | Own ISS + cosim API; in-repo TBs stub compare; RISCV-DV claim external | `sim_t` + HTIF/fesvr + DTB + commit logs + memtracer + histogram |

---

## 15. Reuse assessment — what plugs in, what blocks, what to change

### Directly reusable [V]

`core/riscv/*` (hart), `isa_sim/{riscv.h,riscv.cpp,riscv_isa.h}` (golden twin + decoder mirror), `top_tcm_axi/src_v/*` (preload + split-reset pattern), `top_cache_axi/src_v/{icache,dcache}.*` (write-back cache + AXI burst pattern), `cosim_api.*` (event envelope), `elf_load.*` (libelf/BFD section loader).

### Blockers for standalone reuse [V]

1. **Opt-in privilege is off by default.** Both tops ship M-only/MMU-off; S/MMU Awake only via params. Any Linux/S-mode reuse must set `SUPPORT_SUPER=1,SUPPORT_MMU=1` and re-verify (TLB is 1+1, no A/D, ASID ignored, cause truncated).
2. **Silent CSR gaps.** Unknown CSR read-0 / write-ignore with no illegal trap; `SUPER=0` disables all priv/RO checks; `SSTATUS` hides MXR/MPRV; `MISA` hides S/U. Silent gaps diverge from Spike/Sail goldens.
3. **PMP/debug/H/A/C/F/D/V absent.** No isolation, no FP/vector/compressed/atomics, no halt/step/trigger. NVM/persistence,_vector, compressed code, and hosted debug need new units.
4. **Single-wire IRQ + internal timer.** No CLINT/PLIC, no MSI/MTI, no NMI, direct-only vectors. Multi-cause SoCs need an external controller + `mideleg` wiring.
5. **RV32-only + LWU quirk + URET-aliased-to-SRET + WFI/FENCE NOP.** 64-bit, RVC, and power-aware code will misbehave vs spec.
6. **In-repo lockstep is stubbed.** Do not rely on shipped TBs for correctness; re-attach ISS via `cosim_api` properly or vs Spike/Sail.

### Clean reuse boundary [I] — ordered plan

0. Freeze reuse set (no change).
1. Param up: `SUPPORT_SUPER=1,SUPPORT_MMU=1` build + regression vs ISS (`basic.elf`, `linux.elf -b 0x80000000 -s 32M`) with real `cosim::step` compare (fix TB stubs).
2. IRQ/timer split: keep `intr_i` for compat but add `IrqIf{raise,clear,tick(mtime)}` driving MEIP/MTIP/MSIP + externalize `mtimecmp` to machine-side CLINT.
3. CSR hardening: illegal on unknown CSR, full RO/priv checks independent of SUPER, `MISA` S/U advertise, `SSTATUS` MXR/MPRV views, `mtvec` MODE support or explicit direct-only assert.
4. Optional units behind params: PMP (free `0x3A0+` clash first — move cache ops), RVC decoder, LR/SC+AMO bus path, WFI sleep + `take_interrupt` wake, vectored trap.
5. Single-hart bring-up without ELF magic: preload via AXI4 slave, split-reset release, `reset_vector_i` = entry; multi-hart later: N cores × private TLB/GPR/CSR + shared bus with LR/SC arbitration + external IPI/PLIC fan-out.

*End. RTL claims cite `core/riscv/*` lines above; ISS claims cite `isa_sim/*`; tops claims cite `top_*_axi/src_v/*`; spec versions follow `README.md:19` + `doc/*.pdf`; reuse guidance is recommendation, not existing behavior.*

# Ultraembedded Hart Architecture Diagrams

> Source: `github.com/ultraembedded/riscv` (RV32IM Verilog plus C++ ISS). Companion: `independent-hart-audit-ultraembedded-riscv.md`.
> Mermaid source for both diagrams below renders in GitHub / VSCode.

---

## 1. Hart from ultraembedded components

The Hart in `core/riscv`: pipelined RV32IM core with own GPRs, CSRs, and TLBs. Single Hart only.

```mermaid
flowchart TB
    subgraph HART["riscv_core"]
        PIPE["fetch / decode / issue<br/>regfile / pipe_ctrl<br/>E1 E2 WB"]
        EXE["exec + alu<br/>branch resolution"]
        MULDIV["mul 2-stage<br/>div approx 34c"]
        LSU["lsu<br/>align / tag FIFO<br/>misalign trap"]
        CSR["csr + csr_regfile<br/>trap entry exit<br/>counters"]
        MMU["mmu<br/>Sv32 walk / 1-entry TLBs<br/>permission checks"]
        PIPE --- EXE
        PIPE --- MULDIV
        PIPE --- LSU
        PIPE --- CSR
        PIPE --- MMU
    end
```

Files: `core/riscv/riscv_core.v`, `riscv_fetch.v`, `riscv_decode.v`, `riscv_decoder.v`, `riscv_issue.v`, `riscv_pipe_ctrl.v`, `riscv_regfile.v`, `riscv_exec.v`, `riscv_alu.v`, `riscv_multiplier.v`, `riscv_divider.v`, `riscv_lsu.v`, `riscv_csr.v`, `riscv_csr_regfile.v`, `riscv_mmu.v`, `riscv_defs.v`.

---

## 2. Hart in the system boundaries

What the Hart connects to: instruction port, data port, interrupt, reset and config. Everything outside `riscv_core` ports is machine side.

```mermaid
flowchart LR
    subgraph HART2["riscv_core"]
        H["fetch / issue / execute<br/>trap logic<br/>GPRs / CSRs / TLBs"]
    end
    IPORT["Instruction port<br/>rd / pc / flush<br/>accept / valid / inst"]
    DPORT["Data port<br/>addr / wdata / rd / wr<br/>accept / ack / tag"]
    IRQ["Interrupt + Time<br/>intr_i wire<br/>mtimecmp compare"]
    RST["Reset + Config<br/>reset_vector_i / cpu_id_i<br/>SUPPORT_* params"]

    HART2 <-->|"fetch"| IPORT
    HART2 <-->|"load / store"| DPORT
    IRQ -->|"take_interrupt"| HART2
    RST -->|"reset / params"| HART2
```

Machine side in repo: `top_tcm_axi` (64 KB TCM plus AXI preload) and `top_cache_axi` (16 KB I$ plus 16 KB D$ plus AXI masters). Keep the `riscv_core` box as-is; provide I/D memory, interrupt source, and reset vector from your system.

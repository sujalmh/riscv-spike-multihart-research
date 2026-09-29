# Spike Hart Architecture Diagrams

> Source: `riscv-software-src/riscv-isa-sim @ 1e05dda` (`1.1.1-dev`).
> Mermaid source for both diagrams below renders in GitHub / VSCode.

---

## 1. Hart from Spike components

The Hart as it exists in Spike: `processor_t` control plus per-Hart state, MMU, CSR file, decode/execute, FP/vector, triggers/debug, and extensions.

```mermaid
flowchart TB
    subgraph HART["Spike Hart"]
        PROC["processor_t<br/>step / trap / decode"]
        STATE["state_t<br/>pc / XPR / FPR / prv + v<br/>CSRs / counters"]
        MMU["mmu_t<br/>translate + walk + PMP<br/>TLB / icache"]
        CSRS["CSR file<br/>permissions + side effects"]
        EXEC["Decode + Execute<br/>opcode tables + insns/*"]
        FV["FP + Vector<br/>SoftFloat + VU"]
        TRG["Triggers + Debug regs<br/>TM / dcsr / dpc"]
        EXT["Extensions + IMSIC<br/>RoCC / custom"]
        PROC --- STATE
        PROC --- MMU
        PROC --- CSRS
        PROC --- EXEC
        PROC --- FV
        PROC --- TRG
        PROC --- EXT
    end
```

Files: `riscv/processor.h`, `riscv/processor.cc`, `riscv/execute.cc`, `riscv/mmu.h`, `riscv/mmu.cc`, `riscv/csrs.h`, `riscv/csrs.cc`, `riscv/csr_init.cc`, `riscv/decode.h`, `riscv/insns/*`, `riscv/vector_unit.h`, `riscv/triggers.h`.

---

## 2. Hart in the simulator boundaries

What the Hart needs from the surrounding simulator: memory access, interrupts/time, debug, config. The reuse boundary for a standalone Hart.

```mermaid
flowchart LR
    subgraph HART2["Spike Hart"]
        H["fetch / decode / execute<br/>trap + interrupt logic<br/>arch state"]
    end
    MEM["Memory<br/>bus + DRAM / NVM<br/>fast path + MMIO"]
    IRQ["Interrupts + Time<br/>CLINT / PLIC / timer"]
    DBG["Debug<br/>halt / resume / reset"]
    CFG["Config<br/>ISA / priv / hartId<br/>reset vector / PMP"]

    HART2 <-->|"load / store / fetch"| MEM
    IRQ -->|"raise / clear / tick"| HART2
    DBG <-->|"halt / enter_debug"| HART2
    CFG -->|"at construction"| HART2
```

Reuse: keep the Hart box as-is (`processor`, `mmu`, `csrs`, `decode`, `insns`, `vector`, `softfloat`, `triggers`); provide memory, interrupt, debug, and config from your simulator.

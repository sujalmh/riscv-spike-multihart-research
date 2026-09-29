# RISC-V Hart Work

Two top-level folders: runnable 4-hart implementation, and Hart research notes.

```text
.
├── 4-hart-implementation/      # Runnable Spike 4-hart work
│   ├── lab/                    # 4x C sources + Makefile + link.ld (build/ output is git-ignored)
│   ├── scripts/                # build-spike.sh, build-pk.sh
│   ├── spike-4-hart-lab-log.md
│   ├── spike-4-hart-results.md (+.pdf)
│
├── hart-research/              # Hart research notes (md + pdf together per subfolder)
│   ├── spike/                  # Spike Hart analysis
│   └── ultraembedded/          # ultraembedded/riscv RV32IM audit
```

## 4-hart-implementation/

Bare-metal + pk programs run on Spike with `-p4`. Build with `cd 4-hart-implementation/lab && make all`
(binaries go to `4-hart-implementation/lab/build/`).

| File | What it is |
|---|---|
| `lab/01-hello-single.c` | Single-hart sanity test under pk |
| `lab/02-four-harts-independent.c` | Bare-metal, mhartid dispatch, private stacks, per-slot DRAM results |
| `lab/03-hello-each-hart.c` | Bare-metal, ordered UART via `turn` flag |
| `lab/04-matmul-fp.c` | Bare-metal parallel DGEMM N=64, `cycle` CSR timing |
| `lab/Makefile`, `lab/link.ld` | Toolchain-detect build, DRAM `0x80000000` + HTIF `.tohost` |
| `scripts/build-spike.sh`, `scripts/build-pk.sh` | Reproducible Spike / riscv-pk builds |
| `spike-4-hart-lab-log.md` | Verbatim step-by-step log |
| `spike-4-hart-results.md` (+`.pdf`) | Implementation + results summary |

Note: Spike is functionally accurate, not cycle-accurate — `mcycle` ≈ retired-instruction count.

## hart-research/spike/

Spike (`riscv-isa-sim @ 1e05dda`, v1.1.1-dev) Hart analysis. Each `.md` sits next to its `.pdf`.

| File | What it is |
|---|---|
| `spike-hart-architecture-overview.md` (+`.pdf`) | Technical overview — start here |
| `spike-hart-architecture-textbook.md` (+`.pdf`) | Long-form Hart vs machine account |
| `spike-hart-architecture-and-standalone-plan.md` (+`.pdf`) | Findings + standalone Hart plan |
| `spike-hart-diagrams.md` (+`.pdf`) | Mermaid diagrams (renders in GitHub/VSCode) |
| `spike-hart-architecture.pptx` | Slide deck |
| `whiteboard.md` | Pre-report scratch notes |

Verdict: `processor_t` is the center of a Hart complex, not the boundary. True Hart = `processor_t` + `state_t` + per-hart `mmu_t` + vector/triggers/CSRs + disassembler + extensions. Narrow waist = `simif_t`.

## hart-research/ultraembedded/

Audit of `ultraembedded/riscv` V1.0.1 as a self-contained RV32IM Hart reference.

| File | What it is |
|---|---|
| `independent-hart-audit-ultraembedded-riscv.md` | Full audit; §14 contrasts with Spike |
| `independent-hart-diagrams.md` (+`.pdf`) | Mermaid diagrams |

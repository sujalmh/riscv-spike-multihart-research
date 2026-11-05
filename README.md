# 4 Harts, One Machine — RISC-V Multiprocessing on Spike

Four RISC-V harts, one shared machine: private PCs, registers, and stacks per
hart; shared DRAM, bus, UART, and exit signal. Seven experiments run on stock
`spike -p4` — hosted baseline, independent workloads, ordered output, parallel
FP matmul, user-mode execution with machine-mode services, and parallel
**MD5** + **SHA-256** hashing.

## Run it

```sh
export PATH="$HOME/riscv/bin:$HOME/riscv/riscv64-unknown-elf/bin:$PATH"
cd lab && make all && ./demo.sh        # 8 runs, all must end in PASS
```

| Exp | Program | Harts | What happens |
|-----|---------|-------|--------------|
| 1 / 1b | `01-hello-single` | 1, then 4 under `pk` | `printf` sanity; pk runs hart 0 only, harts 1–3 park |
| 2 | `02-four-harts-independent` | 4 bare metal | sum / factorial / fib / primes, hart 0 collects, `PASS` |
| 3 | `03-hello-each-hart` | 4 bare metal | ordered hellos via `turn` flag, `PASS` |
| 4 | `04-matmul-fp` | 4 bare metal + FP | N=64 DGEMM, 16 rows/hart, speedup ~4.0, checksums match |
| 5 | `05-four-harts-user-mode` | 4, U-mode + M-mode | PMP drop to U-mode, ecall services, illegal-CSR trap proves privilege |
| 6 | `06-md5-parallel` | 4 bare metal | MD5 vector check + 16 KiB reference, 4 KiB hashed per hart, re-hash verified |
| 7 | `07-sha256-parallel` | 4 bare metal | same structure in SHA-256, digests cross-checked vs `hashlib` |

Details + measured outputs: [`docs/results.md`](docs/results.md).
Full write-up: [`docs/4-hart-lab.md`](docs/4-hart-lab.md) (brief: [`docs/4-hart-lab-brief.md`](docs/4-hart-lab-brief.md)).
MD5/SHA-256 one-page report: [`docs/md5-sha256-report.md`](docs/md5-sha256-report.md) (PDF: [`docs/md5-sha256-report.pdf`](docs/md5-sha256-report.pdf)).

## Layout

```text
lab/                  # THE HIGHLIGHT: 8 C programs (7 experiments) + Makefile + link.ld + demo.sh
scripts/              # reproducible Spike / riscv-pk builds
docs/                 # lab write-up, results, verbatim lab log
demo/                 # standalone-driver demo page + runner
research/             # the survey before: Spike Hart analysis, ultraembedded audit
standalone-hart/      # follow-up track: harts running outside sim_t
```

- `research/` is background reading — start with
  `research/spike/spike-hart-architecture-overview.md`.
- `standalone-hart/` replays the lab ELFs through a driver that owns the
  harts directly (see its README).

## Notes

- Spike is functionally exact, not cycle-accurate: `mcycle`/`cycle` counts
  retired instructions, so speedups measure work distribution, not silicon.
- Hash/matmul programs read the `cycle` CSR — keep Zicntr in the ISA
  (default Spike ISA has it; a custom `--isa` without it traps — see Exp 4).
- `pk` is single-hart by design; all-hart execution needs bare metal with its
  own UART/`tohost` plumbing (provided in `lab/`).

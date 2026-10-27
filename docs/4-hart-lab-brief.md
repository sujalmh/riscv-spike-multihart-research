# Four-Hart Multiprocessing on the Spike RISC-V Simulator

## 1 Introduction

- One program image is loaded once into shared memory and executed
  concurrently by four RISC-V hardware threads (harts).
- Each hart reads its hardware identity number, selects its own work,
  publishes through a shared mailbox; hart 0 collects, reports, and exits.
- Five experiments: hosted baseline; independent workloads; ordered
  output; parallel matrix multiplication; user-mode execution with
  machine-mode services.
- The simulator is deterministic and functionally exact. Cycle counts
  are retired instruction counts; speedups describe work distribution,
  not physical performance.

## 2 The simulated machine

- Hart: program counter, register files, control registers. The
  `mhartid` register holds its identity (0--3): the sole source of
  per-hart behavior differences.
- Spike: functional simulator. Four processor models share one memory,
  bus, and device subsystem, advancing round-robin ($\approx$ 5000
  instructions per turn) on a single host thread; invisible to
  synchronized programs.
- One shared address space (Table 1). Private state exists only in
  registers and convention-assigned stacks.

| Region | Base address | Contents |
|---|---|---|
| Boot ROM | 0x00001000 | Reset vector, startup code |
| UART | 0x10000000 | Character transmit register |
| DRAM | 0x80000000 | Image, data, stacks, signals |

: Address map.

- UART: each byte stored to its base address appears on the host terminal.
- Host interface: writing 1 to `tohost` halts the run with exit status 0.
- Device tree: enumerates the machine (four processors); its address is
  passed to every hart at boot. Idle harts wait with `wfi`.

```{=latex}
\begin{figure}[ht]
\centering
\resizebox{0.92\textwidth}{!}{%
\begin{tikzpicture}[
  hart/.style={draw, rectangle, minimum width=2.7cm, minimum height=1.15cm, align=center, font=\small},
  bus/.style={draw, rectangle, fill=gray!15, minimum width=12.3cm, minimum height=0.55cm, align=center, font=\small},
  dev/.style={draw, rectangle, minimum width=2.7cm, minimum height=1.15cm, align=center, font=\small}
]
\node[hart] (h0) at (0,0) {Hart 0 \\ {\footnotesize PC, regs, mhartid = 0}};
\node[hart] (h1) at (3.1,0) {Hart 1 \\ {\footnotesize PC, regs, mhartid = 1}};
\node[hart] (h2) at (6.2,0) {Hart 2 \\ {\footnotesize PC, regs, mhartid = 2}};
\node[hart] (h3) at (9.3,0) {Hart 3 \\ {\footnotesize PC, regs, mhartid = 3}};
\node[bus] (b) at (4.65,-1.8) {Shared bus};
\node[dev] (d0) at (0,-3.5) {DRAM \\ {\footnotesize image, stacks, mailbox}};
\node[dev] (d1) at (3.1,-3.5) {UART \\ {\footnotesize character output}};
\node[dev] (d2) at (6.2,-3.5) {Boot ROM \\ {\footnotesize reset, startup}};
\node[dev] (d3) at (9.3,-3.5) {Host interface \\ {\footnotesize tohost / fromhost}};
\foreach \s in {h0,h1,h2,h3} \draw[<->] (\s.south) -- (\s.south |- b.north);
\foreach \s in {d0,d1,d2,d3} \draw[<->] (\s.north) -- (\s.north |- b.south);
\end{tikzpicture}%
}
\caption{Four private hart contexts sharing memory, bus, and devices.}
\label{fig:machine}
\end{figure}
```

## 3 Image, loading, boot, and initialization

- Bare-metal image (Experiments 2--5): entry routine first at the DRAM
  base, then code, constants, `tohost`/`fromhost`, shared data.
  Freestanding, static, `rv64imac_zicsr_zifencei`.
- Load: ELF segments copied once into DRAM; entry recorded; signal
  symbols resolved for monitoring; device tree built; all harts reset
  to the ROM.
- ROM: identity $\to$ `a0`, device-tree address $\to$ `a1`, jump to the
  DRAM base. Entry is uniform for all harts.
- Entry routine: private 4 KiB stacks per hart (M-mode at
  0x80020000 $+$ $i \times$ 4K; Experiment 5 adds U-mode stacks above);
  out-of-range identities parked; floating point enabled where needed.

```{=latex}
\begin{figure}[ht]
\centering
\resizebox{\textwidth}{!}{%
\begin{tikzpicture}[
  stage/.style={draw, rectangle, minimum width=2.1cm, minimum height=0.85cm, align=center, font=\footnotesize},
  arr/.style={->, >=stealth, thick}
]
\node[stage] (s0) at (0,0) {Reset\\in ROM};
\node[stage] (s1) at (2.6,0) {Jump\\to entry};
\node[stage] (s2) at (5.2,0) {Stack\\setup};
\node[stage] (s3) at (7.8,0) {Work\\selection};
\node[stage] (s4) at (10.4,0) {Compute};
\node[stage] (s5) at (13.0,0) {Publish\\and collect};
\node[stage] (s6) at (15.6,0) {Report\\and exit};
\foreach \a/\b in {s0/s1,s1/s2,s2/s3,s3/s4,s4/s5,s5/s6} \draw[arr] (\a) -- (\b);
\end{tikzpicture}%
}
\caption{Hart lifecycle from reset to shutdown; behavior diverges at work selection.}
\label{fig:lifecycle}
\end{figure}
```

## 4 The five experiments

| Exp. | Mode | Harts | Subject |
|---|---|---|---|
| 1 | Hosted (proxy kernel) | 1 | Baseline functional test |
| 2 | Bare metal | 4 | Independent workloads, collection |
| 3 | Bare metal | 4 | Ordered output from all harts |
| 4 | Bare metal + FP | 4 | Parallel $64 \times 64$ matmul, barriers |
| 5 | Bare metal, U-mode + M-mode services | 4 | Privilege drop, syscalls, proof |

: Experimental program.

Experiment 1:

- Prints one line under the proxy kernel, which runs user code on hart 0
  only and parks harts 1--3. Identical output under one and four harts:
  single-hart behavior is a property of the kernel's design.

Experiment 2:

- Each hart runs a disjoint computation (Table 3), then publishes:
  store result, fence, store flag, fence. Single-writer slots: no locks.
- Hart 0 polls flags 1--3, fences, verifies, and reports:

| Hart | Computation | Result |
|---|---|---|
| 0 | Sum 1--100 | 5050 |
| 1 | $10!$ | 3628800 |
| 2 | Fibonacci F(20) | 6765 |
| 3 | Primes $\le 50$ | 15 |

: Experiment 2 workloads.

    hart0: sum 1..100 = 5050 (expect 5050)
    hart1: 10! = 3628800 (expect 3628800)
    hart2: fib(20) = 6765 (expect 6765)
    hart3: primes<=50 = 15 (expect 15)
    PASS: all 4 independent harts completed

Experiment 3:

- A shared turn variable serializes the single output device: hart $i$
  waits for turn $= i$, prints, advances the turn. Only the holder
  writes the variable, so ordering needs no locks.

Experiment 4:

- $64 \times 64$ double-precision product (524288 FLOP) in
  barrier-separated phases: hart 0 initializes; hart 0 runs a timed
  reference (1876635 instructions); each hart times its own 16-row
  quarter (469178 each, bit-identical); hart 0 verifies checksums.
- Sense-reversing barrier over one atomic increment, reusable per phase.
- Speedup 3.999 = exact quartering of the instruction stream. The
  instruction-set string must retain Zicntr or cycle reads trap.

Experiment 5:

- M-mode installs the trap handler and opens DRAM to U-mode with one
  PMP entry, then drops privilege via `mret` (MPP = U). All computation
  runs in U-mode; M-mode provides print / park / exit syscalls.
- Every `ecall` arrives as mcause 8 (from U-mode). A deliberate M-only
  CSR read from U-mode traps with mcause 2 and previous-privilege U,
  then resumes: the privilege level is demonstrated, not assumed.
- Same four results, collected and printed through syscalls:

    u-mode hart0: sum 1..100 = 5050 (expect 5050)
    u-mode hart1: 10! = 3628800 (expect 3628800)
    u-mode hart2: fib(20) = 6765 (expect 6765)
    u-mode hart3: primes<=50 = 15 (expect 15)
    privilege probe: M-CSR read from U-mode trapped: OK
    syscall path: ecall arrived as mcause=8 (from U-mode)
    PASS: 4 harts computed in U-mode, M-mode served syscalls

## 5 Synchronization, output, and termination

- Single-writer mailbox slots with flag polling (Experiments 2, 3, 5).
- Fences: read-write between each result store and its flag; read fence
  before the collector reads. An observed flag implies an observable result.
- Atomics: one shared counter for barrier arrivals (Experiment 4); the
  turn handoff (Experiment 3) stays single-writer by discipline.
- Hart 0 is the sole collector, printer, and terminator: no contention
  on the single output device or the single exit signal.
- Characters leave by byte stores to the UART address; numbers are
  converted in software. Termination is a write of 1 to `tohost`.

## 6 Verification and summary

- Device tree holds four processor nodes: a four-hart machine.
- Instruction trace shows per-hart streams interleaved at the
  5000-instruction quantum, with workload-proportional retired counts
  (6770/68/137/656 in Experiment 2).
- Experiment 5 trace: all four harts execute the M-to-U `mret`;
  24 user-mode ecalls plus 1 illegal-instruction trap; zero faults.
- Negative controls fail as predicted: Experiment 2 silent under one
  hart; Experiment 3 stalls after two lines under two harts.
- All runs are bit-identical on repetition.
- Supervisor domains / CoVE are absent from this Spike: no Smmtt
  extension, no memory-tracking CSRs, and the corresponding
  instruction-set strings are rejected. No confidential-computing
  hardware is available to target yet.
- In sum: one load; uniform boot; identity-driven divergence; sharing
  confined to mailbox, flag, and counter locations guarded by fences
  and one atomic; a single coordinator reports and terminates.

## A Reproducing the runs

    make all
    spike pk build/01-hello-single
    spike -p4 pk build/01-hello-single
    spike -p4 build/02-four-harts-independent
    spike -p4 build/03-hello-each-hart
    spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp
    spike -p4 build/05-four-harts-user-mode

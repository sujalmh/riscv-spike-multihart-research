# Four-Hart Multiprocessing on the Spike RISC-V Simulator

## 1 Introduction

This chapter describes a series of experiments in concurrent execution on
a simulated RISC-V multiprocessor. Using the Spike instruction-set
simulator configured with four hardware threads (harts), a single program
image is loaded once into shared memory and executed concurrently by all
four harts. The experiments progress from a single-hart baseline, to four
fully independent computations, to ordered cooperation between harts, and
finally to a parallel floating-point matrix multiplication using barrier
synchronization.

The central result may be stated concisely: one copy of the program
resides in memory; four private execution contexts traverse it; each hart
distinguishes itself by reading its hardware identity number and selects
its own work accordingly; results are exchanged through explicitly shared
memory locations; and one designated hart collects the results, reports
them, and terminates the simulation.

Two qualifications apply throughout. First, the simulator is
deterministic: repeated runs produce identical instruction streams and
identical output. Second, the simulator is functionally accurate but not
timing-accurate. Instruction counts are exact, while cycle counts and
speedups characterize the distribution of work across harts rather than
the performance of physical hardware.

## 2 The simulated machine

### 2.1 Harts

A hart, the RISC-V term for a hardware thread, is an independent
execution context comprising a program counter, a general-purpose
register file, floating-point registers where the configured instruction
set includes them, a set of control and status registers (CSRs), and
private address-translation and caching structures. One CSR, `mhartid`,
holds the hart's immutable identity number: 0, 1, 2, or 3 in a four-hart
configuration. All behavioral differences between harts in these
experiments derive from this number.

### 2.2 Execution model of the simulator

Spike is a functional simulator: it reproduces the architectural effect
of every instruction without modeling pipelines, cache timing, or
interconnect contention. Requesting four processors instantiates four
processor models that share a single memory, bus, and device subsystem.
The four models advance on one host thread in round-robin order, each
executing a quantum of approximately 5000 instructions before yielding to
the next. This interleaving is invisible to correctly synchronized
programs: because all coordination passes through shared memory with
explicit ordering constraints, the same program image would behave
identically on truly parallel hardware.

One consequence is that the cycle counter advances once per retired
instruction, equivalent to assuming one cycle per instruction. Reported
cycle counts are therefore dynamic instruction counts, and reported
speedups measure the division of work across harts.

### 2.3 Memory and address map

All harts share a single physical address space. Table 1 lists the
regions referenced by the experiments.

| Region | Base address | Contents |
|---|---|---|
| Boot ROM | 0x00001000 | Reset vector and startup code |
| UART | 0x10000000 | Character transmit register |
| DRAM | 0x80000000 | Program image, data, stacks, signal variables |

: Address map of the simulated machine.

Private execution state exists only in registers and in stack regions
that software assigns by convention (Section 5). Every other location is
potentially visible to every hart, which is both the communication
mechanism and the discipline the programs must manage.

### 2.4 Devices and the host interface

Three platform facilities are used:

UART. Storing a single byte to the UART base address transmits one
character to the host terminal. Successive stores emit successive
characters, which is sufficient to produce complete textual reports
without any operating-system support.

Host interface. Two 8-byte locations, `tohost` and `fromhost`, are
monitored by the simulator. Writing the value 1 to `tohost` denotes
successful completion; the simulator halts and reports a host exit status
equal to the written value shifted right by one bit, that is, 0.

Device tree. A binary description enumerating the machine's processors
and devices. Its address is supplied to every hart at boot. In the
four-hart configuration it contains four processor nodes.

Interrupt controllers are present but unused: no interrupts occur in
these experiments. Harts idle with the wait-for-interrupt (`wfi`)
instruction, which suspends execution at negligible simulated cost.

```{=latex}
\begin{figure}[ht]
\centering
\begin{tikzpicture}[
  hart/.style={draw, rectangle, minimum width=2.7cm, minimum height=1.3cm, align=center, font=\small},
  bus/.style={draw, rectangle, fill=gray!15, minimum width=12.3cm, minimum height=0.6cm, align=center, font=\small},
  dev/.style={draw, rectangle, minimum width=2.7cm, minimum height=1.3cm, align=center, font=\small}
]
\node[hart] (h0) at (0,0) {Hart 0 \\ {\footnotesize PC, registers,} \\ {\footnotesize CSRs (mhartid = 0)}};
\node[hart] (h1) at (3.1,0) {Hart 1 \\ {\footnotesize PC, registers,} \\ {\footnotesize CSRs (mhartid = 1)}};
\node[hart] (h2) at (6.2,0) {Hart 2 \\ {\footnotesize PC, registers,} \\ {\footnotesize CSRs (mhartid = 2)}};
\node[hart] (h3) at (9.3,0) {Hart 3 \\ {\footnotesize PC, registers,} \\ {\footnotesize CSRs (mhartid = 3)}};
\node[bus] (b) at (4.65,-1.95) {Shared bus};
\node[dev] (d0) at (0,-3.9) {DRAM \\ {\footnotesize program, data,} \\ {\footnotesize stacks, mailbox}};
\node[dev] (d1) at (3.1,-3.9) {UART \\ {\footnotesize character} \\ {\footnotesize output}};
\node[dev] (d2) at (6.2,-3.9) {Boot ROM \\ {\footnotesize reset vector,} \\ {\footnotesize startup code}};
\node[dev] (d3) at (9.3,-3.9) {Host interface \\ {\footnotesize tohost,} \\ {\footnotesize fromhost}};
\draw[<->] (h0.south) -- (h0.south |- b.north);
\draw[<->] (h1.south) -- (h1.south |- b.north);
\draw[<->] (h2.south) -- (h2.south |- b.north);
\draw[<->] (h3.south) -- (h3.south |- b.north);
\draw[<->] (d0.north) -- (d0.north |- b.south);
\draw[<->] (d1.north) -- (d1.north |- b.south);
\draw[<->] (d2.north) -- (d2.north |- b.south);
\draw[<->] (d3.north) -- (d3.north |- b.south);
\end{tikzpicture}
\caption{Organization of the simulated four-hart machine. Each hart holds private execution state; memory, bus, and devices are shared.}
\label{fig:machine}
\end{figure}
```

Figure 1 summarizes the organization: four private hart contexts attached
through a shared bus to shared memory and devices.

## 3 Program images and loading

### 3.1 The bare-metal image

Experiments 2 through 4 run without any operating system: no C library,
no system calls, and no thread support. A linker script places the entry
routine at the DRAM base address so that it becomes the first instruction
executed after boot. Table 2 gives the section order within the image.

| Section | Contents |
|---|---|
| .text.init | Entry routine; first byte at the DRAM base |
| .text | Remaining program code |
| .rodata | Constants |
| .tohost, .fromhost | Host-interface signal variables |
| .data | Initialized shared variables (result and flag arrays) |
| .bss | Zero-initialized data (including matrices in Experiment 4) |

: Section layout of the bare-metal image, in memory order.

The image is freestanding and statically linked. The build specifies the
instruction-set string `rv64imac_zicsr_zifencei`: the Zicsr extension
provides the CSR access instructions required to read the hart identity
and control registers, and Zifencei provides the memory-ordering
instructions used for synchronization. Fixed-width integer types are
declared in source, as the toolchain installation provides no C library
headers.

### 3.2 The hosted image

Experiment 1 is a standard C program using formatted output, executed
under a minimal proxy kernel that emulates system calls. The proxy kernel
assigns the user program to hart 0 and parks the remaining harts in a
wait loop at boot. Single-hart execution is therefore a property of the
proxy kernel's design, not a limitation of the simulator.

### 3.3 The load procedure

Loading proceeds as follows:

1. The operator invokes the simulator with a hart count of four and the
   path of the program image.
2. The simulator instantiates four hart models, the shared memory, bus,
   and devices, and constructs the device tree.
3. The ELF loader copies the loadable segments of the image into DRAM
   beginning at the DRAM base address, records the entry address, and
   resolves the `tohost` and `fromhost` symbols to the addresses it will
   monitor.
4. All harts are reset to the boot ROM, and round-robin execution begins.

Exactly one copy of the image is loaded. All four harts fetch
instructions from, and read and write data in, this shared copy.

## 4 Reset and boot

Every hart fetches its first instruction from the reset vector in the
boot ROM. The ROM sequence performs three actions: it reads the hart
identity number into argument register `a0`, it loads the device-tree
address into argument register `a1`, and it jumps to the DRAM base
address. Each hart therefore arrives at the program entry point carrying
its identity. Entry is uniform; all subsequent divergence is produced by
software acting on the identity value.

## 5 Hart initialization

The entry routine executes identically on all harts and produces
per-hart state in three steps. First, it re-reads the identity CSR
rather than relying on the register convention of the boot ROM. Second,
it assigns a private stack: hart $i$ sets its stack pointer to
0x80020000 $+$ $i \times$ 4096, giving each hart a disjoint 4 KiB strip
with stacks growing downward. Identities outside the expected range are
parked in a wait-for-interrupt loop so that they cannot interfere.
Third, the floating-point experiment additionally sets the floating-point
status field in `mstatus`, enabling the floating-point register file,
which machine-mode software must enable explicitly. Control then
transfers to the main routine, where a dispatch on the identity number
selects each hart's behavior.

```{=latex}
\begin{figure}[ht]
\centering
\resizebox{\textwidth}{!}{%
\begin{tikzpicture}[
  stage/.style={draw, rectangle, minimum width=2.1cm, minimum height=0.9cm, align=center, font=\footnotesize},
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
\caption{Hart lifecycle from reset to simulator shutdown. All harts traverse the same stages; behavior diverges at work selection.}
\label{fig:lifecycle}
\end{figure}
```

Figure 2 shows the complete lifecycle traversed by every hart from reset
to shutdown.

## 6 The four experiments

Table 3 summarizes the experimental program.

| Experiment | Mode | Active harts | Subject |
|---|---|---|---|
| 1 | Hosted (proxy kernel) | 1 | Baseline functional test |
| 2 | Bare metal | 4 | Independent workloads with collection |
| 3 | Bare metal | 4 | Ordered output from all harts |
| 4 | Bare metal with floating point | 4 | Parallel matrix multiplication with barriers |

: Overview of the four experiments.

### 6.1 Experiment 1: hosted single-hart program

A minimal program prints one line through the standard output facility
under the proxy kernel. Executed with one hart and with four harts, it
produces identical output:

    hello from RISC-V (single-hart test)

The run terminates with host exit status 0 in both cases. The four-hart
invocation confirms the proxy kernel's single-hart property: harts 1
through 3 are parked before user code begins, so only hart 0 contributes.

### 6.2 Experiment 2: four independent workloads

Each hart executes a distinct, self-contained computation selected by its
identity number. Table 4 lists the assignment.

| Hart | Computation | Result |
|---|---|---|
| 0 | Sum of integers 1 to 100 | 5050 |
| 1 | Factorial of 10 | 3628800 |
| 2 | Fibonacci number F(20) | 6765 |
| 3 | Count of primes not exceeding 50 | 15 |

: Workload assigned to each hart in Experiment 2.

The workloads are independent in the strong sense: disjoint inputs,
disjoint register and stack state, and disjoint write sets. Upon
completing its computation, each hart publishes its result in three
ordered steps: it stores the result in its dedicated slot of a shared
four-element array; it issues a read-write ordering fence; it then stores
1 in its dedicated slot of a shared four-element flag array and fences
again. Because each slot has exactly one writer, no locking is required.
Harts 1 through 3 then enter the wait-for-interrupt state.

Hart 0 performs the additional role of collector. After publishing its
own result, it polls the remaining three flags until all are set, issues
a read-ordering fence, reads the four result slots, and verifies them
against the expected values. It then prints one line per hart with the
observed and expected values, a verdict line, and the four results in
hexadecimal as an independent cross-check:

    hart0: sum 1..100 = 5050 (expect 5050)
    hart1: 10! = 3628800 (expect 3628800)
    hart2: fib(20) = 6765 (expect 6765)
    hart3: primes<=50 = 15 (expect 15)
    PASS: all 4 independent harts completed
    0x00000000000013ba 0x0000000000375f00 0x0000000000001a6d 0x000000000000000f

The run terminates with host exit status 0. The hexadecimal values
correspond to the decimal results (0x13ba = 5050, 0x375f00 = 3628800,
0x1a6d = 6765, 0x0f = 15).

### 6.3 Experiment 3: ordered output from all harts

This experiment demonstrates that all four harts traverse the shared
image concurrently. A shared turn variable, initially 0, serializes
access to the single character-output device: each hart polls until the
variable equals its identity, prints its line, fences, and advances the
variable to the next identity. The final hart prints a summary line and
raises the completion signal:

    hello from hart 0 of 4 (independent hart running C)
    hello from hart 1 of 4 (independent hart running C)
    hello from hart 2 of 4 (independent hart running C)
    hello from hart 3 of 4 (independent hart running C)
    all harts said hello: PASS

The run terminates with host exit status 0. Ordering is achieved without
locks, since only the current holder of the turn ever writes the turn
variable.

### 6.4 Experiment 4: parallel matrix multiplication

All four harts cooperate on one double-precision matrix multiplication
of size $N = 64$ (524288 floating-point operations), structured in
phases separated by barriers, that is, rendezvous points at which no
hart proceeds until all have arrived:

1. Initialization. Hart 0 fills the input matrices with a fixed pattern
   ($A_{ij} = i + 0.5j$, $B_{ij} = 0.25i - j$) and zeroes the result.
   The remaining harts wait at the barrier.
2. Reference run. Hart 0 multiplies the full matrix while timing itself
   with its cycle counter, then zeroes the result matrix for a fair
   repetition. The remaining harts wait.
3. Parallel run. Each hart multiplies its own quarter of the rows (hart
   $i$ takes rows $16i$ through $16i + 15$), timing itself independently.
4. Report. Hart 0 sums the four partial checksums, compares the total
   against the reference checksum, and prints timings, speedup, and the
   verdict.

The barrier is a sense-reversing design over an atomic increment
instruction, which the hardware executes indivisibly: each arrival adds
one to a shared counter, and the final arrival resets the counter and
inverts a shared sense flag, releasing all waiters. Inversion of the
sense flag makes the barrier reusable across phases.

Per-hart timing uses the cycle CSR. The simulator invocation must retain
the Zicntr extension in its instruction-set string; omitting it causes
cycle-counter reads to trap as illegal instructions. This failure was
observed directly during development: hart 0 trapped while the remaining
harts waited at the barrier indefinitely. The general rule is that an
explicit instruction-set string replaces the default set, withholding
whatever it omits.

Observed output, with host exit status 0:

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

The near-perfect ratio of 3.999 reflects exact quartering of the dynamic
instruction stream: per-hart counts are bit-identical at 469178, and the
reference count of 1876635 divided by four equals 469158.75, matching to
within the small constant cost of loop setup. No contention is modeled,
so the measurement characterizes work distribution only.

## 7 Synchronization through shared memory

All coordination in these experiments passes through shared memory.
Three patterns cover every case.

### 7.1 The single-writer mailbox

The result and flag arrays of Experiment 2 assign one slot per hart,
each written by exactly one hart and read by the collector only after
the corresponding flag is observed. Disjoint write sets eliminate data
races by construction, and no locks are required or used.

### 7.2 Ordering and fences

A flag must never become visible before the data it guards. Each
publisher therefore places a read-write fence between its result store
and its flag store, and the collector places a read fence before reading
results after observing all flags. These instructions constrain both
compiler and hardware reordering so that observing a flag implies
observability of the corresponding result.

### 7.3 Atomic updates and barriers

Counting arrivals, unlike publishing results, involves multiple writers
to one location and requires indivisibility: the atomic increment
guarantees that concurrent arrivals are each counted exactly once. The
turn variable of Experiment 3 avoids the issue differently: although all
harts read it, only the current holder writes it, preserving the
single-writer property through a handoff discipline.

## 8 Output and termination

### 8.1 Character output

Each character is emitted by storing its byte code to the UART base
address. Numeric values are converted to decimal, hexadecimal, or fixed
fraction-digit floating-point text by dedicated software routines before
emission. Two output disciplines appear: a sole printer (Experiments 2
and 4, where only the collector writes) and ordered printers
(Experiment 3, where the turn variable serializes writers). Both prevent
interleaving on the single output device.

### 8.2 Termination

Completion is signaled by writing 1 to the monitored `tohost` location,
upon which the simulator halts the round-robin loop and exits with host
status 0. All harts park in wait-for-interrupt loops afterward, ensuring
harmless idling should execution ever continue, as during interactive
debugging.

## 9 Observed results and verification

All reported values match their expected counterparts in every run. Five
independent lines of evidence confirm genuine four-hart execution:

1. Device enumeration. The device tree contains four processor nodes,
   confirming that the simulator constructed a four-hart machine.
2. Instruction trace. The per-instruction execution log tags every entry
   with its hart number. Hart 1 first appears after approximately 5000
   entries, matching the documented interleave quantum; the boot-ROM
   sequence and the program entry sequence each appear once per hart;
   and the log tail shows hart 0 storing to the completion signal
   before idling.
3. Workload-proportional instruction counts. In Experiment 2, retired
   counts differ by workload: 6770 for the collector (which also prints),
   against 68, 137, and 656 for the factorial, Fibonacci, and prime-count
   workers respectively.
4. Negative controls. Experiment 2 under a single hart produces no output
   and never terminates: the collector waits for flags that no worker
   exists to raise. Experiment 3 under two harts prints exactly two lines
   before stalling at the absent third turn. Missing harts are observably
   missing.
5. Determinism. All outputs, including the matrix-multiplication
   instruction counts, are bit-identical across repeated runs.

## 10 Summary

1. A single program image is loaded once into shared memory; four
   private hart contexts fetch and execute from it concurrently.
2. Uniform boot delivers every hart to a common entry point; subsequent
   divergence is driven entirely by the hardware identity number.
3. Register files and convention-assigned stacks are private; all
   sharing is explicit, confined to designated mailbox, flag, and
   counter locations.
4. Coordination uses single-writer flags with ordering fences, one
   atomic counter for barrier arrivals, and a designated collector hart
   for reporting and termination.
5. The simulator provides exact functional fidelity with deterministic
   replay; its cycle counts and speedups describe instruction-stream
   structure, not physical timing.

## A Glossary

Atomic operation. A read-modify-write sequence the hardware executes
indivisibly, such that concurrent executions do not interleave.

Barrier. A rendezvous at which each hart waits until all participating
harts have arrived.

Bare metal. Execution without an operating system, with the program
managing hardware resources directly.

Bus. The interconnect joining harts to memory and devices.

CSR. Control and status register. Includes the hart identity register
(`mhartid`), the cycle counter, and machine status fields.

Device tree. A binary data structure enumerating the machine's
processors, memory, and devices.

DRAM. The main shared memory of the simulated machine.

ELF. Executable and Linkable Format, the container format of the compiled
program image.

Fence. An instruction constraining the order in which preceding and
following memory operations become visible.

Hart. A RISC-V hardware thread: an independent execution context with
private registers and program counter.

Host interface. The simulator-monitored `tohost`/`fromhost` mechanism
used to signal completion.

Interleave quantum. The number of instructions (approximately 5000) each
hart executes per round-robin turn in the simulator.

Linker script. Build configuration fixing the memory placement of
program sections and the entry point.

Program counter. The per-hart pointer to the currently executing
instruction.

Proxy kernel. A minimal supervisor providing system-call emulation for
hosted programs; executes user code on hart 0 only.

Stack. A per-hart private memory region used for function calls and
local storage.

UART. Universal asynchronous receiver-transmitter; here, the character
output device.

WFI. Wait-for-interrupt: an instruction suspending the hart until an
interrupt arrives, used for low-power idling.

## B Reproducing the experiments

The toolchain, simulator, and proxy kernel are assumed installed, with
their binary directories on the search path. From the laboratory
directory, build all images, then execute each run:

    make all
    spike pk build/01-hello-single
    spike -p4 pk build/01-hello-single
    spike -p4 build/02-four-harts-independent
    spike -p4 build/03-hello-each-hart
    spike -p4 --isa=rv64imafdc_zicsr_zifencei_zicntr build/04-matmul-fp

Each run terminates with host exit status 0, except as noted for the
deliberate negative controls in Section 9, and reproduces the outputs
quoted in Section 6 exactly.

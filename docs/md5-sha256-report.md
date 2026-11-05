---
title: "Parallel MD5 and SHA-256 on Four RISC-V Harts"
header-includes:
  - \usepackage{microtype}
  - \setlength{\emergencystretch}{2em}
---

Four RISC-V harts on Spike (spike -p4) hash a 16 KiB buffer in 4 KiB slices
using self-contained MD5 (RFC 1321) and SHA-256 (FIPS 180-4) implementations.
Hart 0 validates the standard "abc" vector and times a single-hart reference;
the harts then hash their slices in parallel, and hart 0 re-hashes every slice
serially for exact verification. Both runs pass, all slice digests match Python
hashlib, and MD5/SHA-256 achieve 3.946x/3.949x speedups against a 3.954x
padding-adjusted bound; Spike's cycle CSR counts retired instructions, so the
ratios measure work distribution, not silicon timing.

| Algorithm | Ref. cycles | Per-hart cycles | Speedup | Throughput | Verdict |
|---|---|---|---|---|---|
| MD5 | 602022 | 152552 | 3.946x | 0.107 B/cycle | PASS |
| SHA-256 | 1323471 | 335057 | 3.949x | 0.048 B/cycle | PASS |

: Measured results.

## Implementation and Run

- Bare-metal C on Spike with four harts; RV64IMAC with Zicsr and Zifencei; no libc; linked at 0x80000000.
- Input is a fixed 16 KiB buffer split into four 4 KiB slices, one per hart.
- MD5 and SHA-256 are self-contained integer implementations with no external crypto library.
- Hart 0 fills the buffer, checks the "abc" vector, and times the full 16 KiB single-hart reference.
- Each hart hashes its slice, records its digest and cycle count, publishes both to its own result slots, and synchronizes at a sense-reversing barrier.
- Hart 0 re-hashes each slice serially and requires exact equality, then reports the results and exits through tohost.
- Build with the lab Makefile targets md5 and sha256; run build/06-md5-parallel and build/07-sha256-parallel under spike -p4; both exit 0 with PASS.
- All slice and full-buffer digests were cross-checked against Python hashlib.

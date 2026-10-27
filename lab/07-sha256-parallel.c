// 07-sha256-parallel.c — BARE-METAL: parallel SHA-256 hashing on 4 harts.
//
// Each hart hashes its own 4 KiB quarter of a shared 16 KiB message with an
// independent SHA-256 context (FIPS 180-4, self-contained integer code, no
// libc). Hart 0 first checks the implementation against the standard vector
// SHA256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad,
// times a single-threaded reference hash of the full buffer, then all harts
// hash their quarter timed by the `cycle` CSR behind sense-reversing
// barriers. Hart 0 re-hashes each quarter single-threaded and requires
// bit-identical digests: the PASS is self-verifying.
//
// Cross-check (Python hashlib, pattern buf[i] = i + (i>>8)*13 + 7):
//   full 16 KiB : ca57c315ae72eaa3372d85cccec38ea19ec5276fecc9fb467bedbe3cb92172a4
//   slice 0..3  : 42d2ff15... / a2c64ce0... / aa13b01b... / ae7783d6...
//
// NOTE on speedup: SHA-256 pads every message with a length block, so the
// work is 257 blocks single vs 65 blocks per hart -> expect ~3.95x, not
// exactly 4x. (Same honesty note as 04: Spike `cycle` = retired
// instructions, so this measures work distribution, not silicon timing.)
//
// Build: (see Makefile target `sha256`)
//   riscv64-elf-gcc -march=rv64imac_zicsr_zifencei -mabi=lp64 -O2 -nostdlib
//     -static -ffreestanding -mcmodel=medany -T link.ld
//     -o build/07-sha256-parallel 07-sha256-parallel.c
// Run: spike -p4 build/07-sha256-parallel   (default ISA already has Zicntr,
//   so no --isa override is needed; overriding without Zicntr would trap
//   the `cycle` read — see 04-matmul-fp.c header)

typedef unsigned long  uint64_t;
typedef long           int64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

#define UART_BASE 0x10000000UL
#define NHARTS 4
#define NBUF 16384
#define SLICE (NBUF / NHARTS)

static inline void uart_putc(char c) { *(volatile uint8_t *)UART_BASE = (uint8_t)c; }
static void uart_puts(const char *s) { while (*s) uart_putc(*s++); }
static void uart_putdec64(uint64_t v) {
  char buf[24]; int n = 0;
  if (v == 0) { uart_putc('0'); return; }
  while (v > 0 && n < 23) { buf[n++] = '0' + (v % 10); v /= 10; }
  while (n--) uart_putc(buf[n]);
}
static void uart_puthex8(uint8_t v) {
  uart_putc("0123456789abcdef"[(v >> 4) & 0xF]);
  uart_putc("0123456789abcdef"[v & 0xF]);
}
static void uart_putdigest(const uint8_t *d, int n) {
  for (int i = 0; i < n; i++) uart_puthex8(d[i]);
}
// print num/den with 3 fractional digits (integer-only fixed point:
// this is a pure-integer workload, so no FP instructions are used)
static void uart_putratio(uint64_t num, uint64_t den) {
  if (den == 0) { uart_puts("inf"); return; }
  uart_putdec64(num / den);
  uart_putc('.');
  uint64_t r = num % den;
  for (int i = 0; i < 3; i++) {
    r *= 10;
    uart_putc('0' + (char)(r / den));
    r %= den;
  }
}

volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));

static uint8_t msg[NBUF];                              // shared input, filled by hart 0
static volatile uint64_t hart_cycles[NHARTS];
static volatile uint8_t hart_digest[NHARTS][32];       // one row per hart, single-writer
static volatile int b_count = 0, b_sense = 0; // sense-reversing barrier (reusable)

// ================= SHA-256 (FIPS 180-4) =================

static const uint32_t SHA256_K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,
  0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
  0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,
  0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,
  0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
  0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,
  0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,
  0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
  0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static uint32_t sha_rotr(uint32_t x, uint32_t c) { return (x >> c) | (x << (32 - c)); }

static void sha256_block(const uint8_t *p, uint32_t *st) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[4*i] << 24) | ((uint32_t)p[4*i+1] << 16) |
           ((uint32_t)p[4*i+2] << 8) | (uint32_t)p[4*i+3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = sha_rotr(w[i-15], 7) ^ sha_rotr(w[i-15], 18) ^ (w[i-15] >> 3);
    uint32_t s1 = sha_rotr(w[i-2], 17) ^ sha_rotr(w[i-2], 19) ^ (w[i-2] >> 10);
    w[i] = w[i-16] + s0 + w[i-7] + s1;
  }
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
    uint32_t ch = (e & f) ^ ((~e) & g);
    uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
    uint32_t S0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + maj;
    h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  st[0] += a; st[1] += b; st[2] += c; st[3] += d;
  st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static void sha256(const uint8_t *m, uint32_t len, uint8_t out[32]) {
  uint32_t st[8] = {
    0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
    0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL
  };
  uint32_t orig = len;
  while (len >= 64) { sha256_block(m, st); m += 64; len -= 64; }
  uint8_t tail[128];
  for (uint32_t i = 0; i < len; i++) tail[i] = m[i];
  tail[len] = 0x80;
  uint32_t tlen = len + 1;
  uint32_t nblocks = (tlen <= 56) ? 1 : 2;
  uint32_t total = nblocks * 64;
  for (uint32_t i = tlen; i < total; i++) tail[i] = 0;
  uint64_t bits = (uint64_t)orig * 8UL;
  for (int i = 0; i < 8; i++) tail[total - 8 + i] = (uint8_t)(bits >> (8*(7-i)));
  sha256_block(tail, st);
  if (nblocks == 2) sha256_block(tail + 64, st);
  for (int i = 0; i < 8; i++) {
    out[4*i]   = (uint8_t)((st[i] >> 24) & 0xFF);
    out[4*i+1] = (uint8_t)((st[i] >> 16) & 0xFF);
    out[4*i+2] = (uint8_t)((st[i] >> 8) & 0xFF);
    out[4*i+3] = (uint8_t)(st[i] & 0xFF);
  }
}

// Standard test vector SHA256("abc")
static const uint8_t ABC[3] = { 'a', 'b', 'c' };
static const uint8_t ABC_SHA256[32] = {
  0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,
  0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
  0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,
  0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
};

static int digest_eq(volatile const uint8_t *a, const uint8_t *b, int n) {
  for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0;
  return 1;
}

// ================= hart machinery =================

static inline uint64_t read_mhartid(void) {
  uint64_t id; __asm__ volatile("csrr %0, mhartid" : "=r"(id)); return id;
}
static inline uint64_t read_cycle(void) {
  uint64_t c; __asm__ volatile("csrr %0, cycle" : "=r"(c)); return c;
}
// Classic sense barrier over amoadd (Zaamo): last arriver flips global sense.
static void barrier(uint64_t hid) {
  (void)hid;
  int my_sense = b_sense;
  int n = __atomic_add_fetch(&b_count, 1, __ATOMIC_ACQ_REL);
  if (n == NHARTS) {
    b_count = 0;
    __atomic_store_n(&b_sense, !my_sense, __ATOMIC_RELEASE);
  } else {
    while (__atomic_load_n(&b_sense, __ATOMIC_ACQUIRE) == my_sense) { }
  }
}

__attribute__((naked, noreturn, section(".text.init")))
void _start(void) {
  __asm__ volatile(
    "csrr a0, mhartid\n"
    "li   t0, 0x80020000\n"
    "slli a1, a0, 12\n"
    "add  sp, t0, a1\n"
    "j    hart_main\n"
  );
  __builtin_unreachable();
}

void hart_main(void) {
  uint64_t hid = read_mhartid();
  if (hid >= NHARTS) { while (1) { __asm__ volatile("wfi"); } }

  // init (hart 0), others wait
  if (hid == 0) {
    for (uint32_t i = 0; i < NBUF; i++)
      msg[i] = (uint8_t)(i + ((i >> 8) * 13) + 7);
  }
  barrier(hid);

  // Phase 1: correctness vector + single-threaded reference on hart 0
  uint8_t vec[32], ref[32];
  uint64_t ref_cycles = 0;
  int vec_ok = 0;
  if (hid == 0) {
    sha256(ABC, 3, vec);
    vec_ok = digest_eq(vec, ABC_SHA256, 32);
    uint64_t t0 = read_cycle();
    sha256(msg, NBUF, ref);
    uint64_t t1 = read_cycle();
    ref_cycles = t1 - t0;
  }
  barrier(hid);

  // Phase 2: parallel — each hart hashes its own quarter
  uint32_t off = (uint32_t)hid * SLICE;
  uint8_t mine[32];
  uint64_t t0 = read_cycle();
  sha256(msg + off, SLICE, mine);
  uint64_t t1 = read_cycle();
  for (int i = 0; i < 32; i++) hart_digest[hid][i] = mine[i];
  hart_cycles[hid] = t1 - t0;
  __asm__ volatile("fence rw,rw" ::: "memory");
  barrier(hid);

  if (hid == 0) {
    uint8_t chk[32];
    int all_ok = vec_ok;
    uint64_t worst = 0;
    for (int h = 0; h < NHARTS; h++)
      if (hart_cycles[h] > worst) worst = hart_cycles[h];

    uart_puts("SHA-256 4-hart: NBUF=");
    uart_putdec64(NBUF);
    uart_puts(" bytes, ");
    uart_putdec64(SLICE);
    uart_puts(" bytes/hart\n");
    uart_puts("vector sha256(\"abc\") = ");
    uart_putdigest(vec, 32);
    uart_puts(vec_ok ? ": OK\n" : ": MISMATCH\n");
    uart_puts("single-hart : cycles=");
    uart_putdec64(ref_cycles);
    uart_puts(" digest=");
    uart_putdigest(ref, 32);
    uart_putc('\n');
    for (int h = 0; h < NHARTS; h++) {
      sha256(msg + (uint32_t)h * SLICE, SLICE, chk); // re-hash: ground truth
      int eq = digest_eq(hart_digest[h], chk, 32);
      if (!eq) all_ok = 0;
      uart_puts("hart");
      uart_putc('0' + h);
      uart_puts(" slice ");
      uart_putdec64((uint64_t)h * SLICE);
      uart_putc('-');
      uart_putdec64((uint64_t)(h + 1) * SLICE - 1);
      uart_puts(": cycles=");
      uart_putdec64(hart_cycles[h]);
      uart_puts(" digest=");
      uart_putdigest((const uint8_t *)hart_digest[h], 32);
      uart_puts(eq ? " match\n" : " MISMATCH\n");
    }
    uart_puts("parallel  : worst-hart cycles=");
    uart_putdec64(worst);
    uart_putc('\n');
    uart_puts("speedup (single/worst) = ");
    uart_putratio(ref_cycles, worst);
    uart_putc('\n');
    uart_puts("bytes per cycle (parallel) = ");
    uart_putratio(NBUF, worst);
    uart_putc('\n');
    uart_puts(all_ok ? "PASS: 4-hart SHA-256 OK\n" : "FAIL: SHA-256 mismatch\n");
    tohost = 1;
  }
  while (1) { __asm__ volatile("wfi"); }
}

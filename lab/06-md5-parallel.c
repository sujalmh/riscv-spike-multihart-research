// 06-md5-parallel.c — BARE-METAL: parallel MD5 hashing on 4 harts.
//
// Each hart hashes its own 4 KiB quarter of a shared 16 KiB message with an
// independent MD5 context (RFC 1321, self-contained integer code, no libc).
// Hart 0 first checks the implementation against the standard vector
// MD5("abc") = 900150983cd24fb0d6963f7d28e17f72, times a single-threaded
// reference hash of the full buffer, then all harts hash their quarter timed
// by the `cycle` CSR behind sense-reversing barriers. Hart 0 re-hashes each
// quarter single-threaded and requires bit-identical digests: the PASS is
// self-verifying, no hardcoded slice digests needed.
//
// Cross-check (Python hashlib, pattern buf[i] = i + (i>>8)*13 + 7):
//   full 16 KiB : 07cd50ca9f32c58dbbc564e26d4cfbc9
//   slice 0..3  : 48cb6233... / 095ec3ef... / 1b881ca7... / e3429cc6...
//
// NOTE on speedup: MD5 pads every message with a length block, so the work is
// 257 blocks single vs 65 blocks per hart -> expect ~3.95x, not exactly 4x.
// (Same honesty note as 04: Spike `cycle` = retired instructions, so this
// measures work distribution, not silicon timing.)
//
// Build: (see Makefile target `md5`)
//   riscv64-elf-gcc -march=rv64imac_zicsr_zifencei -mabi=lp64 -O2 -nostdlib
//     -static -ffreestanding -mcmodel=medany -T link.ld
//     -o build/06-md5-parallel 06-md5-parallel.c
// Run: spike -p4 build/06-md5-parallel   (default ISA already has Zicntr,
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
static volatile uint8_t hart_digest[NHARTS][16];       // one row per hart, single-writer
static volatile int b_count = 0, b_sense = 0; // sense-reversing barrier (reusable)

// ================= MD5 (RFC 1321) =================

static const uint32_t MD5_S[64] = {
  7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
  5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
  4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
  6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
};

static const uint32_t MD5_K[64] = {
  0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,
  0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
  0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,
  0x6b901122,0xfd987193,0xa679438e,0x49b40821,
  0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,
  0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
  0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,
  0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
  0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,
  0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
  0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,
  0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
  0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,
  0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
  0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,
  0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
};

static uint32_t md5_lrot(uint32_t x, uint32_t c) { return (x << c) | (x >> (32 - c)); }

static void md5_block(const uint8_t *p, uint32_t *st) {
  uint32_t w[16];
  for (int i = 0; i < 16; i++)
    w[i] = (uint32_t)p[4*i] | ((uint32_t)p[4*i+1] << 8) |
           ((uint32_t)p[4*i+2] << 16) | ((uint32_t)p[4*i+3] << 24);
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  for (int i = 0; i < 64; i++) {
    uint32_t f; int g;
    if (i < 16)      { f = (b & c) | ((~b) & d); g = i; }
    else if (i < 32) { f = (d & b) | ((~d) & c); g = (5*i + 1) & 15; }
    else if (i < 48) { f = b ^ c ^ d; g = (3*i + 5) & 15; }
    else             { f = c ^ (b | (~d)); g = (7*i) & 15; }
    uint32_t tmp = d; d = c; c = b;
    b = b + md5_lrot(a + f + MD5_K[i] + w[g], MD5_S[i]);
    a = tmp;
  }
  st[0] += a; st[1] += b; st[2] += c; st[3] += d;
}

static void md5(const uint8_t *m, uint32_t len, uint8_t out[16]) {
  uint32_t st[4] = { 0x67452301UL, 0xefcdab89UL, 0x98badcfeUL, 0x10325476UL };
  uint32_t orig = len;
  while (len >= 64) { md5_block(m, st); m += 64; len -= 64; }
  uint8_t tail[128];
  for (uint32_t i = 0; i < len; i++) tail[i] = m[i];
  tail[len] = 0x80;
  uint32_t tlen = len + 1;
  uint32_t nblocks = (tlen <= 56) ? 1 : 2;
  uint32_t total = nblocks * 64;
  for (uint32_t i = tlen; i < total; i++) tail[i] = 0;
  uint64_t bits = (uint64_t)orig * 8UL;
  for (int i = 0; i < 8; i++) tail[total - 8 + i] = (uint8_t)(bits >> (8*i));
  md5_block(tail, st);
  if (nblocks == 2) md5_block(tail + 64, st);
  for (int i = 0; i < 4; i++) {
    out[4*i]   = (uint8_t)(st[i] & 0xFF);
    out[4*i+1] = (uint8_t)((st[i] >> 8) & 0xFF);
    out[4*i+2] = (uint8_t)((st[i] >> 16) & 0xFF);
    out[4*i+3] = (uint8_t)((st[i] >> 24) & 0xFF);
  }
}

// Standard test vector MD5("abc")
static const uint8_t ABC[3] = { 'a', 'b', 'c' };
static const uint8_t ABC_MD5[16] = {
  0x90,0x01,0x50,0x98,0x3c,0xd2,0x4f,0xb0,
  0xd6,0x96,0x3f,0x7d,0x28,0xe1,0x7f,0x72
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
  uint8_t vec[16], ref[16];
  uint64_t ref_cycles = 0;
  int vec_ok = 0;
  if (hid == 0) {
    md5(ABC, 3, vec);
    vec_ok = digest_eq(vec, ABC_MD5, 16);
    uint64_t t0 = read_cycle();
    md5(msg, NBUF, ref);
    uint64_t t1 = read_cycle();
    ref_cycles = t1 - t0;
  }
  barrier(hid);

  // Phase 2: parallel — each hart hashes its own quarter
  uint32_t off = (uint32_t)hid * SLICE;
  uint8_t mine[16];
  uint64_t t0 = read_cycle();
  md5(msg + off, SLICE, mine);
  uint64_t t1 = read_cycle();
  for (int i = 0; i < 16; i++) hart_digest[hid][i] = mine[i];
  hart_cycles[hid] = t1 - t0;
  __asm__ volatile("fence rw,rw" ::: "memory");
  barrier(hid);

  if (hid == 0) {
    uint8_t chk[16];
    int all_ok = vec_ok;
    uint64_t worst = 0;
    for (int h = 0; h < NHARTS; h++)
      if (hart_cycles[h] > worst) worst = hart_cycles[h];

    uart_puts("MD5 4-hart: NBUF=");
    uart_putdec64(NBUF);
    uart_puts(" bytes, ");
    uart_putdec64(SLICE);
    uart_puts(" bytes/hart\n");
    uart_puts("vector md5(\"abc\") = ");
    uart_putdigest(vec, 16);
    uart_puts(vec_ok ? ": OK\n" : ": MISMATCH\n");
    uart_puts("single-hart : cycles=");
    uart_putdec64(ref_cycles);
    uart_puts(" digest=");
    uart_putdigest(ref, 16);
    uart_putc('\n');
    for (int h = 0; h < NHARTS; h++) {
      md5(msg + (uint32_t)h * SLICE, SLICE, chk); // re-hash: ground truth
      int eq = digest_eq(hart_digest[h], chk, 16);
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
      uart_putdigest((const uint8_t *)hart_digest[h], 16);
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
    uart_puts(all_ok ? "PASS: 4-hart MD5 OK\n" : "FAIL: MD5 mismatch\n");
    tohost = 1;
  }
  while (1) { __asm__ volatile("wfi"); }
}

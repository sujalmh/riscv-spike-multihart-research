// 04-matmul-fp.c — BARE-METAL FP benchmark: parallel double-precision DGEMM on 4 harts.
// N=64. Phase 1: hart0 times a single-threaded reference. Phase 2: all 4 harts
// compute 16 rows each (barrier-separated), timed per hart via the `cycle` CSR.
// Hart 0 prints: reference vs parallel cycles, speedup, checksum check.
//
// HONESTY NOTE: Spike is functionally accurate but not cycle-accurate —
// `mcycle` bumps once per retired instruction (CPI=1, execute.cc), so "cycles"
// below = dynamic instruction count, and "speedup" measures work distribution,
// not silicon timing. Still exact for correctness + relative scaling.
//
// Build (needs F/D + lp64d ABI + A for amo barriers):
//   -march=rv64imafdc_zicsr_zifencei -mabi=lp64d (see Makefile target `matmul`)
// Run: spike -p4 --isa=rv64imafdc_zicsr_zifencei build/04-matmul-fp

typedef unsigned long  uint64_t;
typedef long           int64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

#define UART_BASE 0x10000000UL
#define NHARTS 4
#define N 64
#define ROWS_PER (N / NHARTS)

static inline void uart_putc(char c) { *(volatile uint8_t *)UART_BASE = (uint8_t)c; }
static void uart_puts(const char *s) { while (*s) uart_putc(*s++); }
static void uart_putdec64(uint64_t v) {
  char buf[24]; int n = 0;
  if (v == 0) { uart_putc('0'); return; }
  while (v > 0 && n < 23) { buf[n++] = '0' + (v % 10); v /= 10; }
  while (n--) uart_putc(buf[n]);
}
// print double with 3 fractional digits, handles sign + NaN/Inf defensively
static void uart_putfp(double v, int frac_digits) {
  if (v != v) { uart_puts("nan"); return; }
  if (v > 1e18 || v < -1e18) { uart_puts("inf"); return; }
  if (v < 0) { uart_putc('-'); v = -v; }
  uint64_t ip = (uint64_t)v;
  uart_putdec64(ip);
  uart_putc('.');
  double f = v - (double)ip;
  for (int i = 0; i < frac_digits; i++) {
    f *= 10.0;
    int d = (int)f;
    uart_putc('0' + d);
    f -= d;
  }
}

volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));

static double A[N][N], B[N][N], C[N][N];   // ~96 KB in .bss
static volatile uint64_t hart_cycles[NHARTS];
static volatile double hart_cksum[NHARTS];
static volatile int b_count = 0, b_sense = 0; // sense-reversing barrier (reusable)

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

static void matmul_rows(int r0, int r1, double *cksum) {
  double s = 0.0;
  for (int i = r0; i < r1; i++)
    for (int k = 0; k < N; k++) {
      double aik = A[i][k];
      for (int j = 0; j < N; j++)
        C[i][j] += aik * B[k][j];
    }
  for (int i = r0; i < r1; i++)
    for (int j = 0; j < N; j++)
      s += C[i][j];
  *cksum = s;
}

__attribute__((naked, noreturn, section(".text.init")))
void _start(void) {
  __asm__ volatile(
    "csrr a0, mhartid\n"
    "li   t0, 0x80020000\n"
    "slli a1, a0, 12\n"
    "add  sp, t0, a1\n"
    "li   t0, 0x6000\n"        // mstatus.FS = 01 (Initial) — enable F/D
    "csrs mstatus, t0\n"
    "j    hart_main\n"
  );
  __builtin_unreachable();
}

void hart_main(void) {
  uint64_t hid = read_mhartid();
  if (hid >= NHARTS) { while (1) { __asm__ volatile("wfi"); } }

  // init (hart0), others wait
  if (hid == 0) {
    for (int i = 0; i < N; i++)
      for (int j = 0; j < N; j++) {
        A[i][j] = (double)i + 0.5 * (double)j;
        B[i][j] = 0.25 * (double)i - (double)j;
        C[i][j] = 0.0;
      }
  }
  barrier(hid);

  // Phase 1: single-threaded reference on hart0
  double ref_ck = 0.0;
  uint64_t ref_cycles = 0;
  if (hid == 0) {
    uint64_t t0 = read_cycle();
    matmul_rows(0, N, &ref_ck);
    uint64_t t1 = read_cycle();
    ref_cycles = t1 - t0;
    for (int i = 0; i < N; i++)   // reset C for the parallel run
      for (int j = 0; j < N; j++) C[i][j] = 0.0;
  }
  barrier(hid);

  // Phase 2: parallel — each hart takes ROWS_PER rows
  int r0 = (int)hid * ROWS_PER, r1 = r0 + ROWS_PER;
  double my_ck = 0.0;
  uint64_t t0 = read_cycle();
  matmul_rows(r0, r1, &my_ck);
  uint64_t t1 = read_cycle();
  hart_cycles[hid] = t1 - t0;
  hart_cksum[hid] = my_ck;
  __asm__ volatile("fence rw,rw" ::: "memory");
  barrier(hid);

  if (hid == 0) {
    double par_ck = 0.0;
    uint64_t worst = 0;
    for (int h = 0; h < NHARTS; h++) {
      par_ck += hart_cksum[h];
      if (hart_cycles[h] > worst) worst = hart_cycles[h];
    }
    double diff = ref_ck - par_ck; if (diff < 0) diff = -diff;
    double rel = diff / (ref_ck < 0 ? -ref_ck : ref_ck);
    uint64_t flops = 2UL * N * N * N;

    uart_puts("DGEMM N="); uart_putdec64(N);
    uart_puts(" double, FLOP="); uart_putdec64(flops); uart_putc('\n');
    uart_puts("single-hart : cycles="); uart_putdec64(ref_cycles);
    uart_puts(" checksum="); uart_putfp(ref_ck, 3); uart_putc('\n');
    for (int h = 0; h < NHARTS; h++) {
      uart_puts("hart"); uart_putc('0' + h);
      uart_puts(" rows "); uart_putdec64((uint64_t)h * ROWS_PER);
      uart_putc('-'); uart_putdec64((uint64_t)(h + 1) * ROWS_PER - 1);
      uart_puts(": cycles="); uart_putdec64(hart_cycles[h]); uart_putc('\n');
    }
    uart_puts("parallel  : worst-hart cycles="); uart_putdec64(worst);
    uart_puts(" checksum="); uart_putfp(par_ck, 3); uart_putc('\n');
    uart_puts("speedup (single/worst) = ");
    uart_putfp((double)ref_cycles / (double)worst, 3); uart_putc('\n');
    uart_puts("FLOP per cycle (parallel) = ");
    uart_putfp((double)flops / (double)worst, 3); uart_putc('\n');
    uart_puts(rel < 1e-9 ? "PASS: checksums match, 4-hart FP matmul OK\n"
                         : "FAIL: checksum mismatch\n");
    tohost = 1;
  }
  while (1) { __asm__ volatile("wfi"); }
}

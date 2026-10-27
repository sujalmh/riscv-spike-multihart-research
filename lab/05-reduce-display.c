// 05-reduce-display.c — BARE-METAL: workers compute partial sums, hart 0
// processes (reduces) them and displays the final result.
//
// Data: A[i] = i+1 for i in 0..399. Each hart h sums its own 100-element
// slice into results[h], sets done[h]. Hart 0 waits for all, then PROCESSES:
// total = sum of partials, plus the largest partial and which hart produced
// it. Hart 0 DISPLAYS partials + processed total + max, checks against the
// expected values, and signals HTIF pass via tohost.
//
// Expected: hart0: 1..100 = 5050, hart1: 101..200 = 15050,
//           hart2: 201..300 = 25050, hart3: 301..400 = 35050,
//           total = 80200, max = hart3.
//
// Build: riscv64-*-gcc -march=rv64imac -mabi=lp64 -nostdlib -static -T link.ld
// Run:   driver --harts=4 build/05-reduce-display  (or spike -p4 ...)

typedef unsigned long  uint64_t;
typedef long           int64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

#define UART_BASE 0x10000000UL
#define NHARTS 4
#define N 400
#define SLICE (N / NHARTS)

static inline void uart_putc(char c) {
  *(volatile uint8_t *)UART_BASE = (uint8_t)c;
}
static void uart_puts(const char *s) { while (*s) uart_putc(*s++); }
static void uart_putdec64(uint64_t v) {
  char buf[24];
  int n = 0;
  if (v == 0) { uart_putc('0'); return; }
  while (v > 0 && n < 23) { buf[n++] = '0' + (v % 10); v /= 10; }
  while (n--) uart_putc(buf[n]);
}

volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));

// Shared DRAM: one result slot per hart (single-writer) + dataset.
volatile uint64_t results[NHARTS] __attribute__((section(".data")));
volatile uint64_t done[NHARTS] __attribute__((section(".data")));
uint64_t dataset[N] __attribute__((section(".data")));

static inline uint64_t read_mhartid(void) {
  uint64_t id;
  __asm__ volatile("csrr %0, mhartid" : "=r"(id));
  return id;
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

  // Hart 0 initialises the dataset; all harts rendezvous before computing.
  if (hid == 0) {
    for (uint64_t i = 0; i < N; i++)
      dataset[i] = i + 1;
    __asm__ volatile("fence rw,rw" ::: "memory");
    done[0] = 1;  // dataset ready (reused as init flag, reset below)
  } else {
    while (!done[0]) { /* wait for dataset */ }
    __asm__ volatile("fence r,rw" ::: "memory");
  }

  // Each hart sums its own slice. Hart 0 clears its init flag first.
  if (hid == 0)
    done[0] = 0;
  uint64_t lo = hid * SLICE, sum = 0;
  for (uint64_t i = lo; i < lo + SLICE; i++)
    sum += dataset[i];
  results[hid] = sum;
  __asm__ volatile("fence rw,rw" ::: "memory");
  done[hid] = 1;
  __asm__ volatile("fence rw,rw" ::: "memory");

  if (hid != 0) {
    while (1) { __asm__ volatile("wfi"); }  // workers park; hart 0 processes
  }

  // ---- hart 0: gather, PROCESS, display ----
  for (int i = 1; i < NHARTS; i++) {
    while (!done[i]) { /* spin on shared flag */ }
  }
  __asm__ volatile("fence r,rw" ::: "memory");

  uint64_t total = 0, max = 0;
  int max_hart = -1;
  for (int h = 0; h < NHARTS; h++) {
    uart_puts("hart");
    uart_putc('0' + (char)h);
    uart_puts(" partial = ");
    uart_putdec64(results[h]);
    uart_putc('\n');
    total += results[h];
    if (results[h] > max) { max = results[h]; max_hart = h; }
  }

  uart_puts("hart0 processed total = ");
  uart_putdec64(total);
  uart_puts(" (expect 80200)\n");
  uart_puts("hart0 processed max = hart");
  uart_putc('0' + (char)max_hart);
  uart_puts(" with ");
  uart_putdec64(max);
  uart_puts(" (expect hart3 with 35050)\n");

  int ok = (total == 80200) && (max == 35050) && (max_hart == 3) &&
           (results[0] == 5050) && (results[1] == 15050) &&
           (results[2] == 25050) && (results[3] == 35050);
  uart_puts(ok ? "PASS: hart0 processed and displayed all results\n"
               : "FAIL: reduction mismatch\n");

  tohost = 1;
  while (1) { __asm__ volatile("wfi"); }
}

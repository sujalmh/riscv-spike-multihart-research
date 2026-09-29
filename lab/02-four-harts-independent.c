// 02-four-harts-independent.c — BARE-METAL, 4 independent harts, no pk needed.
// Each hart runs its OWN workload selected by mhartid, writes its result to
// its OWN slot in shared DRAM, then sets its OWN done flag. Hart 0 waits for
// all, prints via UART MMIO (0x10000000), then signals HTIF pass via tohost.
//
// Build: riscv64-*-gcc -march=rv64imac -mabi=lp64 -nostdlib -static -T link.ld
// Run:   spike -p4 build/02-four-harts-independent
//
// Independence properties demonstrated:
//  - private PC/regs per hart (each takes a different branch of mhartid)
//  - private stack per hart (0x80020000 + hartid*0x1000, growing down)
//  - shared DRAM only for results[]/done[] (explicit, no locks needed: 1 writer per slot)
//  - no pk, no syscalls, no threading library — harts never share a kernel stack.

// 02-four-harts-independent.c — BARE-METAL, 4 independent harts, no pk needed.
// Freestanding: NO libc headers (brew riscv64-elf-gcc ships without newlib, so even
// <stdint.h> is unavailable). Fixed-width types are defined manually (LP64: long=64b).

typedef unsigned long  uint64_t;
typedef long           int64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

// ---- Spike platform addresses (riscv/platform.h in riscv-isa-sim) ----
#define UART_BASE 0x10000000UL

static inline void uart_putc(char c) {
  volatile uint8_t *tx = (volatile uint8_t *)UART_BASE;
  *tx = (uint8_t)c;
}

static void uart_puts(const char *s) {
  while (*s) uart_putc(*s++);
}

static void uart_puthex64(uint64_t v) {
  uart_puts("0x");
  for (int i = 15; i >= 0; i--) {
    unsigned d = (v >> (i * 4)) & 0xF;
    uart_putc(d < 10 ? '0' + d : 'a' + d - 10);
  }
}

static void uart_putdec64(uint64_t v) {
  char buf[24];
  int n = 0;
  if (v == 0) { uart_putc('0'); return; }
  while (v > 0 && n < 23) { buf[n++] = '0' + (v % 10); v /= 10; }
  while (n--) uart_putc(buf[n]);
}

// ---- HTIF exit protocol: spike watches the `tohost` symbol ----
// Writing 1 (low bit set, device=0,cmd=1) = pass. See fesvr/htif.cc.
volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));

// ---- Shared DRAM mailbox: one slot per hart, single-writer ----
#define NHARTS 4
volatile uint64_t results[NHARTS] __attribute__((section(".data")));
volatile uint64_t done[NHARTS] __attribute__((section(".data")));

// ---- Independent workloads: different function per hart ----
static uint64_t work_hart0(void) { // sum 1..100 = 5050
  uint64_t s = 0;
  for (uint64_t i = 1; i <= 100; i++) s += i;
  return s;
}
static uint64_t work_hart1(void) { // 10! = 3628800
  uint64_t f = 1;
  for (uint64_t i = 2; i <= 10; i++) f *= i;
  return f;
}
static uint64_t work_hart2(void) { // fib(20) = 6765
  uint64_t a = 0, b = 1;
  for (int i = 0; i < 20; i++) { uint64_t t = a + b; a = b; b = t; }
  return a;
}
static uint64_t work_hart3(void) { // count primes <= 50 = 15
  uint64_t c = 0;
  for (uint64_t n = 2; n <= 50; n++) {
    int prime = 1;
    for (uint64_t d = 2; d * d <= n; d++) if (n % d == 0) { prime = 0; break; }
    if (prime) c++;
  }
  return c;
}

static inline uint64_t read_mhartid(void) {
  uint64_t id;
  __asm__ volatile("csrr %0, mhartid" : "=r"(id));
  return id;
}

// _start: raw entry, per-hart private stack, then branch on mhartid.
// Stacks: hart i gets 0x80020000 + i*0x1000 (grows down, 4KB each).
// Linker puts _start at DRAM base 0x80000000 (see link.ld).
__attribute__((naked, noreturn, section(".text.init")))
void _start(void) {
  __asm__ volatile(
    "csrr a0, mhartid\n"          // a0 = hart id
    "li   t0, 0x80020000\n"       // stack base
    "slli a1, a0, 12\n"           // hartid * 4096
    "add  sp, t0, a1\n"           // sp = base + hartid*4K (top of private stack)
    "j    hart_main\n"
  );
  __builtin_unreachable();
}

void hart_main(void) {
  uint64_t hid = read_mhartid();
  if (hid >= NHARTS) { // park unexpected harts
    while (1) { __asm__ volatile("wfi"); }
  }

  uint64_t r = 0;
  switch (hid) {
    case 0: r = work_hart0(); break;
    case 1: r = work_hart1(); break;
    case 2: r = work_hart2(); break;
    case 3: r = work_hart3(); break;
  }
  results[hid] = r;
  __asm__ volatile("fence rw,rw" ::: "memory");
  done[hid] = 1;
  __asm__ volatile("fence rw,rw" ::: "memory");

  if (hid == 0) {
    // Hart 0 is the collector/reporter; others park after publishing.
    for (int i = 1; i < NHARTS; i++) {
      while (!done[i]) { /* spin on shared flag */ }
    }
    __asm__ volatile("fence r,rw" ::: "memory");

    uart_puts("hart0: sum 1..100 = ");
    uart_putdec64(results[0]);
    uart_puts(" (expect 5050)\n");

    uart_puts("hart1: 10! = ");
    uart_putdec64(results[1]);
    uart_puts(" (expect 3628800)\n");

    uart_puts("hart2: fib(20) = ");
    uart_putdec64(results[2]);
    uart_puts(" (expect 6765)\n");

    uart_puts("hart3: primes<=50 = ");
    uart_putdec64(results[3]);
    uart_puts(" (expect 15)\n");

    int ok = (results[0] == 5050) && (results[1] == 3628800) &&
             (results[2] == 6765) && (results[3] == 15);
    uart_puts(ok ? "PASS: all 4 independent harts completed\n"
                 : "FAIL: mismatch in hart results\n");
    uart_puthex64(results[0]); uart_putc(' ');
    uart_puthex64(results[1]); uart_putc(' ');
    uart_puthex64(results[2]); uart_putc(' ');
    uart_puthex64(results[3]); uart_putc('\n');

    tohost = 1; // HTIF pass -> spike exits
    while (1) { __asm__ volatile("wfi"); }
  } else {
    while (1) { __asm__ volatile("wfi"); } // park worker harts
  }
}

// 05-four-harts-user-mode.c — BARE-METAL, 4 harts, M-mode setup + U-mode work.
//
// Each hart boots in M-mode, installs a trap handler, opens a 2 GiB DRAM
// window to U-mode via PMP, then drops to U-mode with mret. All computation
// happens in U-mode; M-mode only provides ecall services: print, park, exit.
//
// Privilege is proven, not assumed:
//  - every ecall arrives as mcause=8 (environment call from U-mode),
//    never 11 (from M-mode);
//  - hart 0 deliberately executes the M-mode-only `csrr mhartid` while in
//    U-mode and observes the illegal-instruction trap (mcause=2) arriving
//    with previous-privilege = U-mode, then resumes after it.
//
// Build: (see Makefile target `usermode`)
//   riscv64-*-gcc -march=rv64imac_zicsr_zifencei -mabi=lp64 -nostdlib ...
// Run:   spike -p4 build/05-four-harts-user-mode

typedef unsigned long  uint64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

// ---- Stacks: separate M-mode and U-mode stacks per hart (4 KiB each) ----
#define MSTACK_BASE 0x80020000UL
#define USTACK_BASE 0x80024000UL
#define STACK_STRIDE 0x1000UL

// ---- PMP: one NAPOT entry covering 0x80000000-0xFFFFFFFF (2 GiB) --------
// pmpaddr0 = (base>>2) | ((size>>3)-1); pmpcfg0 = R|W|X|NAPOT.
#define PMP_NAPOT_2GIB 0x2FFFFFFFUL
#define PMPCFG_RWX_NAPOT 0x1FUL

// ---- Syscall numbers (a7) and trap causes -------------------------------
#define SVC_PRINT 1UL
#define SVC_EXIT  2UL
#define SVC_PARK  3UL
#define MCAUSE_U_ECALL 8UL
#define MCAUSE_ILLEGAL 2UL

#define NHARTS 4
#define UART_BASE 0x10000000UL

// ================= M-mode services (UART, exit, mailbox) =================

static inline void uart_putc(char c) {
  volatile uint8_t *tx = (volatile uint8_t *)UART_BASE;
  *tx = (uint8_t)c;
}

static void uart_puts(const char *s) {
  while (*s) uart_putc(*s++);
}

static void uart_putdec64(uint64_t v) {
  char buf[24];
  int n = 0;
  if (v == 0) { uart_putc('0'); return; }
  while (v > 0 && n < 23) { buf[n++] = (char)('0' + (v % 10)); v /= 10; }
  while (n--) uart_putc(buf[n]);
}

// ---- HTIF exit protocol: spike watches the `tohost` symbol ----
volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));

// ---- Shared DRAM mailbox: one slot per hart, single-writer ----
volatile uint64_t results[NHARTS] __attribute__((section(".data")));
volatile uint64_t done[NHARTS] __attribute__((section(".data")));

// ---- Trap evidence, written by M-mode handler, read by U-mode hart 0 ----
volatile uint64_t last_ecall_cause __attribute__((section(".data")));
volatile uint64_t last_trap_cause __attribute__((section(".data")));
volatile uint64_t last_trap_priv __attribute__((section(".data")));

// ---- Trap frame layout; must match the save/restore order in trap_entry --
typedef struct {
  uint64_t ra, t0, t1, t2;
  uint64_t a0, a1, a2, a3, a4, a5, a6, a7;
  uint64_t mepc, mcause, mstatus;
} trap_frame_t;

void m_trap_handler(trap_frame_t *f) {
  uint64_t prev_priv = (f->mstatus >> 11) & 3UL;

  if (f->mcause == MCAUSE_U_ECALL && prev_priv == 0) {
    last_ecall_cause = MCAUSE_U_ECALL;
    uint64_t svc = f->a7;
    if (svc == SVC_PRINT) {
      uart_puts((const char *)f->a0);
    } else if (svc == SVC_EXIT) {
      tohost = 1; // HTIF pass -> spike exits
      while (1) { __asm__ volatile("wfi"); }
    } else if (svc == SVC_PARK) {
      while (1) { __asm__ volatile("wfi"); }
    } else {
      uart_puts("M: bad syscall number\n");
      tohost = 3; // HTIF fail (exit code 1)
      while (1) { __asm__ volatile("wfi"); }
    }
    f->mepc += 4; // ecall is always 4 bytes
    return;
  }

  if (f->mcause == MCAUSE_ILLEGAL && prev_priv == 0) {
    // Expected: U-mode probed an M-mode-only CSR. Deny it and resume.
    last_trap_cause = MCAUSE_ILLEGAL;
    last_trap_priv = 0;
    f->a0 = 0; // sentinel delivered to the faulting `csrr a0, mhartid`
    f->mepc += 4;
    return;
  }

  uart_puts("M: unexpected trap, mcause=");
  uart_putdec64(f->mcause);
  uart_puts(" mepc=");
  uart_putdec64(f->mepc);
  uart_puts("\n");
  tohost = 3;
  while (1) { __asm__ volatile("wfi"); }
}

// M-mode trap entry: swap to the M-stack via mscratch, save a frame,
// run the C handler, restore, return to U-mode.
__attribute__((naked, aligned(4))) void trap_entry(void) {
  __asm__ volatile(
    "csrrw sp, mscratch, sp\n"
    "addi sp, sp, -120\n"
    "sd ra, 0(sp)\n"
    "sd t0, 8(sp)\n"
    "sd t1, 16(sp)\n"
    "sd t2, 24(sp)\n"
    "sd a0, 32(sp)\n"
    "sd a1, 40(sp)\n"
    "sd a2, 48(sp)\n"
    "sd a3, 56(sp)\n"
    "sd a4, 64(sp)\n"
    "sd a5, 72(sp)\n"
    "sd a6, 80(sp)\n"
    "sd a7, 88(sp)\n"
    "csrr t0, mepc\n"
    "sd t0, 96(sp)\n"
    "csrr t0, mcause\n"
    "sd t0, 104(sp)\n"
    "csrr t0, mstatus\n"
    "sd t0, 112(sp)\n"
    "mv a0, sp\n"
    "call m_trap_handler\n"
    "ld t0, 96(sp)\n"
    "csrw mepc, t0\n"
    "ld ra, 0(sp)\n"
    "ld t0, 8(sp)\n"
    "ld t1, 16(sp)\n"
    "ld t2, 24(sp)\n"
    "ld a0, 32(sp)\n"
    "ld a1, 40(sp)\n"
    "ld a2, 48(sp)\n"
    "ld a3, 56(sp)\n"
    "ld a4, 64(sp)\n"
    "ld a5, 72(sp)\n"
    "ld a6, 80(sp)\n"
    "ld a7, 88(sp)\n"
    "addi sp, sp, 120\n"
    "csrrw sp, mscratch, sp\n"
    "mret\n"
  );
  __builtin_unreachable();
}

static inline uint64_t read_mhartid(void) {
  uint64_t id;
  __asm__ volatile("csrr %0, mhartid" : "=r"(id));
  return id;
}

void u_entry(void); // U-mode entry, defined below

// M-mode boot: install handler, open DRAM to U-mode, drop privilege.
__attribute__((noreturn)) void m_boot(void) {
  uint64_t hid = read_mhartid();
  if (hid >= NHARTS) {
    while (1) { __asm__ volatile("wfi"); }
  }
  uint64_t mstack_top = MSTACK_BASE + hid * STACK_STRIDE;
  uint64_t ustack_top = USTACK_BASE + hid * STACK_STRIDE;

  __asm__ volatile("csrw mtvec, %0" :: "r"(trap_entry)); // direct mode
  __asm__ volatile("csrw pmpaddr0, %0" :: "r"(PMP_NAPOT_2GIB));
  __asm__ volatile("csrw pmpcfg0, %0" :: "r"(PMPCFG_RWX_NAPOT));

  uint64_t ms;
  __asm__ volatile("csrr %0, mstatus" : "=r"(ms));
  ms &= ~0x1800UL; // MPP = U-mode

  __asm__ volatile(
    "csrw mepc, %0\n"
    "csrw mstatus, %1\n"
    "csrw mscratch, %2\n" // trap stack for the swap in trap_entry
    "mv a0, %3\n"         // hart id survived into U-mode
    "mv sp, %4\n"         // U-mode stack
    "mret\n"
    :: "r"(u_entry), "r"(ms), "r"(mstack_top), "r"(hid), "r"(ustack_top)
    : "memory");
  __builtin_unreachable();
}

// Raw M-mode entry: per-hart M-stack, then M-mode boot.
__attribute__((naked, noreturn, section(".text.init")))
void _start(void) {
  __asm__ volatile(
    "csrr a0, mhartid\n"
    "li   t0, 0x80020000\n"
    "slli a1, a0, 12\n"
    "add  sp, t0, a1\n"
    "j    m_boot\n"
  );
  __builtin_unreachable();
}

// ================= U-mode program (runs after mret) ======================

static inline uint64_t u_ecall(uint64_t svc, uint64_t arg) {
  register uint64_t a0 __asm__("a0") = arg;
  register uint64_t a7 __asm__("a7") = svc;
  __asm__ volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

static inline void u_print(const char *s) { u_ecall(SVC_PRINT, (uint64_t)s); }

static void u_print_dec(uint64_t v) {
  char buf[24];
  int n = 0;
  if (v == 0) { u_print("0"); return; }
  while (v > 0 && n < 23) { buf[n++] = (char)('0' + (v % 10)); v /= 10; }
  buf[n] = '\0';
  for (int i = 0, j = n - 1; i < j; i++, j--) {
    char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
  }
  u_print(buf);
}

static uint64_t work_sum(void) { // 1..100 = 5050
  uint64_t s = 0;
  for (uint64_t i = 1; i <= 100; i++) s += i;
  return s;
}
static uint64_t work_fact(void) { // 10! = 3628800
  uint64_t f = 1;
  for (uint64_t i = 2; i <= 10; i++) f *= i;
  return f;
}
static uint64_t work_fib(void) { // fib(20) = 6765
  uint64_t a = 0, b = 1;
  for (int i = 0; i < 20; i++) { uint64_t t = a + b; a = b; b = t; }
  return a;
}
static uint64_t work_prime(void) { // primes <= 50 = 15
  uint64_t c = 0;
  for (uint64_t n = 2; n <= 50; n++) {
    int prime = 1;
    for (uint64_t d = 2; d * d <= n; d++) if (n % d == 0) { prime = 0; break; }
    if (prime) c++;
  }
  return c;
}

void u_main(uint64_t hid) {
  uint64_t r = 0;
  switch (hid) {
    case 0: r = work_sum(); break;
    case 1: r = work_fact(); break;
    case 2: r = work_fib(); break;
    case 3: r = work_prime(); break;
    default: u_ecall(SVC_PARK, 0); while (1) { }
  }
  results[hid] = r;
  __asm__ volatile("fence rw,rw" ::: "memory");
  done[hid] = 1;
  __asm__ volatile("fence rw,rw" ::: "memory");

  if (hid != 0) {
    u_ecall(SVC_PARK, 0); // M-mode parks us; never returns
    while (1) { }
  }

  // Hart 0 (still in U-mode): prove the privilege level. Reading the
  // M-mode-only identity CSR must trap; the handler records the evidence
  // and resumes us with a0 = 0.
  uint64_t probe = 0xFFFFFFFFFFFFFFFFUL;
  __asm__ volatile("csrr a0, mhartid\n\tmv %0, a0"
                   : "=r"(probe) :: "a0", "memory");
  int priv_ok = (probe == 0) && (last_trap_cause == MCAUSE_ILLEGAL) &&
                (last_trap_priv == 0);

  for (int i = 1; i < NHARTS; i++) {
    while (!done[i]) { /* spin on shared flag */ }
  }
  __asm__ volatile("fence r,rw" ::: "memory");

  u_print("u-mode hart0: sum 1..100 = ");
  u_print_dec(results[0]);
  u_print(" (expect 5050)\n");

  u_print("u-mode hart1: 10! = ");
  u_print_dec(results[1]);
  u_print(" (expect 3628800)\n");

  u_print("u-mode hart2: fib(20) = ");
  u_print_dec(results[2]);
  u_print(" (expect 6765)\n");

  u_print("u-mode hart3: primes<=50 = ");
  u_print_dec(results[3]);
  u_print(" (expect 15)\n");

  u_print("privilege probe: M-CSR read from U-mode trapped, mcause=");
  u_print_dec(last_trap_cause);
  u_print(" prev-priv=U: ");
  u_print(priv_ok ? "OK\n" : "FAIL\n");

  u_print("syscall path: ecall arrived as mcause=");
  u_print_dec(last_ecall_cause);
  u_print(" (8 = from U-mode)\n");

  int ok = priv_ok && (results[0] == 5050) && (results[1] == 3628800) &&
           (results[2] == 6765) && (results[3] == 15) &&
           (last_ecall_cause == MCAUSE_U_ECALL);
  u_print(ok ? "PASS: 4 harts computed in U-mode, M-mode served syscalls\n"
             : "FAIL: user-mode demo mismatch\n");
  u_ecall(SVC_EXIT, 0);
  while (1) { }
}

// U-mode entry: a0 already holds the hart id from M-mode boot.
__attribute__((naked, noreturn)) void u_entry(void) {
  __asm__ volatile("j u_main\n");
  __builtin_unreachable();
}

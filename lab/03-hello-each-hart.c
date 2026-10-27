// 03-hello-each-hart.c — BARE-METAL: every hart prints its own hello line.
// Harts take turns in hartid order via a shared `turn` flag (hart N spins until
// turn==N), so UART lines come out ordered without needing locks. Hart 3 finishes
// with the HTIF tohost=1 pass signal.
//
// Build: (see Makefile target `hello`)
//   riscv64-elf-gcc -march=rv64imac_zicsr_zifencei -mabi=lp64 -O2 -nostdlib
//     -static -ffreestanding -mcmodel=medany -T link.ld
//     -o build/03-hello-each-hart 03-hello-each-hart.c
// Run: spike -p4 build/03-hello-each-hart   (try -p2/-p1 to see it wait)

typedef unsigned long  uint64_t;
typedef unsigned int   uint32_t;
typedef unsigned char  uint8_t;

#define UART_BASE 0x10000000UL
#define NHARTS 4

static inline void uart_putc(char c) {
  *(volatile uint8_t *)UART_BASE = (uint8_t)c;
}
static void uart_puts(const char *s) { while (*s) uart_putc(*s++); }

volatile uint64_t tohost __attribute__((section(".tohost")));
volatile uint64_t fromhost __attribute__((section(".fromhost")));
volatile uint64_t turn __attribute__((section(".data"))); // whose turn to print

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

  while (turn != hid) { /* wait for my turn */ }
  __asm__ volatile("fence r,rw" ::: "memory");

  uart_puts("hello from hart ");
  uart_putc('0' + (char)hid);
  uart_puts(" of 4 (independent hart running C)\n");

  __asm__ volatile("fence rw,rw" ::: "memory");
  turn = hid + 1;

  if (hid == NHARTS - 1) {
    uart_puts("all harts said hello: PASS\n");
    tohost = 1;
  }
  while (1) { __asm__ volatile("wfi"); }
}

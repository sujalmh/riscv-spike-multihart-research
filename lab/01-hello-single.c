// 01-hello-single.c — single-hart sanity test under Proxy Kernel (pk).
// Run: spike pk build/01-hello-single   (1 hart)
//      spike -p4 pk build/01-hello-single (4 harts, see log for what pk does)
#include <stdio.h>

int main(void) {
  printf("hello from RISC-V (single-hart test)\n");
  return 0;
}

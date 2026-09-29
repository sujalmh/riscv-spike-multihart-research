// MinimalBus MMIO: UART TX byte port only. Single-byte writes to kUartBase
// go to stdout (matches ns16550 TX behavior relied on by the lab programs).
// Anything else fails so the mmu raises a precise access fault instead of
// silently succeeding.
#include "minimal_bus.h"

#include <cstdio>

#include "processor.h"
#include "mmu.h"

bool MinimalBus::io_read(uint64_t /*paddr*/, size_t /*len*/, uint8_t* /*out*/) {
  return false;
}

bool MinimalBus::io_write(uint64_t paddr, size_t len, const uint8_t* in) {
  if (paddr == kUartBase && len == 1) {
    putchar_unlocked(in[0]);
    return true;
  }
  return false;
}

void MinimalBus::tlb_shootdown(uint64_t ppn) {
  for (const auto& [_, hart] : harts_)
    hart->get_mmu()->flush_tlb_ppn(ppn);
}

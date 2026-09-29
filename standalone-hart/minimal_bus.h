// MinimalBus: Step-2+ minimal machine. Implements PhysBusIf (flat DRAM +
// UART MMIO byte port) and the IrqIf/DebugIf roles with no controller
// attached (raise/clear/tick accepted and ignored; halted() is false).
// Shared by N harts; tlb_shootdown fans out to every registered Hart.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "hart_if.h"

class processor_t;

class MinimalBus : public PhysBusIf, public IrqIf, public DebugIf {
 public:
  static constexpr uint64_t kUartBase = 0x10000000ULL;

  MinimalBus(uint64_t dram_base, size_t dram_size)
      : dram_base_(dram_base), dram_(dram_size, 0) {}

  char* fast_ptr(uint64_t paddr) override {
    if (paddr < dram_base_ || paddr - dram_base_ >= dram_.size())
      return nullptr;
    return dram_.data() + (paddr - dram_base_);
  }
  bool io_read(uint64_t paddr, size_t len, uint8_t* out) override;
  bool io_write(uint64_t paddr, size_t len, const uint8_t* in) override;
  void tlb_shootdown(uint64_t ppn) override;

  void raise(unsigned cause) override { (void)cause; }
  void clear(unsigned cause) override { (void)cause; }
  void tick(uint64_t mtime) override { (void)mtime; }

  bool halted(unsigned hart) const override {
    (void)hart;
    return false;
  }

  // Raw DRAM access for the ELF loader and tohost polling.
  char* dram() { return dram_.data(); }
  uint64_t dram_base() const { return dram_base_; }
  size_t dram_size() const { return dram_.size(); }
  void register_hart(unsigned id, processor_t* p) { harts_[id] = p; }

 private:
  uint64_t dram_base_;
  std::vector<char> dram_;
  std::map<unsigned, processor_t*> harts_;
};

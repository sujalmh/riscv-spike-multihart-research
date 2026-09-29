// SimIfAdapter: Step-1 seam kept for the legacy-machine direction.
// Exposes a simif_t-backed machine through PhysBusIf (forwards only).
// Smoke-tested by `driver --selftest` against a stub simif_t.
#pragma once

#include <cstddef>
#include <cstdint>

#include "hart_if.h"  // resolves to third_party riscv/hart_if.h via -I

class simif_t;

class SimIfAdapter : public PhysBusIf {
 public:
  explicit SimIfAdapter(simif_t* sim) : sim_(sim) {}
  char* fast_ptr(uint64_t paddr) override;
  bool io_read(uint64_t paddr, size_t len, uint8_t* bytes) override;
  bool io_write(uint64_t paddr, size_t len, const uint8_t* bytes) override;
  bool reservable(uint64_t paddr) override;

 private:
  simif_t* sim_;
};

// SimIfAdapter forwarding shims. reg_t is 64-bit (decode.h); the casts are
// exact on RV64 Spike builds.
#include "sim_if_adapter.h"

#include "simif.h"

char* SimIfAdapter::fast_ptr(uint64_t paddr) {
  return sim_->addr_to_mem(reg_t(paddr));
}

bool SimIfAdapter::io_read(uint64_t paddr, size_t len, uint8_t* bytes) {
  return sim_->mmio_load(reg_t(paddr), len, bytes);
}

bool SimIfAdapter::io_write(uint64_t paddr, size_t len, const uint8_t* bytes) {
  return sim_->mmio_store(reg_t(paddr), len, bytes);
}

bool SimIfAdapter::reservable(uint64_t paddr) {
  return sim_->reservable(reg_t(paddr));
}

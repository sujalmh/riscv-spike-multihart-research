// driver: standalone Hart driver (Steps 2-7). Constructs N processor_t with
// no sim_t anywhere: HartConfig + MinimalBus (PhysBusIf/IrqIf/DebugIf).
// Loads a bare-metal ELF at resetVec, steps the harts round-robin
// (INTERLEAVE-style), exits on the HTIF tohost mailbox.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "elf_loader.h"
#include "hart_if.h"
#include "minimal_bus.h"
#include "processor.h"
#include "sim_if_adapter.h"
#include "simif.h"

namespace {

constexpr uint64_t kDramBase = 0x80000000ULL;
constexpr size_t kDramSize = 256 << 20;
constexpr size_t kQuantum = 5000;  // insns per hart per turn, cf. INTERLEAVE

// Minimal simif_t solely to exercise SimIfAdapter forwarding.
class FakeSim : public simif_t {
 public:
  FakeSim() : dram_(1 << 20, 0) { debug_mmu = nullptr; }
  char* addr_to_mem(reg_t paddr) override {
    if (paddr < kDramBase || paddr - kDramBase >= dram_.size())
      return nullptr;
    return dram_.data() + (paddr - kDramBase);
  }
  bool mmio_load(reg_t, size_t, uint8_t*) override { return false; }
  bool mmio_store(reg_t paddr, size_t len, const uint8_t* b) override {
    return paddr == MinimalBus::kUartBase && len == 1 && (putchar_unlocked(b[0]), true);
  }
  void proc_reset(unsigned) override {}
  const cfg_t& get_cfg() const override { return cfg_; }
  const std::map<size_t, processor_t*>& get_harts() const override { return harts_; }
  const char* get_symbol(uint64_t) override { return nullptr; }
  char* dram() { return dram_.data(); }

 private:
  cfg_t cfg_;
  std::vector<char> dram_;
  std::map<size_t, processor_t*> harts_;
};

int selftest() {
  bool ok = true;

  // SimIfAdapter forwarding against a simif_t.
  FakeSim fsim;
  SimIfAdapter bus(&fsim);
  ok &= (bus.fast_ptr(kDramBase) == fsim.dram());
  ok &= (bus.fast_ptr(MinimalBus::kUartBase) == nullptr);
  ok &= bus.reservable(kDramBase) && !bus.reservable(MinimalBus::kUartBase);
  uint8_t z = 'Z';
  ok &= bus.io_write(MinimalBus::kUartBase, 1, &z);  // prints one 'Z'
  uint8_t b = 0;
  ok &= !bus.io_read(MinimalBus::kUartBase, 1, &b);
  bus.tlb_shootdown(0);

  // New Hart API on a live Hart (constructed with no sim_t).
  MinimalBus mbus(kDramBase, 1 << 20);
  HartConfig hc;
  hc.resetVec = kDramBase;
  processor_t hart(hc, &mbus, &mbus, &mbus, nullptr);
  mbus.register_hart(0, &hart);
  hart.reset();
  ok &= (hart.get_state()->pc == kDramBase);
  ok &= ((hart.get_csr(CSR_MIP) & MIP_MSIP) == 0);
  hart.raise_irq(IRQ_M_SOFT);
  ok &= ((hart.get_csr(CSR_MIP) & MIP_MSIP) != 0);
  hart.clear_irq(IRQ_M_SOFT);
  ok &= ((hart.get_csr(CSR_MIP) & MIP_MSIP) == 0);
  hart.msip(true);
  ok &= hart.msip_level();
  hart.msip(false);
  ok &= !hart.msip_level();
  hart.tick_time(12345);  // must not crash (no controller attached)
  hart.put_csr(CSR_SATP, 0);
  ok &= (hart.get_csr(CSR_SATP) == 0);

  std::cout << (ok ? "SELFTEST PASS\n" : "SELFTEST FAIL\n");
  return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  size_t nharts = 4;
  const char* isa = nullptr;
  uint64_t max_steps = 500ULL << 20;
  const char* elf = nullptr;

  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--selftest")
      return selftest();
    if (a.rfind("--harts=", 0) == 0)
      nharts = std::stoul(a.substr(8));
    else if (a.rfind("--isa=", 0) == 0)
      isa = argv[i] + 6;
    else if (a.rfind("--steps=", 0) == 0)
      max_steps = std::stoull(a.substr(8));
    else if (a[0] != '-')
      elf = argv[i];
    else {
      std::cerr << "usage: driver [--harts=N] [--isa=STR] [--steps=N] <elf>\n";
      return 2;
    }
  }
  if (!elf) {
    std::cerr << "usage: driver [--harts=N] [--isa=STR] [--steps=N] <elf>\n";
    return 2;
  }

  MinimalBus bus(kDramBase, kDramSize);
  ElfImage img;
  try {
    img = load_elf(elf, bus.dram(), bus.dram_base(), bus.dram_size());
  } catch (const std::exception& e) {
    std::cerr << "driver: " << e.what() << "\n";
    return 2;
  }

  HartConfig base;
  if (isa)
    base.isa = isa;
  base.priv = "M";
  base.resetVec = img.entry;  // boot ROM skipped; reset() lands on payload

  std::vector<std::unique_ptr<processor_t>> harts;
  for (size_t id = 0; id < nharts; id++) {
    HartConfig c = base;
    c.hartId = (unsigned)id;
    harts.emplace_back(new processor_t(c, &bus, &bus, &bus, nullptr));
    bus.register_hart((unsigned)id, harts.back().get());
  }
  for (auto& h : harts)
    h->reset();

  volatile uint64_t* tohost =
      reinterpret_cast<volatile uint64_t*>(bus.dram() + (img.tohost_addr - kDramBase));
  uint64_t steps = 0;
  while (steps < max_steps) {
    for (auto& h : harts) {
      h->step(kQuantum);
      steps += kQuantum;
      if (*tohost & 1)
        goto done;
      if (steps >= max_steps)
        break;
    }
  }
done:
  std::fflush(stdout);
  if (!(*tohost & 1)) {
    std::cerr << "driver: timeout after " << steps << " steps, tohost=0\n";
    return 2;
  }
  return (int)(*tohost >> 1);  // riscv-tests convention: 0 = pass
}

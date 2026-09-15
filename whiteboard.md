# Whiteboard — Spike Hart reverse-engineering (memory)

Repo: /tmp/opencode/riscv-isa-sim (depth-1 clone, Sep 2026)
Target file from prompt: riscv/processor.h (438 lines)

## Working verdict (to prove in report)
- `processor_t` is NOT the Hart boundary. It is the *center* of a Hart complex.
- True Hart = processor_t + state_t + mmu_t(per-hart) + vectorUnit_t + triggers::module_t + csr file (~100 shared_ptr) + disassembler_t + imsic_t(optional) + extension_t* plugins + entropy_source.
- Machine = sim_t + bus_t + mem_t(DRAM) + clint/plic/aplic/imsic-mmio/uart/bootrom/debug_module/debug_mmu/htif + cfg/dts/dtb.
- Narrow waist between them = `simif_t` (simif.h:14-38): addr_to_mem / mmio_fetch-load-store / proc_reset / get_cfg / get_harts / get_symbol / debug_mmu. Everything per-step goes through it.
- Friends break encapsulation: mmu_t, clint_t, plic_t, extension_t poke processor privates directly.
- Lifecycle owner: spike.cc main -> sim_t owns procs[] -> processor owns mmu+disassembler, borrows sim/cfg.

## Key evidence anchors
- processor.h:233-436 class def, :373-396 privates (isa,cfg,sim,mmu,custom_ext,disassembler,state,id,xlen...)
- processor.cc:33-86 ctor (new mmu, new disassembler, VU.p/TM.proc, imsic, reset, register_base_instructions)
- processor.cc:88-103 dtor only deletes mmu+disassembler (extension leak by design)
- processor.cc:155-178 reset + sim->proc_reset(176-177)
- execute.cc:199-203 slow_path, :206-360 step (halt_req, take_pending_interrupt, fast icache vs slow load_insn, trap/trigger catches, minstret/mcycle bump)
- mmu.h:395-414 per-hart sim*,proc*,icache[4096],tlb[256]x3,pte_cache; mmu.cc fetch/load/store slow paths -> sim->addr_to_mem / mmio_*
- sim.h:30-179 sim_t owns procs/harts/bus/devices/debug_module/debug_mmu; sim.cc:107-256 hart creation (no-dtb vs dtb+fdt), :364-383 round-robin step INTERLEAVE=5000, :488-503 addr_to_mem page cache, :429-441 mmio, :512-541 reset/idle/run
- simif.h:14-38 minimal interface = standalone boundary candidate
- csrs.h/csrs.cc/csr_init.cc: ~40 csr subclasses with proc/state back-pointers; triggers.h, vector_unit.h, imsic.h, disasm.h, extension.h/rocc.h, devices.h/clint.cc/plic.cc, debug_module.h/cc, platform.h addresses, cfg.h params
- decode: decode.h insn_t, encoding.h MATCH/MASK, riscv.mk.in generation, insn_template.cc PROLOGUE/EPILOGUE, processor.cc:678-722 decode_insn/build_opcode_map, insns/*.h bodies via decode_macros.h RS1/WRITE_RD/require_*

## Standalone recipe (for final section)
1. Keep: processor+state+mmu+csrs+decode/execute/insns+triggers+vector+isa_parser+softfloat+disasm.
2. Abstract: replace simif_t with BusIf (fetch/load/store/reservable + get_time + ipi/clint callbacks + trigger shootdown).
3. Fix: owned extension lifetime (unique_ptr), remove sout_/log_file FILE* coupling, remove sim->get_symbol/get_harts iteration (inject callbacks), remove cfg borrow (value struct HartConfig), remove HTIF/debug_module backdoor (external halt_request + dmi interface), make pmp/pma/platform constants injectable, make CLINT/PLIC/AIA push-interrupts instead of backdoor mip writes (or keep backdoor but document).
4. Proposed class: StandaloneHart { HartConfig, MemIf, IrqIf, DebugIf, step(n), reset, put/get_csr, get_state, register_extension, enable_log } — detail in report.

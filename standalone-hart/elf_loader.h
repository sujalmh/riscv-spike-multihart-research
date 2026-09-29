// Minimal ELF64 loader for the freestanding lab images. Loads PT_LOAD
// segments by p_vaddr into [mem_base, mem_base + size), zero-fills bss,
// returns the entry point and the "tohost" symbol address (0 if absent).
// Throws std::runtime_error on malformed input or out-of-range segments.
#pragma once

#include <cstdint>

struct ElfImage {
  uint64_t entry = 0;
  uint64_t tohost_addr = 0;
};

ElfImage load_elf(const char* path, char* mem_base, uint64_t mem_base_addr,
                  uint64_t mem_size);

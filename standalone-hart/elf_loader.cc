#include "elf_loader.h"

// NOTE: <elf.h> here must be the system header; Spike's fesvr/elf.h shadows
// the name on our -I path, so include it by absolute path.
#include "/usr/include/elf.h"

#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

template <typename T>
void read_at(std::ifstream& f, uint64_t off, T& out, const char* what) {
  f.seekg(off);
  f.read(reinterpret_cast<char*>(&out), sizeof(out));
  if (!f)
    throw std::runtime_error(std::string("elf: cannot read ") + what);
}

void check(bool ok, const std::string& msg) {
  if (!ok)
    throw std::runtime_error("elf: " + msg);
}

}  // namespace

ElfImage load_elf(const char* path, char* mem_base, uint64_t mem_base_addr,
                  uint64_t mem_size) {
  std::ifstream f(path, std::ios::binary);
  check(f.good(), std::string("cannot open ") + path);

  Elf64_Ehdr ehdr;
  f.read(reinterpret_cast<char*>(&ehdr), sizeof(ehdr));
  check(f.gcount() == (std::streamsize)sizeof(ehdr), "short ELF header");
  check(std::memcmp(ehdr.e_ident, ELFMAG, SELFMAG) == 0, "bad magic");
  check(ehdr.e_ident[EI_CLASS] == ELFCLASS64, "not 64-bit");
  check(ehdr.e_ident[EI_DATA] == ELFDATA2LSB, "not little-endian");
  check(ehdr.e_machine == EM_RISCV, "not RISC-V");

  auto in_range = [&](uint64_t addr, uint64_t len) {
    return addr >= mem_base_addr && len <= mem_size &&
           addr - mem_base_addr <= mem_size - len;
  };

  for (uint16_t i = 0; i < ehdr.e_phnum; i++) {
    Elf64_Phdr phdr;
    read_at(f, ehdr.e_phoff + i * ehdr.e_phentsize, phdr, "program header");
    if (phdr.p_type != PT_LOAD)
      continue;
    check(in_range(phdr.p_vaddr, phdr.p_memsz), "segment out of DRAM range");
    char* dst = mem_base + (phdr.p_vaddr - mem_base_addr);
    if (phdr.p_filesz > 0) {
      f.seekg(phdr.p_offset);
      f.read(dst, phdr.p_filesz);
      check(f.gcount() == (std::streamsize)phdr.p_filesz, "short segment data");
    }
    std::memset(dst + phdr.p_filesz, 0, phdr.p_memsz - phdr.p_filesz);
  }

  ElfImage img;
  img.entry = ehdr.e_entry;
  check(in_range(img.entry, 4), "entry point outside DRAM");

  // Symbol table scan for "tohost" (HTIF pass/fail mailbox).
  for (uint16_t i = 0; i < ehdr.e_shnum; i++) {
    Elf64_Shdr shdr;
    read_at(f, ehdr.e_shoff + i * ehdr.e_shentsize, shdr, "section header");
    if (shdr.sh_type != SHT_SYMTAB || shdr.sh_entsize == 0)
      continue;
    Elf64_Shdr strtab;
    read_at(f, ehdr.e_shoff + shdr.sh_link * ehdr.e_shentsize, strtab,
            "string table header");
    std::vector<char> strs(shdr.sh_size ? strtab.sh_size : 0);
    if (!strs.empty()) {
      f.seekg(strtab.sh_offset);
      f.read(strs.data(), strs.size());
      check(f.gcount() == (std::streamsize)strs.size(), "short strtab");
    }
    size_t count = shdr.sh_size / shdr.sh_entsize;
    for (size_t s = 0; s < count; s++) {
      Elf64_Sym sym;
      read_at(f, shdr.sh_offset + s * shdr.sh_entsize, sym, "symbol");
      if (sym.st_name < strs.size() &&
          std::strcmp(strs.data() + sym.st_name, "tohost") == 0) {
        check(in_range(sym.st_value, 8), "tohost outside DRAM");
        img.tohost_addr = sym.st_value;
      }
    }
  }
  check(img.tohost_addr != 0, "no tohost symbol");
  return img;
}

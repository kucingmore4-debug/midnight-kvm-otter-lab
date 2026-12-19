#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#if FUZZ_TARGET == 4
#include "platform/elf_parser.h"
#elif FUZZ_TARGET == 5
#include "platform/maps_parser.h"
#elif FUZZ_TARGET >= 6
#include "base/common.h"
#include "memory/MemoryAllocator.h"
#include "routing/InstructionRelocation.h"
#endif

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
#if FUZZ_TARGET == 4
  elf_parser::Header header;
  if (elf_parser::parse_header(data, size, &header)) {
    for (uint16_t i = 0; i < header.phnum; i++) {
      const uint8_t *phdr = elf_parser::program_header(data, size, header, i);
      volatile uint64_t sink = elf_parser::program_type(phdr, header) + elf_parser::program_offset(phdr, header) +
                               elf_parser::program_vaddr(phdr, header) + elf_parser::program_filesz(phdr, header) +
                               elf_parser::program_memsz(phdr, header);
      (void)sink;
      elf_parser::program_range_ok(data, size, header, i);
    }
    for (uint16_t i = 0; i < header.shnum; i++) {
      const uint8_t *shdr = elf_parser::section_header(data, size, header, i);
      volatile uint64_t sink = elf_parser::section_name(shdr, header) + elf_parser::section_type(shdr, header) +
                               elf_parser::section_offset(shdr, header) + elf_parser::section_size(shdr, header) +
                               elf_parser::section_link(shdr, header) + elf_parser::section_entsize(shdr, header);
      (void)sink;
      elf_parser::section_range_ok(data, size, header, i);
      const char *name = nullptr;
      size_t name_len = 0;
      elf_parser::string_at(data, size, elf_parser::section_name(shdr, header), &name, &name_len);
    }
  }
#elif FUZZ_TARGET == 5
  if (size > 65536)
    size = 65536;
  char *text = (char *)malloc(size + 1);
  if (!text)
    return 0;
  memcpy(text, data, size);
  text[size] = '\0';
  char *cursor = text;
  while (*cursor) {
    char *line = cursor;
    while (*cursor && *cursor != '\n')
      cursor++;
    if (*cursor == '\n')
      *cursor++ = '\0';
    maps_parser::Entry entry;
    if (maps_parser::parse_line(line, &entry)) {
      volatile uint64_t sink = entry.start + entry.end + entry.offset + entry.inode + entry.path_offset;
      (void)sink;
    }
  }
  free(text);
#elif FUZZ_TARGET >= 6
  if (size < 4)
    return 0;
  size_t patch_size = 4 + (data[0] % 16) * 4;
  bool branch = (data[1] & 1) != 0;
  uint8_t code[128];
  memset(code, 0, sizeof(code));
  size_t available = size - 2;
  if (available > sizeof(code) - 2)
    available = sizeof(code) - 2;
  memcpy(code, data + 2, available);
  addr_t origin_addr = 0x10000000;
  void *buffer = code;
#if FUZZ_TARGET == 6
  static uint8_t *origin_page = nullptr;
  if (!origin_page) {
    origin_page = (uint8_t *)mmap((void *)origin_addr, 0x10000, PROT_READ | PROT_WRITE | PROT_EXEC,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (origin_page == MAP_FAILED)
      return 0;
  }
  memcpy(origin_page, code, sizeof(code));
  buffer = origin_page;
#elif FUZZ_TARGET == 7
  bool thumb = (data[1] & 2) != 0;
  if (thumb) {
    origin_addr |= 1;
    buffer = code + 1;
  }
#endif
  CodeMemBlock origin(origin_addr, patch_size);
  CodeMemBlock relocated(0, 0);
  GenRelocateCode(buffer, &origin, &relocated, branch);
  if (relocated.addr()) {
    MemBlock block(relocated.addr() & ~(addr_t)1, relocated.size);
    gMemoryAllocator.freeMemBlock(block, true);
  }
#endif
  return 0;
}

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace elf_parser {

struct Header {
  bool is64;
  bool little_endian;
  uint16_t type;
  uint16_t machine;
  uint64_t entry;
  uint64_t phoff;
  uint64_t shoff;
  uint16_t ehsize;
  uint16_t phentsize;
  uint16_t phnum;
  uint16_t shentsize;
  uint16_t shnum;
  uint16_t shstrndx;
};

inline uint16_t load16(const uint8_t *p, bool little) {
  return little ? (uint16_t)(p[0] | (p[1] << 8)) : (uint16_t)((p[0] << 8) | p[1]);
}

inline uint32_t load32(const uint8_t *p, bool little) {
  if (little)
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

inline uint64_t load64(const uint8_t *p, bool little) {
  if (little)
    return (uint64_t)load32(p, true) | ((uint64_t)load32(p + 4, true) << 32);
  return ((uint64_t)load32(p, false) << 32) | load32(p + 4, false);
}

inline bool range_ok(uint64_t offset, uint64_t size, size_t total) {
  return offset <= total && size <= total - offset;
}

inline bool table_ok(uint64_t offset, uint16_t entsize, uint16_t count, uint16_t expected, size_t total) {
  if (count == 0)
    return true;
  if (entsize != expected || offset == 0)
    return false;
  uint64_t bytes = (uint64_t)entsize * count;
  return range_ok(offset, bytes, total);
}

inline bool parse_header(const uint8_t *data, size_t size, Header *out) {
  if (!data || !out || size < 16)
    return false;
  if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F')
    return false;
  if (data[4] != 1 && data[4] != 2)
    return false;
  if (data[5] != 1 && data[5] != 2)
    return false;
  if (data[6] != 1)
    return false;
  Header header = {};
  header.is64 = data[4] == 2;
  header.little_endian = data[5] == 1;
  size_t needed = header.is64 ? 64 : 52;
  if (size < needed)
    return false;
  bool le = header.little_endian;
  header.type = load16(data + 16, le);
  header.machine = load16(data + 18, le);
  if (header.is64) {
    header.entry = load64(data + 24, le);
    header.phoff = load64(data + 32, le);
    header.shoff = load64(data + 40, le);
    header.ehsize = load16(data + 52, le);
    header.phentsize = load16(data + 54, le);
    header.phnum = load16(data + 56, le);
    header.shentsize = load16(data + 58, le);
    header.shnum = load16(data + 60, le);
    header.shstrndx = load16(data + 62, le);
  } else {
    header.entry = load32(data + 24, le);
    header.phoff = load32(data + 28, le);
    header.shoff = load32(data + 32, le);
    header.ehsize = load16(data + 40, le);
    header.phentsize = load16(data + 42, le);
    header.phnum = load16(data + 44, le);
    header.shentsize = load16(data + 46, le);
    header.shnum = load16(data + 48, le);
    header.shstrndx = load16(data + 50, le);
  }
  if (header.ehsize != needed)
    return false;
  if (!table_ok(header.phoff, header.phentsize, header.phnum, header.is64 ? 56 : 32, size))
    return false;
  if (!table_ok(header.shoff, header.shentsize, header.shnum, header.is64 ? 64 : 40, size))
    return false;
  if (header.shnum != 0 && header.shstrndx >= header.shnum && header.shstrndx != 0xffff)
    return false;
  *out = header;
  return true;
}

inline const uint8_t *program_header(const uint8_t *data, size_t size, const Header &header, uint16_t index) {
  if (!data || index >= header.phnum)
    return nullptr;
  uint64_t offset = header.phoff + (uint64_t)index * header.phentsize;
  if (!range_ok(offset, header.phentsize, size))
    return nullptr;
  return data + offset;
}

inline const uint8_t *section_header(const uint8_t *data, size_t size, const Header &header, uint16_t index) {
  if (!data || index >= header.shnum)
    return nullptr;
  uint64_t offset = header.shoff + (uint64_t)index * header.shentsize;
  if (!range_ok(offset, header.shentsize, size))
    return nullptr;
  return data + offset;
}

inline uint32_t program_type(const uint8_t *phdr, const Header &header) {
  return phdr ? load32(phdr, header.little_endian) : 0;
}

inline uint64_t program_offset(const uint8_t *phdr, const Header &header) {
  if (!phdr)
    return 0;
  return header.is64 ? load64(phdr + 8, header.little_endian) : load32(phdr + 4, header.little_endian);
}

inline uint64_t program_vaddr(const uint8_t *phdr, const Header &header) {
  if (!phdr)
    return 0;
  return header.is64 ? load64(phdr + 16, header.little_endian) : load32(phdr + 8, header.little_endian);
}

inline uint64_t program_filesz(const uint8_t *phdr, const Header &header) {
  if (!phdr)
    return 0;
  return header.is64 ? load64(phdr + 32, header.little_endian) : load32(phdr + 16, header.little_endian);
}

inline uint64_t program_memsz(const uint8_t *phdr, const Header &header) {
  if (!phdr)
    return 0;
  return header.is64 ? load64(phdr + 40, header.little_endian) : load32(phdr + 20, header.little_endian);
}

inline bool program_range_ok(const uint8_t *data, size_t size, const Header &header, uint16_t index) {
  const uint8_t *phdr = program_header(data, size, header, index);
  if (!phdr)
    return false;
  uint64_t filesz = program_filesz(phdr, header);
  uint64_t memsz = program_memsz(phdr, header);
  if (filesz > memsz && program_type(phdr, header) == 1)
    return false;
  return range_ok(program_offset(phdr, header), filesz, size);
}

inline uint32_t section_name(const uint8_t *shdr, const Header &header) {
  return shdr ? load32(shdr, header.little_endian) : 0;
}

inline uint32_t section_type(const uint8_t *shdr, const Header &header) {
  return shdr ? load32(shdr + 4, header.little_endian) : 0;
}

inline uint64_t section_offset(const uint8_t *shdr, const Header &header) {
  if (!shdr)
    return 0;
  return header.is64 ? load64(shdr + 24, header.little_endian) : load32(shdr + 16, header.little_endian);
}

inline uint64_t section_size(const uint8_t *shdr, const Header &header) {
  if (!shdr)
    return 0;
  return header.is64 ? load64(shdr + 32, header.little_endian) : load32(shdr + 20, header.little_endian);
}

inline uint32_t section_link(const uint8_t *shdr, const Header &header) {
  if (!shdr)
    return 0;
  return load32(shdr + (header.is64 ? 40 : 24), header.little_endian);
}

inline uint64_t section_entsize(const uint8_t *shdr, const Header &header) {
  if (!shdr)
    return 0;
  return header.is64 ? load64(shdr + 56, header.little_endian) : load32(shdr + 36, header.little_endian);
}

inline bool section_range_ok(const uint8_t *data, size_t size, const Header &header, uint16_t index) {
  const uint8_t *shdr = section_header(data, size, header, index);
  if (!shdr)
    return false;
  if (section_type(shdr, header) == 8)
    return true;
  return range_ok(section_offset(shdr, header), section_size(shdr, header), size);
}

inline bool string_at(const uint8_t *table, size_t table_size, uint32_t offset, const char **out, size_t *length) {
  if (!table || !out || offset >= table_size)
    return false;
  const char *start = (const char *)table + offset;
  size_t max_len = table_size - offset;
  size_t len = 0;
  while (len < max_len && start[len] != '\0')
    len++;
  if (len == max_len)
    return false;
  *out = start;
  if (length)
    *length = len;
  return true;
}

} // namespace elf_parser

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace maps_parser {

struct Entry {
  uint64_t start;
  uint64_t end;
  uint64_t offset;
  uint64_t inode;
  uint32_t dev_major;
  uint32_t dev_minor;
  int perm;
  size_t path_offset;
};

inline bool parse_hex(const char *&cursor, uint64_t *out) {
  if (!cursor || !out)
    return false;
  uint64_t value = 0;
  size_t digits = 0;
  while (true) {
    char c = *cursor;
    uint32_t digit;
    if (c >= '0' && c <= '9')
      digit = (uint32_t)(c - '0');
    else if (c >= 'a' && c <= 'f')
      digit = (uint32_t)(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F')
      digit = (uint32_t)(c - 'A' + 10);
    else
      break;
    if (value > (UINT64_MAX - digit) / 16)
      return false;
    value = value * 16 + digit;
    cursor++;
    digits++;
  }
  if (digits == 0)
    return false;
  *out = value;
  return true;
}

inline bool parse_dec(const char *&cursor, uint64_t *out) {
  if (!cursor || !out)
    return false;
  uint64_t value = 0;
  size_t digits = 0;
  while (*cursor >= '0' && *cursor <= '9') {
    uint32_t digit = (uint32_t)(*cursor - '0');
    if (value > (UINT64_MAX - digit) / 10)
      return false;
    value = value * 10 + digit;
    cursor++;
    digits++;
  }
  if (digits == 0)
    return false;
  *out = value;
  return true;
}

inline bool consume(const char *&cursor, char expected) {
  if (*cursor != expected)
    return false;
  cursor++;
  return true;
}

inline void skip_spaces(const char *&cursor) {
  while (*cursor == ' ' || *cursor == '\t')
    cursor++;
}

inline bool parse_line(const char *line, Entry *out) {
  if (!line || !out)
    return false;
  Entry entry = {};
  const char *cursor = line;
  if (!parse_hex(cursor, &entry.start) || !consume(cursor, '-') || !parse_hex(cursor, &entry.end))
    return false;
  if (entry.end <= entry.start)
    return false;
  skip_spaces(cursor);
  if (cursor[0] == '\0' || cursor[1] == '\0' || cursor[2] == '\0' || cursor[3] == '\0')
    return false;
  const char *perms = cursor;
  if (!((perms[0] == 'r' || perms[0] == '-') && (perms[1] == 'w' || perms[1] == '-') &&
        (perms[2] == 'x' || perms[2] == '-') && (perms[3] == 'p' || perms[3] == 's')))
    return false;
  entry.perm = (perms[0] == 'r' ? 1 : 0) | (perms[1] == 'w' ? 2 : 0) | (perms[2] == 'x' ? 4 : 0);
  cursor += 4;
  skip_spaces(cursor);
  uint64_t dev_major = 0;
  uint64_t dev_minor = 0;
  if (!parse_hex(cursor, &entry.offset))
    return false;
  skip_spaces(cursor);
  if (!parse_hex(cursor, &dev_major) || !consume(cursor, ':') || !parse_hex(cursor, &dev_minor))
    return false;
  if (dev_major > UINT32_MAX || dev_minor > UINT32_MAX)
    return false;
  entry.dev_major = (uint32_t)dev_major;
  entry.dev_minor = (uint32_t)dev_minor;
  skip_spaces(cursor);
  if (!parse_dec(cursor, &entry.inode))
    return false;
  skip_spaces(cursor);
  entry.path_offset = (size_t)(cursor - line);
  *out = entry;
  return true;
}

} // namespace maps_parser

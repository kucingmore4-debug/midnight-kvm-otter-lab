#pragma once

#include <stddef.h>
#include <stdint.h>

namespace plt_packed {

struct Reloc {
  uint64_t offset;
  uint64_t info;
  int64_t addend;
  bool has_addend;
};

typedef void (*Callback)(void *ctx, const Reloc &reloc);

namespace detail {

const int64_t kMaxRelocs = 1 << 24;

struct Reader {
  const uint8_t *data;
  size_t size;
  size_t pos;

  bool sleb(int64_t *out) {
    uint64_t result = 0;
    for (int i = 0; i < 10; i++) {
      if (pos >= size)
        return false;
      uint8_t byte = data[pos++];
      if (i == 9) {
        if (byte != 0x00 && byte != 0x7f)
          return false;
        result |= (uint64_t)(byte & 1) << 63;
        *out = (int64_t)result;
        return true;
      }
      result |= (uint64_t)(byte & 0x7f) << (i * 7);
      if (!(byte & 0x80)) {
        int shift = i * 7 + 7;
        if (shift < 64 && (byte & 0x40))
          result |= ~(uint64_t)0 << shift;
        *out = (int64_t)result;
        return true;
      }
    }
    return false;
  }
};

inline bool add_checked(int64_t a, int64_t b, int64_t *out) {
  if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    return false;
  *out = a + b;
  return true;
}

inline bool valid_offset(int64_t offset) {
  if (offset < 0)
    return false;
#if UINTPTR_MAX == 0xffffffffu
  if ((uint64_t)offset > 0xffffffffu)
    return false;
#endif
  return true;
}

inline bool valid_info(int64_t info) {
#if UINTPTR_MAX == 0xffffffffu
  if (info < 0 || (uint64_t)info > 0xffffffffu)
    return false;
#else
  (void)info;
#endif
  return true;
}

}

inline bool decode(const uint8_t *data, size_t size, Callback callback, void *ctx) {
  using namespace detail;
  if (!data || size < 4 || data[0] != 'A' || data[1] != 'P' || data[2] != 'S' || data[3] != '2')
    return false;
  Reader reader{data, size, 4};
  int64_t count = 0;
  int64_t offset = 0;
  if (!reader.sleb(&count) || count < 0 || count > kMaxRelocs)
    return false;
  if (!reader.sleb(&offset) || !valid_offset(offset))
    return false;

  int64_t addend = 0;
  int64_t remaining = count;
  while (remaining > 0) {
    int64_t group_size = 0;
    int64_t flags = 0;
    if (!reader.sleb(&group_size) || group_size <= 0 || group_size > remaining)
      return false;
    if (!reader.sleb(&flags) || flags < 0 || flags > 0xf)
      return false;
    bool grouped_info = (flags & 1) != 0;
    bool grouped_offset = (flags & 2) != 0;
    bool grouped_addend = (flags & 4) != 0;
    bool has_addend = (flags & 8) != 0;

    int64_t group_offset_delta = 0;
    int64_t group_info = 0;
    int64_t group_addend_delta = 0;
    if (grouped_offset && !reader.sleb(&group_offset_delta))
      return false;
    if (grouped_info && (!reader.sleb(&group_info) || !valid_info(group_info)))
      return false;
    if (has_addend && grouped_addend && !reader.sleb(&group_addend_delta))
      return false;

    for (int64_t i = 0; i < group_size; i++) {
      int64_t offset_delta = group_offset_delta;
      int64_t info = group_info;
      int64_t addend_delta = group_addend_delta;
      if (!grouped_offset && !reader.sleb(&offset_delta))
        return false;
      if (!grouped_info && (!reader.sleb(&info) || !valid_info(info)))
        return false;
      if (has_addend && !grouped_addend && !reader.sleb(&addend_delta))
        return false;
      if (!add_checked(offset, offset_delta, &offset) || !valid_offset(offset))
        return false;
      if (has_addend && !add_checked(addend, addend_delta, &addend))
        return false;
      if (callback) {
        Reloc reloc{(uint64_t)offset, (uint64_t)info, has_addend ? addend : 0, has_addend};
        callback(ctx, reloc);
      }
    }
    remaining -= group_size;
  }
  return true;
}

}

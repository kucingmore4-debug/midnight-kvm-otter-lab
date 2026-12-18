#include "platform/xz_decoder.h"

#include <stdlib.h>
#include <string.h>

static constexpr uint32_t kProbBits = 11;
static constexpr uint16_t kProbInit = 1 << (kProbBits - 1);

enum ProbOffset {
  kProbIsMatch = 0,                              // 12 state * 16 pos state
  kProbIsRep = kProbIsMatch + 12 * 16,           // 12
  kProbIsRepG0 = kProbIsRep + 12,                // 12
  kProbIsRepG1 = kProbIsRepG0 + 12,              // 12
  kProbIsRepG2 = kProbIsRepG1 + 12,              // 12
  kProbIsRepLong = kProbIsRepG2 + 12,            // 12 * 16
  kProbPosSlot = kProbIsRepLong + 12 * 16,       // 4 * 64
  kProbSpecPos = kProbPosSlot + 4 * 64,          // 128
  kProbAlign = kProbSpecPos + 128,               // 16
  kProbLen = kProbAlign + 16,                    // 2 + 16*8 + 16*8 + 256
  kProbRepLen = kProbLen + 2 + 16 * 8 + 16 * 8 + 256,
  kProbLiteral = kProbRepLen + 2 + 16 * 8 + 16 * 8 + 256, // 16 * 0x300
  kProbTotal = kProbLiteral + 16 * 0x300,
};

struct Decoder {
  const uint8_t *src;
  size_t src_size;
  size_t src_pos;
  uint8_t *dst;
  size_t dst_size;
  size_t dst_cap;
  size_t dst_max;
  uint32_t crc32_table[256];
  uint64_t crc64_table[256];
  uint16_t *probs;
  uint32_t state;
  uint32_t reps[4];
  uint32_t lc;
  uint32_t lp;
  uint32_t pb;
  bool props_set;
  size_t dict_start;
  uint32_t dict_size;
  const uint8_t *rc_src;
  size_t rc_pos;
  size_t rc_end;
  uint32_t rc_range;
  uint32_t rc_code;
  bool rc_error;
};

static uint32_t load_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_le64(const uint8_t *p) {
  return (uint64_t)load_le32(p) | ((uint64_t)load_le32(p + 4) << 32);
}

static void crc_init(Decoder *d) {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c32 = i;
    uint64_t c64 = i;
    for (int k = 0; k < 8; k++) {
      c32 = (c32 & 1) ? (0xEDB88320u ^ (c32 >> 1)) : (c32 >> 1);
      c64 = (c64 & 1) ? (0xC96C5795D7870F42ull ^ (c64 >> 1)) : (c64 >> 1);
    }
    d->crc32_table[i] = c32;
    d->crc64_table[i] = c64;
  }
}

static uint32_t crc32(const Decoder *d, const uint8_t *data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; i++)
    crc = d->crc32_table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

static uint64_t crc64(const Decoder *d, const uint8_t *data, size_t size) {
  uint64_t crc = 0xFFFFFFFFFFFFFFFFull;
  for (size_t i = 0; i < size; i++)
    crc = d->crc64_table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFFFFFFFFFull;
}

static bool dst_reserve(Decoder *d, size_t total) {
  if (total > d->dst_max)
    return false;
  if (total <= d->dst_cap)
    return true;
  size_t cap = d->dst_cap ? d->dst_cap : 4096;
  while (cap < total) {
    if (cap > d->dst_max / 2) {
      cap = d->dst_max;
      break;
    }
    cap *= 2;
  }
  uint8_t *buf = (uint8_t *)realloc(d->dst, cap);
  if (!buf)
    return false;
  d->dst = buf;
  d->dst_cap = cap;
  return true;
}

static bool read_vli(const uint8_t *src, size_t end, size_t *pos, uint64_t *value) {
  uint64_t result = 0;
  for (int i = 0; i < 9; i++) {
    if (*pos >= end)
      return false;
    uint8_t byte = src[(*pos)++];
    result |= (uint64_t)(byte & 0x7F) << (7 * i);
    if (!(byte & 0x80)) {
      if (i > 0 && byte == 0)
        return false;
      *value = result;
      return true;
    }
  }
  return false;
}

static void rc_normalize(Decoder *d) {
  if (d->rc_range < 0x01000000u) {
    if (d->rc_pos >= d->rc_end) {
      d->rc_error = true;
      return;
    }
    d->rc_range <<= 8;
    d->rc_code = (d->rc_code << 8) | d->rc_src[d->rc_pos++];
  }
}

static uint32_t rc_bit(Decoder *d, uint16_t *prob) {
  uint32_t bound = (d->rc_range >> kProbBits) * *prob;
  uint32_t bit;
  if (d->rc_code < bound) {
    d->rc_range = bound;
    *prob = (uint16_t)(*prob + ((2048 - *prob) >> 5));
    bit = 0;
  } else {
    d->rc_code -= bound;
    d->rc_range -= bound;
    *prob = (uint16_t)(*prob - (*prob >> 5));
    bit = 1;
  }
  rc_normalize(d);
  return bit;
}

static uint32_t rc_bits(Decoder *d, uint32_t count) {
  uint32_t value = 0;
  for (uint32_t i = 0; i < count; i++) {
    d->rc_range >>= 1;
    value <<= 1;
    if (d->rc_code >= d->rc_range) {
      d->rc_code -= d->rc_range;
      value |= 1;
    }
    rc_normalize(d);
  }
  return value;
}

static uint32_t rc_tree(Decoder *d, uint16_t *probs, uint32_t bits) {
  uint32_t symbol = 1;
  for (uint32_t i = 0; i < bits; i++)
    symbol = (symbol << 1) | rc_bit(d, &probs[symbol]);
  return symbol - (1u << bits);
}

static uint32_t rc_tree_reverse(Decoder *d, uint16_t *probs, uint32_t bits) {
  uint32_t symbol = 1;
  uint32_t value = 0;
  for (uint32_t i = 0; i < bits; i++) {
    uint32_t bit = rc_bit(d, &probs[symbol]);
    symbol = (symbol << 1) | bit;
    value |= bit << i;
  }
  return value;
}

static void lzma_reset_state(Decoder *d) {
  for (int i = 0; i < kProbTotal; i++)
    d->probs[i] = kProbInit;
  d->state = 0;
  d->reps[0] = d->reps[1] = d->reps[2] = d->reps[3] = 0;
}

static uint32_t lzma_len(Decoder *d, uint16_t *probs, uint32_t pos_state) {
  if (!rc_bit(d, &probs[0]))
    return rc_tree(d, &probs[2 + pos_state * 8], 3);
  if (!rc_bit(d, &probs[1]))
    return 8 + rc_tree(d, &probs[2 + 16 * 8 + pos_state * 8], 3);
  return 16 + rc_tree(d, &probs[2 + 16 * 8 + 16 * 8], 8);
}

static bool lzma_chunk(Decoder *d, size_t chunk_end, size_t target) {
  if (chunk_end - d->src_pos < 5 || d->src[d->src_pos] != 0)
    return false;
  d->rc_src = d->src;
  d->rc_pos = d->src_pos + 1;
  d->rc_end = chunk_end;
  d->rc_range = 0xFFFFFFFFu;
  d->rc_code = ((uint32_t)d->src[d->rc_pos] << 24) | ((uint32_t)d->src[d->rc_pos + 1] << 16) |
               ((uint32_t)d->src[d->rc_pos + 2] << 8) | d->src[d->rc_pos + 3];
  d->rc_pos += 4;
  d->rc_error = false;
  size_t produced_start = d->dst_size;
  while (d->dst_size - produced_start < target) {
    size_t dict_pos = d->dst_size - d->dict_start;
    uint32_t pos_state = (uint32_t)(dict_pos & ((1u << d->pb) - 1));
    uint32_t state = d->state;
    if (!rc_bit(d, &d->probs[kProbIsMatch + (state << 4) + pos_state])) {
      uint32_t prev = dict_pos ? d->dst[d->dst_size - 1] : 0;
      uint32_t sub = (uint32_t)(((dict_pos & ((1u << d->lp) - 1)) << d->lc) + (prev >> (8 - d->lc)));
      uint16_t *probs = &d->probs[kProbLiteral + sub * 0x300];
      uint32_t symbol = 1;
      if (state >= 7) {
        if (d->reps[0] >= dict_pos)
          return false;
        uint32_t match = d->dst[d->dst_size - d->reps[0] - 1];
        while (true) {
          uint32_t match_bit = (match >> 7) & 1;
          match <<= 1;
          uint32_t bit = rc_bit(d, &probs[0x100 + (match_bit << 8) + symbol]);
          symbol = (symbol << 1) | bit;
          if (match_bit != bit || symbol >= 0x100)
            break;
        }
      }
      while (symbol < 0x100)
        symbol = (symbol << 1) | rc_bit(d, &probs[symbol]);
      d->dst[d->dst_size++] = (uint8_t)symbol;
      d->state = state < 4 ? 0 : (state < 10 ? state - 3 : state - 6);
    } else {
      uint32_t len;
      if (rc_bit(d, &d->probs[kProbIsRep + state])) {
        if (dict_pos == 0)
          return false;
        if (!rc_bit(d, &d->probs[kProbIsRepG0 + state])) {
          if (!rc_bit(d, &d->probs[kProbIsRepLong + (state << 4) + pos_state])) {
            d->state = state < 7 ? 9 : 11;
            if (d->reps[0] >= dict_pos)
              return false;
            d->dst[d->dst_size] = d->dst[d->dst_size - d->reps[0] - 1];
            d->dst_size++;
            if (d->rc_error)
              return false;
            continue;
          }
        } else {
          uint32_t dist;
          if (!rc_bit(d, &d->probs[kProbIsRepG1 + state])) {
            dist = d->reps[1];
          } else {
            if (!rc_bit(d, &d->probs[kProbIsRepG2 + state])) {
              dist = d->reps[2];
            } else {
              dist = d->reps[3];
              d->reps[3] = d->reps[2];
            }
            d->reps[2] = d->reps[1];
          }
          d->reps[1] = d->reps[0];
          d->reps[0] = dist;
        }
        len = lzma_len(d, &d->probs[kProbRepLen], pos_state);
        d->state = state < 7 ? 8 : 11;
      } else {
        d->reps[3] = d->reps[2];
        d->reps[2] = d->reps[1];
        d->reps[1] = d->reps[0];
        len = lzma_len(d, &d->probs[kProbLen], pos_state);
        d->state = state < 7 ? 7 : 10;
        uint32_t len_class = len < 3 ? len : 3;
        uint32_t slot = rc_tree(d, &d->probs[kProbPosSlot + len_class * 64], 6);
        uint32_t dist;
        if (slot < 4) {
          dist = slot;
        } else {
          uint32_t direct = (slot >> 1) - 1;
          dist = (2 + (slot & 1)) << direct;
          if (slot < 14) {
            dist += rc_tree_reverse(d, &d->probs[kProbSpecPos + dist - slot - 1], direct);
          } else {
            dist += rc_bits(d, direct - 4) << 4;
            dist += rc_tree_reverse(d, &d->probs[kProbAlign], 4);
          }
        }
        if (dist == 0xFFFFFFFFu)
          return false;
        d->reps[0] = dist;
      }
      len += 2;
      if (d->reps[0] >= dict_pos || d->reps[0] >= d->dict_size)
        return false;
      if (len > target - (d->dst_size - produced_start))
        return false;
      for (uint32_t i = 0; i < len; i++) {
        d->dst[d->dst_size] = d->dst[d->dst_size - d->reps[0] - 1];
        d->dst_size++;
      }
    }
    if (d->rc_error)
      return false;
  }
  return !d->rc_error;
}

static bool lzma2_block(Decoder *d) {
  bool need_dict_reset = true;
  bool need_state_reset = true;
  d->props_set = false;
  while (true) {
    if (d->src_pos >= d->src_size)
      return false;
    uint8_t control = d->src[d->src_pos++];
    if (control == 0)
      return true;
    if (control == 1 || control == 2) {
      if (control == 1) {
        d->dict_start = d->dst_size;
        need_dict_reset = false;
      } else if (need_dict_reset) {
        return false;
      }
      if (d->src_size - d->src_pos < 2)
        return false;
      size_t size = (((size_t)d->src[d->src_pos] << 8) | d->src[d->src_pos + 1]) + 1;
      d->src_pos += 2;
      if (size > d->src_size - d->src_pos)
        return false;
      if (!dst_reserve(d, d->dst_size + size))
        return false;
      memcpy(d->dst + d->dst_size, d->src + d->src_pos, size);
      d->dst_size += size;
      d->src_pos += size;
      need_state_reset = true;
      continue;
    }
    if (control < 0x80)
      return false;
    if (d->src_size - d->src_pos < 4)
      return false;
    size_t unpacked = (((size_t)(control & 0x1F) << 16) |
                       ((size_t)d->src[d->src_pos] << 8) | d->src[d->src_pos + 1]) +
                      1;
    size_t packed = (((size_t)d->src[d->src_pos + 2] << 8) | d->src[d->src_pos + 3]) + 1;
    d->src_pos += 4;
    uint32_t reset = (control >> 5) & 3;
    if (reset == 3) {
      d->dict_start = d->dst_size;
      need_dict_reset = false;
    } else if (need_dict_reset) {
      return false;
    }
    if (need_state_reset && reset == 0)
      return false;
    if (reset >= 2) {
      if (d->src_pos >= d->src_size)
        return false;
      uint32_t props = d->src[d->src_pos++];
      if (props >= 225)
        return false;
      d->pb = props / 45;
      d->lp = (props % 45) / 9;
      d->lc = props % 9;
      if (d->lc + d->lp > 4)
        return false;
      d->props_set = true;
      lzma_reset_state(d);
    } else if (reset == 1) {
      if (!d->props_set)
        return false;
      lzma_reset_state(d);
    } else if (!d->props_set) {
      return false;
    }
    if (packed > d->src_size - d->src_pos)
      return false;
    if (!dst_reserve(d, d->dst_size + unpacked))
      return false;
    size_t chunk_end = d->src_pos + packed;
    if (!lzma_chunk(d, chunk_end, unpacked))
      return false;
    d->src_pos = chunk_end;
    need_state_reset = false;
  }
}

static uint32_t load_le16(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static void store_le16(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)value;
  p[1] = (uint8_t)(value >> 8);
}

static void store_le32(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)value;
  p[1] = (uint8_t)(value >> 8);
  p[2] = (uint8_t)(value >> 16);
  p[3] = (uint8_t)(value >> 24);
}

static void delta_decode(uint8_t *buf, size_t size, uint32_t dist) {
  for (size_t i = dist; i < size; i++)
    buf[i] = (uint8_t)(buf[i] + buf[i - dist]);
}

static void bcj_arm_decode(uint8_t *buf, size_t size, uint32_t start) {
  for (size_t i = 0; i + 4 <= size; i += 4) {
    uint32_t insn = load_le32(buf + i);
    if ((insn >> 24) != 0xEB)
      continue;
    int32_t addr = (int32_t)((insn & 0xFFFFFF) << 2);
    if (addr & 0x2000000)
      addr -= 0x4000000;
    uint32_t dest = ((uint32_t)addr - (start + (uint32_t)i + 8)) & 0x3FFFFFF;
    store_le32(buf + i, 0xEB000000 | (dest >> 2));
  }
}

static void bcj_arm64_decode(uint8_t *buf, size_t size, uint32_t start) {
  for (size_t i = 0; i + 4 <= size; i += 4) {
    uint32_t insn = load_le32(buf + i);
    if ((insn & 0xFC000000) == 0x94000000) {
      int32_t addr = (int32_t)((insn & 0x3FFFFFF) << 2);
      if (addr & 0x8000000)
        addr -= 0x10000000;
      uint32_t dest = ((uint32_t)addr - (start + (uint32_t)i)) & 0xFFFFFFF;
      store_le32(buf + i, 0x94000000 | (dest >> 2));
    } else if ((insn & 0x9F000000) == 0x90000000) {
      uint32_t imm = (((insn >> 5) & 0x7FFFF) << 2) | ((insn >> 29) & 3);
      uint32_t low = imm & 0x3FFFF;
      int32_t sext = (low & 0x20000) ? (int32_t)low - 0x40000 : (int32_t)low;
      if (((uint32_t)sext & 0x1FFFFF) != imm)
        continue;
      uint32_t dest = ((uint32_t)sext - ((start + (uint32_t)i) >> 12)) & 0x3FFFF;
      if (dest & 0x20000)
        dest |= 0x1C0000;
      store_le32(buf + i, (insn & 0x9F00001F) | ((dest & 3) << 29) | (((dest >> 2) & 0x7FFFF) << 5));
    }
  }
}

static void bcj_thumb_decode(uint8_t *buf, size_t size, uint32_t start) {
  for (size_t i = 0; i + 4 <= size; i += 2) {
    uint32_t h1 = load_le16(buf + i);
    uint32_t h2 = load_le16(buf + i + 2);
    if ((h1 & 0xF800) != 0xF000 || (h2 & 0xF800) != 0xF800)
      continue;
    uint32_t s = (h1 >> 10) & 1;
    uint32_t j1 = (h2 >> 13) & 1;
    uint32_t j2 = (h2 >> 11) & 1;
    uint32_t addr = (s << 24) | ((1 - (j1 ^ s)) << 23) | ((1 - (j2 ^ s)) << 22) |
                    ((h1 & 0x3FF) << 12) | ((h2 & 0x7FF) << 1);
    int32_t offset = (addr & 0x1000000) ? (int32_t)addr - 0x2000000 : (int32_t)addr;
    uint32_t dest = ((uint32_t)offset - (start + (uint32_t)i + 4)) & 0x7FFFFF;
    if (dest & 0x400000)
      dest = (dest - 0x800000) & 0x1FFFFFF;
    uint32_t s2 = (dest >> 24) & 1;
    uint32_t nj1 = 1 - (((dest >> 23) & 1) ^ s2);
    uint32_t nj2 = 1 - (((dest >> 22) & 1) ^ s2);
    store_le16(buf + i, 0xF000 | (s2 << 10) | ((dest >> 12) & 0x3FF));
    store_le16(buf + i + 2, (h2 & 0xD000) | (nj1 << 13) | (nj2 << 11) | ((dest >> 1) & 0x7FF));
  }
}

struct BlockRecord {
  uint64_t unpadded;
  uint64_t uncompressed;
};

static bool decode_block(Decoder *d, uint32_t check_type, BlockRecord *record) {
  size_t block_start = d->src_pos;
  size_t header_size = ((size_t)d->src[d->src_pos] + 1) * 4;
  if (header_size < 8 || header_size > d->src_size - d->src_pos)
    return false;
  const uint8_t *header = d->src + d->src_pos;
  if (crc32(d, header, header_size - 4) != load_le32(header + header_size - 4))
    return false;
  uint32_t flags = header[1];
  if (flags & 0x3C)
    return false;
  uint32_t num_filters = (flags & 3) + 1;
  if (num_filters > 2)
    return false;
  size_t pos = 2;
  size_t header_end = header_size - 4;
  uint64_t uncompressed_size = 0;
  bool has_uncompressed_size = false;
  uint64_t compressed_size = 0;
  bool has_compressed_size = false;
  if (flags & 0x40) {
    if (!read_vli(header, header_end, &pos, &compressed_size))
      return false;
    has_compressed_size = true;
  }
  if (flags & 0x80) {
    if (!read_vli(header, header_end, &pos, &uncompressed_size))
      return false;
    has_uncompressed_size = true;
  }
  uint64_t filter_id[2] = {0, 0};
  const uint8_t *filter_props[2] = {nullptr, nullptr};
  uint64_t filter_props_size[2] = {0, 0};
  for (uint32_t i = 0; i < num_filters; i++) {
    if (!read_vli(header, header_end, &pos, &filter_id[i]))
      return false;
    if (!read_vli(header, header_end, &pos, &filter_props_size[i]))
      return false;
    if (filter_props_size[i] > header_end - pos)
      return false;
    filter_props[i] = header + pos;
    pos += (size_t)filter_props_size[i];
  }
  for (size_t i = pos; i < header_end; i++) {
    if (header[i] != 0)
      return false;
  }
  // Last filter must be LZMA2; first may be Delta/BCJ.
  uint32_t last = num_filters - 1;
  if (filter_id[last] != 0x21 || filter_props_size[last] != 1)
    return false;
  uint32_t dict_prop = filter_props[last][0];
  if (dict_prop > 40)
    return false;
  d->dict_size = dict_prop == 40 ? 0xFFFFFFFFu : ((uint32_t)(2 + (dict_prop & 1)) << (dict_prop / 2 + 11));
  uint64_t pre_filter = 0;
  uint32_t pre_arg = 0;
  if (num_filters == 2) {
    pre_filter = filter_id[0];
    if (pre_filter == 0x03) {
      if (filter_props_size[0] != 1)
        return false;
      pre_arg = (uint32_t)filter_props[0][0] + 1;
    } else if (pre_filter == 0x07 || pre_filter == 0x08 || pre_filter == 0x0A) {
      if (filter_props_size[0] == 4)
        pre_arg = load_le32(filter_props[0]);
      else if (filter_props_size[0] != 0)
        return false;
      if ((pre_filter == 0x08 && (pre_arg & 1)) || (pre_filter != 0x08 && (pre_arg & 3)))
        return false;
    } else {
      return false;
    }
  }
  d->src_pos += header_size;
  size_t comp_start = d->src_pos;
  size_t out_start = d->dst_size;
  d->dict_start = out_start;
  if (!lzma2_block(d))
    return false;
  size_t comp_size = d->src_pos - comp_start;
  size_t padding = (4 - (comp_size & 3)) & 3;
  size_t check_size = check_type == 0 ? 0 : (check_type == 1 ? 4 : 8);
  if (padding + check_size > d->src_size - d->src_pos)
    return false;
  for (size_t i = 0; i < padding; i++) {
    if (d->src[d->src_pos + i] != 0)
      return false;
  }
  d->src_pos += padding;
  uint8_t *out = d->dst ? d->dst + out_start : nullptr;
  size_t out_size = d->dst_size - out_start;
  if (pre_filter == 0x03)
    delta_decode(out, out_size, pre_arg);
  else if (pre_filter == 0x07)
    bcj_arm_decode(out, out_size, pre_arg);
  else if (pre_filter == 0x08)
    bcj_thumb_decode(out, out_size, pre_arg);
  else if (pre_filter == 0x0A)
    bcj_arm64_decode(out, out_size, pre_arg);
  if (check_type == 1 && crc32(d, out, out_size) != load_le32(d->src + d->src_pos))
    return false;
  if (check_type == 4 && crc64(d, out, out_size) != load_le64(d->src + d->src_pos))
    return false;
  d->src_pos += check_size;
  if (has_uncompressed_size && uncompressed_size != out_size)
    return false;
  if (has_compressed_size && compressed_size != comp_size)
    return false;
  record->unpadded = (uint64_t)(d->src_pos - block_start - padding);
  record->uncompressed = out_size;
  return true;
}

static bool decode_stream(Decoder *d) {
  static const uint8_t kMagic[6] = {0xFD, '7', 'z', 'X', 'Z', 0x00};
  if (d->src_size - d->src_pos < 24)
    return false;
  const uint8_t *header = d->src + d->src_pos;
  if (memcmp(header, kMagic, 6) != 0 || header[6] != 0 || (header[7] & 0xF0) != 0)
    return false;
  uint32_t check_type = header[7] & 0x0F;
  if (check_type != 0 && check_type != 1 && check_type != 4)
    return false;
  if (crc32(d, header + 6, 2) != load_le32(header + 8))
    return false;
  d->src_pos += 12;
  BlockRecord *records = nullptr;
  size_t num_records = 0;
  size_t records_cap = 0;
  bool ok = false;
  while (true) {
    if (d->src_pos >= d->src_size)
      goto done;
    if (d->src[d->src_pos] == 0)
      break;
    if (num_records == records_cap) {
      size_t cap = records_cap ? records_cap * 2 : 16;
      BlockRecord *buf = (BlockRecord *)realloc(records, cap * sizeof(BlockRecord));
      if (!buf)
        goto done;
      records = buf;
      records_cap = cap;
    }
    if (!decode_block(d, check_type, &records[num_records]))
      goto done;
    num_records++;
  }
  {
    size_t index_start = d->src_pos;
    size_t pos = d->src_pos + 1;
    uint64_t count = 0;
    if (!read_vli(d->src, d->src_size, &pos, &count) || count != num_records)
      goto done;
    for (size_t i = 0; i < num_records; i++) {
      uint64_t unpadded = 0;
      uint64_t uncompressed = 0;
      if (!read_vli(d->src, d->src_size, &pos, &unpadded) ||
          !read_vli(d->src, d->src_size, &pos, &uncompressed))
        goto done;
      if (unpadded != records[i].unpadded || uncompressed != records[i].uncompressed)
        goto done;
    }
    size_t index_body = pos - index_start;
    size_t index_padding = (4 - (index_body & 3)) & 3;
    if (index_padding + 4 > d->src_size - pos)
      goto done;
    for (size_t i = 0; i < index_padding; i++) {
      if (d->src[pos + i] != 0)
        goto done;
    }
    pos += index_padding;
    if (crc32(d, d->src + index_start, pos - index_start) != load_le32(d->src + pos))
      goto done;
    pos += 4;
    size_t index_size = pos - index_start;
    if (d->src_size - pos < 12)
      goto done;
    const uint8_t *footer = d->src + pos;
    if (footer[10] != 'Y' || footer[11] != 'Z')
      goto done;
    if (footer[8] != header[6] || footer[9] != header[7])
      goto done;
    if (crc32(d, footer + 4, 6) != load_le32(footer))
      goto done;
    if (((uint64_t)load_le32(footer + 4) + 1) * 4 != index_size)
      goto done;
    d->src_pos = pos + 12;
    ok = true;
  }
done:
  free(records);
  return ok;
}

int dobby_xz_decompress(const uint8_t *src, size_t src_size, uint8_t **dst, size_t *dst_size,
                        size_t max_dst_size) {
  if (!dst || !dst_size)
    return -1;
  *dst = nullptr;
  *dst_size = 0;
  if (!src || src_size == 0 || max_dst_size == 0)
    return -1;
  Decoder *d = (Decoder *)calloc(1, sizeof(Decoder));
  if (!d)
    return -1;
  d->probs = (uint16_t *)malloc(kProbTotal * sizeof(uint16_t));
  if (!d->probs) {
    free(d);
    return -1;
  }
  d->src = src;
  d->src_size = src_size;
  d->dst_max = max_dst_size;
  crc_init(d);
  bool ok = dst_reserve(d, 4096 < max_dst_size ? 4096 : max_dst_size);
  int streams = 0;
  while (ok && d->src_pos < d->src_size) {
    if (streams > 0) {
      size_t padding = 0;
      while (d->src_pos + padding < d->src_size && d->src[d->src_pos + padding] == 0)
        padding++;
      if (padding % 4 != 0) {
        ok = false;
        break;
      }
      d->src_pos += padding;
      if (d->src_pos >= d->src_size)
        break;
    }
    if (!decode_stream(d)) {
      ok = false;
      break;
    }
    streams++;
  }
  if (streams == 0 || !ok || d->src_pos != d->src_size) {
    free(d->dst);
    free(d->probs);
    free(d);
    return -1;
  }
  *dst = d->dst;
  *dst_size = d->dst_size;
  free(d->probs);
  free(d);
  return 0;
}

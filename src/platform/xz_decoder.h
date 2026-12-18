#pragma once

#include <stddef.h>
#include <stdint.h>

// XZ/LZMA2 decompress to malloc buffer; 0 ok, -1 fail.
int dobby_xz_decompress(const uint8_t *src, size_t src_size, uint8_t **dst, size_t *dst_size,
                        size_t max_dst_size);

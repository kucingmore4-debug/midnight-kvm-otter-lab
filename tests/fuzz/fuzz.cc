#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if FUZZ_TARGET == 1
#include "arch/x86/x86_insn_decode.h"
#elif FUZZ_TARGET == 2
#include "platform/xz_decoder.h"
#elif FUZZ_TARGET == 3
#include "plt/packed_reloc.h"
static void count_reloc(void *ctx, const plt_packed::Reloc &reloc) {
  volatile uint64_t sink = reloc.offset + reloc.info + (uint64_t)reloc.addend;
  (void)sink;
  (*(size_t *)ctx)++;
}
#endif

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
#if FUZZ_TARGET == 1
  if (size < 16)
    return 0;
  uint8_t bytes[16];
  memcpy(bytes, data, sizeof(bytes));
  const int modes[] = {64, 32};
  for (int mode : modes) {
    x86_insn_decode_t insn;
    memset(&insn, 0, sizeof(insn));
    x86_options_t options;
    options.mode = (int8_t)mode;
    x86_insn_decode(&insn, bytes, &options);
    if (insn.length > 15)
      abort();
  }
#elif FUZZ_TARGET == 2
  uint8_t *out = nullptr;
  size_t out_size = 0;
  if (dobby_xz_decompress(data, size, &out, &out_size, 1 << 20) == 0) {
    volatile uint8_t sink = out_size ? out[0] : 0;
    (void)sink;
    free(out);
  }
#elif FUZZ_TARGET == 3
  size_t count = 0;
  plt_packed::decode(data, size, count_reloc, &count);
#endif
  return 0;
}

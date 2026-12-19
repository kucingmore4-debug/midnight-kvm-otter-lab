#pragma once

#include <stddef.h>
#include <stdint.h>

namespace compat {

struct PageProt {
  uintptr_t page;
  int prot;
};

struct SavedProts {
  PageProt *items = nullptr;
  size_t count = 0;
};

int page_size();

int query_prot(const void *address);

bool save_prots(const void *address, size_t size, SavedProts *out);

bool set_range_prot(const void *address, size_t size, int prot);

bool restore_prots(SavedProts *saved);

void free_saved(SavedProts *saved);

bool make_target_readable(const void *address, size_t size, SavedProts *saved);

}

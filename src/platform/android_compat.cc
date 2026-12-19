#include "platform/android_compat.h"
#include "platform/maps_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

namespace compat {

struct Region {
  uintptr_t start;
  uintptr_t end;
  int prot;
};

static bool read_regions(Region **out_regions, size_t *out_count) {
  FILE *fp = fopen("/proc/self/maps", "r");
  if (!fp)
    return false;
  Region *regions = nullptr;
  size_t count = 0;
  size_t capacity = 0;
  char *line = nullptr;
  size_t line_capacity = 0;
  ssize_t line_size;
  while ((line_size = getline(&line, &line_capacity, fp)) > 0) {
    maps_parser::Entry entry;
    if (!maps_parser::parse_line(line, &entry))
      continue;
    unsigned long start = (unsigned long)entry.start;
    unsigned long end = (unsigned long)entry.end;
    if (count == capacity) {
      size_t new_capacity = capacity ? capacity * 2 : 256;
      Region *grown = (Region *)realloc(regions, new_capacity * sizeof(Region));
      if (!grown) {
        free(regions);
        free(line);
        fclose(fp);
        return false;
      }
      regions = grown;
      capacity = new_capacity;
    }
    int prot = 0;
    if (entry.perm & 1)
      prot |= PROT_READ;
    if (entry.perm & 2)
      prot |= PROT_WRITE;
    if (entry.perm & 4)
      prot |= PROT_EXEC;
    regions[count].start = (uintptr_t)start;
    regions[count].end = (uintptr_t)end;
    regions[count].prot = prot;
    count++;
  }
  free(line);
  fclose(fp);
  *out_regions = regions;
  *out_count = count;
  return true;
}

int page_size() {
  static int size = [] {
    long value = sysconf(_SC_PAGESIZE);
    if (value < 4096 || (value & (value - 1)) != 0)
      return 4096;
    return (int)value;
  }();
  return size;
}

int query_prot(const void *address) {
  Region *regions = nullptr;
  size_t count = 0;
  if (!read_regions(&regions, &count))
    return -1;
  uintptr_t addr = (uintptr_t)address;
  int result = -1;
  for (size_t i = 0; i < count; i++) {
    if (addr >= regions[i].start && addr < regions[i].end) {
      result = regions[i].prot;
      break;
    }
  }
  free(regions);
  return result;
}

bool save_prots(const void *address, size_t size, SavedProts *out) {
  out->items = nullptr;
  out->count = 0;
  if (!address || size == 0 || size - 1 > UINTPTR_MAX - (uintptr_t)address)
    return false;
  uintptr_t page = (uintptr_t)page_size();
  uintptr_t first = (uintptr_t)address & ~(page - 1);
  uintptr_t last = ((uintptr_t)address + size - 1) & ~(page - 1);
  size_t count = (size_t)((last - first) / page) + 1;
  Region *regions = nullptr;
  size_t region_count = 0;
  if (!read_regions(&regions, &region_count))
    return false;
  PageProt *items = (PageProt *)malloc(count * sizeof(PageProt));
  if (!items) {
    free(regions);
    return false;
  }
  size_t region_index = 0;
  for (size_t i = 0; i < count; i++) {
    uintptr_t current = first + i * page;
    while (region_index < region_count && current >= regions[region_index].end)
      region_index++;
    if (region_index >= region_count || current < regions[region_index].start) {
      free(items);
      free(regions);
      return false;
    }
    items[i].page = current;
    items[i].prot = regions[region_index].prot;
  }
  free(regions);
  out->items = items;
  out->count = count;
  return true;
}

bool set_range_prot(const void *address, size_t size, int prot) {
  if (!address || size == 0)
    return false;
  uintptr_t page = (uintptr_t)page_size();
  if (size > UINTPTR_MAX - (uintptr_t)address - (page - 1))
    return false;
  uintptr_t first = (uintptr_t)address & ~(page - 1);
  uintptr_t end = ((uintptr_t)address + size + page - 1) & ~(page - 1);
  return mprotect((void *)first, (size_t)(end - first), prot) == 0;
}

bool restore_prots(SavedProts *saved) {
  if (!saved || !saved->items || saved->count == 0)
    return true;
  bool ok = true;
  uintptr_t page = (uintptr_t)page_size();
  size_t i = 0;
  while (i < saved->count) {
    size_t j = i + 1;
    while (j < saved->count && saved->items[j].prot == saved->items[i].prot &&
           saved->items[j].page == saved->items[j - 1].page + page)
      j++;
    if (mprotect((void *)saved->items[i].page, (j - i) * (size_t)page, saved->items[i].prot) != 0)
      ok = false;
    i = j;
  }
  free_saved(saved);
  return ok;
}

void free_saved(SavedProts *saved) {
  if (!saved)
    return;
  free(saved->items);
  saved->items = nullptr;
  saved->count = 0;
}

bool make_target_readable(const void *address, size_t size, SavedProts *saved) {
  saved->items = nullptr;
  saved->count = 0;
  if (!save_prots(address, size, saved))
    return false;
  bool any_unreadable = false;
  for (size_t i = 0; i < saved->count; i++) {
    if (saved->items[i].prot == 0) {
      free_saved(saved);
      return false;
    }
    if (!(saved->items[i].prot & PROT_READ))
      any_unreadable = true;
  }
  if (!any_unreadable) {
    free_saved(saved);
    return true;
  }
  for (size_t i = 0; i < saved->count; i++) {
    if (saved->items[i].prot & PROT_READ)
      continue;
    if (!set_range_prot((void *)saved->items[i].page, (size_t)page_size(), saved->items[i].prot | PROT_READ)) {
      restore_prots(saved);
      return false;
    }
  }
  return true;
}

}

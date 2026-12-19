// Copyright 2012-2018 Matthew Endsley (tinystl, BSD-2-Clause; see NOTICE).

#ifndef TINYSTL_NEW_H
#define TINYSTL_NEW_H

#include "base/tinystl/stddef.h"

namespace tinystl {

struct placeholder {};
}

inline void *operator new(size_t, tinystl::placeholder, void *ptr) {
  return ptr;
}

inline void operator delete(void *, tinystl::placeholder, void *) throw() {
}

#endif

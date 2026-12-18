// Copyright 2012-2018 Matthew Endsley (tinystl, BSD-2-Clause; see NOTICE).

#ifndef TINYSTL_ALLOCATOR_H
#define TINYSTL_ALLOCATOR_H

#include "base/tinystl/stddef.h"

namespace tinystl {

	struct allocator {
		static void* static_allocate(size_t bytes) {
			return operator new(bytes);
		}

		static void static_deallocate(void* ptr, size_t  ) {
			operator delete(ptr);
		}
	};
}

#ifndef TINYSTL_ALLOCATOR
#	define TINYSTL_ALLOCATOR ::tinystl::allocator
#endif

#endif

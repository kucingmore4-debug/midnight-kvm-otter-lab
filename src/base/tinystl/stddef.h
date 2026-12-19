// Copyright 2012-2018 Matthew Endsley (tinystl, BSD-2-Clause; see NOTICE).

#ifndef TINYSTL_STDDEF_H
#define TINYSTL_STDDEF_H

#if defined(__SIZE_TYPE__) && defined(__PTRDIFF_TYPE__)
	typedef __SIZE_TYPE__ size_t;
	typedef __PTRDIFF_TYPE__ ptrdiff_t;
#else
#	include <stddef.h>
#endif

#endif

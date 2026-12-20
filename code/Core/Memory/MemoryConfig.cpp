/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Memory/MemoryConfig.h"

#include "Core/Memory/Alloc.h"
#include "Core/Memory/DebugAllocator.h"
#include "Core/Memory/DynamicFastAllocator.h"
#include "Core/Memory/StdAllocator.h"
#include "Core/Memory/SystemConstruct.h"
#include "Core/Memory/TrackAllocator.h"

#include <cstdlib>
#if defined(__LINUX__)
#	include <malloc.h>
#endif

namespace traktor
{
namespace
{

IAllocator* s_stdAllocator = nullptr;
IAllocator* s_allocator = nullptr;

#if !defined(__MAC__) && !defined(__IOS__)
void destroyAllocator()
{
	if (s_allocator != s_stdAllocator)
		freeDestruct(s_allocator);

	freeDestruct(s_stdAllocator);

	s_stdAllocator = nullptr;
	s_allocator = nullptr;
}
#endif

}

IAllocator* getAllocator()
{
	if (!s_allocator)
	{
		s_stdAllocator = allocConstruct< StdAllocator >();

#if defined(__ANDROID__) || defined(__APPLE__) || defined(__RPI__)
		s_allocator = s_stdAllocator;

#elif defined(__LINUX__)
		// Return large blocks to system when freed; by default they're kept in heap once any have been freed.
		mallopt(M_MMAP_THRESHOLD, 1024 * 1024);

#	if !defined(_DEBUG)
		s_allocator = allocConstruct< DynamicFastAllocator >(s_stdAllocator);
#	else
		s_allocator = allocConstruct< TrackAllocator >(s_stdAllocator);
#	endif

#elif defined(_WIN32)
#	if !defined(_DEBUG)
		s_allocator = allocConstruct< DynamicFastAllocator >(s_stdAllocator);
#	else
		s_allocator = allocConstruct< TrackAllocator >(s_stdAllocator);
#	endif

#endif

#if !defined(__APPLE__)
		std::atexit(destroyAllocator);
#endif
	}
	return s_allocator;
}

}

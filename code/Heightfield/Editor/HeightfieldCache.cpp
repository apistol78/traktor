/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/HeightfieldCache.h"

#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Misc/IPersistentCache.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Singleton/SingletonManager.h"
#include "Core/Thread/Acquire.h"
#include "Heightfield/Heightfield.h"
#include "Heightfield/HeightfieldFormat.h"

namespace traktor::hf
{
namespace
{

const int32_t c_cacheVersion = 4; //!< Bump when evaluation of layers change.

HeightfieldCache* createInstance()
{
	HeightfieldCache* instance = new HeightfieldCache();
	SingletonManager::getInstance().add(instance);
	return instance;
}

}

HeightfieldCache& HeightfieldCache::getInstance()
{
	// Initialized once even when first used by several jobs at once.
	static HeightfieldCache* s_instance = createInstance();
	return *s_instance;
}

void HeightfieldCache::destroy()
{
	delete this;
}

Ref< Heightfield > HeightfieldCache::get(IPersistentCache* cache, const std::wstring& name, uint64_t stamp, const Vector4& worldExtent, const Vector4& worldCenter, const std::function< Ref< Heightfield >() >& create)
{
	if (!cache)
		return create();

	Murmur3 nameHash;
	nameHash.begin();
	nameHash.feed(name);
	nameHash.feed(c_cacheVersion);
	nameHash.end();

	const Key key(0x00000500, nameHash.get(), (uint32_t)(stamp >> 32), (uint32_t)stamp);

	Semaphore* lock;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		lock = &m_locks[name];
	}

	// Concurrent requests of same tile wait for first to read or create it.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(*lock);

	Ref< IStream > stream = cache->get(key);
	if (stream)
	{
		Ref< Heightfield > tile = HeightfieldFormat().read(stream, worldExtent, worldCenter);
		stream->close();
		if (tile)
			return tile;
	}

	Ref< Heightfield > tile = create();
	if (!tile)
		return nullptr;

	if ((stream = cache->put(key)) != nullptr)
	{
		if (HeightfieldFormat().write(stream, tile))
			stream->close();
		else
			log::warning << L"Unable to write heightfield tile \"" << name << L"\" into cache." << Endl;
	}

	return tile;
}

}

/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/Cache/MemoryPersistentCache.h"

#include "Core/Io/ChunkMemoryStream.h"
#include "Core/Thread/Acquire.h"

namespace traktor::editor
{

class MemoryPersistentPutStream : public ChunkMemoryStream
{
public:
	explicit MemoryPersistentPutStream(MemoryPersistentCache* cache, const Key& key, ChunkMemory* memory)
		: ChunkMemoryStream(memory, false, true)
		, m_cache(cache)
		, m_key(key)
		, m_memory(memory)
	{
	}

	virtual void close() override final
	{
		ChunkMemoryStream::close();
		if (m_cache)
		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_cache->m_lock);
			m_cache->m_blobs[m_key] = m_memory;
			m_cache = nullptr;
		}
	}

private:
	Ref< MemoryPersistentCache > m_cache;
	Key m_key;
	Ref< ChunkMemory > m_memory;
};

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.MemoryPersistentCache", MemoryPersistentCache, IPersistentCache)

bool MemoryPersistentCache::create(const PropertyGroup* settings)
{
	return true;
}

void MemoryPersistentCache::destroy()
{
}

Ref< IStream > MemoryPersistentCache::get(const Key& key)
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);

	auto it = m_blobs.find(key);
	if (it == m_blobs.end())
		return nullptr;

	return new ChunkMemoryStream(it->second, true, false);
}

Ref< IStream > MemoryPersistentCache::put(const Key& key)
{
	return new MemoryPersistentPutStream(this, key, new ChunkMemory());
}

void MemoryPersistentCache::getInformation(OutputStream& os)
{
}

}

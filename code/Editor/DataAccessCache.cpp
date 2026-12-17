/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Misc/EnterLeave.h"
#include "Core/Misc/IPersistentCache.h"
#include "Core/Serialization/BinarySerializer.h"
#include "Core/Thread/Acquire.h"
#include "Editor/DataAccessCache.h"

namespace traktor::editor
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.DataAccessCache", DataAccessCache, Object)

DataAccessCache::DataAccessCache(IPersistentCache* cache)
:	m_cache(cache)
{
}

Ref< const ISerializable > DataAccessCache::readObject(
	const Key& key,
	const std::function< Ref< const ISerializable > () >& create
)
{
	Semaphore* keyLock;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		keyLock = &m_keyLocks[key];
	}

	// Concurrent reads of same key wait for first to create and upload object.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(*keyLock);

	Ref< IStream > s;

	// Try to read from cache first.
	if (m_cache != nullptr)
	{
		if ((s = m_cache->get(key)) != nullptr)
		{
			Ref< const ISerializable > object = BinarySerializer(s).readObject();
			s->close();
			return object;
		}
	}

	// No cached entry; need to fabricate object.
	Ref< const ISerializable > object = create();
	if (!object)
		return nullptr;

	// Upload to cache and then return object.
	if (m_cache != nullptr)
	{
		if ((s = m_cache->put(key)) != nullptr)
		{
			const bool result = BinarySerializer(s).writeObject(object);
			if (result)
				s->close();
			else
				log::error << L"Unable to upload memento object to cache." << Endl;
		}
	}
	
	return object;
}

}

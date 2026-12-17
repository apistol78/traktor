/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Io/FileSystem.h"
#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Misc/IPersistentCache.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Serialization/BinarySerializer.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Singleton/SingletonManager.h"
#include "Core/Thread/Acquire.h"
#include "Core/Thread/JobManager.h"
#include "Model/Model.h"
#include "Model/ModelCache.h"
#include "Model/ModelFormat.h"

namespace traktor::model
{
	namespace
	{

const uint32_t c_cacheVersion = 8;

uint32_t hash(const std::wstring& text)
{
	Murmur3 cs;
	cs.begin();
	cs.feed(text);
	cs.end();
	return cs.get();
}

	}

ModelCache& ModelCache::getInstance()
{
	static ModelCache* s_instance = nullptr;
	if (!s_instance)
	{
		s_instance = new ModelCache();
		SingletonManager::getInstance().add(s_instance);
	}
	return *s_instance;
}

void ModelCache::destroy()
{
	delete this;
}

Ref< const Model > ModelCache::get(IPersistentCache* cache, const Path& fileName, const std::wstring& filter)
{
	const auto key = std::make_pair(fileName, filter);

	// Get information about source file.
	Ref< File > file = FileSystem::getInstance().get(fileName);
	if (!file)
		return nullptr;

	ModelWithStamp* entry;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		entry = &m_models[key];
	}

	// Concurrent requests of same model wait for first to load it.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(entry->lock);

	// First check if we have recent model loaded into memory.
	if (entry->model && entry->timeStamp >= file->getLastWriteTime())
		return entry->model;

	// Cached model is identified by source file name, filter and time stamp.
	const Key cacheKey(
		0x00000400,
		hash(fileName.getPathName() + L"!" + filter),
		c_cacheVersion,
		(uint32_t)file->getLastWriteTime().getSecondsSinceEpoch()
	);

	// Read model from persistent cache, filter has already been applied on cached model.
	if (cache != nullptr)
	{
		Ref< IStream > stream = cache->get(cacheKey);
		if (stream != nullptr)
		{
			Ref< const Model > model = BinarySerializer(stream).readObject< Model >();
			stream->close();
			if (model)
			{
				entry->model = model;
				entry->timeStamp = file->getLastWriteTime();
				return model;
			}
		}
	}

	// No cached model exist; need to read source model.
	Ref< const Model > model = ModelFormat::readAny(fileName, filter);
	if (!model)
		return nullptr;

	// Add model to memory map.
	entry->model = model;
	entry->timeStamp = file->getLastWriteTime();

	// Write copy of post-operation model into persistent cache.
	if (cache != nullptr)
	{
		JobManager::getInstance().add([persistentCache = Ref< IPersistentCache >(cache), cacheKey, model]() {
			Ref< IStream > stream = persistentCache->put(cacheKey);
			if (!stream)
				return;

			if (BinarySerializer(stream).writeObject(model))
				stream->close();
			else
				log::error << L"Unable to write model into persistent cache." << Endl;
		});
	}

	// Return model; should be same as one we've written to cache.
	return model;
}

Ref< Model > ModelCache::getMutable(IPersistentCache* cache, const Path& fileName, const std::wstring& filter)
{
	Ref< const Model > model = get(cache, fileName, filter);
	return model != nullptr ? DeepClone(model).create< Model >() : nullptr;
}

}

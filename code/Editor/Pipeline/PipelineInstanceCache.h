/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Object.h"
#include "Core/Containers/SmallMap.h"
#include "Core/Thread/Semaphore.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::db
{

class Database;

}

namespace traktor::editor
{

/*! Pipeline database instance object read-only cache.
 * \ingroup Editor
 */
class T_DLLCLASS PipelineInstanceCache : public Object
{
	T_RTTI_CLASS;

public:
	explicit PipelineInstanceCache(db::Database* database, const std::wstring& cacheDirectory);

	Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid);

	void flush(const Guid& instanceGuid);

private:
	struct CacheEntry
	{
		Ref< const ISerializable > object;
		uint32_t hash;
	};

	Semaphore m_lock;
	Ref< db::Database > m_database;
	std::wstring m_cacheDirectory;
	SmallMap< Guid, CacheEntry > m_readCache;
};

}

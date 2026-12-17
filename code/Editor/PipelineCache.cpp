/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/PipelineCache.h"

#include "Core/Io/IStream.h"
#include "Core/Misc/IPersistentCache.h"

#include <cstring>

namespace traktor::editor
{
namespace
{

Key combineKey(const Guid& guid, const PipelineDependencyHash& hash)
{
	uint32_t g[4];
	std::memcpy(g, (const uint8_t*)guid, sizeof(g));
	return Key(
		g[0] ^ hash.pipelineHash,
		g[1] ^ hash.sourceAssetHash,
		g[2] ^ hash.sourceDataHash,
		g[3] ^ hash.filesHash);
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.PipelineCache", PipelineCache, Object)

PipelineCache::PipelineCache(IPersistentCache* persistentCache)
	: m_persistentCache(persistentCache)
{
}

void PipelineCache::destroy()
{
	m_persistentCache->destroy();
}

Ref< IStream > PipelineCache::get(const Guid& guid, const PipelineDependencyHash& hash)
{
	return m_persistentCache->get(combineKey(guid, hash));
}

Ref< IStream > PipelineCache::put(const Guid& guid, const PipelineDependencyHash& hash)
{
	return m_persistentCache->put(combineKey(guid, hash));
}

Ref< IStream > PipelineCache::get(const Key& key)
{
	return m_persistentCache->get(key);
}

Ref< IStream > PipelineCache::put(const Key& key)
{
	return m_persistentCache->put(key);
}

void PipelineCache::getInformation(OutputStream& os)
{
	m_persistentCache->getInformation(os);
}

}

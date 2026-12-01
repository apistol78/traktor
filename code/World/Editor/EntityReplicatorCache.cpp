/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Editor/EntityReplicatorCache.h"

#include "Core/Containers/AlignedVector.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Thread/Acquire.h"
#include "Model/Model.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"

namespace traktor::world
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.world.EntityReplicatorCache", EntityReplicatorCache, Object)

EntityReplicatorCache::~EntityReplicatorCache()
{
}

bool EntityReplicatorCache::create(const editor::IPipelineSettings* settings)
{
	for (const auto entityReplicatorType : type_of< IEntityReplicator >().findAllOf(false))
	{
		Ref< IEntityReplicator > entityReplicator = mandatory_non_null_type_cast< IEntityReplicator* >(entityReplicatorType->createInstance());
		if (!entityReplicator->create(settings))
			return false;

		for (auto supportedType : entityReplicator->getSupportedTypes())
			m_entityReplicators[supportedType] = entityReplicator;
	}
	return true;
}

const IEntityReplicator* EntityReplicatorCache::getReplicator(const TypeInfo& componentType) const
{
	const auto it = m_entityReplicators.find(&componentType);
	return (it != m_entityReplicators.end()) ? it->second.c_ptr() : nullptr;
}

Ref< const model::Model > EntityReplicatorCache::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const EntityData* entityData,
	const IEntityComponentData* componentData,
	IEntityReplicator::Usage usage,
	uint32_t flags)
{
	const IEntityReplicator* entityReplicator = getReplicator(type_of(componentData));
	if (!entityReplicator)
		return nullptr;

	// Replicators may read any component of entity; children of groups are in world space, thus grouped entities also depend on transform.
	AlignedVector< uint32_t > componentHashes;
	componentHashes.push_back(DeepHash(componentData).get());
	for (auto entityComponentData : entityData->getComponents())
		if (entityComponentData)
			componentHashes.push_back(DeepHash(entityComponentData).get());

	const bool grouped = (entityData->getComponent< GroupComponentData >() != nullptr);
	const Transform& transform = entityData->getTransform();

	Murmur3 hashes[] = { 0u, 1u };
	for (auto& hash : hashes)
	{
		hash.begin();
		hash.feedBuffer(componentHashes.c_ptr(), componentHashes.size() * sizeof(uint32_t));
		if (grouped)
			hash.feedBuffer(&transform, sizeof(transform));
		hash.end();
	}

	const Key key((uint32_t)usage, flags, hashes[0].get(), hashes[1].get());

	Entry* entry;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		entry = &m_entries[key];
	}

	// Concurrent requests of same model wait for first to create it.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(entry->lock);
	if (!entry->created)
	{
		entry->model = entityReplicator->createModel(pipelineCommon, entityData, componentData, usage, flags);
		entry->created = true;
	}
	return entry->model;
}

}

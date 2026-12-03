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
#include "Core/Thread/Acquire.h"
#include "Model/Model.h"
#include "World/EntityData.h"
#include "World/IEntityComponentData.h"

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

bool EntityReplicatorCache::haveReplicator(const TypeInfo& componentType) const
{
	const auto it = m_entityReplicators.find(&componentType);
	return it != m_entityReplicators.end();
}

int32_t EntityReplicatorCache::getReplicatorVersion(const world::IEntityComponentData* componentData) const
{
	const IEntityReplicator* replicator = getReplicator(type_of(componentData));
	return (replicator != nullptr) ? type_of(replicator).getVersion() : 0;
}

RefArray< const world::IEntityComponentData > EntityReplicatorCache::getDependentComponents(
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	const IEntityReplicator* replicator = getReplicator(type_of(componentData));
	if (replicator)
		return replicator->getDependentComponents(entityData, componentData);
	else
		return {};
}

Ref< const model::Model > EntityReplicatorCache::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const EntityData* entityData,
	const IEntityComponentData* componentData,
	IEntityReplicator::Usage usage,
	uint32_t flags)
{
	const IEntityReplicator* replicator = getReplicator(type_of(componentData));
	if (!replicator)
		return nullptr;

	const uint32_t hash = replicator->calculateHash(entityData, componentData);
	const Key key((uint32_t)usage, flags, hash, 0);

	Entry* entry;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		entry = &m_entries[key];
	}

	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(entry->lock);
		if (!entry->created)
		{
			entry->model = replicator->createModel(pipelineCommon, entityData, componentData, usage, flags);
			entry->created = true;
		}
	}

	return entry->model;
}

const IEntityReplicator* EntityReplicatorCache::getReplicator(const TypeInfo& componentType) const
{
	const auto it = m_entityReplicators.find(&componentType);
	return (it != m_entityReplicators.end()) ? it->second.c_ptr() : nullptr;
}

}

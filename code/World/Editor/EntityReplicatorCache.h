/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/SmallMap.h"
#include "Core/Misc/Key.h"
#include "Core/Object.h"
#include "Core/Ref.h"
#include "Core/Thread/Semaphore.h"
#include "World/Editor/IEntityReplicator.h"

#include <map>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_WORLD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::world
{

/*! Entity replicators of all component types and models they have created.
 * \ingroup World
 *
 * A model is created once and then shared by every entity with identical components,
 * thus it's immutable and kept for as long as the cache is alive.
 */
class T_DLLCLASS EntityReplicatorCache : public Object
{
	T_RTTI_CLASS;

public:
	virtual ~EntityReplicatorCache();

	bool create(const editor::IPipelineSettings* settings);

	bool haveReplicator(const TypeInfo& componentType) const;

	int32_t getReplicatorVersion(const world::IEntityComponentData* componentData) const;

	RefArray< const world::IEntityComponentData > getDependentComponents(
		const world::EntityData* entityData,
		const world::IEntityComponentData* componentData) const;

	/*! Create model replica of component, or get model already created from an entity with identical components.
	 *
	 * \param pipelineCommon Pipeline common implementation.
	 * \param entityData Owner entity data.
	 * \param componentData Component data which we want to represent as a model.
	 * \param usage Usage of replica.
	 * \param flags Flags to skip materials etc.
	 * \return Model replica, null if component has no replicator or replicator doesn't create a model.
	 */
	Ref< const model::Model > createModel(
		editor::IPipelineCommon* pipelineCommon,
		const EntityData* entityData,
		const IEntityComponentData* componentData,
		IEntityReplicator::Usage usage,
		uint32_t flags);

private:
	struct Entry
	{
		Semaphore lock;
		Ref< const model::Model > model;
		bool created = false;
	};

	SmallMap< const TypeInfo*, Ref< const IEntityReplicator > > m_entityReplicators;
	Semaphore m_lock;
	std::map< Key, Entry > m_entries;

	/*! Replicator of component type; null if no replicator support type. */
	const IEntityReplicator* getReplicator(const TypeInfo& componentType) const;
};

}

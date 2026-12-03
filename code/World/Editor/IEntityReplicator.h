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
#include "Core/Ref.h"
#include "Core/RefArray.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_WORLD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class Guid;

}

namespace traktor::editor
{

class IPipelineCommon;
class IPipelineSettings;

}

namespace traktor::model
{

class Model;

}

namespace traktor::world
{

class EntityData;
class GroupComponentData;
class IEntityComponentData;

}

namespace traktor::world
{

/*! Generate model from source entity or component data.
 * \ingroup World
 *
 * Entity replicators are used by editor/pipeline to allow
 * systems to generate a system agnostic 3d model of an entity/component data.
 *
 * This is useful for example lightmap ray tracing, AI nav mesh generation etc.
 */
class T_DLLCLASS IEntityReplicator : public Object
{
	T_RTTI_CLASS;

public:
	enum class Usage
	{
		Visual,
		Collision
	};

	struct Flags
	{
		enum
		{
			Default = 0,
			SkipMaterials = 1 << 0
		};
	};

	/*! */
	virtual bool create(const editor::IPipelineSettings* settings) = 0;

	/*! */
	virtual TypeInfoSet getSupportedTypes() const = 0;

	/*! Calculate a hash of used data; useful for caching products from replicators.
	 *
	 * \param entityData Owner entity data.
	 * \param componentData Component data which we want to represent as a model.
	 * \return Hash
	 */
	virtual uint32_t calculateHash(
		const world::EntityData* entityData,
		const world::IEntityComponentData* componentData) const = 0;

	/*! Get all components from the entity which the component depend upon to generate geometry.
	 *
	 * \param entityData Owner entity data.
	 * \param componentData Component data which we want to represent as a model.
	 * \return Dependent components.
	 */
	virtual RefArray< const world::IEntityComponentData > getDependentComponents(
		const world::EntityData* entityData,
		const world::IEntityComponentData* componentData) const = 0;

	/*! Create model replica from entity or component data.
	 *
	 * \param pipelineCommon Pipeline common implementation.
	 * \param entityData Owner entity data.
	 * \param componentData Component data which we want to represent as a model.
	 * \param usage Usage of replica.
	 * \param flags Flags to skip materials etc.
	 * \return Model replica of entity or component.
	 */
	virtual Ref< const model::Model > createModel(
		editor::IPipelineCommon* pipelineCommon,
		const world::EntityData* entityData,
		const world::IEntityComponentData* componentData,
		Usage usage,
		uint32_t flags) const = 0;
};

}

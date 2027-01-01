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
#include "Core/Guid.h"
#include "Core/Math/Aabb3.h"
#include "Core/Object.h"
#include "Core/Ref.h"

#include <string>

namespace traktor::editor
{

class IPipelineBuilder;
class IPipelineCommon;
class IPipelineDepends;
class IPipelineSettings;

}

namespace traktor::world
{

class BillboardComponentData;
class EntityData;
class EntityReplicatorCache;

}

namespace traktor::scene
{

/*! Build billboards of entities with a HLOD component.
 * \ingroup Scene
 */
class EntityStreamingBillboardBuilder : public Object
{
	T_RTTI_CLASS;

public:
	bool create(const editor::IPipelineSettings* settings);

	/*! Add shader and texture pipeline used by billboards. */
	void addDependencies(editor::IPipelineDepends* pipelineDepends) const;

	/*! World space bounding box of entity and its children, from models of entity replicators. */
	Aabb3 calculateBoundingBox(
		editor::IPipelineCommon* pipelineCommon,
		const world::EntityData* entityData,
		bool visualOnly,
		SmallMap< uint32_t, Aabb3 >& inoutModelBoundingBoxes
	) const;

	/*! Entity, in its own space and without identity, which billboard is rendered from; null if entity has no HLOD component. */
	Ref< const world::EntityData > createSource(editor::IPipelineCommon* pipelineCommon, const world::EntityData* entityData) const;

	/*! Build atlas textures of source entity; returned billboard has no instances. */
	Ref< world::BillboardComponentData > build(
		editor::IPipelineBuilder* pipelineBuilder,
		const world::EntityData* sourceEntityData,
		const std::wstring& name,
		SmallMap< uint32_t, Aabb3 >& inoutModelBoundingBoxes
	) const;

	/*! Resolve entity data referenced by external entity; non external entity is returned as is. */
	static Ref< const world::EntityData > resolveEntity(editor::IPipelineCommon* pipelineCommon, const world::EntityData* entityData);

	/*! Id of generated billboard texture or entity from hash of its source. */
	static Guid billboardId(const Guid& seed, uint32_t hash);

	/*! Id of output instance which hold billboard of an entity instance, when target is editor. */
	static Guid previewId(const Guid& entityDataId);

private:
	Ref< world::EntityReplicatorCache > m_entityReplicatorCache;
};

}

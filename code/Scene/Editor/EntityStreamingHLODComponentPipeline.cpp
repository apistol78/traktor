/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/EntityStreamingHLODComponentPipeline.h"

#include "Core/Settings/PropertyBoolean.h"
#include "Database/Instance.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineSettings.h"
#include "Scene/Editor/EntityStreamingBillboardBuilder.h"
#include "Scene/Editor/EntityStreamingHLODComponentData.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/EntityData.h"

namespace traktor::scene
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.scene.EntityStreamingHLODComponentPipeline", 1, EntityStreamingHLODComponentPipeline, world::EntityPipeline)

bool EntityStreamingHLODComponentPipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	if (!world::EntityPipeline::create(settings, database))
		return false;

	if (settings->getPropertyIncludeHash< bool >(L"Pipeline.TargetEditor", false))
	{
		m_billboardBuilder = new EntityStreamingBillboardBuilder();
		if (!m_billboardBuilder->create(settings))
			return false;
	}

	return true;
}

void EntityStreamingHLODComponentPipeline::destroy()
{
	m_billboardBuilder = nullptr;
	world::EntityPipeline::destroy();
}

TypeInfoSet EntityStreamingHLODComponentPipeline::getAssetTypes() const
{
	return makeTypeInfoSet< EntityStreamingHLODComponentData >();
}

bool EntityStreamingHLODComponentPipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid
) const
{
	if (m_billboardBuilder)
		m_billboardBuilder->addDependencies(pipelineDepends);
	return true;
}

Ref< ISerializable > EntityStreamingHLODComponentPipeline::buildProduct(
	editor::IPipelineBuilder* pipelineBuilder,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const Object* buildParams
) const
{
	if (!m_billboardBuilder || !sourceInstance)
		return nullptr;

	// Owner is partially built, thus billboard is built from source; only root entity of an instance has a billboard.
	const world::EntityData* ownerEntityData = mandatory_non_null_type_cast< const world::EntityData* >(buildParams);
	Ref< const world::EntityData > entityData = pipelineBuilder->getObjectReadOnly< world::EntityData >(sourceInstance->getGuid());
	if (!entityData || entityData->getId() != ownerEntityData->getId())
		return nullptr;

	Ref< const world::EntityData > sourceEntityData = m_billboardBuilder->createSource(pipelineBuilder, entityData);
	if (!sourceEntityData)
		return nullptr;

	SmallMap< uint32_t, Aabb3 > modelBoundingBoxes;
	Ref< world::BillboardComponentData > billboardComponentData = m_billboardBuilder->build(pipelineBuilder, sourceEntityData, entityData->getName(), modelBoundingBoxes);
	if (!billboardComponentData)
		return nullptr;

	// Scene editor read billboard from its own instance as component is removed from built entity.
	const Guid outputGuid = EntityStreamingBillboardBuilder::previewId(sourceInstance->getGuid());
	Ref< db::Instance > outputInstance = pipelineBuilder->createOutputInstance(L"Generated/" + outputGuid.format(), outputGuid);
	if (outputInstance)
	{
		outputInstance->setObject(billboardComponentData);
		outputInstance->commit();
	}

	return nullptr;
}

}

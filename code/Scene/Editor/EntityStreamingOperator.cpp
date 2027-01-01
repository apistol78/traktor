/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/EntityStreamingOperator.h"

#include "Core/Log/Log.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/RfmObject.h"
#include "Core/Reflection/RfpMemberType.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Render/ITexture.h"
#include "Render/Shader.h"
#include "Scene/Editor/EntityStreamingBillboardBuilder.h"
#include "Scene/Editor/EntityStreamingOperationData.h"
#include "Scene/Editor/SceneAsset.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/Entity/EntityStreamingComponentData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/Entity/PropertyEntityReference.h"
#include "World/EntityData.h"

#include <cmath>

namespace traktor::scene
{
namespace
{

const Guid c_billboardEntitySeed(L"{62658050-61A0-42DB-B19A-6B86F40EF839}");

/*! Collect id of every entity referenced through an entity property. */
void collectReferencedEntities(const ISerializable* object, SmallSet< Guid >& outIds, SmallSet< const ISerializable* >& visited)
{
	if (object == nullptr || !visited.insert(object))
		return;

	if (auto reference = dynamic_type_cast< const world::PropertyEntityReference* >(object))
	{
		if (reference->getEntityId().isNotNull())
			outIds.insert(reference->getEntityId());
		return;
	}

	Ref< Reflection > reflection = Reflection::create(object);
	if (!reflection)
		return;

	RefArray< ReflectionMember > objectMembers;
	reflection->findMembers(RfpMemberType(type_of< RfmObject >()), objectMembers);
	for (const ReflectionMember* member : objectMembers)
		collectReferencedEntities(static_cast< const RfmObject* >(member)->get(), outIds, visited);
}

/*! Entity, or any of its children, referenced through an entity property. */
bool isReferenced(editor::IPipelineCommon* pipelineCommon, const world::EntityData* entityData, const SmallSet< Guid >& referencedIds)
{
	if (referencedIds.find(entityData->getId()) != referencedIds.end())
		return true;

	Ref< const world::EntityData > resolvedEntityData = EntityStreamingBillboardBuilder::resolveEntity(pipelineCommon, entityData);
	if (!resolvedEntityData)
		return false;

	if (auto groupComponentData = resolvedEntityData->getComponent< world::GroupComponentData >())
	{
		for (auto child : groupComponentData->getEntityData())
			if (child && isReferenced(pipelineCommon, child, referencedIds))
				return true;
	}

	return false;
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.scene.EntityStreamingOperator", 0, EntityStreamingOperator, ISceneOperator)

bool EntityStreamingOperator::create(const editor::IPipelineSettings* settings)
{
	m_targetEditor = settings->getPropertyIncludeHash< bool >(L"Pipeline.TargetEditor", false);

	if (!m_targetEditor)
	{
		m_billboardBuilder = new EntityStreamingBillboardBuilder();
		if (!m_billboardBuilder->create(settings))
			return false;
	}

	return true;
}

void EntityStreamingOperator::destroy()
{
	m_billboardBuilder = nullptr;
}

TypeInfoSet EntityStreamingOperator::getOperatorTypes() const
{
	return makeTypeInfoSet< EntityStreamingOperationData >();
}

void EntityStreamingOperator::addDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const ISerializable* operatorData) const
{
	// Shader and texture pipeline of generated billboards.
	if (!m_targetEditor)
		m_billboardBuilder->addDependencies(pipelineDepends);
}

bool EntityStreamingOperator::transform(
	const TransformContext& context,
	const ISerializable* operatorData,
	SceneAsset* inoutSceneAsset)
{
	return true;
}

bool EntityStreamingOperator::build(
	editor::IPipelineBuilder* pipelineBuilder,
	const ISerializable* operatorData,
	const db::Instance* sourceInstance,
	SceneAsset* inoutSceneAsset,
	bool rebuild) const
{
	const auto data = mandatory_non_null_type_cast< const EntityStreamingOperationData* >(operatorData);

	// Do nothing in case editor is the target; streaming is not supported in editor.
	if (m_targetEditor)
		return true;

	// Referenced entities must always be present in world.
	SmallSet< Guid > referencedIds;
	SmallSet< const ISerializable* > visited;
	collectReferencedEntities(inoutSceneAsset, referencedIds, visited);

	SmallMap< uint32_t, Aabb3 > modelBoundingBoxes;
	RefArray< world::EntityData > entityData;
	AlignedVector< Aabb3 > boundingBoxes;
	for (auto layer : inoutSceneAsset->getLayers())
	{
		if (!layer || !layer->getState().visible || layer->getState().dynamic || layer->getState().resident)
			continue;
		if (auto groupComponentData = layer->getComponent< world::GroupComponentData >())
			harvestEntities(pipelineBuilder, groupComponentData, referencedIds, modelBoundingBoxes, entityData, boundingBoxes);
	}
	if (entityData.empty())
		return true;

	// Group entities into grid cells by center of their bounding box; billboards stand in for entities beyond load distance.
	const float cellSize = data->getCellSize();
	SmallMap< std::pair< int32_t, int32_t >, world::EntityStreamingComponentData::Cell > cells;
	SmallMap< std::pair< std::pair< int32_t, int32_t >, uint32_t >, AlignedVector< Transform > > cellBillboards;
	SmallMap< uint32_t, Ref< const world::BillboardComponentData > > billboards;
	int32_t billboardCount = 0;
	for (size_t i = 0; i < entityData.size(); ++i)
	{
		const Vector4 center = boundingBoxes[i].getCenter();
		const auto cellKey = std::make_pair((int32_t)std::floor((float)center.x() / cellSize), (int32_t)std::floor((float)center.z() / cellSize));

		auto& cell = cells[cellKey];
		cell.boundingBox.contain(boundingBoxes[i]);
		cell.entityData.push_back(entityData[i]);

		// Entities of same source share billboard.
		Ref< const world::EntityData > sourceEntityData = m_billboardBuilder->createSource(pipelineBuilder, entityData[i]);
		if (!sourceEntityData)
			continue;

		const uint32_t billboardHash = DeepHash(sourceEntityData).get();
		auto it = billboards.find(billboardHash);
		if (it == billboards.end())
		{
			billboards[billboardHash] = m_billboardBuilder->build(pipelineBuilder, sourceEntityData, entityData[i]->getName(), modelBoundingBoxes);
			it = billboards.find(billboardHash);
		}
		if (it->second)
		{
			cellBillboards[std::make_pair(cellKey, billboardHash)].push_back(entityData[i]->getTransform());
			++billboardCount;
		}
	}

	// Billboards of a cell sharing atlas are merged into a single entity.
	for (const auto& it : cellBillboards)
	{
		const auto& [cellKey, billboardHash] = it.first;
		const world::BillboardComponentData* billboard = billboards[billboardHash];

		Ref< world::EntityData > billboardEntityData = new world::EntityData();
		billboardEntityData->setId(EntityStreamingBillboardBuilder::billboardId(c_billboardEntitySeed, billboardHash).permutation(((uint32_t)cellKey.first << 16) | ((uint32_t)cellKey.second & 0xffff)));
		billboardEntityData->setComponent(new world::BillboardComponentData(
			billboard->getShader(),
			billboard->getAlbedoTexture(),
			billboard->getNormalTexture(),
			billboard->getDepthTexture(),
			billboard->getAngles(),
			billboard->getElevations(),
			billboard->getElevationFrom(),
			billboard->getElevationTo(),
			billboard->getSize(),
			billboard->getOffset(),
			it.second));
		cells[cellKey].hlodEntityData.push_back(billboardEntityData);
	}

	AlignedVector< world::EntityStreamingComponentData::Cell > outputCells;
	for (const auto& it : cells)
		outputCells.push_back(it.second);

	Ref< world::EntityStreamingComponentData > entityStreamingComponentData = new world::EntityStreamingComponentData();
	entityStreamingComponentData->setLoadDistance(data->getLoadDistance());
	entityStreamingComponentData->setUnloadDistance(std::max(data->getUnloadDistance(), data->getLoadDistance()));
	entityStreamingComponentData->setHlodLoadDistance(data->getHlodLoadDistance());
	entityStreamingComponentData->setHlodUnloadDistance(std::max(data->getHlodUnloadDistance(), data->getHlodLoadDistance()));
	entityStreamingComponentData->setCells(outputCells);
	inoutSceneAsset->setWorldComponent(entityStreamingComponentData);

	log::info << L"Entity streaming; " << (int32_t)entityData.size() << L" entities, " << billboardCount << L" billboards as " << (int32_t)cellBillboards.size() << L" entities, in " << (int32_t)outputCells.size() << L" cells." << Endl;
	return true;
}

void EntityStreamingOperator::harvestEntities(
	editor::IPipelineCommon* pipelineCommon,
	world::GroupComponentData* groupComponentData,
	const SmallSet< Guid >& referencedIds,
	SmallMap< uint32_t, Aabb3 >& inoutModelBoundingBoxes,
	RefArray< world::EntityData >& outEntityData,
	AlignedVector< Aabb3 >& outBoundingBoxes) const
{
	const RefArray< world::EntityData > children = groupComponentData->getEntityData();
	for (auto child : children)
	{
		if (!child || !child->getState().visible || child->getState().dynamic || child->getState().resident)
			continue;

		// Groups without components of their own are split so children stream individually.
		auto childGroupComponentData = child->getComponent< world::GroupComponentData >();
		if (childGroupComponentData != nullptr && child->getComponents().size() == 1)
		{
			harvestEntities(pipelineCommon, childGroupComponentData, referencedIds, inoutModelBoundingBoxes, outEntityData, outBoundingBoxes);
			continue;
		}

		// Entities without geometry, such as lights or scripts, cannot be measured and are kept.
		const Aabb3 boundingBox = m_billboardBuilder->calculateBoundingBox(pipelineCommon, child, false, inoutModelBoundingBoxes);
		if (boundingBox.empty() || isReferenced(pipelineCommon, child, referencedIds))
		{
			if (childGroupComponentData)
				harvestEntities(pipelineCommon, childGroupComponentData, referencedIds, inoutModelBoundingBoxes, outEntityData, outBoundingBoxes);
			continue;
		}

		groupComponentData->removeEntityData(child);
		outEntityData.push_back(child);
		outBoundingBoxes.push_back(boundingBox);
	}
}

}

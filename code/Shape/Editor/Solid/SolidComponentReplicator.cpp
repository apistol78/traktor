/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Shape/Editor/Solid/SolidComponentReplicator.h"

#include "Core/Serialization/DeepHash.h"
#include "Database/Database.h"
#include "Editor/IPipelineCommon.h"
#include "Mesh/Editor/MeshAsset.h"
#include "Mesh/MeshComponentData.h"
#include "Model/Model.h"
#include "Model/Operations/Boolean.h"
#include "Model/Operations/CleanDegenerate.h"
#include "Model/Operations/MergeCoplanarAdjacents.h"
#include "Model/Operations/Transform.h"
#include "Physics/Editor/MeshAsset.h"
#include "Physics/MeshShapeDesc.h"
#include "Physics/StaticBodyDesc.h"
#include "Physics/World/RigidBodyComponentData.h"
#include "Shape/Editor/Solid/IShape.h"
#include "Shape/Editor/Solid/PrimitiveComponentData.h"
#include "Shape/Editor/Solid/SolidComponentData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"

namespace traktor::shape
{
//		namespace
//		{
//
// void associateMaterials(
//	db::Database* database,
//	model::Model* model,
//	const SmallMap< int32_t, Guid >& materialMap
//)
//{
//	uint32_t tc = model->addUniqueTexCoordChannel(L"UVMap");
//
//	AlignedVector< model::Material > materials = model->getMaterials();
//	for (const auto& m : materialMap)
//	{
//		if (m.first >= materials.size())
//			continue;
//
//		Ref< Material > sm = database->getObjectReadOnly< Material >(m.second);
//		if (!sm)
//			continue;
//
//		auto& material = materials[m.first];
//		sm->prepareMaterial(tc, material);
//	}
//	model->setMaterials(materials);
//}
//
//		}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.shape.SolidComponentReplicator", 0, SolidComponentReplicator, world::IEntityReplicator)

bool SolidComponentReplicator::create(const editor::IPipelineSettings* settings)
{
	return true;
}

TypeInfoSet SolidComponentReplicator::getSupportedTypes() const
{
	return makeTypeInfoSet< SolidComponentData >();
}

uint32_t SolidComponentReplicator::calculateHash(
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	DeepHash hash(componentData);

	for (auto entityComponentData : entityData->getComponents())
		if (entityComponentData)
			hash.append(entityComponentData);

	return hash.get();
}

RefArray< const world::IEntityComponentData > SolidComponentReplicator::getDependentComponents(
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData) const
{
	RefArray< const world::IEntityComponentData > dependentComponentData;
	dependentComponentData.push_back(componentData);
	return dependentComponentData;
}

Ref< const model::Model > SolidComponentReplicator::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData,
	Usage usage,
	uint32_t flags) const
{
	const SolidComponentData* solidComponentData = mandatory_non_null_type_cast< const SolidComponentData* >(componentData);

	auto group = entityData->getComponent< world::GroupComponentData >();
	if (!group)
		return nullptr;

	// Get all primitive entities with shape.
	RefArray< const world::EntityData > primitiveEntityDatas;
	for (auto entityData : group->getEntityData())
		if (entityData->getComponent< PrimitiveComponentData >() != nullptr)
			primitiveEntityDatas.push_back(entityData);

	// Merge all primitives.
	model::Model current;

	auto it = primitiveEntityDatas.begin();
	if (it != primitiveEntityDatas.end())
	{
		const world::EntityData* firstEntityData = *it;
		const PrimitiveComponentData* firstPrimitiveComponentData = firstEntityData->getComponent< PrimitiveComponentData >();

		auto model = firstPrimitiveComponentData->getShape()->createModel();
		if (!model)
			return nullptr;

		// associateMaterials(
		//	pipelineBuilder->getSourceDatabase(),
		//	model,
		//	(*it)->getMaterials()
		//);

		current = *model;
		current.apply(model::Transform(firstEntityData->getTransform().toMatrix44()));

		for (++it; it != primitiveEntityDatas.end(); ++it)
		{
			const world::EntityData* entityData = *it;
			const PrimitiveComponentData* primitiveComponentData = entityData->getComponent< PrimitiveComponentData >();

			auto other = primitiveComponentData->getShape()->createModel();
			if (!other)
				continue;

			// associateMaterials(
			//	pipelineBuilder->getSourceDatabase(),
			//	other,
			//	(*it)->getMaterials()
			//);

			model::Model result;

			switch (primitiveComponentData->getOperation())
			{
			case BooleanOperation::Union:
				{
					result.apply(model::Boolean(
						current,
						Transform::identity(),
						*other,
						entityData->getTransform(),
						model::Boolean::BoUnion));
				}
				break;

			case BooleanOperation::Intersection:
				{
					result.apply(model::Boolean(
						current,
						Transform::identity(),
						*other,
						entityData->getTransform(),
						model::Boolean::BoIntersection));
				}
				break;

			case BooleanOperation::Difference:
				{
					result.apply(model::Boolean(
						current,
						Transform::identity(),
						*other,
						entityData->getTransform(),
						model::Boolean::BoDifference));
				}
				break;
			}

			current = std::move(result);
			current.apply(model::CleanDegenerate());
			current.apply(model::MergeCoplanarAdjacents());
		}
	}

	current.apply(model::Transform(entityData->getTransform().inverse().toMatrix44()));

	return new model::Model(current);
}

}

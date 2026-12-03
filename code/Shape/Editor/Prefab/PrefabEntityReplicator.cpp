/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Shape/Editor/Prefab/PrefabEntityReplicator.h"

#include "Core/Io/FileSystem.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyObject.h"
#include "Core/Settings/PropertyString.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineSettings.h"
#include "Mesh/Editor/MeshAsset.h"
#include "Mesh/MeshComponentData.h"
#include "Model/Model.h"
#include "Model/ModelCache.h"
#include "Model/ModelFormat.h"
#include "Model/Operations/MergeModel.h"
#include "Model/Operations/Transform.h"
#include "Physics/Editor/MeshAsset.h"
#include "Physics/MeshShapeDesc.h"
#include "Physics/StaticBodyDesc.h"
#include "Physics/World/RigidBodyComponentData.h"
#include "Render/Editor/Shader/ShaderGraph.h"
#include "Render/Editor/Shader/ShaderGraphPreview.h"
#include "Render/Editor/Texture/TextureSet.h"
#include "Shape/Editor/Prefab/PrefabComponentData.h"
#include "World/Editor/Traverser.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"

namespace traktor::shape
{
namespace
{

const Guid c_shapeMeshAssetSeed(L"{FEC54BB1-1F55-48F5-AB87-58FE1712C42D}");

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.shape.PrefabEntityReplicator", 2, PrefabEntityReplicator, world::IEntityReplicator)

bool PrefabEntityReplicator::create(const editor::IPipelineSettings* settings)
{
	m_assetPath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.AssetPath");
	m_modelCachePath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.ModelCache.Path");
	return true;
}

TypeInfoSet PrefabEntityReplicator::getSupportedTypes() const
{
	return makeTypeInfoSet< PrefabComponentData >();
}

uint32_t PrefabEntityReplicator::calculateHash(
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	DeepHash hash(componentData);

	for (auto entityComponentData : entityData->getComponents())
		if (entityComponentData)
			hash.append(entityComponentData);

	return hash.get();
}

RefArray< const world::IEntityComponentData > PrefabEntityReplicator::getDependentComponents(
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	// We do not include PrefabComponent since it's not relevant for generating models.
	RefArray< const world::IEntityComponentData > dependentComponentData;
	if (auto groupComponent = entityData->getComponent< world::GroupComponentData >())
		dependentComponentData.push_back(groupComponent);
	return dependentComponentData;
}

Ref< const model::Model > PrefabEntityReplicator::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData,
	Usage usage,
	uint32_t flags) const
{
	if (usage == Usage::Visual)
		return createVisualModel(pipelineCommon, entityData, componentData);
	else if (usage == Usage::Collision)
		return createCollisionModel(pipelineCommon, entityData, componentData);
	else
		return nullptr;
}

Ref< const model::Model > PrefabEntityReplicator::createVisualModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	const world::GroupComponentData* groupComponentData = entityData->getComponent< world::GroupComponentData >();
	if (!groupComponentData)
		return nullptr;

	RefArray< model::Model > models;
	SmallMap< std::wstring, Guid > materialShaders;

	// Collect all models from prefab component.
	world::Traverser::visit(groupComponentData, [&](const world::EntityData* inEntityData) -> world::Traverser::Result {
		// Dynamic layers do not get included in prefab.
		if (!inEntityData->getState().visible || inEntityData->getState().dynamic)
			return world::Traverser::Result::Skip;

		if (auto meshComponentData = inEntityData->getComponent< mesh::MeshComponentData >())
		{
			Ref< const mesh::MeshAsset > meshAsset = pipelineCommon->getObjectReadOnly< mesh::MeshAsset >(
				meshComponentData->getMesh());
			if (!meshAsset)
			{
				log::error << L"Prefab failed; unable to read mesh asset \"" << Guid(meshComponentData->getMesh()).format() << L"\"." << Endl;
				return world::Traverser::Result::Failed;
			}

			// Load the model references by the mesh asset.
			const Path filePath = FileSystem::getInstance().getAbsolutePath(Path(m_assetPath) + meshAsset->getFileName());
			Ref< model::Model > model = model::ModelCache::getInstance().getMutable(m_modelCachePath, filePath, meshAsset->getImportFilter());
			if (!model)
			{
				log::error << L"Prefab failed; unable to read model \"" << filePath.getPathName() << L"\"." << Endl;
				return world::Traverser::Result::Failed;
			}

			// Transform model into world space.
			model->apply(model::Transform(
				translate(meshAsset->getOffset()) *
				scale(meshAsset->getScaleFactor())));
			model->apply(model::Transform(
				inEntityData->getTransform().toMatrix44()));

			model->clear(model::Model::CfColors | model::Model::CfJoints);
			models.push_back(model);

			// Insert material shaders.
			for (const auto& ms : meshAsset->getMaterialShaders())
				materialShaders[ms.first] = ms.second;
		}

		return world::Traverser::Result::Continue;
	});

	log::info << L"Prefab replicator collected " << models.size() << L" models to be merged." << Endl;

	// Create merged model.
	Ref< model::Model > outputModel = new model::Model();
	for (auto mdl : models)
		outputModel->apply(model::MergeModel(*mdl, Transform::identity(), 0.001f));

	outputModel->apply(model::Transform(
		entityData->getTransform().inverse().toMatrix44()));

	// Bind texture references in material maps.
	for (auto& material : outputModel->getMaterials())
	{
		const auto it = materialShaders.find(material.getName());
		if (it != materialShaders.end())
		{
			const Ref< const render::ShaderGraph > materialShaderGraph = pipelineCommon->getObjectReadOnly< render::ShaderGraph >(it->second);
			if (!materialShaderGraph)
				continue;

			Ref< const drawing::Image > image = render::ShaderGraphPreview(m_assetPath, pipelineCommon->getSourceDatabase()).generate(materialShaderGraph, 128, 128);
			if (!image)
				continue;

			auto diffuseMap = material.getDiffuseMap();
			diffuseMap.image = image;
			material.setDiffuseMap(diffuseMap);
		}
	}

	// Create a mesh asset; used by bake pipeline to set appropriate materials.
	Ref< mesh::MeshAsset > outputMeshAsset = new mesh::MeshAsset();
	outputMeshAsset->setMeshType(mesh::MeshAsset::MeshType::Static);
	outputMeshAsset->setMaterialShaders(materialShaders);
	outputModel->setProperty< PropertyObject >(type_name(outputMeshAsset), outputMeshAsset);

	return outputModel;
}

Ref< const model::Model > PrefabEntityReplicator::createCollisionModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	const world::IEntityComponentData* componentData) const
{
	const world::GroupComponentData* groupComponentData = entityData->getComponent< world::GroupComponentData >();
	if (!groupComponentData)
		return nullptr;

	RefArray< model::Model > models;
	SmallMap< std::wstring, Guid > materialPhysics;
	SmallSet< resource::Id< physics::CollisionSpecification > > collisionGroup;
	SmallSet< resource::Id< physics::CollisionSpecification > > collisionMask;
	float friction = 0.0f;
	float restitution = 0.0f;
	float margin = 0.0f;

	// Collect all models from prefab component.
	world::Traverser::visit(groupComponentData, [&](const world::EntityData* inEntityData) -> world::Traverser::Result {
		// Dynamic layers do not get included in prefab.
		if (!inEntityData->getState().visible || inEntityData->getState().dynamic)
			return world::Traverser::Result::Skip;

		if (auto rigidBodyComponentData = inEntityData->getComponent< physics::RigidBodyComponentData >())
		{
			auto bodyDesc = dynamic_type_cast< const physics::StaticBodyDesc* >(rigidBodyComponentData->getBodyDesc());
			if (!bodyDesc)
				return world::Traverser::Result::Continue;

			auto meshShape = dynamic_type_cast< const physics::MeshShapeDesc* >(rigidBodyComponentData->getBodyDesc()->getShape());
			if (!meshShape)
				return world::Traverser::Result::Continue;

			Ref< const physics::MeshAsset > meshAsset = pipelineCommon->getObjectReadOnly< physics::MeshAsset >(meshShape->getMesh());
			if (!meshAsset)
			{
				log::error << L"Prefab failed; unable to read collision mesh \"" << Guid(meshShape->getMesh()).format() << L"\"." << Endl;
				return world::Traverser::Result::Failed;
			}

			// Load the model references by the mesh asset.
			const Path filePath = FileSystem::getInstance().getAbsolutePath(Path(m_assetPath) + meshAsset->getFileName());
			Ref< model::Model > shapeModel = model::ModelCache::getInstance().getMutable(m_modelCachePath, filePath, meshAsset->getImportFilter());
			if (!shapeModel)
			{
				log::error << L"Prefab failed; unable to read collision model \"" << filePath.getPathName() << L"\"." << Endl;
				return world::Traverser::Result::Failed;
			}

			// Transform model into world space.
			shapeModel->apply(model::Transform(
				inEntityData->getTransform().toMatrix44()));

			models.push_back(shapeModel);

			collisionGroup.insert(meshShape->getCollisionGroup().begin(), meshShape->getCollisionGroup().end());
			collisionMask.insert(meshShape->getCollisionMask().begin(), meshShape->getCollisionMask().end());

			for (auto it : meshAsset->getMaterials())
				materialPhysics[it.first] = it.second;

			friction += bodyDesc->getFriction();
			restitution += bodyDesc->getRestitution();
			margin = std::max(margin, meshAsset->getMargin());
		}

		return world::Traverser::Result::Continue;
	});

	if (models.empty())
		return nullptr;

	// Use average material properties as default for physics shape.
	friction /= (float)models.size();
	restitution /= (float)models.size();

	// Create merged model.
	Ref< model::Model > outputModel = new model::Model();
	for (auto mdl : models)
		outputModel->apply(model::MergeModel(*mdl, Transform::identity(), 0.001f));

	outputModel->apply(model::Transform(
		entityData->getTransform().inverse().toMatrix44()));

	// Create shape descriptor; used by bake pipeline to set appropriate collision materials.
	Ref< physics::MeshAsset > outputShapeMeshAsset = new physics::MeshAsset();
	outputShapeMeshAsset->setCalculateConvexHull(false);
	outputShapeMeshAsset->setMargin(margin);
	outputShapeMeshAsset->setMaterials(materialPhysics);
	outputModel->setProperty< PropertyObject >(type_name(outputShapeMeshAsset), outputShapeMeshAsset);

	Ref< physics::ShapeDesc > outputShapeDesc = new physics::ShapeDesc();
	outputShapeDesc->setCollisionGroup(collisionGroup);
	outputShapeDesc->setCollisionMask(collisionMask);
	outputModel->setProperty< PropertyObject >(type_name(outputShapeDesc), outputShapeDesc);

	Ref< physics::StaticBodyDesc > outputBodyDesc = new physics::StaticBodyDesc();
	outputBodyDesc->setFriction(friction);
	outputBodyDesc->setRestitution(restitution);
	outputModel->setProperty< PropertyObject >(type_name(outputBodyDesc), outputBodyDesc);

	return outputModel;
}

}
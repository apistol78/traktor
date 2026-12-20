/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Mesh/Editor/MeshEntityReplicator.h"

#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyObject.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Drawing/Image.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Mesh/Editor/MeshAsset.h"
#include "Mesh/Editor/MeshAssetImporter.h"
#include "Mesh/MeshComponentData.h"
#include "Model/Model.h"
#include "Render/Editor/Shader/ShaderGraph.h"
#include "Render/Editor/Shader/ShaderGraphPreview.h"
#include "Render/Editor/Texture/TextureSet.h"
#include "World/EntityData.h"

namespace traktor::mesh
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.mesh.MeshEntityReplicator", 1, MeshEntityReplicator, world::IEntityReplicator)

bool MeshEntityReplicator::create(const editor::IPipelineSettings* settings)
{
	m_assetPath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.AssetPath");
	return true;
}

TypeInfoSet MeshEntityReplicator::getSupportedTypes() const
{
	return makeTypeInfoSet< MeshComponentData >();
}

uint32_t MeshEntityReplicator::calculateHash(
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData) const
{
	return DeepHash(componentData).get();
}

RefArray< const world::IEntityComponentData > MeshEntityReplicator::getDependentComponents(
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData) const
{
	RefArray< const world::IEntityComponentData > dependentComponentData;
	dependentComponentData.push_back(componentData);
	return dependentComponentData;
}

Ref< const model::Model > MeshEntityReplicator::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData,
	Usage usage,
	uint32_t flags) const
{
	if (usage != Usage::Visual)
		return nullptr;

	const MeshComponentData* meshComponentData = mandatory_non_null_type_cast< const MeshComponentData* >(componentData);

	// Get referenced mesh asset.
	Ref< const MeshAsset > meshAsset = pipelineCommon->getObjectReadOnly< MeshAsset >(meshComponentData->getMesh());
	if (!meshAsset)
		return nullptr;

	const bool materials = (flags & world::IEntityReplicator::Flags::SkipMaterials) == 0;

	// Read imported model.
	Ref< const db::Instance > meshAssetInstance = pipelineCommon->getSourceDatabase()->getInstance(meshComponentData->getMesh());
	Ref< model::Model > model = meshAssetInstance ? MeshAssetImporter::readModel(meshAssetInstance, materials) : nullptr;
	if (!model)
		return nullptr;

	if (materials)
	{
		// Create a mesh asset; used by bake pipeline to set appropriate materials.
		Ref< mesh::MeshAsset > outputMeshAsset = new mesh::MeshAsset();
		outputMeshAsset->setMeshType(mesh::MeshAsset::MeshType::Static);
		outputMeshAsset->setMaterialShaders(meshAsset->getMaterialShaders());

		const auto& materialShaders = meshAsset->getMaterialShaders();

		// Previews are shared by all models created by this replicator.
		Ref< render::ShaderGraphPreview > shaderGraphPreview;
		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_shaderGraphPreviewLock);
			if (!m_shaderGraphPreview)
				m_shaderGraphPreview = new render::ShaderGraphPreview(m_assetPath, pipelineCommon->getSourceDatabase());
			shaderGraphPreview = m_shaderGraphPreview;
		}

		for (auto& material : model->getMaterials())
		{
			const auto it = materialShaders.find(material.getName());
			if (it != materialShaders.end())
			{
				const Ref< const render::ShaderGraph > materialShaderGraph = pipelineCommon->getObjectReadOnly< render::ShaderGraph >(it->second);
				if (!materialShaderGraph)
					continue;

				Ref< const drawing::Image > image = shaderGraphPreview->generate(materialShaderGraph, 128, 128);
				if (!image)
					continue;

				auto diffuseMap = material.getDiffuseMap();
				diffuseMap.image = image;
				material.setDiffuseMap(diffuseMap);
			}
		}

		outputMeshAsset->setMaterialTextures(meshAsset->getMaterialTextures());
		model->setProperty< PropertyObject >(type_name< MeshAsset >(), outputMeshAsset);
	}

	return model;
}

}

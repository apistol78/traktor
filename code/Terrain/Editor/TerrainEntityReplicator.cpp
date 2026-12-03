/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/TerrainEntityReplicator.h"

#include "Core/Io/IStream.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyString.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Editor/ConvertHeightfield.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"
#include "Model/Model.h"
#include "Render/Editor/Shader/ShaderGraph.h"
#include "Render/Editor/Shader/ShaderGraphPreview.h"
#include "Terrain/Editor/TerrainAsset.h"
#include "Terrain/TerrainComponentData.h"
#include "World/IEntityComponentData.h"

namespace traktor::terrain
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.shape.TerrainEntityReplicator", 0, TerrainEntityReplicator, world::IEntityReplicator)

bool TerrainEntityReplicator::create(const editor::IPipelineSettings* settings)
{
	m_assetPath = settings->getPropertyIncludeHash< std::wstring >(L"Pipeline.AssetPath", L"");
	m_heightfieldCachePath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.HeightfieldCache.Path", L"");
	return true;
}

TypeInfoSet TerrainEntityReplicator::getSupportedTypes() const
{
	return makeTypeInfoSet< TerrainComponentData >();
}

uint32_t TerrainEntityReplicator::calculateHash(
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData) const
{
	return DeepHash(componentData).get();
}

RefArray< const world::IEntityComponentData > TerrainEntityReplicator::getDependentComponents(
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData) const
{
	RefArray< const world::IEntityComponentData > dependentComponentData;
	dependentComponentData.push_back(componentData);
	return dependentComponentData;
}

Ref< const model::Model > TerrainEntityReplicator::createModel(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* /*entityData*/,
	const world::IEntityComponentData* componentData,
	Usage usage,
	uint32_t flags) const
{
	if (usage != Usage::Visual)
		return nullptr;

	const TerrainComponentData* terrainComponentData = mandatory_non_null_type_cast< const TerrainComponentData* >(componentData);
	const resource::Id< terrain::Terrain >& terrain = terrainComponentData->getTerrain();

	Ref< const terrain::TerrainAsset > terrainAsset = pipelineCommon->getObjectReadOnly< terrain::TerrainAsset >(terrain);
	if (!terrain)
		return nullptr;

	Ref< db::Instance > heightfieldAssetInstance = pipelineCommon->getSourceDatabase()->getInstance(terrainAsset->getHeightfield());
	if (!heightfieldAssetInstance)
		return nullptr;

	Ref< const hf::HeightfieldAsset > heightfieldAsset = heightfieldAssetInstance->getObject< const hf::HeightfieldAsset >();
	if (!heightfieldAsset)
		return nullptr;

	const hf::TileStorage storage(heightfieldAssetInstance, heightfieldAsset, m_heightfieldCachePath);
	const int32_t size = storage.readSize();

	Ref< hf::Heightfield > heightfield = storage.readHeightfieldOverview(heightfieldAsset->getWorldExtent());
	if (!heightfield)
		return nullptr;

	// Same distance between vertices as with heightfield of entire terrain.
	Ref< model::Model > heightfieldModel = hf::ConvertHeightfield().convert(heightfield, std::max(64 * heightfield->getSize() / size, 1));
	if (!heightfieldModel)
		return nullptr;

	if ((flags & world::IEntityReplicator::Flags::SkipMaterials) == 0)
	{
		const uint32_t baseChannel = heightfieldModel->getTexCoordChannel(L"Base");

		Ref< const render::ShaderGraph > surfaceShader = !terrainAsset->getSurfaceShaders().empty() ? pipelineCommon->getSourceDatabase()->getObjectReadOnly< render::ShaderGraph >(terrainAsset->getSurfaceShaders().front()) : nullptr;
		if (surfaceShader)
		{
			Ref< const drawing::Image > surfaceImage = render::ShaderGraphPreview(m_assetPath, pipelineCommon->getSourceDatabase()).generate(surfaceShader, 1024, 1024);
			if (surfaceImage)
			{
				AlignedVector< model::Material > materials = heightfieldModel->getMaterials();
				materials.front().setDiffuseMap(model::Material::Map(
					L"Diffuse",
					baseChannel,
					true,
					Guid(),
					surfaceImage));
				heightfieldModel->setMaterials(materials);
			}
		}
	}

	return heightfieldModel;
}

}

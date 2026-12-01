/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/ScatterOnTerrainOperator.h"

#include "Core/Containers/AlignedVector.h"
#include "Core/Log/Log.h"
#include "Core/Math/Const.h"
#include "Core/Math/MathUtils.h"
#include "Core/Math/Quaternion.h"
#include "Core/Math/Transform.h"
#include "Core/Math/Vector4.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"
#include "Scene/Editor/SceneAsset.h"
#include "Terrain/Editor/ScatterOnTerrainOperationData.h"
#include "Terrain/Editor/TerrainAsset.h"
#include "Terrain/TerrainComponentData.h"
#include "World/Editor/Traverser.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"

#include <algorithm>
#include <cmath>

namespace traktor::terrain
{
namespace
{

const Guid c_layerIdSeed(L"{4F2B8C61-7D3E-4A95-B1C8-2E6F9A0D5B37}");
const Guid c_entityIdSeed(L"{A93D5E07-1C64-4B8F-9E2A-7F0B3C8D6E14}");

//! Position of entity already in layer, keyed by its cell.
struct Occupant
{
	int64_t cell;
	float x;
	float z;
};

uint32_t hashMix(uint32_t h)
{
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	h ^= h >> 16;
	return h;
}

//! Random value in [0, 1) of channel of cell.
float cellRandom(uint32_t seed, int32_t cellX, int32_t cellZ, uint32_t channel)
{
	const uint32_t h = hashMix(seed ^ hashMix((uint32_t)cellX ^ hashMix((uint32_t)cellZ ^ hashMix(channel + 1))));
	return (float)(h >> 8) * (1.0f / 16777216.0f);
}

//! World position of candidate of cell, always within cell.
void cellPosition(uint32_t seed, int32_t cellX, int32_t cellZ, float originX, float originZ, float spacing, float& outX, float& outZ)
{
	outX = originX + ((float)cellX + cellRandom(seed, cellX, cellZ, 0)) * spacing;
	outZ = originZ + ((float)cellZ + cellRandom(seed, cellX, cellZ, 1)) * spacing;
}

//! Identifier of entity scattered in cell; same as long as entity, attribute and spacing are the same.
Guid scatteredEntityId(const Guid& entityId, uint8_t attribute, int32_t cellX, int32_t cellZ)
{
	uint8_t d[16];
	for (int32_t i = 0; i < 16; ++i)
		d[i] = entityId[i] ^ c_entityIdSeed[i];
	for (int32_t i = 0; i < 4; ++i)
	{
		d[i] ^= (uint8_t)((uint32_t)cellX >> (i * 8));
		d[4 + i] ^= (uint8_t)((uint32_t)cellZ >> (i * 8));
	}
	d[8] ^= attribute;
	return Guid(d);
}

const world::EntityData* findTerrainInScene(scene::SceneAsset* sceneAsset)
{
	const world::EntityData* terrainEntityData = nullptr;
	for (auto layer : sceneAsset->getLayers())
	{
		if (!layer)
			continue;

		world::Traverser::visit(layer, [&](const world::EntityData* entityData) -> world::Traverser::Result {
			if (!terrainEntityData && entityData->getComponent< TerrainComponentData >() != nullptr)
				terrainEntityData = entityData;
			return world::Traverser::Result::Continue;
		});

		if (terrainEntityData)
			break;
	}
	return terrainEntityData;
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.terrain.ScatterOnTerrainOperator", 0, ScatterOnTerrainOperator, scene::ISceneOperator)

bool ScatterOnTerrainOperator::create(const editor::IPipelineSettings* settings)
{
	m_heightfieldCachePath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.HeightfieldCache.Path", L"");
	return true;
}

void ScatterOnTerrainOperator::destroy()
{
}

TypeInfoSet ScatterOnTerrainOperator::getOperatorTypes() const
{
	return makeTypeInfoSet< ScatterOnTerrainOperationData >();
}

void ScatterOnTerrainOperator::addDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const ISerializable* operatorData) const
{
	// Scattered entities are external references to entity.
	const ScatterOnTerrainOperationData* data = mandatory_non_null_type_cast< const ScatterOnTerrainOperationData* >(operatorData);
	pipelineDepends->addDependency(data->getEntity(), editor::PdfBuild);
}

bool ScatterOnTerrainOperator::isGeometricTransform() const
{
	return true;
}

bool ScatterOnTerrainOperator::transform(
	const scene::ISceneOperator::TransformContext& context,
	const ISerializable* operatorData,
	scene::SceneAsset* inoutSceneAsset) const
{
	const ScatterOnTerrainOperationData* data = mandatory_non_null_type_cast< const ScatterOnTerrainOperationData* >(operatorData);

	const Guid& entityId = data->getEntity();
	const int32_t count = data->getCount();
	if (entityId.isNull() || count <= 0)
		return true;

	Ref< const world::EntityData > entityData = context.getObjectReadOnly< world::EntityData >(entityId);
	if (!entityData)
	{
		log::warning << L"ScatterOnTerrain; unable to read entity " << entityId.format() << L", nothing scattered." << Endl;
		return true;
	}

	const world::EntityData* terrainEntityData = findTerrainInScene(inoutSceneAsset);
	if (!terrainEntityData)
	{
		log::warning << L"ScatterOnTerrain; no terrain found in scene, nothing scattered." << Endl;
		return true;
	}

	const Guid terrainId = terrainEntityData->getComponent< TerrainComponentData >()->getTerrain();

	Ref< const TerrainAsset > terrainAsset = context.getObjectReadOnly< TerrainAsset >(terrainId);
	if (!terrainAsset)
		return true;

	Ref< db::Instance > heightfieldInstance = context.getSourceDatabase()->getInstance(terrainAsset->getHeightfield());
	if (!heightfieldInstance)
		return true;

	Ref< const hf::HeightfieldAsset > heightfieldAsset = heightfieldInstance->getObject< const hf::HeightfieldAsset >();
	if (!heightfieldAsset)
		return true;

	const Vector4& worldExtent = heightfieldAsset->getWorldExtent();
	const hf::TileStorage storage(heightfieldInstance, heightfieldAsset, m_heightfieldCachePath);
	const bool tiled = (heightfieldAsset->getTileCount() > 0);
	const int32_t tileCount = std::max(heightfieldAsset->getTileCount(), 1);
	const uint8_t attribute = (uint8_t)clamp(data->getAttribute(), 0, hf::Heightfield::MaxAttributes - 1);
	const float spacing = std::max(data->getSpacing(), 1.0f);

	const float originX = -worldExtent.x() * 0.5f;
	const float originZ = -worldExtent.z() * 0.5f;
	const float tileWorldX = worldExtent.x() / tileCount;
	const float tileWorldZ = worldExtent.z() / tileCount;
	const int32_t cellsX = (int32_t)std::ceil(worldExtent.x() / spacing);
	const int32_t cellsZ = (int32_t)std::ceil(worldExtent.z() / spacing);

	// Candidates depend on entity and attribute so other scatterings don't pick same positions.
	Murmur3 hash;
	hash.begin();
	hash.feedBuffer((const uint8_t*)entityId, 16);
	hash.feedBuffer(&attribute, 1);
	hash.end();
	const uint32_t seed = hash.get();

	// Candidates only change with heightfield and parameters, thus kept from last scattering.
	const Guid heightfieldId = heightfieldInstance->getGuid();
	const uint32_t heightfieldHash = DeepHash(heightfieldAsset).get();
	const uint32_t heightfieldStamp = storage.readStamp(0, 0, tileCount - 1, tileCount - 1);
	hash.begin();
	hash.feedBuffer((const uint8_t*)heightfieldId, 16);
	hash.feedBuffer(&heightfieldHash, sizeof(heightfieldHash));
	hash.feedBuffer(&heightfieldStamp, sizeof(heightfieldStamp));
	hash.feedBuffer(&seed, sizeof(seed));
	hash.feedBuffer(&spacing, sizeof(spacing));
	hash.end();
	const uint32_t candidatesHash = hash.get();

	AlignedVector< Candidate > candidates;
	bool haveCandidates = false;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_candidatesLock);
		const auto it = m_candidates.find(seed);
		if (it != m_candidates.end() && it->second.hash == candidatesHash)
		{
			candidates = it->second.candidates;
			haveCandidates = true;
		}
	}

	if (!haveCandidates)
	{
		// Tiles are read sequentially since transform might run in a job.
		for (int32_t tz = 0; tz < tileCount; ++tz)
		{
			for (int32_t tx = 0; tx < tileCount; ++tx)
			{
				Ref< hf::Heightfield > heightfield = tiled ? storage.readHeightfieldTile(worldExtent, tx, tz, 1) : storage.readHeightfield(worldExtent);
				if (!heightfield)
				{
					log::error << L"ScatterOnTerrain; unable to read heightfield tile " << tx << L", " << tz << L"." << Endl;
					return false;
				}

				if (!heightfield->haveAttribute(attribute))
					continue;

				// Each candidate belongs to the tile it's positioned in.
				const float x0 = originX + tx * tileWorldX;
				const float x1 = originX + (tx + 1) * tileWorldX;
				const float z0 = originZ + tz * tileWorldZ;
				const float z1 = originZ + (tz + 1) * tileWorldZ;

				const int32_t cx0 = std::max((int32_t)std::floor((x0 - originX) / spacing), 0);
				const int32_t cx1 = std::min((int32_t)std::ceil((x1 - originX) / spacing), cellsX);
				const int32_t cz0 = std::max((int32_t)std::floor((z0 - originZ) / spacing), 0);
				const int32_t cz1 = std::min((int32_t)std::ceil((z1 - originZ) / spacing), cellsZ);

				for (int32_t cz = cz0; cz < cz1; ++cz)
				{
					for (int32_t cx = cx0; cx < cx1; ++cx)
					{
						float x, z;
						cellPosition(seed, cx, cz, originX, originZ, spacing, x, z);
						if (x < x0 || x >= x1 || z < z0 || z >= z1)
							continue;

						const float density = heightfield->getWorldAttributeDensity(x, z, attribute);
						if (density <= 0.0f || !heightfield->getWorldCut(x, z))
							continue;

						candidates.push_back({ cellRandom(seed, cx, cz, 2) / density, heightfield->getWorldHeight(x, z), cx, cz });
					}
				}
			}
		}

		std::sort(candidates.begin(), candidates.end(), [](const Candidate& lh, const Candidate& rh) {
			if (lh.key != rh.key)
				return lh.key < rh.key;
			if (lh.cellZ != rh.cellZ)
				return lh.cellZ < rh.cellZ;
			return lh.cellX < rh.cellX;
		});

		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_candidatesLock);
		CachedCandidates& cached = m_candidates[seed];
		cached.hash = candidatesHash;
		cached.candidates = candidates;
	}

	// Find, or create, layer which entities are added to.
	RefArray< world::EntityData > layers = inoutSceneAsset->getLayers();
	world::EntityData* layer = nullptr;
	for (auto it : layers)
	{
		if (it && it->getName() == data->getLayer())
		{
			layer = it;
			break;
		}
	}
	if (!layer)
	{
		Ref< world::EntityData > layerEntityData = new world::EntityData();
		layerEntityData->setId(c_layerIdSeed.permutation(entityId));
		layerEntityData->setName(data->getLayer());
		layers.push_back(layerEntityData);
		inoutSceneAsset->setLayers(layers);
		layer = layerEntityData;
	}

	world::GroupComponentData* group = layer->getComponent< world::GroupComponentData >();
	if (!group)
	{
		group = new world::GroupComponentData();
		layer->setComponent(group);
	}

	// Entities already in layer, such as hand placed or scattered by earlier operations, keep their space.
	AlignedVector< Occupant > occupants;
	for (auto occupant : group->getEntityData())
	{
		if (!occupant)
			continue;

		const Vector4 p = occupant->getTransform().translation();
		const int32_t cx = (int32_t)std::floor((p.x() - originX) / spacing);
		const int32_t cz = (int32_t)std::floor((p.z() - originZ) / spacing);
		if (cx >= 0 && cz >= 0 && cx < cellsX && cz < cellsZ)
			occupants.push_back({ cx + (int64_t)cz * cellsX, p.x(), p.z() });
	}
	std::sort(occupants.begin(), occupants.end(), [](const Occupant& lh, const Occupant& rh) {
		return lh.cell < rh.cell;
	});

	const float spacing2 = spacing * spacing;
	AlignedVector< uint32_t > picked(((size_t)cellsX * cellsZ + 31) / 32, 0);
	int32_t scattered = 0;

	for (const auto& candidate : candidates)
	{
		if (scattered >= count)
			break;

		float x, z;
		cellPosition(seed, candidate.cellX, candidate.cellZ, originX, originZ, spacing, x, z);

		// Only neighbouring cells can be closer than spacing.
		bool free = true;
		for (int32_t iz = -1; iz <= 1 && free; ++iz)
		{
			for (int32_t ix = -1; ix <= 1 && free; ++ix)
			{
				const int32_t nx = candidate.cellX + ix;
				const int32_t nz = candidate.cellZ + iz;
				if (nx < 0 || nz < 0 || nx >= cellsX || nz >= cellsZ)
					continue;

				const int64_t cell = nx + (int64_t)nz * cellsX;
				if ((picked[cell >> 5] & (1u << (cell & 31))) != 0)
				{
					float px, pz;
					cellPosition(seed, nx, nz, originX, originZ, spacing, px, pz);
					if ((px - x) * (px - x) + (pz - z) * (pz - z) < spacing2)
						free = false;
				}

				auto it = std::lower_bound(occupants.begin(), occupants.end(), cell, [](const Occupant& lh, int64_t rh) {
					return lh.cell < rh;
				});
				for (; it != occupants.end() && it->cell == cell && free; ++it)
					if ((it->x - x) * (it->x - x) + (it->z - z) * (it->z - z) < spacing2)
						free = false;
			}
		}
		if (!free)
			continue;

		const int64_t cell = candidate.cellX + (int64_t)candidate.cellZ * cellsX;
		picked[cell >> 5] |= 1u << (cell & 31);

		Ref< world::ExternalEntityData > scatteredEntityData = new world::ExternalEntityData(data->getEntity());
		scatteredEntityData->setId(scatteredEntityId(entityId, attribute, candidate.cellX, candidate.cellZ));
		scatteredEntityData->setName(entityData->getName());
		scatteredEntityData->setTransform(Transform(
			Vector4(x, candidate.y, z, 1.0f),
			Quaternion::fromEulerAngles(cellRandom(seed, candidate.cellX, candidate.cellZ, 3) * TWO_PI, 0.0f, 0.0f)));
		group->addEntityData(scatteredEntityData);
		++scattered;
	}

	if (scattered < count)
		log::warning << L"ScatterOnTerrain; only room for " << scattered << L" of " << count << L" \"" << entityData->getName() << L"\" on attribute " << (int32_t)attribute << L"." << Endl;
	else
		log::info << L"ScatterOnTerrain; scattered " << scattered << L" \"" << entityData->getName() << L"\" into layer \"" << data->getLayer() << L"\"." << Endl;

	return true;
}

bool ScatterOnTerrainOperator::build(
	editor::IPipelineBuilder* pipelineBuilder,
	const ISerializable* operatorData,
	const db::Instance* sourceInstance,
	scene::SceneAsset* inoutSceneAsset,
	bool rebuild) const
{
	return true;
}

}

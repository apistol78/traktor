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
#include "Core/Containers/SmallSet.h"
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
const uint32_t c_maxMemos = 8;

//! Position of entity which scattered entities keep their space from, keyed by its cell.
struct Occupant
{
	int64_t cell;
	float x;
	float z;
	float spacing;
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
	// Scattered entities are external references to entities.
	const ScatterOnTerrainOperationData* data = mandatory_non_null_type_cast< const ScatterOnTerrainOperationData* >(operatorData);
	for (const auto& layer : data->getLayers())
		pipelineDepends->addDependency(layer.entity, editor::PdfBuild);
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
	if (data->getLayers().empty())
		return true;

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
	const hf::TileStorage storage(heightfieldInstance, heightfieldAsset, context.getPersistentCache());
	const int32_t tileCount = heightfieldAsset->getTileCount();
	const float originX = -worldExtent.x() * 0.5f;
	const float originZ = -worldExtent.z() * 0.5f;

	// Candidates only change with heightfield and parameters of layer, thus kept from last scattering.
	const Guid heightfieldId = heightfieldInstance->getGuid();
	const uint32_t heightfieldDeepHash = DeepHash(heightfieldAsset).get();
	const uint32_t heightfieldStamp = storage.readStamp(0, 0, tileCount - 1, tileCount - 1);
	Murmur3 hash;
	hash.begin();
	hash.feedBuffer((const uint8_t*)heightfieldId, 16);
	hash.feedBuffer(&heightfieldDeepHash, sizeof(heightfieldDeepHash));
	hash.feedBuffer(&heightfieldStamp, sizeof(heightfieldStamp));
	hash.end();
	const uint32_t heightfieldHash = hash.get();

	// Scattering only change with operation, heightfield, entities read and entities already in target layers.
	const uint32_t dataHash = DeepHash(data).get();
	Murmur3 memoHashes[] = { 0u, 1u };
	for (auto& memoHash : memoHashes)
	{
		memoHash.begin();
		memoHash.feedBuffer(&dataHash, sizeof(dataHash));
		memoHash.feedBuffer(&heightfieldHash, sizeof(heightfieldHash));
	}

	SmallSet< const world::GroupComponentData* > hashedGroups;
	for (const auto& layer : data->getLayers())
	{
		if (layer.entity.isNull() || layer.count <= 0)
			continue;

		const uint8_t readable = context.getObjectReadOnly< world::EntityData >(layer.entity) != nullptr ? 1 : 0;
		for (auto& memoHash : memoHashes)
			memoHash.feedBuffer(&readable, sizeof(readable));

		const world::GroupComponentData* group = nullptr;
		for (auto it : inoutSceneAsset->getLayers())
		{
			if (it && it->getName() == layer.targetLayer)
			{
				group = it->getComponent< world::GroupComponentData >();
				break;
			}
		}
		if (!group || !hashedGroups.insert(group))
			continue;

		const uint32_t existingCount = (uint32_t)group->getEntityData().size();
		for (auto& memoHash : memoHashes)
			memoHash.feedBuffer(&existingCount, sizeof(existingCount));

		for (auto occupant : group->getEntityData())
		{
			if (!occupant)
				continue;

			const Vector4 p = occupant->getTransform().translation();
			const float xz[] = { p.x(), p.z() };
			for (auto& memoHash : memoHashes)
				memoHash.feedBuffer(xz, sizeof(xz));
		}
	}

	for (auto& memoHash : memoHashes)
		memoHash.end();
	const uint64_t memoKey = ((uint64_t)memoHashes[1].get() << 32) | memoHashes[0].get();

	// Entities scattered by last transform with same key are reused; taken from memo while in use.
	AlignedVector< Placement > placements;
	bool reuse = false;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_memosLock);
		const auto it = m_memos.find(memoKey);
		if (it != m_memos.end())
		{
			placements.swap(it->second.placements);
			m_memos.erase(it);
			reuse = true;
		}
	}

	//! Layer scattered together with other layers of same target layer.
	struct Scattering
	{
		int32_t layer = 0;
		Ref< const world::EntityData > entityData;
		uint8_t attribute = 0;
		float spacing = 0.0f;
		int32_t cellsX = 0;
		int32_t cellsZ = 0;
		uint32_t seed = 0;
		size_t candidateCount = 0;
		AlignedVector< Candidate > candidates;
		size_t next = 0;							//!< Next candidate to pick.
		int32_t count = 0;							//!< Number of entities scattered.
		AlignedVector< Occupant > occupants;		//!< Entities of earlier target layers and entities already in target layer, keyed by cell.
		int32_t reach = 0;							//!< Cells which occupants can be within spacing from.
		AlignedVector< uint32_t > picked;			//!< Cells of picked candidates, one bit each.
	};

	// Entities scattered into earlier target layers.
	AlignedVector< Occupant > scattered;
	AlignedVector< bool > grouped(data->getLayers().size(), false);
	size_t next = 0;

	// Layers of same target layer are scattered together so their entities mix; target layers in order of their first layer.
	for (int32_t firstLayer = 0; firstLayer < (int32_t)data->getLayers().size(); ++firstLayer)
	{
		if (grouped[firstLayer])
			continue;

		const std::wstring& targetLayerName = data->getLayers()[firstLayer].targetLayer;
		AlignedVector< Scattering > scatterings;
		for (int32_t layerIndex = firstLayer; layerIndex < (int32_t)data->getLayers().size(); ++layerIndex)
		{
			const auto& layer = data->getLayers()[layerIndex];
			if (layer.targetLayer != targetLayerName)
				continue;

			grouped[layerIndex] = true;

			const Guid& entityId = layer.entity;
			if (entityId.isNull() || layer.count <= 0)
				continue;

			Ref< const world::EntityData > entityData = context.getObjectReadOnly< world::EntityData >(entityId);
			if (!entityData)
			{
				log::warning << L"ScatterOnTerrain; unable to read entity " << entityId.format() << L", nothing scattered." << Endl;
				continue;
			}

			scatterings.push_back(Scattering());
			Scattering& scattering = scatterings.back();
			scattering.layer = layerIndex;
			scattering.entityData = entityData;
			scattering.attribute = (uint8_t)clamp(layer.attribute, 0, hf::Heightfield::MaxAttributes - 1);
			scattering.spacing = std::max(layer.spacing, 1.0f);
			scattering.cellsX = (int32_t)std::ceil(worldExtent.x() / scattering.spacing);
			scattering.cellsZ = (int32_t)std::ceil(worldExtent.z() / scattering.spacing);

			// Candidates depend on entity and attribute so other scatterings don't pick same positions.
			hash.begin();
			hash.feedBuffer((const uint8_t*)entityId, 16);
			hash.feedBuffer(&scattering.attribute, 1);
			hash.end();
			scattering.seed = hash.get();
		}
		if (scatterings.empty())
			continue;

		// Find, or create, layer which entities are added to.
		RefArray< world::EntityData > layers = inoutSceneAsset->getLayers();
		world::EntityData* targetLayer = nullptr;
		for (auto it : layers)
		{
			if (it && it->getName() == targetLayerName)
			{
				targetLayer = it;
				break;
			}
		}
		if (!targetLayer)
		{
			Ref< world::EntityData > layerEntityData = new world::EntityData();
			const Guid& firstEntityId = data->getLayers()[scatterings.front().layer].entity;
			layerEntityData->setId(c_layerIdSeed.permutation(firstEntityId));
			layerEntityData->setName(targetLayerName);
			layers.push_back(layerEntityData);
			inoutSceneAsset->setLayers(layers);
			targetLayer = layerEntityData;
		}

		world::GroupComponentData* group = targetLayer->getComponent< world::GroupComponentData >();
		if (!group)
		{
			group = new world::GroupComponentData();
			targetLayer->setComponent(group);
		}

		const size_t first = next;
		if (reuse)
		{
			while (next < placements.size() && data->getLayers()[placements[next].layer].targetLayer == targetLayerName)
				++next;
		}
		else
		{
			const uint32_t existingCount = (uint32_t)group->getEntityData().size();
			for (auto& scattering : scatterings)
			{
				// Some candidates are rejected, more are gathered if these are exhausted.
				scattering.candidateCount = (size_t)data->getLayers()[scattering.layer].count * 8;
				if (!getCandidates(storage, worldExtent, tileCount, heightfieldHash, scattering.seed, scattering.attribute, scattering.spacing, scattering.candidateCount, scattering.candidates))
					return false;

				// Entities already in target layer, such as hand placed or scattered by earlier operations, keep their space, and so do entities of earlier target layers.
				AlignedVector< Occupant >& occupants = scattering.occupants;
				occupants = scattered;
				for (uint32_t i = 0; i < existingCount; ++i)
				{
					const world::EntityData* occupant = group->getEntityData()[i];
					if (!occupant)
						continue;

					const Vector4 p = occupant->getTransform().translation();
					occupants.push_back({ 0, p.x(), p.z(), scattering.spacing });
				}

				float maxSpacing = scattering.spacing;
				size_t inside = 0;
				for (const auto& occupant : occupants)
				{
					const int32_t cx = (int32_t)std::floor((occupant.x - originX) / scattering.spacing);
					const int32_t cz = (int32_t)std::floor((occupant.z - originZ) / scattering.spacing);
					if (cx < 0 || cz < 0 || cx >= scattering.cellsX || cz >= scattering.cellsZ)
						continue;

					occupants[inside++] = { cx + (int64_t)cz * scattering.cellsX, occupant.x, occupant.z, occupant.spacing };
					maxSpacing = std::max(maxSpacing, occupant.spacing);
				}
				occupants.resize(inside);
				std::sort(occupants.begin(), occupants.end(), [](const Occupant& lh, const Occupant& rh) {
					return lh.cell < rh.cell;
				});

				// Occupants with larger spacing than layer can be further away than neighbouring cells.
				scattering.reach = (int32_t)std::ceil((scattering.spacing + maxSpacing) * 0.5f / scattering.spacing);
				scattering.picked.resize(((size_t)scattering.cellsX * scattering.cellsZ + 31) / 32, 0);
			}

			for (;;)
			{
				// Layer furthest from its count picks next, so entities of layers mix by their counts.
				Scattering* picking = nullptr;
				for (auto& scattering : scatterings)
				{
					const int32_t maxCount = data->getLayers()[scattering.layer].count;
					if (scattering.count >= maxCount)
						continue;

					if (scattering.next >= scattering.candidates.size() && scattering.candidates.size() >= scattering.candidateCount)
					{
						scattering.candidateCount *= 8;
						if (!getCandidates(storage, worldExtent, tileCount, heightfieldHash, scattering.seed, scattering.attribute, scattering.spacing, scattering.candidateCount, scattering.candidates))
							return false;
					}

					if (scattering.next >= scattering.candidates.size())
						continue;

					if (!picking || (int64_t)scattering.count * data->getLayers()[picking->layer].count < (int64_t)picking->count * maxCount)
						picking = &scattering;
				}
				if (!picking)
					break;

				const Candidate& candidate = picking->candidates[picking->next++];
				const float spacing = picking->spacing;

				float x, z;
				cellPosition(picking->seed, candidate.cellX, candidate.cellZ, originX, originZ, spacing, x, z);

				// Entities of different layers keep average of their spacings.
				bool free = true;
				for (int32_t iz = -picking->reach; iz <= picking->reach && free; ++iz)
				{
					for (int32_t ix = -picking->reach; ix <= picking->reach && free; ++ix)
					{
						const int32_t nx = candidate.cellX + ix;
						const int32_t nz = candidate.cellZ + iz;
						if (nx < 0 || nz < 0 || nx >= picking->cellsX || nz >= picking->cellsZ)
							continue;

						const int64_t cell = nx + (int64_t)nz * picking->cellsX;
						auto it = std::lower_bound(picking->occupants.begin(), picking->occupants.end(), cell, [](const Occupant& lh, int64_t rh) {
							return lh.cell < rh;
						});
						for (; it != picking->occupants.end() && it->cell == cell && free; ++it)
						{
							const float distance = (spacing + it->spacing) * 0.5f;
							if ((it->x - x) * (it->x - x) + (it->z - z) * (it->z - z) < distance * distance)
								free = false;
						}
					}
				}
				for (const auto& other : scatterings)
				{
					const float distance = (spacing + other.spacing) * 0.5f;
					const int32_t x0 = std::max((int32_t)std::floor((x - distance - originX) / other.spacing), 0);
					const int32_t x1 = std::min((int32_t)std::floor((x + distance - originX) / other.spacing), other.cellsX - 1);
					const int32_t z0 = std::max((int32_t)std::floor((z - distance - originZ) / other.spacing), 0);
					const int32_t z1 = std::min((int32_t)std::floor((z + distance - originZ) / other.spacing), other.cellsZ - 1);
					for (int32_t nz = z0; nz <= z1 && free; ++nz)
					{
						for (int32_t nx = x0; nx <= x1 && free; ++nx)
						{
							const int64_t cell = nx + (int64_t)nz * other.cellsX;
							if ((other.picked[cell >> 5] & (1u << (cell & 31))) == 0)
								continue;

							float px, pz;
							cellPosition(other.seed, nx, nz, originX, originZ, other.spacing, px, pz);
							if ((px - x) * (px - x) + (pz - z) * (pz - z) < distance * distance)
								free = false;
						}
					}
				}
				if (!free)
					continue;

				const int64_t cell = candidate.cellX + (int64_t)candidate.cellZ * picking->cellsX;
				picking->picked[cell >> 5] |= 1u << (cell & 31);

				// Candidates thinned by density still keep their space, so scattered entities are proportional to density.
				if (!candidate.scattered)
					continue;

				const Transform transform(
					Vector4(x, candidate.y, z, 1.0f),
					Quaternion::fromEulerAngles(cellRandom(picking->seed, candidate.cellX, candidate.cellZ, 3) * TWO_PI, 0.0f, 0.0f));
				placements.push_back({ transform, picking->layer, candidate.cellX, candidate.cellZ });
				scattered.push_back({ 0, x, z, spacing });
				picking->count++;
			}

			next = placements.size();
		}

		for (auto& scattering : scatterings)
			scattering.count = 0;

		for (size_t i = first; i < next; ++i)
		{
			const Placement& placement = placements[i];
			auto scattering = std::find_if(scatterings.begin(), scatterings.end(), [&](const Scattering& s) {
				return s.layer == placement.layer;
			});
			if (scattering == scatterings.end())
				continue;

			const auto& layer = data->getLayers()[placement.layer];
			Ref< world::ExternalEntityData > scatteredEntityData = new world::ExternalEntityData(layer.entity);
			scatteredEntityData->setId(scatteredEntityId(layer.entity, scattering->attribute, placement.cellX, placement.cellZ));
			scatteredEntityData->setName(scattering->entityData->getName());
			scatteredEntityData->setTransform(placement.transform);
			group->addEntityData(scatteredEntityData);
			scattering->count++;
		}

		for (const auto& scattering : scatterings)
			log::info << L"ScatterOnTerrain; scattered " << scattering.count << L" of at most " << data->getLayers()[scattering.layer].count << L" \"" << scattering.entityData->getName() << L"\" into layer \"" << targetLayerName << L"\"." << Endl;
	}

	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_memosLock);
		Memo& stored = m_memos[memoKey];
		stored.placements.swap(placements);
		stored.lastUsed = ++m_memoCounter;

		// Least recently used memo is dropped, since operations which are edited leave theirs behind.
		if (m_memos.size() > c_maxMemos)
		{
			auto oldest = m_memos.begin();
			for (auto it = m_memos.begin(); it != m_memos.end(); ++it)
				if (it->second.lastUsed < oldest->second.lastUsed)
					oldest = it;
			m_memos.erase(oldest);
		}
	}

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

bool ScatterOnTerrainOperator::getCandidates(
	const hf::TileStorage& storage,
	const Vector4& worldExtent,
	int32_t tileCount,
	uint32_t heightfieldHash,
	uint32_t seed,
	uint8_t attribute,
	float spacing,
	size_t count,
	AlignedVector< Candidate >& outCandidates) const
{
	Murmur3 hash;
	hash.begin();
	hash.feedBuffer(&seed, sizeof(seed));
	hash.feedBuffer(&spacing, sizeof(spacing));
	hash.end();
	const uint32_t key = hash.get();

	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_candidatesLock);
		const auto it = m_candidates.find(key);
		if (it != m_candidates.end() && it->second.hash == heightfieldHash && (it->second.complete || it->second.candidates.size() >= count))
		{
			outCandidates = it->second.candidates;
			return true;
		}
	}

	const float originX = -worldExtent.x() * 0.5f;
	const float originZ = -worldExtent.z() * 0.5f;
	const float tileWorldX = worldExtent.x() / tileCount;
	const float tileWorldZ = worldExtent.z() / tileCount;
	const int32_t cellsX = (int32_t)std::ceil(worldExtent.x() / spacing);
	const int32_t cellsZ = (int32_t)std::ceil(worldExtent.z() / spacing);

	// Tiles are read sequentially since transform might run in a job.
	outCandidates.resize(0);
	for (int32_t tz = 0; tz < tileCount; ++tz)
	{
		for (int32_t tx = 0; tx < tileCount; ++tx)
		{
			Ref< hf::Heightfield > heightfield = storage.readHeightfieldTile(worldExtent, tx, tz, 1);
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

					outCandidates.push_back({ cellRandom(seed, cx, cz, 2), heightfield->getWorldHeight(x, z), cx, cz, cellRandom(seed, cx, cz, 4) < density });
				}
			}
		}
	}

	const auto less = [](const Candidate& lh, const Candidate& rh) {
		if (lh.key != rh.key)
			return lh.key < rh.key;
		if (lh.cellZ != rh.cellZ)
			return lh.cellZ < rh.cellZ;
		return lh.cellX < rh.cellX;
	};
	const bool complete = outCandidates.size() <= count;
	if (!complete)
	{
		std::nth_element(outCandidates.ptr(), outCandidates.ptr() + count, outCandidates.ptr() + outCandidates.size(), less);
		outCandidates.resize(count);
	}
	std::sort(outCandidates.begin(), outCandidates.end(), less);

	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_candidatesLock);
	CachedCandidates& cached = m_candidates[key];
	cached.hash = heightfieldHash;
	cached.complete = complete;
	cached.candidates = outCandidates;
	return true;
}

}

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
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Core/Thread/JobManager.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"
#include "Model/Model.h"
#include "Scene/Editor/SceneAsset.h"
#include "Terrain/Editor/ScatterOnTerrainOperationData.h"
#include "Terrain/Editor/TerrainAsset.h"
#include "Terrain/Editor/TransformContextPipelineCommon.h"
#include "Terrain/TerrainComponentData.h"
#include "World/Editor/EntityReplicatorCache.h"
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

//! Maximum entity nesting depth traversed when measuring bounding boxes.
constexpr int32_t c_maxEntityDepth = 8;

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

//! Seed of candidates; depends on entity and attribute so different layers don't pick same positions.
uint32_t candidateSeed(const Guid& entityId, uint8_t attribute)
{
	Murmur3 hash;
	hash.begin();
	hash.feedBuffer((const uint8_t*)entityId, 16);
	hash.feedBuffer(&attribute, 1);
	hash.end();
	return hash.get();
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
	// Create entity replicators; used to measure entities in avoid layers.
	m_entityReplicatorCache = new world::EntityReplicatorCache();
	return m_entityReplicatorCache->create(settings);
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
	scene::SceneAsset* inoutSceneAsset)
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
	const hf::VirtualHeightfield virtualHeightfield(heightfieldInstance, heightfieldAsset);
	const float originX = -worldExtent.x() * 0.5f;
	const float originZ = -worldExtent.z() * 0.5f;

	if (virtualHeightfield.getSize() <= 0)
	{
		log::error << L"ScatterOnTerrain; unable to read heightfield." << Endl;
		return false;
	}

	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);

	// Only layers whose candidates aren't kept since last transform are sampled.
	const uint32_t heightfieldHash = virtualHeightfield.calculateHash();
	AlignedVector< Job::task_t > tasks;
	m_layerCandidates.resize(data->getLayers().size());
	for (size_t i = 0; i < m_layerCandidates.size(); ++i)
	{
		const auto& layer = data->getLayers()[i];
		LayerCandidates& layerCandidates = m_layerCandidates[i];
		layerCandidates.next = 0;
		if (layer.entity.isNull() || layer.count <= 0)
			continue;

		const Guid& entityId = layer.entity;
		Murmur3 hash;
		hash.begin();
		hash.feedBuffer(&heightfieldHash, sizeof(heightfieldHash));
		hash.feedBuffer((const uint8_t*)entityId, 16);
		hash.feedBuffer(&layer.attribute, sizeof(layer.attribute));
		hash.feedBuffer(&layer.spacing, sizeof(layer.spacing));
		hash.end();
		if (layerCandidates.hash == hash.get() && (layerCandidates.complete || !layerCandidates.candidates.empty()))
			continue;

		layerCandidates.hash = hash.get();
		layerCandidates.complete = true;
		tasks.push_back([&]() {
			// Heightfield must only be used by one thread.
			getCandidates(hf::VirtualHeightfield(heightfieldInstance, heightfieldAsset), layer, layerCandidates.candidates);
		});
	}
	JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

	AlignedVector< AvoidArea > avoidAreas;
	getAvoidAreas(context, data, inoutSceneAsset, avoidAreas);

	AlignedVector< Placement > placements;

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
		int32_t count = 0;							//!< Number of entities scattered.
		AlignedVector< Occupant > occupants;		//!< Entities of earlier target layers and entities already in target layer, keyed by cell.
		int32_t reach = 0;							//!< Cells which occupants can be within spacing from.
		AlignedVector< uint32_t > occupied;			//!< Cells with occupants, one bit each.
		AlignedVector< uint32_t > picked;			//!< Cells of picked candidates, one bit each.
		AlignedVector< uint32_t > avoided;			//!< Cells of candidates within avoid areas, one bit each.
	};

	// Entities scattered into earlier target layers.
	AlignedVector< Occupant > scattered;
	AlignedVector< bool > grouped(data->getLayers().size(), false);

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
			scattering.seed = candidateSeed(entityId, scattering.attribute);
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

		const size_t first = placements.size();
		const uint32_t existingCount = (uint32_t)group->getEntityData().size();
		for (auto& scattering : scatterings)
		{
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
			scattering.avoided.resize(scattering.picked.size(), 0);
			scattering.occupied.resize(scattering.picked.size(), 0);
			for (const auto& occupant : occupants)
				scattering.occupied[occupant.cell >> 5] |= 1u << (occupant.cell & 31);

			// Mark candidates within avoid areas, extended by half spacing so entities don't reach into them.
			for (const auto& area : avoidAreas)
			{
				const Aabb3 footprint = area.footprint.expand(Scalar(scattering.spacing * 0.5f));
				const Aabb3 bounds = footprint.transform(Transform(area.position, area.heading));
				const Quaternion inverseHeading = area.heading.inverse();
				const int32_t x0 = std::max((int32_t)std::floor((bounds.mn.x() - originX) / scattering.spacing), 0);
				const int32_t x1 = std::min((int32_t)std::floor((bounds.mx.x() - originX) / scattering.spacing), scattering.cellsX - 1);
				const int32_t z0 = std::max((int32_t)std::floor((bounds.mn.z() - originZ) / scattering.spacing), 0);
				const int32_t z1 = std::min((int32_t)std::floor((bounds.mx.z() - originZ) / scattering.spacing), scattering.cellsZ - 1);
				for (int32_t cz = z0; cz <= z1; ++cz)
				{
					for (int32_t cx = x0; cx <= x1; ++cx)
					{
						float x, z;
						cellPosition(scattering.seed, cx, cz, originX, originZ, scattering.spacing, x, z);

						const Vector4 p = inverseHeading * Vector4(x - area.position.x(), 0.0f, z - area.position.z(), 0.0f);
						if (p.x() < footprint.mn.x() || p.x() > footprint.mx.x() || p.z() < footprint.mn.z() || p.z() > footprint.mx.z())
							continue;

						const int64_t cell = cx + (int64_t)cz * scattering.cellsX;
						scattering.avoided[cell >> 5] |= 1u << (cell & 31);
					}
				}
			}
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

				LayerCandidates& layerCandidates = m_layerCandidates[scattering.layer];
				if (layerCandidates.next >= layerCandidates.candidates.size())
				{
					if (layerCandidates.complete)
						continue;

					// Kept candidates are first of all candidates, thus picking continue where it was.
					getCandidates(virtualHeightfield, data->getLayers()[scattering.layer], layerCandidates.candidates);
					layerCandidates.complete = true;
					if (layerCandidates.next >= layerCandidates.candidates.size())
						continue;
				}

				if (!picking || (int64_t)scattering.count * data->getLayers()[picking->layer].count < (int64_t)picking->count * maxCount)
					picking = &scattering;
			}
			if (!picking)
				break;

			LayerCandidates& pickingCandidates = m_layerCandidates[picking->layer];
			const Candidate& candidate = pickingCandidates.candidates[pickingCandidates.next++];
			const float spacing = picking->spacing;

			const int64_t cell = candidate.cellX + (int64_t)candidate.cellZ * picking->cellsX;
			if ((picking->avoided[cell >> 5] & (1u << (cell & 31))) != 0)
				continue;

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
					if ((picking->occupied[cell >> 5] & (1u << (cell & 31))) == 0)
						continue;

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

		for (auto& scattering : scatterings)
			scattering.count = 0;

		for (size_t i = first; i < placements.size(); ++i)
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

	// Few candidates are picked; keep twice as many so picking a few more doesn't sample again.
	for (auto& layerCandidates : m_layerCandidates)
	{
		const size_t keep = layerCandidates.next * 2;
		if (keep == 0 || keep >= layerCandidates.candidates.size())
			continue;

		AlignedVector< Candidate > candidates(layerCandidates.candidates.begin(), layerCandidates.candidates.begin() + keep);
		layerCandidates.candidates.swap(candidates);
		layerCandidates.complete = false;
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

void ScatterOnTerrainOperator::getAvoidAreas(
	const scene::ISceneOperator::TransformContext& context,
	const ScatterOnTerrainOperationData* data,
	const scene::SceneAsset* sceneAsset,
	AlignedVector< AvoidArea >& outAvoidAreas) const
{
	const AlignedVector< std::wstring >& avoidLayers = data->getAvoidLayers();
	TransformContextPipelineCommon pipelineCommon(context);
	boundingBoxCache_t boundingBoxCache;

	for (auto layer : sceneAsset->getLayers())
	{
		if (!layer || std::find(avoidLayers.begin(), avoidLayers.end(), layer->getName()) == avoidLayers.end())
			continue;

		auto group = layer->getComponent< world::GroupComponentData >();
		if (!group)
			continue;

		for (auto entityData : group->getEntityData())
		{
			const Aabb3 boundingBox = calculateBoundingBox(&pipelineCommon, entityData, boundingBoxCache, 0);
			if (boundingBox.empty())
				continue;

			// Keep heading of entity so footprint is tight also when entity is rotated.
			const Transform& transform = entityData->getTransform();
			const Quaternion heading = Quaternion::fromEulerAngles(transform.rotation().toEulerAngles().x(), 0.0f, 0.0f);
			outAvoidAreas.push_back({ transform.translation(), heading, boundingBox.transform(Transform(heading.inverse() * transform.rotation())) });
		}
	}
}

Aabb3 ScatterOnTerrainOperator::calculateBoundingBox(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	boundingBoxCache_t& inoutCache,
	int32_t depth) const
{
	Aabb3 boundingBox;
	if (!entityData || depth >= c_maxEntityDepth)
		return boundingBox;

	// External entities are measured once and reused for every placement.
	if (auto externalEntityData = dynamic_type_cast< const world::ExternalEntityData* >(entityData))
	{
		const Guid& externalId = externalEntityData->getEntityData();
		const auto it = inoutCache.find(externalId);
		if (it != inoutCache.end())
			boundingBox = it->second;
		else
		{
			const Ref< const world::EntityData > referencedEntityData = pipelineCommon->getObjectReadOnly< world::EntityData >(externalId);
			boundingBox = calculateBoundingBox(pipelineCommon, referencedEntityData, inoutCache, depth + 1);
			inoutCache[externalId] = boundingBox;
		}
	}

	for (auto componentData : entityData->getComponents())
	{
		if (!componentData || is_a< TerrainComponentData >(componentData))
			continue;

		const Ref< const model::Model > model = m_entityReplicatorCache->createModel(
			pipelineCommon,
			entityData,
			componentData,
			world::IEntityReplicator::Usage::Visual,
			world::IEntityReplicator::Flags::SkipMaterials);
		if (!model)
			continue;

		const Aabb3 modelBoundingBox = model->getBoundingBox();
		if (!modelBoundingBox.empty())
			boundingBox.contain(modelBoundingBox);
	}

	if (auto group = entityData->getComponent< world::GroupComponentData >())
	{
		for (auto childEntityData : group->getEntityData())
		{
			const Aabb3 childBoundingBox = calculateBoundingBox(pipelineCommon, childEntityData, inoutCache, depth + 1);
			if (!childBoundingBox.empty())
				boundingBox.contain(childBoundingBox.transform(childEntityData->getTransform()));
		}
	}

	return boundingBox;
}

void ScatterOnTerrainOperator::getCandidates(
	const hf::VirtualHeightfield& virtualHeightfield,
	const ScatterOnTerrainOperationData::Layer& layer,
	AlignedVector< Candidate >& outCandidates) const
{
	const Vector4& worldExtent = virtualHeightfield.getWorldExtent();
	const float originX = -worldExtent.x() * 0.5f;
	const float originZ = -worldExtent.z() * 0.5f;
	const int32_t tileCount = virtualHeightfield.getTileCount();
	const uint8_t attribute = (uint8_t)clamp(layer.attribute, 0, hf::Heightfield::MaxAttributes - 1);
	const uint32_t seed = candidateSeed(layer.entity, attribute);
	const float spacing = std::max(layer.spacing, 1.0f);
	const int32_t cellsX = (int32_t)std::ceil(worldExtent.x() / spacing);
	const int32_t cellsZ = (int32_t)std::ceil(worldExtent.z() / spacing);

	// Sampled one tile at a time, so each tile is only loaded once.
	outCandidates.clear();
	for (int32_t tile = 0; tile < tileCount * tileCount; ++tile)
	{
		const int64_t tileX = tile % tileCount;
		const int64_t tileZ = tile / tileCount;
		const int32_t x0 = (int32_t)(cellsX * tileX / tileCount);
		const int32_t x1 = (int32_t)(cellsX * (tileX + 1) / tileCount);
		const int32_t z0 = (int32_t)(cellsZ * tileZ / tileCount);
		const int32_t z1 = (int32_t)(cellsZ * (tileZ + 1) / tileCount);

		for (int32_t cz = z0; cz < z1; ++cz)
		{
			for (int32_t cx = x0; cx < x1; ++cx)
			{
				float x, z;
				cellPosition(seed, cx, cz, originX, originZ, spacing, x, z);
				if (x >= originX + worldExtent.x() || z >= originZ + worldExtent.z())
					continue;

				const float density = virtualHeightfield.getWorldAttributeDensity(x, z, attribute);
				if (density <= 0.0f || !virtualHeightfield.getWorldCut(x, z))
					continue;

				outCandidates.push_back({ cellRandom(seed, cx, cz, 2), virtualHeightfield.getWorldHeight(x, z), cx, cz, cellRandom(seed, cx, cz, 4) < density });
			}
		}
	}

	std::sort(outCandidates.begin(), outCandidates.end(), [](const Candidate& lh, const Candidate& rh) {
		if (lh.key != rh.key)
			return lh.key < rh.key;
		if (lh.cellZ != rh.cellZ)
			return lh.cellZ < rh.cellZ;
		return lh.cellX < rh.cellX;
	});
}

}

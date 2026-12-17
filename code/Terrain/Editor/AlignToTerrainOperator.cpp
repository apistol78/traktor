/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/AlignToTerrainOperator.h"

#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Math/Const.h"
#include "Core/Math/MathUtils.h"
#include "Core/Math/Quaternion.h"
#include "Core/Math/Random.h"
#include "Core/Math/Transform.h"
#include "Core/Math/Vector4.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"
#include "Model/Model.h"
#include "Scene/Editor/SceneAsset.h"
#include "Terrain/Editor/AlignToTerrainOperationData.h"
#include "Terrain/Editor/TerrainAsset.h"
#include "Terrain/TerrainComponent.h"
#include "Terrain/TerrainComponentData.h"
#include "World/Editor/EntityReplicatorCache.h"
#include "World/Editor/Traverser.h"
#include "World/Entity.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"
#include "World/World.h"

#include <algorithm>
#include <cmath>

namespace traktor::terrain
{
namespace
{

/*! Maximum number of terrain samples taken along each footprint axis. */
constexpr int32_t c_maxFootprintSamples = 8;

/*! Maximum number of samples taken across an entire footprint. */
constexpr int32_t c_maxFootprintSamplesTotal = c_maxFootprintSamples * c_maxFootprintSamples;

/*! Guard against dividing by a near horizontal entity up axis. */
constexpr float c_minUpY = 0.001f;

/*! Maximum entity nesting depth traversed when measuring bounding boxes. */
constexpr int32_t c_maxEntityDepth = 8;

/*! Number of operations which aligned entities are kept for. */
constexpr uint32_t c_maxMemos = 16;

/*! Pipeline common interface backed by a scene operator transform context.
 * Lets entity replicators generate models both at pipeline time and from editor preview.
 */
class TransformContextPipelineCommon : public editor::IPipelineCommon
{
public:
	explicit TransformContextPipelineCommon(const scene::ISceneOperator::TransformContext& context)
		: m_context(context)
	{
	}

	virtual db::Database* getSourceDatabase() const override final
	{
		return m_context.getSourceDatabase();
	}

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) override final
	{
		return m_context.getObjectReadOnly(instanceGuid);
	}

	virtual IPersistentCache* getPersistentCache() const override final
	{
		return m_context.getPersistentCache();
	}

private:
	const scene::ISceneOperator::TransformContext& m_context;
};

/*! Project rotated bounding box onto XZ plane; out min and max are relative to entity origin. */
void projectFootprint(const Aabb3& boundingBox, const Quaternion& rotation, Vector4& outMin, Vector4& outMax)
{
	Vector4 extents[8];
	boundingBox.getExtents(extents);

	outMin = outMax = rotation * extents[0].xyz0();
	for (int32_t i = 1; i < (int32_t)sizeof_array(extents); ++i)
	{
		const Vector4 corner = rotation * extents[i].xyz0();
		outMin = min(outMin, corner);
		outMax = max(outMax, corner);
	}
}

/*! Number of samples required to cover a footprint axis at heightfield resolution. */
int32_t footprintSampleCount(float extent, float cellSize)
{
	if (extent <= cellSize)
		return 1;
	return clamp((int32_t)(extent / cellSize) + 2, 2, c_maxFootprintSamples);
}

/*! Merged tiles of source heightfield, each read when first sampled. */
struct TerrainTiles
{
	const hf::TileStorage* storage = nullptr;
	Vector4 worldExtent = Vector4::zero();
	int32_t size = 0;
	int32_t tileCount = 1;
	AlignedVector< Ref< const hf::Heightfield > > tiles;
};

//! Tile of terrain at world coordinate, clamped onto terrain.
int32_t terrainTile(float world, float worldExtent, int32_t tileCount)
{
	return clamp((int32_t)((world / worldExtent + 0.5f) * tileCount), 0, tileCount - 1);
}

//! Terrain height, and optionally normal, from loaded tile of instantiated terrain or else from source tile.
float sampleTerrain(const TerrainComponent* terrainComponent, TerrainTiles& terrainTiles, float worldX, float worldZ, Vector4* outNormal)
{
	const Vector4& worldExtent = terrainTiles.worldExtent;
	const int32_t tileCount = terrainTiles.tileCount;
	const int32_t tileX = terrainTile(worldX, worldExtent.x(), tileCount);
	const int32_t tileZ = terrainTile(worldZ, worldExtent.z(), tileCount);

	const hf::Heightfield* heightfield = nullptr;
	if (terrainComponent && terrainComponent->getTileCount() == tileCount * tileCount)
		heightfield = terrainComponent->getTileHeightfield(tileX + tileZ * tileCount);

	// Source tiles include a border so samples at tile edges are complete.
	if (!heightfield)
	{
		Ref< const hf::Heightfield >& tile = terrainTiles.tiles[tileX + tileZ * tileCount];
		if (!tile)
			tile = terrainTiles.storage->readHeightfieldTile(worldExtent, tileX, tileZ, 1);
		heightfield = tile;
	}

	if (!heightfield)
		return 0.0f;

	if (outNormal)
	{
		float gridX, gridZ;
		heightfield->worldToGrid(worldX, worldZ, gridX, gridZ);
		*outNormal = heightfield->normalAt(gridX, gridZ);
	}
	return heightfield->getWorldHeight(worldX, worldZ);
}

/*! Sample terrain below entity's projected footprint, relative to entity origin, at no coarser resolution than terrain.
 * Footprint smaller than a cell collapse into a single sample at entity origin; out normals are optional, return number of samples.
 */
int32_t sampleFootprint(
	const TerrainComponent* terrainComponent,
	TerrainTiles& terrainTiles,
	float worldX,
	float worldZ,
	const Vector4& footprintMin,
	const Vector4& footprintMax,
	Vector4* outPositions,
	Vector4* outNormals)
{
	const float cellSize = terrainTiles.worldExtent.x() / (float)terrainTiles.size;
	const float extentX = footprintMax.x() - footprintMin.x();
	const float extentZ = footprintMax.z() - footprintMin.z();

	const int32_t countX = footprintSampleCount(extentX, cellSize);
	const int32_t countZ = footprintSampleCount(extentZ, cellSize);

	int32_t count = 0;
	for (int32_t iz = 0; iz < countZ; ++iz)
	{
		const float fz = (countZ > 1) ? (float)iz / (float)(countZ - 1) : 0.5f;
		const float worldSampleZ = worldZ + footprintMin.z() + extentZ * fz;

		for (int32_t ix = 0; ix < countX; ++ix)
		{
			const float fx = (countX > 1) ? (float)ix / (float)(countX - 1) : 0.5f;
			const float worldSampleX = worldX + footprintMin.x() + extentX * fx;

			outPositions[count] = Vector4(
				worldSampleX,
				sampleTerrain(terrainComponent, terrainTiles, worldSampleX, worldSampleZ, outNormals ? &outNormals[count] : nullptr),
				worldSampleZ,
				1.0f);

			++count;
		}
	}

	return count;
}

/*! Resolve entity world Y from terrain samples, each sample yield Y which place entity's local XZ plane through it.
 * Ground fit picks which of those candidates is used.
 */
float resolveHeight(
	AlignToTerrainOperationData::GroundFit groundFit,
	const Vector4& up,
	float worldX,
	float worldZ,
	const Vector4* positions,
	int32_t count)
{
	const float upX = up.x();
	const float upY = up.y();
	const float upZ = up.z();

	// An entity tipped onto its side has no well defined base plane; fall back
	// to plain terrain heights.
	const bool degenerate = (upY < c_minUpY);

	float lowest = 0.0f;
	float highest = 0.0f;
	float total = 0.0f;

	for (int32_t i = 0; i < count; ++i)
	{
		const Vector4& p = positions[i];
		const float worldY = degenerate
			? p.y()
			: (upX * (p.x() - worldX) + upY * p.y() + upZ * (p.z() - worldZ)) / upY;

		if (i == 0)
			lowest = highest = worldY;
		else
		{
			lowest = min(lowest, worldY);
			highest = max(highest, worldY);
		}

		total += worldY;
	}

	switch (groundFit)
	{
	case AlignToTerrainOperationData::GroundFit::Highest:
		return highest;

	case AlignToTerrainOperationData::GroundFit::Average:
		return total / (float)count;

	default:
		return lowest;
	}
}

/*! Key of everything alignment of entity depends on, terrain by stamps of tiles under its footprint.
 * Tiles of instantiated terrain aren't stamped, thus no key if any of them is sampled.
 */
bool alignmentKey(
	const TerrainComponent* terrainComponent,
	const TerrainTiles& terrainTiles,
	const AlignedVector< uint32_t >& tileStamps,
	const Transform& transform,
	const Aabb3& boundingBox,
	const Quaternion& randomRotation,
	uint64_t& outKey)
{
	const Vector4& worldExtent = terrainTiles.worldExtent;
	const int32_t tileCount = terrainTiles.tileCount;
	const bool instantiated = terrainComponent && terrainComponent->getTileCount() == tileCount * tileCount;

	// Footprint in any orientation is within bounding box radius from entity origin.
	const Vector4 position = transform.translation();
	const float radius = boundingBox.empty() ? 0.0f : (float)max(boundingBox.mn.absolute(), boundingBox.mx.absolute()).xyz0().length();
	const int32_t tileX0 = terrainTile(position.x() - radius, worldExtent.x(), tileCount);
	const int32_t tileX1 = terrainTile(position.x() + radius, worldExtent.x(), tileCount);
	const int32_t tileZ0 = terrainTile(position.z() - radius, worldExtent.z(), tileCount);
	const int32_t tileZ1 = terrainTile(position.z() + radius, worldExtent.z(), tileCount);

	Murmur3 hashes[] = { 0u, 1u };
	for (auto& hash : hashes)
	{
		hash.begin();
		hash.feedBuffer(&transform, sizeof(transform));
		hash.feedBuffer(&boundingBox, sizeof(boundingBox));
		hash.feedBuffer(&randomRotation, sizeof(randomRotation));
	}

	for (int32_t tz = tileZ0; tz <= tileZ1; ++tz)
	{
		for (int32_t tx = tileX0; tx <= tileX1; ++tx)
		{
			const int32_t tile = tx + tz * tileCount;
			if (instantiated && terrainComponent->getTileHeightfield(tile) != nullptr)
				return false;
			for (auto& hash : hashes)
				hash.feedBuffer(&tileStamps[tile], sizeof(uint32_t));
		}
	}

	for (auto& hash : hashes)
		hash.end();

	outKey = ((uint64_t)hashes[1].get() << 32) | hashes[0].get();
	return true;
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

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.terrain.AlignToTerrainOperator", 0, AlignToTerrainOperator, scene::ISceneOperator)

bool AlignToTerrainOperator::create(const editor::IPipelineSettings* settings)
{

	// Create entity replicators; used to measure entity footprints.
	m_entityReplicatorCache = new world::EntityReplicatorCache();
	if (!m_entityReplicatorCache->create(settings))
		return false;

	return true;
}

void AlignToTerrainOperator::destroy()
{
}

TypeInfoSet AlignToTerrainOperator::getOperatorTypes() const
{
	return makeTypeInfoSet< AlignToTerrainOperationData >();
}

void AlignToTerrainOperator::addDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const ISerializable* operatorData) const
{
}

bool AlignToTerrainOperator::isGeometricTransform() const
{
	return true;
}

void AlignToTerrainOperator::gatherGeometry(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	const Transform& transform,
	float contactRatio,
	AlignedVector< GeometryPlacement >& outPlacements,
	boundingBoxCache_t& inoutCache,
	int32_t depth) const
{
	if (!entityData || depth >= c_maxEntityDepth)
		return;

	// External entities are measured once and reused for every placement; only contact box is known, not models.
	if (auto externalEntityData = dynamic_type_cast< const world::ExternalEntityData* >(entityData))
	{
		const Guid& externalId = externalEntityData->getEntityData();

		Aabb3 externalBoundingBox;
		const auto it = inoutCache.find(externalId);
		if (it != inoutCache.end())
			externalBoundingBox = it->second;
		else
		{
			const Ref< const world::EntityData > referencedEntityData = pipelineCommon->getObjectReadOnly< world::EntityData >(externalId);
			externalBoundingBox = calculateContactBoundingBox(pipelineCommon, referencedEntityData, contactRatio, inoutCache, depth + 1);
			inoutCache[externalId] = externalBoundingBox;
		}

		if (!externalBoundingBox.empty())
			outPlacements.push_back({ nullptr, transform, externalBoundingBox.transform(transform) });
	}

	// Geometry contributed by the entity's own components.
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
			outPlacements.push_back({ model, transform, modelBoundingBox.transform(transform) });
	}

	// Geometry contributed by child entities.
	if (auto groupComponentData = entityData->getComponent< world::GroupComponentData >())
		for (auto childEntityData : groupComponentData->getEntityData())
			gatherGeometry(
				pipelineCommon,
				childEntityData,
				transform * childEntityData->getTransform(),
				contactRatio,
				outPlacements,
				inoutCache,
				depth + 1);
}

Aabb3 AlignToTerrainOperator::calculateContactBoundingBox(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	float contactRatio,
	boundingBoxCache_t& inoutCache,
	int32_t depth) const
{
	AlignedVector< GeometryPlacement > placements;
	gatherGeometry(pipelineCommon, entityData, Transform::identity(), contactRatio, placements, inoutCache, depth);

	// Full extent of the entity; establishes where its ground contact slab ends.
	Aabb3 boundingBox;
	for (const auto& placement : placements)
		boundingBox.contain(placement.boundingBox);

	if (boundingBox.empty() || contactRatio >= 1.0f)
		return boundingBox;

	const float threshold = boundingBox.mn.y() + (boundingBox.mx.y() - boundingBox.mn.y()) * contactRatio;

	Aabb3 contactBoundingBox;
	for (const auto& placement : placements)
	{
		// Entirely above the slab; contributes nothing.
		if (placement.boundingBox.mn.y() > threshold)
			continue;

		// Entirely within the slab, or no model to refine against.
		if (!placement.model || placement.boundingBox.mx.y() <= threshold)
		{
			contactBoundingBox.contain(placement.boundingBox);
			continue;
		}

		// Straddles the slab; only the geometry below the threshold counts.
		for (const auto& position : placement.model->getPositions())
		{
			const Vector4 p = placement.transform * position;
			if (p.y() <= threshold)
				contactBoundingBox.contain(p);
		}
	}

	// A model can be built entirely from positions above its own bounds, e.g.
	// when it is degenerate; fall back to the full extent rather than nothing.
	return contactBoundingBox.empty() ? boundingBox : contactBoundingBox;
}

Aabb3 AlignToTerrainOperator::calculateRotatedContactBoundingBox(
	const AlignedVector< GeometryPlacement >& placements,
	const Quaternion& rotation,
	float contactRatio) const
{
	const Transform rotationTransform(rotation);

	// Full extent of rotated geometry; establishes where its ground contact slab ends.
	Aabb3 boundingBox;
	for (const auto& placement : placements)
	{
		if (placement.model)
		{
			const Transform transform = rotationTransform * placement.transform;
			for (const auto& position : placement.model->getPositions())
				boundingBox.contain(transform * position);
		}
		else
			boundingBox.contain(placement.boundingBox.transform(rotationTransform));
	}

	if (boundingBox.empty() || contactRatio >= 1.0f)
		return boundingBox;

	const float threshold = boundingBox.mn.y() + (boundingBox.mx.y() - boundingBox.mn.y()) * contactRatio;

	Aabb3 contactBoundingBox;
	for (const auto& placement : placements)
	{
		if (placement.model)
		{
			const Transform transform = rotationTransform * placement.transform;
			for (const auto& position : placement.model->getPositions())
			{
				const Vector4 p = transform * position;
				if (p.y() <= threshold)
					contactBoundingBox.contain(p);
			}
		}
		else
		{
			const Aabb3 placementBoundingBox = placement.boundingBox.transform(rotationTransform);
			if (placementBoundingBox.mn.y() <= threshold)
				contactBoundingBox.contain(placementBoundingBox);
		}
	}

	return contactBoundingBox.empty() ? boundingBox : contactBoundingBox;
}

bool AlignToTerrainOperator::transform(
	const scene::ISceneOperator::TransformContext& context,
	const ISerializable* operatorData,
	scene::SceneAsset* inoutSceneAsset) const
{
	const AlignToTerrainOperationData* data = mandatory_non_null_type_cast< const AlignToTerrainOperationData* >(operatorData);

	const world::EntityData* terrainEntityData = findTerrainInScene(inoutSceneAsset);
	if (!terrainEntityData)
	{
		log::warning << L"AlignToTerrain; no terrain found in scene, nothing aligned." << Endl;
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

	// Tiles are read through cache of decoded tiles which is shared by all storages.
	const hf::TileStorage storage(heightfieldInstance, heightfieldAsset, context.getPersistentCache());
	TerrainTiles terrainTiles;
	terrainTiles.storage = &storage;
	terrainTiles.worldExtent = heightfieldAsset->getWorldExtent();
	terrainTiles.size = storage.readSize();
	terrainTiles.tileCount = heightfieldAsset->getTileCount();
	terrainTiles.tiles.resize(terrainTiles.tileCount * terrainTiles.tileCount);
	if (terrainTiles.size <= 0)
		return true;

	// Tiles read by earlier transforms are reused until tile, or neighbour within its border, change.
	AlignedVector< uint32_t > tileStamps(terrainTiles.tiles.size());
	for (int32_t tz = 0; tz < terrainTiles.tileCount; ++tz)
		for (int32_t tx = 0; tx < terrainTiles.tileCount; ++tx)
			tileStamps[tx + tz * terrainTiles.tileCount] = storage.readStamp(tx - 1, tz - 1, tx + 1, tz + 1);
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_tilesLock);
		if (m_tilesHeightfieldId == heightfieldInstance->getGuid() && m_tiles.size() == terrainTiles.tiles.size())
			for (size_t i = 0; i < m_tiles.size(); ++i)
				if (m_tileStamps[i] == tileStamps[i])
					terrainTiles.tiles[i] = m_tiles[i];
	}

	// Loaded tiles of instantiated terrain are used if available, avoid reading them from database.
	const TerrainComponent* terrainComponent = nullptr;
	if (world::World* world = context.getWorld())
	{
		world::Entity* terrainEntity = world->getEntity(terrainEntityData->getId());
		terrainComponent = terrainEntity ? terrainEntity->getComponent< TerrainComponent >() : nullptr;
	}

	// Entities aligned by last transform of same operation are reused as long as everything they're aligned from is the same.
	const uint32_t dataHash = DeepHash(data).get();
	const Guid heightfieldId = heightfieldInstance->getGuid();
	Murmur3 memoHash;
	memoHash.begin();
	memoHash.feedBuffer(&dataHash, sizeof(dataHash));
	memoHash.feedBuffer((const uint8_t*)heightfieldId, 16);
	memoHash.end();
	const uint32_t memoKey = memoHash.get();

	AlignedVector< Aligned > lastMemo;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_memosLock);
		const auto it = m_memos.find(memoKey);
		if (it != m_memos.end())
			lastMemo.swap(it->second.aligned);
	}
	AlignedVector< Aligned > memo;

	const AlignedVector< std::wstring >& layerFilters = data->getLayers();
	const AlignToTerrainOperationData::Orientation orientation = data->getOrientation();
	const AlignToTerrainOperationData::GroundFit groundFit = data->getGroundFit();
	const Vector4 up(0.0f, 1.0f, 0.0f, 0.0f);

	TransformContextPipelineCommon pipelineCommon(context);
	boundingBoxCache_t boundingBoxCache;

	// Geometry of external entities in their own local space, shared by every placement of an entity.
	SmallMap< Guid, AlignedVector< GeometryPlacement > > geometryCache;

	Vector4 samplePositions[c_maxFootprintSamplesTotal];
	Vector4 sampleNormals[c_maxFootprintSamplesTotal];

	uint32_t aligned = 0;
	uint32_t reused = 0;
	for (auto layer : inoutSceneAsset->getLayers())
	{
		if (!layer)
			continue;

		if (std::find(layerFilters.begin(), layerFilters.end(), layer->getName()) == layerFilters.end())
			continue;

		auto group = layer->getComponent< world::GroupComponentData >();
		if (!group)
			continue;

		Random rndm;

		for (auto entityData : group->getEntityData())
		{
			if (!entityData)
				continue;

			if (entityData->getComponent< TerrainComponentData >() != nullptr)
				continue;

			const Transform current = entityData->getTransform();
			const Vector4 position = current.translation();
			const float worldX = position.x();
			const float worldZ = position.z();

			// Measure part of entity resting on ground; without measurable geometry, or when fit at center, it collapse to a point.
			// Random orientation may turn any side down, thus entire geometry is kept and measured once rotated.
			AlignedVector< GeometryPlacement > entityPlacements;
			const AlignedVector< GeometryPlacement >* placements = &entityPlacements;
			Aabb3 boundingBox;
			if (orientation == AlignToTerrainOperationData::Orientation::Random)
			{
				if (auto externalEntityData = dynamic_type_cast< const world::ExternalEntityData* >(entityData))
				{
					const Guid& externalId = externalEntityData->getEntityData();
					if (geometryCache.find(externalId) == geometryCache.end())
					{
						const Ref< const world::EntityData > referencedEntityData = context.getObjectReadOnly< world::EntityData >(externalId);
						gatherGeometry(&pipelineCommon, referencedEntityData, Transform::identity(), data->getContactRatio(), geometryCache[externalId], boundingBoxCache, 1);
					}
					placements = &geometryCache[externalId];
				}
				else
					gatherGeometry(&pipelineCommon, entityData, Transform::identity(), data->getContactRatio(), entityPlacements, boundingBoxCache, 0);

				for (const auto& placement : *placements)
					boundingBox.contain(placement.boundingBox);
			}
			else if (groundFit != AlignToTerrainOperationData::GroundFit::Center)
				boundingBox = calculateContactBoundingBox(&pipelineCommon, entityData, data->getContactRatio(), boundingBoxCache, 0);

			// Random rotation is drawn in order of entities in layer, thus part of key.
			Quaternion randomRotation = Quaternion::identity();
			if (orientation == AlignToTerrainOperationData::Orientation::AlignRandomHeading || orientation == AlignToTerrainOperationData::Orientation::RandomHeading)
				randomRotation = Quaternion::fromEulerAngles(rndm.nextFloat() * TWO_PI, 0.0f, 0.0f);
			else if (orientation == AlignToTerrainOperationData::Orientation::Random)
			{
				// Uniformly distributed rotation (Shoemake).
				const float u = rndm.nextFloat();
				const float a = rndm.nextFloat() * TWO_PI;
				const float b = rndm.nextFloat() * TWO_PI;
				randomRotation = Quaternion(
					std::sqrt(1.0f - u) * std::sin(a),
					std::sqrt(1.0f - u) * std::cos(a),
					std::sqrt(u) * std::sin(b),
					std::sqrt(u) * std::cos(b));
			}

			uint64_t key = 0;
			const bool keyed = alignmentKey(terrainComponent, terrainTiles, tileStamps, current, boundingBox, randomRotation, key);
			if (keyed)
			{
				const auto it = std::lower_bound(lastMemo.begin(), lastMemo.end(), key, [](const Aligned& lh, uint64_t rh) {
					return lh.key < rh;
				});
				if (it != lastMemo.end() && it->key == key)
				{
					entityData->setTransform(it->transform);
					memo.push_back(*it);
					++aligned;
					++reused;
					continue;
				}
			}

			Vector4 footprintMin = Vector4::zero();
			Vector4 footprintMax = Vector4::zero();

			Quaternion rotation = current.rotation();

			if (orientation == AlignToTerrainOperationData::Orientation::Align || orientation == AlignToTerrainOperationData::Orientation::AlignRandomHeading)
			{
				// Average surface normal across footprint so large entities follow general slope.
				if (!boundingBox.empty())
					projectFootprint(boundingBox, rotation, footprintMin, footprintMax);

				const int32_t count = sampleFootprint(
					terrainComponent,
					terrainTiles,
					worldX,
					worldZ,
					footprintMin,
					footprintMax,
					samplePositions,
					sampleNormals);

				Vector4 normal = Vector4::zero();
				for (int32_t i = 0; i < count; ++i)
					normal += sampleNormals[i];

				normal = (normal.length() > FUZZY_EPSILON) ? normal.normalized() : Vector4(0.0f, 1.0f, 0.0f, 0.0f);

				// Tilt toward surface normal, entity keep its own heading.
				rotation = slerp(
							   Quaternion(up, normal),
							   Quaternion::identity(),
							   data->getUpness()) *
					Quaternion::fromEulerAngles(current.rotation().toEulerAngles().x(), 0.0f, 0.0f);
			}

			if (orientation == AlignToTerrainOperationData::Orientation::AlignRandomHeading || orientation == AlignToTerrainOperationData::Orientation::RandomHeading)
				rotation = rotation * randomRotation;
			else if (orientation == AlignToTerrainOperationData::Orientation::Random)
				rotation = randomRotation;

			// Footprint depends on the final orientation, hence projected again; randomly rotated entity rests on its lowest point.
			float bottom = 0.0f;
			if (orientation != AlignToTerrainOperationData::Orientation::Random)
			{
				if (!boundingBox.empty())
					projectFootprint(boundingBox, rotation, footprintMin, footprintMax);
			}
			else
			{
				const Aabb3 contactBoundingBox = calculateRotatedContactBoundingBox(*placements, rotation, data->getContactRatio());
				if (!contactBoundingBox.empty())
				{
					if (groundFit != AlignToTerrainOperationData::GroundFit::Center)
					{
						footprintMin = contactBoundingBox.mn.xyz0();
						footprintMax = contactBoundingBox.mx.xyz0();
					}
					bottom = contactBoundingBox.mn.y();
				}
			}

			const int32_t count = sampleFootprint(
				terrainComponent,
				terrainTiles,
				worldX,
				worldZ,
				footprintMin,
				footprintMax,
				samplePositions,
				nullptr);

			const float worldY = resolveHeight(
									 groundFit,
									 (orientation != AlignToTerrainOperationData::Orientation::Random) ? rotation * up : up,
									 worldX,
									 worldZ,
									 samplePositions,
									 count) -
				bottom +
				data->getOffset();

			const Transform transform(Vector4(worldX, worldY, worldZ, 1.0f), rotation);
			entityData->setTransform(transform);
			if (keyed)
				memo.push_back({ key, transform });
			++aligned;
		}
	}

	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_tilesLock);
		m_tilesHeightfieldId = heightfieldInstance->getGuid();
		m_tileStamps = tileStamps;
		m_tiles = terrainTiles.tiles;
	}

	std::sort(memo.begin(), memo.end(), [](const Aligned& lh, const Aligned& rh) {
		return lh.key < rh.key;
	});
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_memosLock);
		Memo& stored = m_memos[memoKey];
		stored.aligned.swap(memo);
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

	log::debug << L"AlignToTerrain; aligned " << aligned << L" entities to terrain, " << reused << L" unchanged." << Endl;
	return true;
}

bool AlignToTerrainOperator::build(
	editor::IPipelineBuilder* pipelineBuilder,
	const ISerializable* operatorData,
	const db::Instance* sourceInstance,
	scene::SceneAsset* inoutSceneAsset,
	bool rebuild) const
{
	// All alignment happens in transform(); nothing to build here.
	return true;
}

}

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
#include "Core/Misc/SafeDestroy.h"
#include "Core/Settings/PropertyString.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Model/Model.h"
#include "Scene/Editor/SceneAsset.h"
#include "Terrain/Editor/AlignToTerrainOperationData.h"
#include "Terrain/Editor/TerrainAsset.h"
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

/*! Maximum number of terrain samples taken along each footprint axis. */
constexpr int32_t c_maxFootprintSamples = 8;

/*! Maximum number of samples taken across an entire footprint. */
constexpr int32_t c_maxFootprintSamplesTotal = c_maxFootprintSamples * c_maxFootprintSamples;

/*! Guard against dividing by a near horizontal entity up axis. */
constexpr float c_minUpY = 0.001f;

/*! Maximum entity nesting depth traversed when measuring bounding boxes. */
constexpr int32_t c_maxEntityDepth = 8;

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

/*! Entity to align, and tile of heightfield it's placed in. */
struct Visit
{
	Quaternion randomRotation;
	world::EntityData* entityData;
	int32_t tile;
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

/*! Sample terrain below entity's projected footprint, relative to entity origin, at no coarser resolution than terrain.
 * Footprint smaller than a cell collapse into a single sample at entity origin; out normals are optional, return number of samples.
 */
int32_t sampleFootprint(
	const hf::VirtualHeightfield& heightfield,
	float worldX,
	float worldZ,
	const Vector4& footprintMin,
	const Vector4& footprintMax,
	Vector4* outPositions,
	Vector4* outNormals)
{
	const float cellSize = heightfield.getWorldExtent().x() / (float)heightfield.getSize();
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

			outPositions[count] = Vector4(worldSampleX, heightfield.getWorldHeight(worldSampleX, worldSampleZ), worldSampleZ, 1.0f);
			if (outNormals)
			{
				float gridX, gridZ;
				heightfield.worldToGrid(worldSampleX, worldSampleZ, gridX, gridZ);
				outNormals[count] = heightfield.normalAt(gridX, gridZ);
			}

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

	const hf::VirtualHeightfield virtualHeightfield(heightfieldInstance, heightfieldAsset);
	if (virtualHeightfield.getSize() <= 0)
		return true;

	const AlignedVector< std::wstring >& layerFilters = data->getLayers();
	const AlignToTerrainOperationData::Orientation orientation = data->getOrientation();
	const AlignToTerrainOperationData::GroundFit groundFit = data->getGroundFit();
	const Vector4 up(0.0f, 1.0f, 0.0f, 0.0f);
	const int32_t tileSize = virtualHeightfield.getSize() / virtualHeightfield.getTileCount();

	TransformContextPipelineCommon pipelineCommon(context);
	boundingBoxCache_t boundingBoxCache;

	// Geometry of external entities in their own local space, shared by every placement of an entity.
	SmallMap< Guid, AlignedVector< GeometryPlacement > > geometryCache;

	Vector4 samplePositions[c_maxFootprintSamplesTotal];
	Vector4 sampleNormals[c_maxFootprintSamplesTotal];

	uint32_t aligned = 0;
	for (auto layer : inoutSceneAsset->getLayers())
	{
		if (!layer)
			continue;

		if (std::find(layerFilters.begin(), layerFilters.end(), layer->getName()) == layerFilters.end())
			continue;

		auto group = layer->getComponent< world::GroupComponentData >();
		if (!group)
			continue;

		// Random rotations are drawn in order of entities in layer.
		Random rndm;
		AlignedVector< Visit > visits;
		for (auto entityData : group->getEntityData())
		{
			if (!entityData)
				continue;

			if (entityData->getComponent< TerrainComponentData >() != nullptr)
				continue;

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

			float gridX, gridZ;
			const Vector4 position = entityData->getTransform().translation();
			virtualHeightfield.worldToGrid(position.x(), position.z(), gridX, gridZ);
			const int32_t tileX = clamp((int32_t)gridX, 0, virtualHeightfield.getSize() - 1) / tileSize;
			const int32_t tileZ = clamp((int32_t)gridZ, 0, virtualHeightfield.getSize() - 1) / tileSize;
			visits.push_back({ randomRotation, entityData, tileX + tileZ * virtualHeightfield.getTileCount() });
		}

		// Entities of same tile are aligned together, so each tile is only loaded once.
		std::sort(visits.begin(), visits.end(), [](const Visit& lh, const Visit& rh) {
			return lh.tile < rh.tile;
		});

		for (const auto& visit : visits)
		{
			world::EntityData* entityData = visit.entityData;
			const Quaternion& randomRotation = visit.randomRotation;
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

			Vector4 footprintMin = Vector4::zero();
			Vector4 footprintMax = Vector4::zero();

			Quaternion rotation = current.rotation();

			if (orientation == AlignToTerrainOperationData::Orientation::Align || orientation == AlignToTerrainOperationData::Orientation::AlignRandomHeading)
			{
				// Average surface normal across footprint so large entities follow general slope.
				if (!boundingBox.empty())
					projectFootprint(boundingBox, rotation, footprintMin, footprintMax);

				const int32_t count = sampleFootprint(
					virtualHeightfield,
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
				virtualHeightfield,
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
			++aligned;
		}
	}

	log::debug << L"AlignToTerrain; aligned " << aligned << L" entities to terrain." << Endl;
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

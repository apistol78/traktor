/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Core/Containers/SmallMap.h"
#include "Core/Guid.h"
#include "Core/Math/Aabb3.h"
#include "Core/Math/Quaternion.h"
#include "Core/Math/Transform.h"
#include "Core/Math/Vector4.h"
#include "Core/Thread/Semaphore.h"
#include "Scene/Editor/ISceneOperator.h"
#include "Terrain/Editor/ScatterOnTerrainOperationData.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_TERRAIN_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::editor
{

class IPipelineCommon;

}

namespace traktor::hf
{

class VirtualHeightfield;

}

namespace traktor::world
{

class EntityData;
class EntityReplicatorCache;

}

namespace traktor::terrain
{

/*! Scene operator which scatter instances of entities over terrain, by density of heightfield attributes.
 * \ingroup Terrain
 *
 * Each cell of a grid, as large as spacing, has one candidate position; candidates are picked in random order, skipping
 * those too close to picked ones, to entities already in target layer or to entities scattered into earlier target layers.
 * Picked candidates scatter an entity by probability of density, until requested number of entities are scattered,
 * thus density of one scatter entities as dense as spacing allow and lower density proportionally fewer.
 * Layers of same target layer are picked together, in one random order, so their entities mix.
 * Nothing is scattered within half spacing of bounding boxes of entities in avoid layers.
 * Candidates only depend on heightfield and layer, thus they are kept between transforms.
 */
class T_DLLCLASS ScatterOnTerrainOperator : public scene::ISceneOperator
{
	T_RTTI_CLASS;

public:
	virtual bool create(const editor::IPipelineSettings* settings) override final;

	virtual void destroy() override final;

	virtual TypeInfoSet getOperatorTypes() const override final;

	virtual void addDependencies(
		editor::IPipelineDepends* pipelineDepends,
		const ISerializable* operatorData
	) const override final;

	virtual bool isGeometricTransform() const override final;

	virtual bool transform(
		const scene::ISceneOperator::TransformContext& context,
		const ISerializable* operatorData,
		scene::SceneAsset* inoutSceneAsset
	) override final;

	virtual bool build(
		editor::IPipelineBuilder* pipelineBuilder,
		const ISerializable* operatorData,
		const db::Instance* sourceInstance,
		scene::SceneAsset* inoutSceneAsset,
		bool rebuild
	) const override final;

private:
	//! Candidate position of a cell; lowest keys are picked first.
	struct Candidate
	{
		float key;
		float y;
		int32_t cellX;
		int32_t cellZ;
		bool scattered; //!< Entity is scattered by probability of density, otherwise candidate only keep its space.
	};

	//! Candidates of a layer, in order they are picked.
	struct LayerCandidates
	{
		uint32_t hash = 0; //!< Hash of heightfield and layer which candidates were sampled from.
		AlignedVector< Candidate > candidates;
		size_t next = 0;	   //!< Next candidate to pick.
		bool complete = false; //!< False if not sampled, or if only first candidates are kept.
	};

	//! Entity scattered by a layer.
	struct Placement
	{
		Transform transform;
		int32_t layer;
		int32_t cellX;
		int32_t cellZ;
	};

	//! Area on ground covered by bounding box of entity in avoid layer.
	struct AvoidArea
	{
		Vector4 position;
		Quaternion heading;
		Aabb3 footprint; //!< Bounding box relative to position and heading.
	};

	//! Bounding boxes of external entities, keyed by their instance id.
	typedef SmallMap< Guid, Aabb3 > boundingBoxCache_t;

	Ref< world::EntityReplicatorCache > m_entityReplicatorCache;
	Semaphore m_lock;
	AlignedVector< LayerCandidates > m_layerCandidates; //!< Candidates of each layer, from last transform.

	//! Areas of every entity in avoid layers.
	void getAvoidAreas(
		const scene::ISceneOperator::TransformContext& context,
		const ScatterOnTerrainOperationData* data,
		const scene::SceneAsset* sceneAsset,
		AlignedVector< AvoidArea >& outAvoidAreas
	) const;

	//! Bounding box of entity, including its children, in its own local space; empty if entity has no geometry.
	Aabb3 calculateBoundingBox(
		editor::IPipelineCommon* pipelineCommon,
		const world::EntityData* entityData,
		boundingBoxCache_t& inoutCache,
		int32_t depth
	) const;

	//! Every candidate of layer, in order they are picked.
	void getCandidates(
		const hf::VirtualHeightfield& virtualHeightfield,
		const ScatterOnTerrainOperationData::Layer& layer,
		AlignedVector< Candidate >& outCandidates
	) const;
};

}

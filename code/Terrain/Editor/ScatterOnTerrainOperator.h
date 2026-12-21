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
#include "Core/Math/Transform.h"
#include "Core/Math/Vector4.h"
#include "Core/Thread/Semaphore.h"
#include "Scene/Editor/ISceneOperator.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_TERRAIN_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::hf
{

class TileStorage;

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
	) const override final;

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

	//! Sorted candidates of last scattering of a layer; only as many as have been needed.
	struct CachedCandidates
	{
		uint32_t hash = 0;	//!< Hash of heightfield which candidates are gathered from.
		bool complete = false;	//!< No more candidates exist.
		AlignedVector< Candidate > candidates;
	};

	//! Entity scattered by a layer.
	struct Placement
	{
		Transform transform;
		int32_t layer;
		int32_t cellX;
		int32_t cellZ;
	};

	//! Entities scattered by last transform of an operation, in order of layers.
	struct Memo
	{
		AlignedVector< Placement > placements;
		uint32_t lastUsed = 0;
	};

	mutable Semaphore m_candidatesLock;
	mutable SmallMap< uint32_t, CachedCandidates > m_candidates;	//!< Keyed by seed and spacing, thus each layer keep its own.
	mutable Semaphore m_memosLock;
	mutable SmallMap< uint64_t, Memo > m_memos;	//!< Keyed by everything scattering depends on.
	mutable uint32_t m_memoCounter = 0;

	/*! Sorted candidates of a layer, gathered from heightfield tiles unless kept from last scattering.
	 * \param heightfieldHash Hash of heightfield and its stored tiles.
	 * \param count Number of candidates needed; fewer are returned only if no more exist.
	 */
	bool getCandidates(
		const hf::TileStorage& storage,
		const Vector4& worldExtent,
		int32_t tileCount,
		uint32_t heightfieldHash,
		uint32_t seed,
		uint8_t attribute,
		float spacing,
		size_t count,
		AlignedVector< Candidate >& outCandidates
	) const;
};

}

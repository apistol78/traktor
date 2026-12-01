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

namespace traktor::terrain
{

/*! Scene operator which scatter instances of an entity over terrain, by density of a heightfield attribute.
 * \ingroup Terrain
 *
 * Each cell of a grid, as large as spacing, has one candidate position; the requested number of candidates
 * are picked in order of random value divided by density, skipping those too close to picked ones.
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
	};

	//! Sorted candidates of last scattering of a seed.
	struct CachedCandidates
	{
		uint32_t hash = 0;	//!< Hash of heightfield and parameters which candidates are gathered from.
		AlignedVector< Candidate > candidates;
	};

	std::wstring m_heightfieldCachePath;
	mutable Semaphore m_candidatesLock;
	mutable SmallMap< uint32_t, CachedCandidates > m_candidates;	//!< Keyed by seed, thus each scattering keep its own.
};

}

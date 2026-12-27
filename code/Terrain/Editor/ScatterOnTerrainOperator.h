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
#include "Core/Math/Transform.h"
#include "Core/Math/Vector4.h"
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

class VirtualHeightfield;

}

namespace traktor::terrain
{

class ScatterOnTerrainOperationData;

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

	//! Entity scattered by a layer.
	struct Placement
	{
		Transform transform;
		int32_t layer;
		int32_t cellX;
		int32_t cellZ;
	};

	//! Every candidate of each layer, in order they are picked.
	void getCandidates(
		const hf::VirtualHeightfield& virtualHeightfield,
		const ScatterOnTerrainOperationData* data,
		AlignedVector< AlignedVector< Candidate > >& outCandidates
	) const;
};

}

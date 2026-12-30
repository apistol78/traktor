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
#include "Core/Math/Color4f.h"
#include "Core/Math/Vector4.h"
#include "Core/Object.h"
#include "Core/Ref.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_TERRAIN_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::db
{

class Instance;

}

namespace traktor::hf
{

class EditLayerData;
class HeightfieldAsset;
class VirtualHeightfield;

}

namespace traktor::terrain
{

/*! Source heightfield of terrain being edited.
 * \ingroup Terrain
 *
 * Heightfield is read as output of edit layer, thus of layers up to and including it;
 * edits are written into edit layer, which take over each edited sample through its mask;
 * heights of delta edit layer are written relative to output of layer below.
 * Reads with merged set read output of all layers, as displayed.
 */
class T_DLLCLASS TerrainEditData : public Object
{
	T_RTTI_CLASS;

public:
	//! \param editLayerId Identifier of edit layer which is edited, or -1 to only read all layers merged.
	bool create(const db::Instance* heightfieldInstance, const hf::HeightfieldAsset* heightfieldAsset, int32_t editLayerId);

	int32_t getSize() const { return m_size; }

	int32_t getTileCount() const { return m_tileCount; }

	int32_t getTileSize() const { return m_tileSize; }

	const Vector4& getWorldExtent() const { return m_worldExtent; }

	float getGridHeightNearest(int32_t gridX, int32_t gridZ, bool merged = false);

	float getGridHeightBilinear(float gridX, float gridZ, bool merged = false);

	float getWorldHeight(float worldX, float worldZ, bool merged = false);

	void setGridHeight(int32_t gridX, int32_t gridZ, float unitY);

	bool getGridCut(int32_t gridX, int32_t gridZ, bool merged = false);

	void setGridCut(int32_t gridX, int32_t gridZ, bool cut);

	uint8_t getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute, bool merged = false);

	void setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density);

	Vector4 normalAt(float gridX, float gridZ, bool merged = false);

	float worldToUnit(float worldY) const;

	void worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const;

	//! Weights, hf::Heightfield::MaxMaterials, of all materials in a sample.
	bool getMaterials(int32_t x, int32_t z, float* outWeights, bool merged = false);

	bool setMaterials(int32_t x, int32_t z, const float* weights);

	bool getColor(int32_t x, int32_t z, Color4f& outColor, bool merged = false);

	bool setColor(int32_t x, int32_t z, const Color4f& color);

	//! Samples around edits which are evaluated again when written.
	static constexpr int32_t Margin = 128;

	//! Save edits into edit layer, and evaluate layers again onto edited samples and a margin around them.
	bool writeHeightfield();

private:
	Ref< const db::Instance > m_assetInstance;
	Ref< const hf::HeightfieldAsset > m_asset;
	Ref< hf::VirtualHeightfield > m_merged; //!< Output of all layers.
	Ref< hf::VirtualHeightfield > m_level;	//!< Output of layers up to edit layer, never saved; same as merged if edit layer is top, or without edit layer.
	Ref< hf::EditLayerData > m_edit;
	AlignedVector< bool > m_evaluated;		//!< Blocks of level which has been evaluated.
	Vector4 m_worldExtent = Vector4::zero();
	int32_t m_size = 0;
	int32_t m_tileCount = 0;
	int32_t m_tileSize = 0;
	int32_t m_layer = -1;					//!< Index of edit layer.
	bool m_delta = false;
	int32_t m_edited[4] = { 0, 0, 0, 0 };	//!< Rectangle of samples edited since last written; end isn't included.

	//! Heightfield to read around sample; level is evaluated there when first read.
	const hf::VirtualHeightfield* getHeightfield(int32_t gridX, int32_t gridZ, bool merged);

	//! Prepare sample of edit layer for edit; false if sample can't be edited.
	bool editSample(int32_t x, int32_t z);

	//! Height painted into edit layer for height of sample; delta edit layer keep height relative to output of layer below.
	float paintedHeight(int32_t x, int32_t z, float unitY) const;
};

}

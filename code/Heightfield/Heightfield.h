/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Math/Aabb3.h"
#include "Core/Math/Color4f.h"
#include "Core/Misc/AutoPtr.h"
#include "Core/Object.h"
#include "Heightfield/HeightfieldTypes.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::hf
{

/*!
 * \ingroup Heightfield
 */
class T_DLLCLASS Heightfield : public Object
{
	T_RTTI_CLASS;

public:
	enum
	{
		//! Number of individual attribute layers.
		MaxAttributes = 16,

		//! Number of materials which splats can weight; at most four per grid sample.
		MaxMaterials = 8
	};

	//! Optional layers of four 8-bit channels per grid sample.
	enum Layers : uint32_t
	{
		LySplat = 1,	//!< Material weights.
		LyColor = 2,	//!< Color.
		LyIndex = 4,	//!< Material of each splat weight.
		LyAll = LySplat | LyColor | LyIndex
	};

	explicit Heightfield(
		int32_t size,
		const Vector4& worldExtent,
		const Vector4& worldCenter);

	/*! Set extent of heightfield in world.
	 *
	 * Heights are stored normalized, thus changing the extent
	 * reinterprets the grid; cell bounds are updated accordingly.
	 */
	void setWorldExtent(const Vector4& worldExtent);

	//! Set horizontal center of heightfield in world, origin by default; cell bounds are updated accordingly.
	void setWorldCenter(const Vector4& worldCenter);

	void setGridHeight(int32_t gridX, int32_t gridZ, float unitY);

	void setGridCut(int32_t gridX, int32_t gridZ, bool cut);

	/*! Set density of a single attribute in a grid cell.
	 *
	 * Attributes are independent layers; setting one leave the others untouched.
	 * The layer is allocated on first use.
	 */
	void setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density);

	/*! Set weights, MaxMaterials, of all materials in a grid sample.
	 *
	 * Four largest weights are kept, scaled to keep total weight of sample.
	 * Splat layer is allocated on first use, index layer once a sample need other than the first four materials.
	 */
	void setGridMaterials(int32_t gridX, int32_t gridZ, const float* weights);

	//! Set color of a grid sample; the layer is allocated on first use.
	void setGridColor(int32_t gridX, int32_t gridZ, const Color4f& color);

	float getGridHeightNearest(int32_t gridX, int32_t gridZ) const;

	float getGridHeightNearestUnsafe(int32_t gridX, int32_t gridZ) const { return m_heights[gridX + gridZ * m_size] / 65535.0f; }

	float getGridHeightBilinear(float gridX, float gridZ) const;

	float getWorldHeight(float worldX, float worldZ) const;

	bool getGridCut(int32_t gridX, int32_t gridZ) const;

	bool getWorldCut(float worldX, float worldZ) const;

	//! Density of a single attribute in a grid cell, 0 to 255.
	uint8_t getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const;

	//! Bilinear filtered density of a single attribute at a world position, 0 to 1.
	float getWorldAttributeDensity(float worldX, float worldZ, uint8_t attribute) const;

	//! Weights, MaxMaterials, of all materials in a grid sample; only first material if splat layer doesn't exist.
	void getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const;

	//! Color of a grid sample; neutral grey if the layer doesn't exist.
	Color4f getGridColor(int32_t gridX, int32_t gridZ) const;

	void gridToWorld(int32_t gridX, int32_t gridZ, float& outWorldX, float& outWorldZ) const;

	void gridToWorld(float gridX, float gridZ, float& outWorldX, float& outWorldZ) const;

	Vector4 gridToWorld(float gridX, float gridZ) const;

	void worldToGrid(float worldX, float worldZ, int32_t& outGridX, int32_t& outGridZ) const;

	void worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const;

	float unitToWorld(float unitY) const;

	float worldToUnit(float worldY) const;

	Vector4 normalAt(float gridX, float gridZ) const;

	bool queryRay(const Vector4& worldRayOrigin, const Vector4& worldRayDirection, Scalar& outDistance) const;

	int32_t getSize() const { return m_size; }

	const Vector4& getWorldExtent() const { return m_worldExtent; }

	const Vector4& getWorldCenter() const { return m_worldCenter; }

	height_t* getHeights() { return m_heights.ptr(); }

	const height_t* getHeights() const { return m_heights.c_ptr(); }

	uint8_t* getCuts() { return m_cuts.ptr(); }

	const uint8_t* getCuts() const { return m_cuts.c_ptr(); }

	//! Allocate, and clear, an attribute layer unless it already exist.
	uint8_t* createAttributes(uint8_t attribute);

	//! Raw attribute layer; null when the layer has never been written.
	const uint8_t* getAttributes(uint8_t attribute) const;

	//! True if the attribute layer exist and contain any density.
	bool haveAttribute(uint8_t attribute) const;

	//! Allocate splat layer, four 8-bit weights per sample, cleared to first material unless it already exist.
	uint8_t* createSplats();

	//! Raw splat layer; null when the layer has never been written.
	const uint8_t* getSplats() const { return m_splats.c_ptr(); }

	//! Allocate index layer, material of each splat weight, cleared to first four materials unless it already exist.
	uint8_t* createIndices();

	//! Raw index layer; null when splat weights are of the first four materials.
	const uint8_t* getIndices() const { return m_indices.c_ptr(); }

	//! Allocate color layer, 8-bit RGBA per sample, cleared to neutral grey unless it already exist.
	uint8_t* createColors();

	//! Raw color layer; null when the layer has never been written.
	const uint8_t* getColors() const { return m_colors.c_ptr(); }

	int32_t gridToCell(int32_t grid) const;

	void updateCellBounds();

	void updateCellBounds(int32_t gridX, int32_t gridZ);

	void updateCellBounds(int32_t gridX0, int32_t gridY0, int32_t gridX1, int32_t gridY1);

private:
	int32_t m_size = 0;
	int32_t m_cellBoundsPitch = 0;
	Vector4 m_worldExtent = Vector4::zero();
	Vector4 m_worldCenter = Vector4::zero();
	float m_worldExtentFloats[4];
	float m_worldCenterFloats[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	AutoArrayPtr< height_t > m_heights;
	AutoArrayPtr< uint8_t > m_cuts;
	AutoArrayPtr< uint8_t > m_attributes[MaxAttributes];
	AutoArrayPtr< uint8_t > m_splats;
	AutoArrayPtr< uint8_t > m_colors;
	AutoArrayPtr< uint8_t > m_indices;
	AutoArrayPtr< Aabb3 > m_cellBounds;
};

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Math/Color4f.h"
#include "Core/Object.h"
#include "Core/RefArray.h"
#include "Heightfield/Heightfield.h"

namespace traktor
{

class IMappedFile;

}

namespace traktor::hf
{

/*! Tile of a heightfield read directly from mapped data of its instance.
 * \ingroup Heightfield
 *
 * Coordinates must be within tile. Created by TileStorage.
 */
class MappedTile : public Object
{
	T_RTTI_CLASS;

public:
	explicit MappedTile(int32_t size);

	bool haveAttribute(uint8_t attribute) const { return attribute < Heightfield::MaxAttributes && m_attributes[attribute] != nullptr; }

	bool haveMaterials() const { return m_splats != nullptr; }

	bool haveColor() const { return m_colors != nullptr; }

	float getGridHeight(int32_t gridX, int32_t gridZ) const;

	bool getGridCut(int32_t gridX, int32_t gridZ) const;

	uint8_t getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const;

	void getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const;

	Color4f getGridColor(int32_t gridX, int32_t gridZ) const;

private:
	friend class TileStorage;

	int32_t m_size;
	RefArray< IMappedFile > m_files;
	const height_t* m_heights = nullptr;
	const uint8_t* m_cuts = nullptr;
	const uint8_t* m_splats = nullptr;	//!< Null if every sample is of first material.
	const uint8_t* m_colors = nullptr;	//!< Null if every sample is neutral grey.
	const uint8_t* m_indices = nullptr; //!< Null if splats are of first four materials.
	const uint8_t* m_attributes[Heightfield::MaxAttributes] = {};
};

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/MappedTile.h"

#include "Core/Io/IMappedFile.h"

#include <algorithm>

namespace traktor::hf
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.MappedTile", MappedTile, Object)

MappedTile::MappedTile(int32_t size)
	: m_size(size)
{
}

float MappedTile::getGridHeight(int32_t gridX, int32_t gridZ) const
{
	return m_heights[gridX + gridZ * m_size] / 65535.0f;
}

bool MappedTile::getGridCut(int32_t gridX, int32_t gridZ) const
{
	const int32_t offset = gridX + gridZ * m_size;
	return (m_cuts[offset / 8] & (1 << (offset & 7))) != 0;
}

uint8_t MappedTile::getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const
{
	return haveAttribute(attribute) ? m_attributes[attribute][gridX + gridZ * m_size] : 0;
}

void MappedTile::getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const
{
	std::fill_n(outWeights, (int32_t)Heightfield::MaxMaterials, 0.0f);
	if (!m_splats)
	{
		outWeights[0] = 1.0f;
		return;
	}

	const size_t offset = ((size_t)gridX + (size_t)gridZ * m_size) * 4;
	for (int32_t i = 0; i < 4; ++i)
	{
		const int32_t material = m_indices ? m_indices[offset + i] : i;
		if (material < Heightfield::MaxMaterials)
			outWeights[material] += m_splats[offset + i] / 255.0f;
	}
}

Color4f MappedTile::getGridColor(int32_t gridX, int32_t gridZ) const
{
	if (!m_colors)
		return Color4f(128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 0.0f);

	const uint8_t* color = m_colors + ((size_t)gridX + (size_t)gridZ * m_size) * 4;
	return Color4f(color[0] / 255.0f, color[1] / 255.0f, color[2] / 255.0f, color[3] / 255.0f);
}

}

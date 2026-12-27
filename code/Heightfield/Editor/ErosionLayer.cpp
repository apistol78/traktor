/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/ErosionLayer.h"

#include "Core/Math/MathUtils.h"
#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Heightfield/Editor/ErosionFilter.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace traktor::hf
{
namespace
{

const int32_t c_margin = 32; //!< Erosion samples around region which droplets enter region from.

//! Catmull-Rom spline between p1 and p2.
float catmullRom(float p0, float p1, float p2, float p3, float t)
{
	return p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
}

//! Bicubic Catmull-Rom sample of difference in unit heights, a - b, of two heightfields of same size, clamped at edges.
float sampleCubicDifference(const Heightfield* a, const Heightfield* b, float gridX, float gridZ)
{
	const int32_t size = a->getSize();
	const int32_t ix = (int32_t)std::floor(gridX);
	const int32_t iz = (int32_t)std::floor(gridZ);

	float rows[4];
	for (int32_t j = 0; j < 4; ++j)
	{
		const int32_t z = clamp(iz + j - 1, 0, size - 1);
		float p[4];
		for (int32_t i = 0; i < 4; ++i)
		{
			const int32_t x = clamp(ix + i - 1, 0, size - 1);
			p[i] = a->getGridHeightNearestUnsafe(x, z) - b->getGridHeightNearestUnsafe(x, z);
		}
		rows[j] = catmullRom(p[0], p[1], p[2], p[3], gridX - ix);
	}
	return catmullRom(rows[0], rows[1], rows[2], rows[3], gridZ - iz);
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.ErosionLayer", 1, ErosionLayer, HeightfieldAssetLayer)

void ErosionLayer::apply(VirtualHeightfield* inoutHeightfield) const
{
	const VirtualHeightfield::Region& region = inoutHeightfield->getRegion();
	const Vector4& worldExtent = inoutHeightfield->getWorldExtent();
	const int32_t size = inoutHeightfield->getSize();
	const int32_t cells = (m_resolution > 0.0f) ? clamp((int32_t)(worldExtent.x() / m_resolution + 0.5f), 2, size) : size;

	// Square of erosion samples, with a margin, around region; within heightfield.
	const int32_t cx0 = clamp((int32_t)((int64_t)region.x0 * cells / size) - c_margin, 0, cells - 1);
	const int32_t cz0 = clamp((int32_t)((int64_t)region.z0 * cells / size) - c_margin, 0, cells - 1);
	const int32_t cx1 = clamp((int32_t)((int64_t)region.x1 * cells / size) + c_margin, 1, cells);
	const int32_t cz1 = clamp((int32_t)((int64_t)region.z1 * cells / size) + c_margin, 1, cells);
	const int32_t erodedSize = std::max(cx1 - cx0, cz1 - cz0);
	const int32_t x0 = std::min(cx0, cells - erodedSize);
	const int32_t z0 = std::min(cz0, cells - erodedSize);

	const float spacingX = worldExtent.x() / cells;
	const float spacingZ = worldExtent.z() / cells;
	Ref< Heightfield > source = new Heightfield(
		erodedSize,
		Vector4(spacingX * erodedSize, worldExtent.y(), spacingZ * erodedSize, 0.0f),
		Vector4(spacingX * (x0 + (erodedSize - cells) * 0.5f), 0.0f, spacingZ * (z0 + (erodedSize - cells) * 0.5f), 0.0f)
	);
	for (int32_t z = 0; z < erodedSize; ++z)
		for (int32_t x = 0; x < erodedSize; ++x)
			source->setGridHeight(x, z, inoutHeightfield->getGridHeightNearest((int32_t)((x0 + x + 0.5) * size / cells), (int32_t)((z0 + z + 0.5) * size / cells)));

	Ref< Heightfield > eroded = new Heightfield(erodedSize, source->getWorldExtent(), source->getWorldCenter());
	std::memcpy(eroded->getHeights(), source->getHeights(), (size_t)erodedSize * erodedSize * sizeof(height_t));

	// Droplets of layer are spread evenly over whole heightfield.
	ErosionFilter::Parameters parameters = m_parameters;
	parameters.iterations = (int32_t)(m_parameters.iterations * 1000.0 * erodedSize * erodedSize / ((double)cells * cells));
	ErosionFilter(parameters).apply(eroded);

	// Change of heights by erosion is upsampled onto region where mask cover.
	const LayerMask mask(inoutHeightfield, getId());
	for (int32_t z = region.z0; z < region.z1; ++z)
	{
		for (int32_t x = region.x0; x < region.x1; ++x)
		{
			const uint16_t m = mask.get(x, z);
			if (m == 0)
				continue;

			float worldX, worldZ, gridX, gridZ;
			inoutHeightfield->gridToWorld(x, z, worldX, worldZ);
			source->worldToGrid(worldX, worldZ, gridX, gridZ);
			inoutHeightfield->setGridHeight(x, z, inoutHeightfield->getGridHeightNearest(x, z) + sampleCubicDifference(eroded, source, gridX, gridZ) * (m / 65535.0f));
		}
	}
}

void ErosionLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);
	s >> Member< int32_t >(L"iterations", m_parameters.iterations, AttributeRange(0));
	s >> Member< float >(L"resolution", m_resolution, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));

	if (s.getVersion< ErosionLayer >() >= 1)
	{
		s >> Member< float >(L"capacity", m_parameters.capacity, AttributeRange(0.0f));
		s >> Member< float >(L"minSlope", m_parameters.minSlope, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
		s >> Member< float >(L"evaporation", m_parameters.evaporation, AttributeRange(0.0f, 1.0f));
		s >> Member< float >(L"erosion", m_parameters.erosion, AttributeRange(0.0f, 1.0f));
		s >> Member< float >(L"deposition", m_parameters.deposition, AttributeRange(0.0f, 1.0f));
		s >> Member< float >(L"inertia", m_parameters.inertia, AttributeRange(0.0f, 1.0f));
		s >> Member< float >(L"gravity", m_parameters.gravity, AttributeRange(0.0f));
	}
}

}

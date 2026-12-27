/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/NoiseLayer.h"

#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Heightfield/Editor/Noise.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"

namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.NoiseLayer", 0, NoiseLayer, HeightfieldAssetLayer)

void NoiseLayer::apply(VirtualHeightfield* inoutHeightfield) const
{
	if (m_scale <= 0.0f)
		return;

	const LayerMask mask(inoutHeightfield, getId());
	const VirtualHeightfield::Region& region = inoutHeightfield->getRegion();
	for (int32_t z = region.z0; z < region.z1; ++z)
	{
		for (int32_t x = region.x0; x < region.x1; ++x)
		{
			const uint16_t m = mask.get(x, z);
			if (m == 0)
				continue;

			float worldX, worldZ;
			inoutHeightfield->gridToWorld(x, z, worldX, worldZ);
			const float noise = m_offset + m_amplitude * fbmNoise(worldX / m_scale, worldZ / m_scale, m_octaves, (uint32_t)m_seed);
			const float height = inoutHeightfield->unitToWorld(inoutHeightfield->getGridHeightNearest(x, z));
			inoutHeightfield->setGridHeight(x, z, inoutHeightfield->worldToUnit(height + noise * m / 65535.0f));
		}
	}
}

void NoiseLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);
	s >> Member< int32_t >(L"seed", m_seed);
	s >> Member< float >(L"scale", m_scale, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< int32_t >(L"octaves", m_octaves, AttributeRange(1, 12));
	s >> Member< float >(L"amplitude", m_amplitude, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"offset", m_offset, AttributeUnit(UnitType::Metres));
}

}

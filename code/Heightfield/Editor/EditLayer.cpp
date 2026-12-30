/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/EditLayer.h"

#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Heightfield/Editor/EditLayerData.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"

namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.EditLayer", 1, EditLayer, HeightfieldAssetLayer)

EditLayer::EditLayer(const std::wstring& name)
:	HeightfieldAssetLayer(name)
{
}

void EditLayer::apply(const db::Instance* assetInstance, const HeightfieldAsset* asset, VirtualHeightfield* inoutHeightfield) const
{
	const EditLayerData data(inoutHeightfield, getId());
	const VirtualHeightfield* samples = data.getSamples();

	const VirtualHeightfield::Region& region = inoutHeightfield->getRegion();
	for (int32_t z = region.z0; z < region.z1; ++z)
	{
		for (int32_t x = region.x0; x < region.x1; ++x)
		{
			const uint16_t mask = data.getMask(x, z);
			if (mask == 0)
				continue;

			// Delta is added onto layer below by mask, otherwise heights are blended by mask.
			const float m = mask / 65535.0f;
			const float below = inoutHeightfield->getGridHeightNearest(x, z);
			const float height = samples->getGridHeightNearest(x, z);
			inoutHeightfield->setGridHeight(x, z, m_delta ? below + (height - ZeroDelta / 65535.0f) * m : lerp(below, height, m));

			if (mask >= 32768)
				inoutHeightfield->setGridCut(x, z, samples->getGridCut(x, z));

			// Channels which aren't painted are kept.
			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
				if (samples->haveGridAttribute(x, z, a))
					inoutHeightfield->setGridAttribute(x, z, a, (uint8_t)(lerp((float)inoutHeightfield->getGridAttributeDensity(x, z, a), (float)samples->getGridAttributeDensity(x, z, a), m) + 0.5f));

			if (samples->haveGridMaterials(x, z))
			{
				float weights[Heightfield::MaxMaterials];
				float belowWeights[Heightfield::MaxMaterials];
				samples->getGridMaterials(x, z, weights);
				inoutHeightfield->getGridMaterials(x, z, belowWeights);
				for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
					weights[i] = lerp(belowWeights[i], weights[i], m);
				inoutHeightfield->setGridMaterials(x, z, weights);
			}

			if (samples->haveGridColor(x, z))
				inoutHeightfield->setGridColor(x, z, lerp(inoutHeightfield->getGridColor(x, z), samples->getGridColor(x, z), Scalar(m)));
		}
	}
}

void EditLayer::serialize(ISerializer& s)
{
	T_ASSERT(s.getVersion< EditLayer >() >= 1);
	HeightfieldAssetLayer::serialize(s);
	s >> Member< bool >(L"delta", m_delta);
}

}

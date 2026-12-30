/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/HeightfieldOverview.h"

#include "Core/Math/Vector4.h"
#include "Core/Ref.h"
#include "Heightfield/Heightfield.h"

namespace traktor::hf
{
namespace
{

const float c_sampleDistance = 2.0f; //!< Maximum distance between overview samples, in world units.
const int32_t c_minSize = 2048;		 //!< Overview isn't downsampled below this size.
const int32_t c_maxSize = 4096;		 //!< Overview is downsampled until within this size, regardless of sample distance.

}

int32_t HeightfieldOverview::calculateSize(int32_t size, float worldSize)
{
	int32_t step = 1;
	while ((size % (step * 2)) == 0 && size / (step * 2) >= c_minSize && (size / step > c_maxSize || step * 2 * worldSize / size <= c_sampleDistance))
		step *= 2;
	return size / step;
}

void HeightfieldOverview::filter(const Heightfield* part, const VirtualHeightfield::Region& region, int32_t step, Heightfield* overview, int32_t x, int32_t z)
{
	const int32_t partSize = part->getSize();
	const uint32_t n = step * step;

	// Part without a channel contribute the channel's default, a single sample read with zero stride.
	Ref< Heightfield > defaults = new Heightfield(1, Vector4(1.0f, 1.0f, 1.0f, 0.0f), Vector4::zero());
	const uint8_t* splats = part->getSplats() ? part->getSplats() : defaults->createSplats();
	const uint8_t* indices = part->getIndices() ? part->getIndices() : defaults->createIndices();
	const uint8_t* colors = part->getColors() ? part->getColors() : defaults->createColors();
	const size_t splatStride = part->getSplats() ? 4 : 0;
	const size_t indexStride = part->getIndices() ? 4 : 0;
	const size_t colorStride = part->getColors() ? 4 : 0;
	uint8_t* overviewColors = (part->getColors() || overview->getColors()) ? overview->createColors() : nullptr;
	const bool materials = (part->getSplats() || overview->getSplats());

	const uint8_t* attributes[Heightfield::MaxAttributes];
	uint8_t* overviewAttributes[Heightfield::MaxAttributes];
	for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
	{
		attributes[a] = part->getAttributes(a);
		overviewAttributes[a] = (attributes[a] || overview->getAttributes(a)) ? overview->createAttributes(a) : nullptr;
	}

	// Overview samples which are partially covered by region are filtered from all of their samples.
	for (int32_t oz = region.z0 / step; oz < (region.z1 + step - 1) / step; ++oz)
	{
		for (int32_t ox = region.x0 / step; ox < (region.x1 + step - 1) / step; ++ox)
		{
			uint32_t height = 0;
			uint32_t cut = 0;
			uint32_t color[4] = { 0 };
			uint32_t attribute[Heightfield::MaxAttributes] = { 0 };
			uint32_t material[Heightfield::MaxMaterials] = { 0 };
			for (int32_t sz = oz * step; sz < (oz + 1) * step; ++sz)
			{
				for (int32_t sx = ox * step; sx < (ox + 1) * step; ++sx)
				{
					const size_t i = sx + (size_t)sz * partSize;
					height += part->getHeights()[i];
					cut += part->getGridCut(sx, sz) ? 1 : 0;
					for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
						if (attributes[a])
							attribute[a] += attributes[a][i];
					for (int32_t c = 0; c < 4; ++c)
					{
						color[c] += colors[i * colorStride + c];
						if (indices[i * indexStride + c] < Heightfield::MaxMaterials)
							material[indices[i * indexStride + c]] += splats[i * splatStride + c];
					}
				}
			}

			// Heights, attributes and colors are averaged; sample is cut if at least half of its samples are, splats are averaged per material.
			const size_t o = (x + ox) + (size_t)(z + oz) * overview->getSize();
			overview->getHeights()[o] = (height_t)((height + n / 2) / n);
			overview->setGridCut(x + ox, z + oz, cut * 2 >= n);
			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
				if (overviewAttributes[a])
					overviewAttributes[a][o] = (uint8_t)((attribute[a] + n / 2) / n);
			for (int32_t c = 0; c < 4 && overviewColors; ++c)
				overviewColors[o * 4 + c] = (uint8_t)((color[c] + n / 2) / n);
			if (materials)
			{
				float weights[Heightfield::MaxMaterials];
				for (int32_t m = 0; m < Heightfield::MaxMaterials; ++m)
					weights[m] = material[m] / (255.0f * n);
				overview->setGridMaterials(x + ox, z + oz, weights);
			}
		}
	}
}

}

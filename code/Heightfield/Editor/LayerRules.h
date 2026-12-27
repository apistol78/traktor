/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Math/Const.h"
#include "Heightfield/Editor/VirtualHeightfield.h"

#include <algorithm>
#include <cmath>

namespace traktor::hf
{

/*! One within range, fading smoothly to zero at blend outside of range.
 * \ingroup Heightfield
 */
inline float rangeWeight(float value, float mn, float mx, float blend)
{
	const float outside = std::max(mn - value, value - mx);
	if (outside <= 0.0f)
		return 1.0f;
	if (outside >= blend)
		return 0.0f;
	const float t = 1.0f - outside / blend;
	return t * t * (3.0f - 2.0f * t);
}

/*! Height of grid sample in world.
 * \ingroup Heightfield
 */
inline float gridWorldHeight(const VirtualHeightfield* heightfield, int32_t x, int32_t z)
{
	return heightfield->unitToWorld(heightfield->getGridHeightNearest(x, z));
}

/*! Slope, in degrees, of grid sample from central differences, one sided at edges of heightfield.
 * \ingroup Heightfield
 */
inline float gridSlope(const VirtualHeightfield* heightfield, int32_t x, int32_t z, float spacingX, float spacingZ)
{
	const int32_t size = heightfield->getSize();
	const int32_t xa = std::max(x - 1, 0);
	const int32_t xb = std::min(x + 1, size - 1);
	const int32_t za = std::max(z - 1, 0);
	const int32_t zb = std::min(z + 1, size - 1);
	const float gx = (gridWorldHeight(heightfield, xb, z) - gridWorldHeight(heightfield, xa, z)) / ((xb - xa) * spacingX);
	const float gz = (gridWorldHeight(heightfield, x, zb) - gridWorldHeight(heightfield, x, za)) / ((zb - za) * spacingZ);
	return rad2deg(std::atan(std::sqrt(gx * gx + gz * gz)));
}

}

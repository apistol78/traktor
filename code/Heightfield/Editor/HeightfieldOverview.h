/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Config.h"
#include "Heightfield/Editor/VirtualHeightfield.h"

namespace traktor::hf
{

class Heightfield;

/*! Overview of a heightfield, the whole heightfield box filtered into fewer samples.
 * \ingroup Heightfield
 *
 * Only used by VirtualHeightfield.
 */
class HeightfieldOverview
{
public:
	//! Size of overview; downsampled by powers of two while samples are within overview sample distance, or until within maximum size.
	static int32_t calculateSize(int32_t size, float worldSize);

	//! Box filter region of part of heightfield, by step samples along each side, into overview where part starts at x, z.
	static void filter(const Heightfield* part, const VirtualHeightfield::Region& region, int32_t step, Heightfield* overview, int32_t x, int32_t z);
};

}

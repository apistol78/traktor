/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Object.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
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

class HeightfieldAsset;

/*! Write data of every layer of a heightfield as another number, and size, of tiles.
 * \ingroup Heightfield
 */
class T_DLLCLASS RearrangeHeightfield : public Object
{
	T_RTTI_CLASS;

public:
	/*! Rearrange heightfield, and evaluate its output again.
	 *
	 * \param instance Instance of heightfield, checked out.
	 * \param asset Heightfield asset, with number, and size, of tiles which heightfield is stored as.
	 * \param offsetX First sample of heightfield to keep; samples outside heightfield repeat its edge.
	 * \param scale Number of samples each new sample is filtered from.
	 */
	bool rearrange(db::Instance* instance, const HeightfieldAsset* asset, int32_t tileCount, int32_t tileSize, int32_t offsetX = 0, int32_t offsetZ = 0, double scale = 1.0) const;
};

}

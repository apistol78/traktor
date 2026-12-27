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
#include "Core/Ref.h"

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
class LayerMask;
class VirtualHeightfield;

/*! Samples painted into an edit layer, and mask of which are painted; stored in instance of heightfield.
 * \ingroup Heightfield
 */
class T_DLLCLASS EditLayerData : public Object
{
	T_RTTI_CLASS;

public:
	/*!
	 * \param heightfield Heightfield which layer is applied to.
	 * \param empty Start without samples, thus nothing is read until saved.
	 */
	explicit EditLayerData(const VirtualHeightfield* heightfield, int32_t layerId, bool empty = false);

	//! Size of tiles which samples are stored as; zero if nothing is stored.
	static int32_t readTileSize(const db::Instance* instance, const HeightfieldAsset* asset, int32_t layerId);

	const VirtualHeightfield* getSamples() const { return m_samples; }

	//! Coverage of sample, 0 to 65535; samples stored without mask are covered entirely.
	uint16_t getMask(int32_t gridX, int32_t gridZ) const;

	void setMask(int32_t gridX, int32_t gridZ, uint16_t mask);

	//! Samples to set sample in; its coverage is left as it is.
	VirtualHeightfield* paint(int32_t gridX, int32_t gridZ);

	bool save();

private:
	Ref< VirtualHeightfield > m_samples;
	Ref< LayerMask > m_mask;
};

}

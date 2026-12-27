/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Heightfield/Editor/HeightfieldAssetLayer.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::hf
{

/*! Procedural layer which add fractal noise onto heights of layer below.
 * \ingroup Heightfield
 *
 * Added height is offset plus amplitude times noise, noise is in [-1, 1].
 * Mask is a data channel of layer in instance, and cover entire heightfield unless stored.
 */
class T_DLLCLASS NoiseLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	virtual void apply(VirtualHeightfield* inoutHeightfield) const override final;

	virtual void serialize(ISerializer& s) override final;

private:
	int32_t m_seed = 0;
	float m_scale = 500.0f;	   //!< Size, in metres, of largest noise features.
	int32_t m_octaves = 4;	   //!< Number of octaves, each half the size and amplitude of previous.
	float m_amplitude = 10.0f; //!< Metres which noise vary height by.
	float m_offset = 0.0f;	   //!< Metres added to height everywhere.
};

}

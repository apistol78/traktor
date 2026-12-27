/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Heightfield/Editor/ErosionFilter.h"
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

/*! Layer which erode heights of layer below.
 * \ingroup Heightfield
 *
 * Region is eroded at once, with a margin around it, at resolution of layer; thus erosion of
 * a part of heightfield differ slightly from erosion of whole heightfield.
 * Mask is a data channel of layer in instance, and cover entire heightfield unless stored.
 */
class T_DLLCLASS ErosionLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	virtual void apply(VirtualHeightfield* inoutHeightfield) const override final;

	virtual void serialize(ISerializer& s) override final;

private:
	ErosionFilter::Parameters m_parameters;
	float m_resolution = 4.0f; //!< Distance, in metres, between erosion samples; zero to erode at resolution of heightfield.
};

}

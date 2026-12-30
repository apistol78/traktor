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

/*! Layer which samples are painted by user, in heightfield editor or in scene editor.
 * \ingroup Heightfield
 *
 * Painted samples, see EditLayerData, replace output of layer
 * below where their mask cover; mask cover nothing until painted, except on
 * base layer where it cover entire heightfield.
 * Heights of delta layer are painted relative to output of layer below,
 * thus follow when layers below change.
 */
class T_DLLCLASS EditLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	EditLayer() = default;

	explicit EditLayer(const std::wstring& name);

	//! Stored height, in units, of zero delta; world zero, as on empty tiles.
	static constexpr uint16_t ZeroDelta = 32768;

	virtual void apply(const db::Instance* assetInstance, const HeightfieldAsset* asset, VirtualHeightfield* inoutHeightfield) const override final;

	virtual void serialize(ISerializer& s) override final;

	bool isDelta() const { return m_delta; }

private:
	bool m_delta = false; //!< Heights are stored relative to output of layer below.
};

}

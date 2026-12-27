/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Io/Path.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/ShapeLayer.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::hf
{

/*! Layer which rewrite attributes of layer below from its heights and slopes.
 * \ingroup Heightfield
 *
 * Each rule weights an attribute by how well height and slope fit its ranges; density of
 * an attribute is the largest weight of its rules, attributes without rules are kept.
 * Shapes of SVG file with "traktor:setAttributes" or "traktor:clearAttributes", arrays of attributes, are drawn last,
 * in document order; filled shapes as areas and stroked shapes as paths, fading out over falloff.
 * Shapes with "traktor:maskAttribute" limit where attribute is written, by rules and shapes, to inside of shapes; fading
 * out over "traktor:maskAttributeFalloff" metres, or falloff of layer.
 * Mask is a data channel of layer in instance, and cover entire heightfield unless stored.
 */
class T_DLLCLASS AttributeLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	//! Attribute weighted by ranges of height and slope, fading out outside of ranges.
	struct Rule
	{
		int32_t attribute = 0;
		float minHeight = -10000.0f;	//!< Metres.
		float maxHeight = 10000.0f;		//!< Metres.
		float heightBlend = 10.0f;		//!< Metres outside of height range over which weight fade out.
		float minSlope = 0.0f;			//!< Degrees.
		float maxSlope = 90.0f;			//!< Degrees.
		float slopeBlend = 5.0f;		//!< Degrees outside of slope range over which weight fade out.

		void serialize(ISerializer& s);
	};

	//! Shapes drawn onto attribute, in document order; height of shape is one where set and zero where cleared.
	struct Shapes
	{
		int32_t attribute = 0;
		AlignedVector< ShapeLayer::Shape > shapes;

		void serialize(ISerializer& s);
	};

	//! Shapes inside of which attribute is written, fading out over falloff.
	struct Mask
	{
		int32_t attribute = 0;
		float falloff = -1.0f; //!< Metres; negative use falloff of layer.
		AlignedVector< ShapeLayer::Shape > shapes;

		void serialize(ISerializer& s);
	};

	virtual void apply(VirtualHeightfield* inoutHeightfield) const override final;

	virtual void serialize(ISerializer& s) override final;

	/*! Import shapes from SVG file, replacing shapes of layer.
	 * \param assetPath Path which relative file name is relative to.
	 */
	bool importShapes(const Path& assetPath);

	//! SVG file of shapes, relative to asset path.
	const Path& getFileName() const { return m_fileName; }

private:
	AlignedVector< Rule > m_rules;
	Path m_fileName;		 //!< SVG file of shapes, relative to asset path.
	float m_falloff = 20.0f; //!< Distance, in metres, outside of shapes over which attributes fade out.
	AlignedVector< Shapes > m_shapes;
	AlignedVector< Mask > m_masks; //!< Attributes with masks are only written inside of their mask shapes.
};

}

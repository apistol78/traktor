/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/AttributeLayer.h"

#include "Core/Log/Log.h"
#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Core/Misc/Split.h"
#include "Core/Serialization/AttributePrivate.h"
#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberComposite.h"
#include "Heightfield/Editor/LayerRules.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"
#include "Svg/Shape.h"
#include "Svg/Style.h"

#include <algorithm>

namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.AttributeLayer", 3, AttributeLayer, HeightfieldAssetLayer)

void AttributeLayer::Rule::serialize(ISerializer& s)
{
	s >> Member< int32_t >(L"attribute", attribute, AttributeRange(0.0f, (float)(Heightfield::MaxAttributes - 1)));
	s >> Member< float >(L"minHeight", minHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"maxHeight", maxHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"heightBlend", heightBlend, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"minSlope", minSlope, AttributeRange(0.0f, 90.0f) | AttributeUnit(UnitType::Degrees));
	s >> Member< float >(L"maxSlope", maxSlope, AttributeRange(0.0f, 90.0f) | AttributeUnit(UnitType::Degrees));
	s >> Member< float >(L"slopeBlend", slopeBlend, AttributeRange(0.0f) | AttributeUnit(UnitType::Degrees));
}

void AttributeLayer::Shapes::serialize(ISerializer& s)
{
	s >> Member< int32_t >(L"attribute", attribute, AttributeRange(0.0f, (float)(Heightfield::MaxAttributes - 1)));
	s >> MemberAlignedVector< ShapeLayer::Shape, MemberComposite< ShapeLayer::Shape > >(L"shapes", shapes);
}

void AttributeLayer::Mask::serialize(ISerializer& s)
{
	s >> Member< int32_t >(L"attribute", attribute, AttributeRange(0.0f, (float)(Heightfield::MaxAttributes - 1)));
	if (s.getVersion< AttributeLayer >() >= 3)
		s >> Member< float >(L"falloff", falloff, AttributeUnit(UnitType::Metres));
	s >> MemberAlignedVector< ShapeLayer::Shape, MemberComposite< ShapeLayer::Shape > >(L"shapes", shapes);
}

void AttributeLayer::apply(VirtualHeightfield* inoutHeightfield) const
{
	if (m_rules.empty() && m_shapes.empty())
		return;

	bool ruled[Heightfield::MaxAttributes] = { false };
	bool written[Heightfield::MaxAttributes] = { false };
	for (const Rule& rule : m_rules)
		ruled[clamp(rule.attribute, 0, Heightfield::MaxAttributes - 1)] = written[clamp(rule.attribute, 0, Heightfield::MaxAttributes - 1)] = true;
	for (const Shapes& shapes : m_shapes)
		written[clamp(shapes.attribute, 0, Heightfield::MaxAttributes - 1)] = true;

	const float spacingX = inoutHeightfield->getWorldExtent().x() / inoutHeightfield->getSize();
	const float spacingZ = inoutHeightfield->getWorldExtent().z() / inoutHeightfield->getSize();
	const LayerMask mask(inoutHeightfield, getId());
	const VirtualHeightfield::Region& region = inoutHeightfield->getRegion();
	for (int32_t bz = region.z0; bz < region.z1; bz += ShapeLayer::BlockSize)
	{
		for (int32_t bx = region.x0; bx < region.x1; bx += ShapeLayer::BlockSize)
		{
			// Density, premultiplied by coverage, and coverage of shapes of each attribute.
			AlignedVector< float > shapeDensities[Heightfield::MaxAttributes];
			AlignedVector< float > shapeCoverage[Heightfield::MaxAttributes];
			for (const Shapes& shapes : m_shapes)
			{
				const int32_t attribute = clamp(shapes.attribute, 0, Heightfield::MaxAttributes - 1);
				ShapeLayer::rasterize(shapes.shapes, m_falloff, inoutHeightfield, bx, bz, shapeDensities[attribute], shapeCoverage[attribute]);
			}

			// Coverage of masks of written attributes, union of masks of each falloff.
			AlignedVector< float > maskHeights;
			AlignedVector< float > coverage;
			AlignedVector< float > maskCoverage[Heightfield::MaxAttributes];
			for (const Mask& attributeMask : m_masks)
			{
				const int32_t attribute = clamp(attributeMask.attribute, 0, Heightfield::MaxAttributes - 1);
				if (!written[attribute])
					continue;

				ShapeLayer::rasterize(attributeMask.shapes, (attributeMask.falloff >= 0.0f) ? attributeMask.falloff : m_falloff, inoutHeightfield, bx, bz, maskHeights, coverage);

				AlignedVector< float >& covered = maskCoverage[attribute];
				covered.resize(coverage.size(), 0.0f);
				for (size_t i = 0; i < coverage.size(); ++i)
					covered[i] += coverage[i] * (1.0f - covered[i]);
			}

			for (int32_t z = bz; z < std::min(bz + ShapeLayer::BlockSize, region.z1); ++z)
			{
				for (int32_t x = bx; x < std::min(bx + ShapeLayer::BlockSize, region.x1); ++x)
				{
					const size_t i = (x - bx) + (size_t)(z - bz) * ShapeLayer::BlockSize;
					// Rules set density of their attributes, partly masked samples are blended with their density.
					const uint16_t m = mask.get(x, z);
					float ruleDensities[Heightfield::MaxAttributes] = { 0.0f };
					if (m != 0 && !m_rules.empty())
					{
						const float slope = gridSlope(inoutHeightfield, x, z, spacingX, spacingZ);
						const float height = gridWorldHeight(inoutHeightfield, x, z);
						for (const Rule& rule : m_rules)
						{
							const float w = rangeWeight(height, rule.minHeight, rule.maxHeight, rule.heightBlend) * rangeWeight(slope, rule.minSlope, rule.maxSlope, rule.slopeBlend);
							float& density = ruleDensities[clamp(rule.attribute, 0, Heightfield::MaxAttributes - 1)];
							density = std::max(density, w);
						}
					}

					for (int32_t a = 0; a < Heightfield::MaxAttributes; ++a)
					{
						if (!written[a])
							continue;

						const uint8_t below = inoutHeightfield->getGridAttributeDensity(x, z, (uint8_t)a);
						uint8_t density = below;

						if (ruled[a] && m != 0)
							density = (uint8_t)(lerp(density / 255.0f, ruleDensities[a], m / 65535.0f) * 255.0f + 0.5f);

						// Shapes are drawn last, over rules and regardless of mask.
						if (!shapeCoverage[a].empty() && shapeCoverage[a][i] > 0.0f)
							density = (uint8_t)((density / 255.0f * (1.0f - shapeCoverage[a][i]) + shapeDensities[a][i]) * 255.0f + 0.5f);

						// Masked attributes keep their density from below outside of their mask.
						if (!maskCoverage[a].empty())
							density = (uint8_t)(lerp(below / 255.0f, density / 255.0f, maskCoverage[a][i]) * 255.0f + 0.5f);

						if (density != below)
							inoutHeightfield->setGridAttribute(x, z, (uint8_t)a, density);
					}
				}
			}
		}
	}
}

void AttributeLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);
	s >> MemberAlignedVector< Rule, MemberComposite< Rule > >(L"rules", m_rules);

	if (s.getVersion< AttributeLayer >() >= 1)
	{
		s >> Member< Path >(L"fileName", m_fileName);
		s >> Member< float >(L"falloff", m_falloff, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
		s >> MemberAlignedVector< Shapes, MemberComposite< Shapes > >(L"shapes", m_shapes, AttributePrivate());
	}

	if (s.getVersion< AttributeLayer >() >= 2)
		s >> MemberAlignedVector< Mask, MemberComposite< Mask > >(L"masks", m_masks, AttributePrivate());
}

bool AttributeLayer::importShapes(const Path& assetPath)
{
	AlignedVector< ShapeLayer::Shape > attributeShapes[Heightfield::MaxAttributes];
	AlignedVector< Mask > masks;
	int32_t count = 0;

	const bool result = ShapeLayer::readOutlines(assetPath, m_fileName, [&](const svg::Shape* svgShape, const ShapeLayer::Shape& outline) {
		AlignedVector< int32_t > attributes[3];
		Split< std::wstring, int32_t >::any(svgShape->getAttribute(L"traktor:clearAttributes").getWideString(), L"[], ", attributes[0]);
		Split< std::wstring, int32_t >::any(svgShape->getAttribute(L"traktor:setAttributes").getWideString(), L"[], ", attributes[1]);
		Split< std::wstring, int32_t >::any(svgShape->getAttribute(L"traktor:maskAttribute").getWideString(), L"[], ", attributes[2]);
		if (attributes[0].empty() && attributes[1].empty() && attributes[2].empty())
			return;

		// Shape is an area where filled and a path where stroked, as drawn in SVG.
		const svg::Style* style = svgShape->getStyle();
		const bool area = !style || style->getFillEnable();
		const bool path = style && style->getStrokeEnable() && outline.width > 0.0f;
		const float maskFalloff = svgShape->hasAttribute(L"traktor:maskAttributeFalloff") ? std::max(svgShape->getAttribute(L"traktor:maskAttributeFalloff").getFloat(), 0.0f) : -1.0f;

		// Cleared attributes are drawn before set attributes, height is one where set; masks are grouped by falloff.
		for (int32_t i = 0; i < 3; ++i)
		{
			for (const int32_t attribute : attributes[i])
			{
				if (attribute < 0 || attribute >= Heightfield::MaxAttributes)
					continue;

				AlignedVector< ShapeLayer::Shape >* shapes = &attributeShapes[attribute];
				if (i == 2)
				{
					size_t m = 0;
					while (m < masks.size() && !(masks[m].attribute == attribute && masks[m].falloff == maskFalloff))
						++m;
					if (m >= masks.size())
						masks.push_back({ attribute, maskFalloff });
					shapes = &masks[m].shapes;
				}

				ShapeLayer::Shape shape = outline;
				shape.startHeight = shape.endHeight = (i == 1) ? 1.0f : 0.0f;
				if (area)
				{
					shape.path = false;
					shape.width = 0.0f;
					shapes->push_back(shape);
				}
				if (path)
				{
					shape.path = true;
					shape.width = outline.width;
					shapes->push_back(shape);
				}
			}
		}
		++count;
	});
	if (!result)
		return false;

	m_shapes.resize(0);
	for (int32_t i = 0; i < Heightfield::MaxAttributes; ++i)
	{
		if (!attributeShapes[i].empty())
			m_shapes.push_back({ i, attributeShapes[i] });
	}
	m_masks = masks;

	if (!m_fileName.empty())
		log::info << L"Imported " << count << L" attribute shape(s) from \"" << m_fileName.getPathName() << L"\"." << Endl;

	return true;
}

}

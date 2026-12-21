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
#include "Heightfield/Editor/TileStorage.h"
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

bool AttributeLayer::apply(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, Heightfield* inoutTile) const
{
	if (m_rules.empty() && m_shapes.empty())
		return true;

	const int32_t size = inoutTile->getSize();
	AlignedVector< uint16_t > mask;
	if (!storage->readStoredMask(layer, tileX, tileZ, size, mask))
	{
		mask.resize(0);
		mask.resize((size_t)size * size, 65535);
	}

	uint8_t* attributes[Heightfield::MaxAttributes] = { nullptr };
	bool ruled[Heightfield::MaxAttributes] = { false };
	for (const Rule& rule : m_rules)
	{
		const uint8_t attribute = (uint8_t)clamp(rule.attribute, 0, Heightfield::MaxAttributes - 1);
		attributes[attribute] = inoutTile->createAttributes(attribute);
		ruled[attribute] = true;
	}

	// Density, premultiplied by coverage, and coverage of shapes of each attribute.
	AlignedVector< float > shapeDensities[Heightfield::MaxAttributes];
	AlignedVector< float > shapeCoverage[Heightfield::MaxAttributes];
	for (const Shapes& shapes : m_shapes)
	{
		const uint8_t attribute = (uint8_t)clamp(shapes.attribute, 0, Heightfield::MaxAttributes - 1);
		attributes[attribute] = inoutTile->createAttributes(attribute);
		ShapeLayer::rasterize(shapes.shapes, m_falloff, worldExtent, inoutTile, shapeDensities[attribute], shapeCoverage[attribute]);
	}

	// Coverage of masks of written attributes, union of masks of each falloff.
	AlignedVector< float > maskHeights;
	AlignedVector< float > coverage;
	AlignedVector< float > maskCoverage[Heightfield::MaxAttributes];
	for (const Mask& mask : m_masks)
	{
		const uint8_t attribute = (uint8_t)clamp(mask.attribute, 0, Heightfield::MaxAttributes - 1);
		if (!attributes[attribute])
			continue;

		ShapeLayer::rasterize(mask.shapes, (mask.falloff >= 0.0f) ? mask.falloff : m_falloff, worldExtent, inoutTile, maskHeights, coverage);

		AlignedVector< float >& covered = maskCoverage[attribute];
		covered.resize(coverage.size(), 0.0f);
		for (size_t i = 0; i < coverage.size(); ++i)
			covered[i] += coverage[i] * (1.0f - covered[i]);
	}

	float x0, z0, x1, z1;
	inoutTile->gridToWorld(0, 0, x0, z0);
	inoutTile->gridToWorld(1, 1, x1, z1);
	const float spacingX = x1 - x0;
	const float spacingZ = z1 - z0;

	for (int32_t z = 0; z < size; ++z)
	{
		for (int32_t x = 0; x < size; ++x)
		{
			const size_t offset = x + (size_t)z * size;
			const uint16_t m = mask[offset];

			uint8_t below[Heightfield::MaxAttributes];
			for (int32_t i = 0; i < Heightfield::MaxAttributes; ++i)
			{
				if (!maskCoverage[i].empty())
					below[i] = attributes[i][offset];
			}

			// Rules set density of their attributes, partly masked samples are blended with their density.
			if (m != 0 && !m_rules.empty())
			{
				const float slope = gridSlope(inoutTile, x, z, spacingX, spacingZ);
				const float height = gridWorldHeight(inoutTile, x, z);

				float densities[Heightfield::MaxAttributes] = { 0.0f };
				for (const Rule& rule : m_rules)
				{
					const float w = rangeWeight(height, rule.minHeight, rule.maxHeight, rule.heightBlend) * rangeWeight(slope, rule.minSlope, rule.maxSlope, rule.slopeBlend);
					float& density = densities[clamp(rule.attribute, 0, Heightfield::MaxAttributes - 1)];
					density = std::max(density, w);
				}

				const float blend = m / 65535.0f;
				for (int32_t i = 0; i < Heightfield::MaxAttributes; ++i)
				{
					if (ruled[i])
						attributes[i][offset] = (uint8_t)(lerp(attributes[i][offset] / 255.0f, densities[i], blend) * 255.0f + 0.5f);
				}
			}

			// Shapes are drawn last, over rules and regardless of mask.
			for (int32_t i = 0; i < Heightfield::MaxAttributes; ++i)
			{
				if (!shapeCoverage[i].empty() && shapeCoverage[i][offset] > 0.0f)
					attributes[i][offset] = (uint8_t)((attributes[i][offset] / 255.0f * (1.0f - shapeCoverage[i][offset]) + shapeDensities[i][offset]) * 255.0f + 0.5f);
			}

			// Masked attributes keep their density from below outside of their mask.
			for (int32_t i = 0; i < Heightfield::MaxAttributes; ++i)
			{
				if (!maskCoverage[i].empty())
					attributes[i][offset] = (uint8_t)(lerp(below[i] / 255.0f, attributes[i][offset] / 255.0f, maskCoverage[i][offset]) * 255.0f + 0.5f);
			}
		}
	}

	return true;
}

Ref< Heightfield > AttributeLayer::read(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >* outMask) const
{
	// Attributes depend on layers below, thus layer alone is an empty tile.
	Ref< Heightfield > tile = storage->createTile(worldExtent, tileX, tileZ);
	if (!tile)
		return nullptr;

	const int32_t size = tile->getSize();
	if (outMask && !storage->readStoredMask(layer, tileX, tileZ, size, *outMask))
	{
		outMask->resize(0);
		outMask->resize((size_t)size * size, 65535);
	}

	return tile;
}

bool AttributeLayer::haveMask() const
{
	return true;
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

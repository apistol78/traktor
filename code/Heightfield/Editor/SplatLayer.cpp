/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/SplatLayer.h"

#include "Core/Log/Log.h"
#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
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

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.SplatLayer", 2, SplatLayer, HeightfieldAssetLayer)

void SplatLayer::Rule::serialize(ISerializer& s)
{
	if (s.getVersion< SplatLayer >() >= 1)
		s >> Member< int32_t >(L"material", material, AttributeRange(0.0f, (float)(Heightfield::MaxMaterials - 1)));
	else
		s >> Member< int32_t >(L"channel", material, AttributeRange(0.0f, 3.0f));
	s >> Member< float >(L"minHeight", minHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"maxHeight", maxHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"heightBlend", heightBlend, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"minSlope", minSlope, AttributeRange(0.0f, 90.0f) | AttributeUnit(UnitType::Degrees));
	s >> Member< float >(L"maxSlope", maxSlope, AttributeRange(0.0f, 90.0f) | AttributeUnit(UnitType::Degrees));
	s >> Member< float >(L"slopeBlend", slopeBlend, AttributeRange(0.0f) | AttributeUnit(UnitType::Degrees));
}

void SplatLayer::Shape::serialize(ISerializer& s)
{
	s >> Member< int32_t >(L"material", material, AttributeRange(0.0f, (float)(Heightfield::MaxMaterials - 1)));
	s >> MemberComposite< ShapeLayer::Shape >(L"shape", shape);
}

bool SplatLayer::apply(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, Heightfield* inoutTile) const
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

	// Weight, premultiplied by coverage, of each material and coverage of shapes; shapes of other materials cover those before them.
	AlignedVector< float > shapeWeights[Heightfield::MaxMaterials];
	AlignedVector< float > shapeCoverage;
	AlignedVector< ShapeLayer::Shape > shapes;
	bool painted[Heightfield::MaxMaterials] = { false };
	for (const Shape& shape : m_shapes)
	{
		shapes.push_back(shape.shape);
		painted[clamp(shape.material, 0, Heightfield::MaxMaterials - 1)] = true;
	}
	for (int32_t material = 0; material < Heightfield::MaxMaterials; ++material)
	{
		if (!painted[material])
			continue;

		for (size_t i = 0; i < shapes.size(); ++i)
			shapes[i].startHeight = shapes[i].endHeight = (clamp(m_shapes[i].material, 0, Heightfield::MaxMaterials - 1) == material) ? 1.0f : 0.0f;
		ShapeLayer::rasterize(shapes, m_falloff, worldExtent, inoutTile, shapeWeights[material], shapeCoverage);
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
			const float coverage = !shapeCoverage.empty() ? shapeCoverage[offset] : 0.0f;
			if ((m == 0 || m_rules.empty()) && coverage <= 0.0f)
				continue;

			bool modified = false;
			float weights[Heightfield::MaxMaterials];
			inoutTile->getGridMaterials(x, z, weights);

			if (m != 0 && !m_rules.empty())
			{
				const float slope = gridSlope(inoutTile, x, z, spacingX, spacingZ);
				const float height = gridWorldHeight(inoutTile, x, z);

				float ruleWeights[Heightfield::MaxMaterials] = { 0.0f };
				float total = 0.0f;
				for (const Rule& rule : m_rules)
				{
					const float w = rangeWeight(height, rule.minHeight, rule.maxHeight, rule.heightBlend) * rangeWeight(slope, rule.minSlope, rule.maxSlope, rule.slopeBlend);
					ruleWeights[clamp(rule.material, 0, Heightfield::MaxMaterials - 1)] += w;
					total += w;
				}

				// Partly covered samples are blended with their splat, as are partly masked.
				if (total > 0.0f)
				{
					const float blend = std::min(total, 1.0f) * m / 65535.0f;
					for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
						weights[i] = lerp(weights[i], ruleWeights[i] / total, blend);
					modified = true;
				}
			}

			// Shapes are painted last, over rules and regardless of mask.
			if (coverage > 0.0f)
			{
				for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
					weights[i] = weights[i] * (1.0f - coverage) + (!shapeWeights[i].empty() ? shapeWeights[i][offset] : 0.0f);
				modified = true;
			}

			if (modified)
				inoutTile->setGridMaterials(x, z, weights);
		}
	}

	return true;
}

Ref< Heightfield > SplatLayer::read(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >* outMask) const
{
	// Splats depend on layers below, thus layer alone is an empty tile.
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

bool SplatLayer::haveMask() const
{
	return true;
}

uint32_t SplatLayer::getChannels() const
{
	return (!m_rules.empty() || !m_shapes.empty()) ? Heightfield::LySplat : 0;
}

void SplatLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);
	s >> MemberAlignedVector< Rule, MemberComposite< Rule > >(L"rules", m_rules);

	if (s.getVersion< SplatLayer >() >= 2)
	{
		s >> Member< Path >(L"fileName", m_fileName);
		s >> Member< float >(L"falloff", m_falloff, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
		s >> MemberAlignedVector< Shape, MemberComposite< Shape > >(L"shapes", m_shapes, AttributePrivate());
	}
}

bool SplatLayer::importShapes(const Path& assetPath)
{
	AlignedVector< Shape > shapes;
	int32_t count = 0;

	const bool result = ShapeLayer::readOutlines(assetPath, m_fileName, [&](const svg::Shape* svgShape, const ShapeLayer::Shape& outline) {
		if (!svgShape->hasAttribute(L"traktor:material"))
			return;

		const int32_t material = svgShape->getAttribute(L"traktor:material").getInt32();
		if (material < 0 || material >= Heightfield::MaxMaterials)
			return;

		// Shape is an area where filled and a path where stroked, as drawn in SVG.
		const svg::Style* style = svgShape->getStyle();
		const bool area = !style || style->getFillEnable();
		const bool path = style && style->getStrokeEnable() && outline.width > 0.0f;

		Shape shape = { material, outline };
		if (area)
		{
			shape.shape.path = false;
			shape.shape.width = 0.0f;
			shapes.push_back(shape);
		}
		if (path)
		{
			shape.shape.path = true;
			shape.shape.width = outline.width;
			shapes.push_back(shape);
		}
		++count;
	});
	if (!result)
		return false;

	m_shapes = shapes;

	if (!m_fileName.empty())
		log::info << L"Imported " << count << L" material shape(s) from \"" << m_fileName.getPathName() << L"\"." << Endl;

	return true;
}

}

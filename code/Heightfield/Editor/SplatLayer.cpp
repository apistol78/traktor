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
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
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

void SplatLayer::apply(VirtualHeightfield* inoutHeightfield) const
{
	if (m_rules.empty() && m_shapes.empty())
		return;

	// Weight, premultiplied by coverage, of each material and coverage of shapes; shapes of other materials cover those before them.
	AlignedVector< float > shapeWeights[Heightfield::MaxMaterials];
	AlignedVector< float > shapeCoverage;
	AlignedVector< ShapeLayer::Shape > shapes;
	bool used[Heightfield::MaxMaterials] = { false };
	for (const Shape& shape : m_shapes)
	{
		shapes.push_back(shape.shape);
		used[clamp(shape.material, 0, Heightfield::MaxMaterials - 1)] = true;
	}

	const float spacingX = inoutHeightfield->getWorldExtent().x() / inoutHeightfield->getSize();
	const float spacingZ = inoutHeightfield->getWorldExtent().z() / inoutHeightfield->getSize();
	const LayerMask mask(inoutHeightfield, getId());
	const VirtualHeightfield::Region& region = inoutHeightfield->getRegion();
	for (int32_t bz = region.z0; bz < region.z1; bz += ShapeLayer::BlockSize)
	{
		for (int32_t bx = region.x0; bx < region.x1; bx += ShapeLayer::BlockSize)
		{
			for (int32_t material = 0; material < Heightfield::MaxMaterials; ++material)
			{
				if (!used[material])
					continue;

				for (size_t i = 0; i < shapes.size(); ++i)
					shapes[i].startHeight = shapes[i].endHeight = (clamp(m_shapes[i].material, 0, Heightfield::MaxMaterials - 1) == material) ? 1.0f : 0.0f;
				ShapeLayer::rasterize(shapes, m_falloff, inoutHeightfield, bx, bz, shapeWeights[material], shapeCoverage);
			}

			for (int32_t z = bz; z < std::min(bz + ShapeLayer::BlockSize, region.z1); ++z)
			{
				for (int32_t x = bx; x < std::min(bx + ShapeLayer::BlockSize, region.x1); ++x)
				{
					const size_t i = (x - bx) + (size_t)(z - bz) * ShapeLayer::BlockSize;
					const uint16_t m = mask.get(x, z);
					const float coverage = !shapeCoverage.empty() ? shapeCoverage[i] : 0.0f;
					if ((m == 0 || m_rules.empty()) && coverage <= 0.0f)
						continue;

					bool modified = false;
					float weights[Heightfield::MaxMaterials];
					inoutHeightfield->getGridMaterials(x, z, weights);

					if (m != 0 && !m_rules.empty())
					{
						const float slope = gridSlope(inoutHeightfield, x, z, spacingX, spacingZ);
						const float height = gridWorldHeight(inoutHeightfield, x, z);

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
							for (int32_t j = 0; j < Heightfield::MaxMaterials; ++j)
								weights[j] = lerp(weights[j], ruleWeights[j] / total, blend);
							modified = true;
						}
					}

					// Shapes are painted last, over rules and regardless of mask.
					if (coverage > 0.0f)
					{
						for (int32_t j = 0; j < Heightfield::MaxMaterials; ++j)
							weights[j] = weights[j] * (1.0f - coverage) + (!shapeWeights[j].empty() ? shapeWeights[j][i] : 0.0f);
						modified = true;
					}

					if (modified)
						inoutHeightfield->setGridMaterials(x, z, weights);
				}
			}
		}
	}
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

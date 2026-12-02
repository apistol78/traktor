/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/SplatLayer.h"

#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberComposite.h"
#include "Heightfield/Editor/LayerRules.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>

namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.SplatLayer", 1, SplatLayer, HeightfieldAssetLayer)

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

bool SplatLayer::apply(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, Heightfield* inoutTile) const
{
	if (m_rules.empty())
		return true;

	const int32_t size = inoutTile->getSize();
	AlignedVector< uint16_t > mask;
	if (!storage->readStoredMask(layer, tileX, tileZ, size, mask))
	{
		mask.resize(0);
		mask.resize((size_t)size * size, 65535);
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
			const uint16_t m = mask[x + (size_t)z * size];
			if (m == 0)
				continue;

			const float slope = gridSlope(inoutTile, x, z, spacingX, spacingZ);
			const float height = gridWorldHeight(inoutTile, x, z);

			float weights[Heightfield::MaxMaterials] = { 0.0f };
			float total = 0.0f;
			for (const Rule& rule : m_rules)
			{
				const float w = rangeWeight(height, rule.minHeight, rule.maxHeight, rule.heightBlend) * rangeWeight(slope, rule.minSlope, rule.maxSlope, rule.slopeBlend);
				weights[clamp(rule.material, 0, Heightfield::MaxMaterials - 1)] += w;
				total += w;
			}
			if (total <= 0.0f)
				continue;

			// Partly covered samples are blended with their splat, as are partly masked.
			const float blend = std::min(total, 1.0f) * m / 65535.0f;
			float below[Heightfield::MaxMaterials];
			inoutTile->getGridMaterials(x, z, below);
			for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
				weights[i] = lerp(below[i], weights[i] / total, blend);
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
	return !m_rules.empty() ? Heightfield::LySplat : 0;
}

void SplatLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);
	s >> MemberAlignedVector< Rule, MemberComposite< Rule > >(L"rules", m_rules);
}

}

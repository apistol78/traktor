/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/ScatterOnTerrainOperationData.h"

#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberComposite.h"
#include "Heightfield/Heightfield.h"
#include "Resource/Member.h"
#include "World/EntityData.h"

namespace traktor::terrain
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.terrain.ScatterOnTerrainOperationData", 2, ScatterOnTerrainOperationData, scene::ISceneOperationData)

void ScatterOnTerrainOperationData::serialize(ISerializer& s)
{
	if (s.getVersion< ScatterOnTerrainOperationData >() >= 1)
	{
		s >> MemberAlignedVector< Layer, MemberComposite< Layer > >(L"layers", m_layers);
		if (s.getVersion< ScatterOnTerrainOperationData >() >= 2)
			s >> MemberAlignedVector< std::wstring >(L"avoidLayers", m_avoidLayers);
		return;
	}

	// Single entity scattered before layers.
	Layer layer;
	s >> resource::Member< world::EntityData >(L"entity", layer.entity);
	s >> Member< int32_t >(L"count", layer.count, AttributeRange(0.0f));
	s >> Member< int32_t >(L"attribute", layer.attribute, AttributeRange(0.0f, (float)(hf::Heightfield::MaxAttributes - 1)));
	s >> Member< std::wstring >(L"layer", layer.targetLayer);
	s >> Member< float >(L"spacing", layer.spacing, AttributeRange(1.0f) | AttributeUnit(UnitType::Metres));
	m_layers.clear();
	m_layers.push_back(layer);
}

void ScatterOnTerrainOperationData::Layer::serialize(ISerializer& s)
{
	s >> resource::Member< world::EntityData >(L"entity", entity);
	s >> Member< int32_t >(L"count", count, AttributeRange(0.0f));
	s >> Member< int32_t >(L"attribute", attribute, AttributeRange(0.0f, (float)(hf::Heightfield::MaxAttributes - 1)));
	s >> Member< std::wstring >(L"targetLayer", targetLayer);
	s >> Member< float >(L"spacing", spacing, AttributeRange(1.0f) | AttributeUnit(UnitType::Metres));
}

}

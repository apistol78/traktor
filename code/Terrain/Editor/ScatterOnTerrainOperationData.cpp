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
#include "Heightfield/Heightfield.h"
#include "Resource/Member.h"
#include "World/EntityData.h"

namespace traktor::terrain
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.terrain.ScatterOnTerrainOperationData", 0, ScatterOnTerrainOperationData, scene::ISceneOperationData)

void ScatterOnTerrainOperationData::serialize(ISerializer& s)
{
	s >> resource::Member< world::EntityData >(L"entity", m_entity);
	s >> Member< int32_t >(L"count", m_count, AttributeRange(0.0f));
	s >> Member< int32_t >(L"attribute", m_attribute, AttributeRange(0.0f, (float)(hf::Heightfield::MaxAttributes - 1)));
	s >> Member< std::wstring >(L"layer", m_layer);
	s >> Member< float >(L"spacing", m_spacing, AttributeRange(1.0f) | AttributeUnit(UnitType::Metres));
}

}

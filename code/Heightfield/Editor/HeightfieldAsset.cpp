/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/HeightfieldAsset.h"

#include "Core/Serialization/AttributeDirection.h"
#include "Core/Serialization/AttributePrivate.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberRefArray.h"
#include "Heightfield/Editor/EditLayer.h"

namespace traktor::hf
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.hf.HeightfieldAsset", 14, HeightfieldAsset, ISerializable)

HeightfieldAsset::HeightfieldAsset()
{
	m_layers.push_back(new EditLayer(L"Base"));
}

HeightfieldAsset::HeightfieldAsset(const Vector4& worldExtent)
	: HeightfieldAsset()
{
	m_worldExtent = worldExtent;
}

void HeightfieldAsset::serialize(ISerializer& s)
{
	T_ASSERT(s.getVersion() >= 14);
	s >> Member< Vector4 >(L"worldExtent", m_worldExtent, AttributeDirection());
	s >> Member< int32_t >(L"tileCount", m_tileCount, AttributePrivate());
	s >> Member< int32_t >(L"tileSize", m_tileSize, AttributePrivate());
	s >> Member< int32_t >(L"nextLayerId", m_nextLayerId, AttributePrivate());
	s >> MemberRefArray< HeightfieldAssetLayer >(L"layers", m_layers, AttributePrivate());

	if (m_layers.empty())
		m_layers.push_back(new EditLayer(L"Base"));
}

void HeightfieldAsset::addLayer(HeightfieldAssetLayer* layer)
{
	layer->m_id = m_nextLayerId++;
	m_layers.push_back(layer);
}

}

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
#include "Heightfield/Editor/VirtualHeightfield.h"

namespace traktor::hf
{
namespace
{

Ref< EditLayer > createBaseLayer()
{
	Ref< EditLayer > layer = new EditLayer();
	layer->setName(L"Base");
	return layer;
}

}

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.hf.HeightfieldAsset", 13, HeightfieldAsset, ISerializable)

HeightfieldAsset::HeightfieldAsset()
{
	m_layers.push_back(createBaseLayer());
}

HeightfieldAsset::HeightfieldAsset(const Vector4& worldExtent)
	: HeightfieldAsset()
{
	m_worldExtent = worldExtent;
}

void HeightfieldAsset::serialize(ISerializer& s)
{
	T_ASSERT(s.getVersion() >= 13);
	s >> Member< Vector4 >(L"worldExtent", m_worldExtent, AttributeDirection());
	s >> Member< int32_t >(L"tileCount", m_tileCount, AttributePrivate());
	s >> Member< int32_t >(L"nextLayerId", m_nextLayerId, AttributePrivate());
	s >> MemberRefArray< HeightfieldAssetLayer >(L"layers", m_layers, AttributePrivate());

	if (m_layers.empty())
		m_layers.push_back(createBaseLayer());
}

void HeightfieldAsset::addLayer(HeightfieldAssetLayer* layer)
{
	layer->m_id = m_nextLayerId++;
	m_layers.push_back(layer);
}

void HeightfieldAsset::evaluate(VirtualHeightfield* outHeightfield, int32_t layerCount) const
{
	outHeightfield->clear();
	for (int32_t i = 0; i < ((layerCount >= 0) ? layerCount : (int32_t)m_layers.size()); ++i)
		m_layers[i]->apply(outHeightfield);
}

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/EditLayerData.h"

#include "Core/Misc/String.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Editor/VirtualHeightfield.h"

namespace traktor::hf
{
namespace
{

std::wstring getName(int32_t layerId)
{
	return L"L" + toString(layerId) + L"_";
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.EditLayerData", EditLayerData, Object)

EditLayerData::EditLayerData(const VirtualHeightfield* heightfield, int32_t layerId, bool empty)
	: m_samples(new VirtualHeightfield(heightfield, getName(layerId), empty))
	, m_mask(new LayerMask(heightfield, layerId, empty))
{
}

int32_t EditLayerData::readTileSize(const db::Instance* instance, const HeightfieldAsset* asset, int32_t layerId)
{
	return TileStorage(instance, getName(layerId), asset->getWorldExtent(), asset->getTileCount()).readTileSize();
}

uint16_t EditLayerData::getMask(int32_t gridX, int32_t gridZ) const
{
	return m_samples->haveSamples(gridX, gridZ) ? m_mask->get(gridX, gridZ) : 0;
}

void EditLayerData::setMask(int32_t gridX, int32_t gridZ, uint16_t mask)
{
	paint(gridX, gridZ);
	m_mask->set(gridX, gridZ, mask);
}

VirtualHeightfield* EditLayerData::paint(int32_t gridX, int32_t gridZ)
{
	// Nothing is covered among samples which are stored by first being painted.
	if (!m_samples->haveSamples(gridX, gridZ))
	{
		m_samples->setGridHeight(gridX, gridZ, 0.5f);
		m_mask->set(gridX, gridZ, 0, 0);
	}
	return m_samples;
}

bool EditLayerData::save()
{
	return m_samples->save() && m_mask->save();
}

}

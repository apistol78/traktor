/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/TerrainEditData.h"

#include "Core/Log/Log.h"
#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/EditLayer.h"
#include "Heightfield/Editor/EditLayerData.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>

namespace traktor::terrain
{
namespace
{

const int32_t c_blockSize = 256; //!< Samples along each side of blocks which level is evaluated in.

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.terrain.TerrainEditData", TerrainEditData, Object)

bool TerrainEditData::create(const db::Instance* heightfieldInstance, const hf::HeightfieldAsset* heightfieldAsset, int32_t editLayerId)
{
	m_assetInstance = heightfieldInstance;
	m_asset = heightfieldAsset;

	m_merged = new hf::VirtualHeightfield(heightfieldInstance, heightfieldAsset);
	m_level = m_merged;
	m_edit = nullptr;

	m_worldExtent = heightfieldAsset->getWorldExtent();
	m_tileCount = heightfieldAsset->getTileCount();
	m_size = m_merged->getSize();
	m_tileSize = m_size / m_tileCount;
	if (m_size <= 0)
	{
		log::error << L"Unable to edit terrain; layers of heightfield must first be evaluated in heightfield editor." << Endl;
		return false;
	}

	const auto& layers = heightfieldAsset->getLayers();
	for (int32_t i = 0; i < (int32_t)layers.size(); ++i)
	{
		const hf::EditLayer* editLayer = dynamic_type_cast< const hf::EditLayer* >(layers[i]);
		if (layers[i]->getId() != editLayerId || !editLayer)
			continue;

		m_layer = i;
		m_delta = editLayer->isDelta();
		m_edit = new hf::EditLayerData(m_merged, editLayerId);
		if (i < (int32_t)layers.size() - 1)
		{
			const int32_t blocks = (m_size + c_blockSize - 1) / c_blockSize;
			m_level = new hf::VirtualHeightfield(heightfieldInstance, heightfieldAsset);
			m_evaluated.resize(blocks * blocks, false);
		}
	}
	if (!m_edit && editLayerId >= 0)
	{
		log::error << L"Unable to edit terrain; no edit layer " << editLayerId << L" in heightfield." << Endl;
		return false;
	}

	return true;
}

float TerrainEditData::getGridHeightNearest(int32_t gridX, int32_t gridZ, bool merged)
{
	return getHeightfield(gridX, gridZ, merged)->getGridHeightNearest(gridX, gridZ);
}

float TerrainEditData::getGridHeightBilinear(float gridX, float gridZ, bool merged)
{
	return getHeightfield((int32_t)gridX, (int32_t)gridZ, merged)->getGridHeightBilinear(gridX, gridZ);
}

float TerrainEditData::getWorldHeight(float worldX, float worldZ, bool merged)
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	return getHeightfield((int32_t)gridX, (int32_t)gridZ, merged)->getWorldHeight(worldX, worldZ);
}

void TerrainEditData::setGridHeight(int32_t gridX, int32_t gridZ, float unitY)
{
	if (!editSample(gridX, gridZ))
		return;

	// Merged follow change of level until layers are evaluated again.
	const float change = unitY - m_level->getGridHeightNearest(gridX, gridZ);
	m_edit->paint(gridX, gridZ)->setGridHeight(gridX, gridZ, paintedHeight(gridX, gridZ, unitY));
	m_level->setGridHeight(gridX, gridZ, unitY);
	if (m_merged != m_level)
		m_merged->setGridHeight(gridX, gridZ, m_merged->getGridHeightNearest(gridX, gridZ) + change);
}

bool TerrainEditData::getGridCut(int32_t gridX, int32_t gridZ, bool merged)
{
	return getHeightfield(gridX, gridZ, merged)->getGridCut(gridX, gridZ);
}

void TerrainEditData::setGridCut(int32_t gridX, int32_t gridZ, bool cut)
{
	if (!editSample(gridX, gridZ))
		return;

	m_edit->paint(gridX, gridZ)->setGridCut(gridX, gridZ, cut);
	m_level->setGridCut(gridX, gridZ, cut);
	if (m_merged != m_level)
		m_merged->setGridCut(gridX, gridZ, cut);
}

uint8_t TerrainEditData::getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute, bool merged)
{
	return getHeightfield(gridX, gridZ, merged)->getGridAttributeDensity(gridX, gridZ, attribute);
}

void TerrainEditData::setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density)
{
	if (!editSample(gridX, gridZ))
		return;

	m_edit->paint(gridX, gridZ)->setGridAttribute(gridX, gridZ, attribute, density);
	m_level->setGridAttribute(gridX, gridZ, attribute, density);
	if (m_merged != m_level)
		m_merged->setGridAttribute(gridX, gridZ, attribute, density);
}

Vector4 TerrainEditData::normalAt(float gridX, float gridZ, bool merged)
{
	return getHeightfield((int32_t)gridX, (int32_t)gridZ, merged)->normalAt(gridX, gridZ);
}

float TerrainEditData::worldToUnit(float worldY) const
{
	return m_merged->worldToUnit(worldY);
}

void TerrainEditData::worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const
{
	m_merged->worldToGrid(worldX, worldZ, outGridX, outGridZ);
}

bool TerrainEditData::getMaterials(int32_t x, int32_t z, float* outWeights, bool merged)
{
	if (x < 0 || x >= m_size || z < 0 || z >= m_size)
		return false;

	getHeightfield(x, z, merged)->getGridMaterials(x, z, outWeights);
	return true;
}

bool TerrainEditData::setMaterials(int32_t x, int32_t z, const float* weights)
{
	if (!editSample(x, z))
		return false;

	m_edit->paint(x, z)->setGridMaterials(x, z, weights);
	m_level->setGridMaterials(x, z, weights);
	if (m_merged != m_level)
		m_merged->setGridMaterials(x, z, weights);
	return true;
}

bool TerrainEditData::getColor(int32_t x, int32_t z, Color4f& outColor, bool merged)
{
	if (x < 0 || x >= m_size || z < 0 || z >= m_size)
		return false;

	outColor = getHeightfield(x, z, merged)->getGridColor(x, z);
	return true;
}

bool TerrainEditData::setColor(int32_t x, int32_t z, const Color4f& color)
{
	if (!editSample(x, z))
		return false;

	m_edit->paint(x, z)->setGridColor(x, z, color);
	m_level->setGridColor(x, z, color);
	if (m_merged != m_level)
		m_merged->setGridColor(x, z, color);
	return true;
}

bool TerrainEditData::writeHeightfield()
{
	if (!m_edit || m_edited[0] >= m_edited[2])
		return true;

	if (!m_edit->save())
		return false;

	if (m_merged != m_level)
	{
		m_merged->setRegion({ m_edited[0] - Margin, m_edited[1] - Margin, m_edited[2] + Margin, m_edited[3] + Margin });
		const hf::VirtualHeightfield::Region region = m_merged->getRegion();
		const int32_t width = region.x1 - region.x0;

		AlignedVector< float > heights;
		heights.reserve((size_t)width * (region.z1 - region.z0));
		for (int32_t z = region.z0; z < region.z1; ++z)
			for (int32_t x = region.x0; x < region.x1; ++x)
				heights.push_back(m_merged->getGridHeightNearest(x, z));

		m_merged->clear();
		for (const hf::HeightfieldAssetLayer* layer : m_asset->getLayers())
			layer->apply(m_assetInstance, m_asset, m_merged);

		m_merged->setRegion({ 0, 0, m_size, m_size });

		// Heights fade into previous heights over margin, as some layers depend on heights outside of region.
		for (int32_t z = region.z0; z < region.z1; ++z)
		{
			for (int32_t x = region.x0; x < region.x1; ++x)
			{
				const int32_t distance = std::max({ m_edited[0] - x, x - m_edited[2] + 1, m_edited[1] - z, z - m_edited[3] + 1, 0 });
				if (distance > 0)
					m_merged->setGridHeight(x, z, lerp(m_merged->getGridHeightNearest(x, z), heights[(x - region.x0) + (size_t)(z - region.z0) * width], (float)distance / Margin));
			}
		}
	}

	if (!m_merged->save())
		return false;

	m_edited[0] = m_edited[1] = m_edited[2] = m_edited[3] = 0;
	return true;
}

const hf::VirtualHeightfield* TerrainEditData::getHeightfield(int32_t gridX, int32_t gridZ, bool merged)
{
	if (merged || m_level == m_merged)
		return m_merged;

	// Filtered samples also read samples next to them.
	const int32_t blocks = (m_size + c_blockSize - 1) / c_blockSize;
	for (int32_t bz = clamp(gridZ - 1, 0, m_size - 1) / c_blockSize; bz <= clamp(gridZ + 2, 0, m_size - 1) / c_blockSize; ++bz)
	{
		for (int32_t bx = clamp(gridX - 1, 0, m_size - 1) / c_blockSize; bx <= clamp(gridX + 2, 0, m_size - 1) / c_blockSize; ++bx)
		{
			if (m_evaluated[bx + bz * blocks])
				continue;

			m_level->setRegion({ bx * c_blockSize, bz * c_blockSize, (bx + 1) * c_blockSize, (bz + 1) * c_blockSize });
			
			m_level->clear();
			for (int32_t i = 0; i < m_layer + 1; ++i)
				m_asset->getLayers()[i]->apply(m_assetInstance, m_asset, m_level);

			m_evaluated[bx + bz * blocks] = true;
		}
	}
	return m_level;
}

bool TerrainEditData::editSample(int32_t x, int32_t z)
{
	if (!m_edit || x < 0 || x >= m_size || z < 0 || z >= m_size)
		return false;

	const bool first = (m_edited[0] >= m_edited[2]);
	m_edited[0] = first ? x : std::min(m_edited[0], x);
	m_edited[1] = first ? z : std::min(m_edited[1], z);
	m_edited[2] = first ? x + 1 : std::max(m_edited[2], x + 1);
	m_edited[3] = first ? z + 1 : std::max(m_edited[3], z + 1);

	// Edit layer take over sample entirely, thus it's first seeded with sample of its output.
	const hf::VirtualHeightfield* level = getHeightfield(x, z, false);
	if (m_edit->getMask(x, z) != 65535)
	{
		const float height = paintedHeight(x, z, level->getGridHeightNearest(x, z));
		hf::VirtualHeightfield* samples = m_edit->paint(x, z);
		samples->setGridHeight(x, z, height);
		samples->setGridCut(x, z, level->getGridCut(x, z));

		// Optional channels are only set if they differ, thus not added to layer unless needed.
		for (uint8_t a = 0; a < hf::Heightfield::MaxAttributes; ++a)
			if (level->getGridAttributeDensity(x, z, a) != samples->getGridAttributeDensity(x, z, a))
				samples->setGridAttribute(x, z, a, level->getGridAttributeDensity(x, z, a));

		float weights[hf::Heightfield::MaxMaterials];
		float paintedWeights[hf::Heightfield::MaxMaterials];
		level->getGridMaterials(x, z, weights);
		samples->getGridMaterials(x, z, paintedWeights);
		if (!std::equal(weights, weights + hf::Heightfield::MaxMaterials, paintedWeights))
			samples->setGridMaterials(x, z, weights);

		if (level->getGridColor(x, z) != samples->getGridColor(x, z))
			samples->setGridColor(x, z, level->getGridColor(x, z));

		m_edit->setMask(x, z, 65535);
	}
	return true;
}

float TerrainEditData::paintedHeight(int32_t x, int32_t z, float unitY) const
{
	if (!m_delta)
		return unitY;

	// Output of layer below is output of edit layer without its delta.
	const float zero = hf::EditLayer::ZeroDelta / 65535.0f;
	const float delta = (m_edit->getSamples()->getGridHeightNearest(x, z) - zero) * m_edit->getMask(x, z) / 65535.0f;
	return unitY - (m_level->getGridHeightNearest(x, z) - delta) + zero;
}

}

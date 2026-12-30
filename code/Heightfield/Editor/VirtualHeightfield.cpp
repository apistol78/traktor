/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/VirtualHeightfield.h"

#include "Core/Date/DateTime.h"
#include "Core/Log/Log.h"
#include "Core/Math/MathUtils.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Misc/String.h"
#include "Core/Thread/JobManager.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldOverview.h"
#include "Heightfield/Editor/MappedTile.h"
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace traktor::hf
{
namespace
{

const wchar_t* c_name = L"Output_";
const wchar_t* c_overviewName = L"Overview_";
const int32_t c_maxTiles = 128; //!< Tiles kept loaded, beside modified and mapped tiles; bounds memory.
const uint32_t c_channels[] = { Heightfield::LySplat, Heightfield::LyColor, Heightfield::LyIndex };

uint8_t* createChannel(Heightfield* heightfield, uint32_t channel)
{
	if (channel == Heightfield::LySplat)
		return heightfield->createSplats();
	else if (channel == Heightfield::LyColor)
		return heightfield->createColors();
	else
		return heightfield->createIndices();
}

const uint8_t* getChannel(const Heightfield* heightfield, uint32_t channel)
{
	if (channel == Heightfield::LySplat)
		return heightfield->getSplats();
	else if (channel == Heightfield::LyColor)
		return heightfield->getColors();
	else
		return heightfield->getIndices();
}

//! Array with a fixed number of bytes per sample; source with zero stride is a single sample.
struct Plane
{
	uint8_t* target;
	const uint8_t* source;
	size_t bytes;
	size_t stride;
};

//! Copy bits, of arrays with eight bits per byte, lowest first.
void copyBits(uint8_t* target, size_t targetBit, const uint8_t* source, size_t sourceBit, size_t count)
{
	if (((targetBit | sourceBit | count) & 7) == 0)
	{
		std::memcpy(target + targetBit / 8, source + sourceBit / 8, count / 8);
		return;
	}

	for (size_t i = 0; i < count; ++i)
	{
		const size_t t = targetBit + i;
		const size_t s = sourceBit + i;
		target[t / 8] = (uint8_t)((target[t / 8] & ~(1 << (t & 7))) | (((source[s / 8] >> (s & 7)) & 1) << (t & 7)));
	}
}

/*! Copy width * height samples of source, from sourceX, sourceZ, into target at targetX, targetZ.
 * Optional channels and attributes which source doesn't have are set to their default in target.
 */
void copySamples(const Heightfield* source, int32_t sourceX, int32_t sourceZ, Heightfield* target, int32_t targetX, int32_t targetZ, int32_t width, int32_t height)
{
	static const uint8_t c_zero = 0;

	Ref< Heightfield > defaults;
	AlignedVector< Plane > planes;
	planes.push_back({ (uint8_t*)target->getHeights(), (const uint8_t*)source->getHeights(), sizeof(height_t), sizeof(height_t) });
	for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
	{
		if (source->getAttributes(a))
			planes.push_back({ target->createAttributes(a), source->getAttributes(a), 1, 1 });
		else if (target->getAttributes(a))
			planes.push_back({ target->createAttributes(a), &c_zero, 1, 0 });
	}
	for (const uint32_t channel : c_channels)
	{
		if (getChannel(source, channel))
			planes.push_back({ createChannel(target, channel), getChannel(source, channel), 4, 4 });
		else if (getChannel(target, channel))
		{
			if (!defaults)
				defaults = new Heightfield(1, Vector4(1.0f, 1.0f, 1.0f, 0.0f), Vector4::zero());
			planes.push_back({ createChannel(target, channel), createChannel(defaults, channel), 4, 0 });
		}
	}

	for (int32_t z = 0; z < height; ++z)
	{
		const size_t s = (size_t)sourceX + (size_t)(sourceZ + z) * source->getSize();
		const size_t t = (size_t)targetX + (size_t)(targetZ + z) * target->getSize();
		for (const Plane& plane : planes)
		{
			if (plane.stride != 0)
				std::memcpy(plane.target + t * plane.bytes, plane.source + s * plane.bytes, width * plane.bytes);
			else
				for (int32_t x = 0; x < width; ++x)
					std::memcpy(plane.target + (t + x) * plane.bytes, plane.source, plane.bytes);
		}
		copyBits(target->getCuts(), t, source->getCuts(), s, width);
	}
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.VirtualHeightfield", VirtualHeightfield, Object)

VirtualHeightfield::VirtualHeightfield(const db::Instance* instance, const HeightfieldAsset* asset)
	: VirtualHeightfield(instance, asset, asset->getTileCount(), asset->getTileSize())
{
}

VirtualHeightfield::VirtualHeightfield(const db::Instance* instance, const HeightfieldAsset* asset, int32_t tileCount, int32_t tileSize)
	: VirtualHeightfield(instance, c_name, asset->getWorldExtent(), tileCount, tileSize, false, true)
{
}

VirtualHeightfield::VirtualHeightfield(const VirtualHeightfield* heightfield, const std::wstring& name, bool empty)
	: VirtualHeightfield(heightfield->m_instance, name, heightfield->m_worldExtent, heightfield->m_tileCount, heightfield->m_tileSize, empty, false)
{
}

VirtualHeightfield::~VirtualHeightfield()
{
}

uint32_t VirtualHeightfield::calculateHash() const
{
	Murmur3 hash;
	hash.begin();
	hash.feedBuffer((const uint8_t*)m_instance->getGuid(), 16);

	const float extent[] = { m_worldExtent.x(), m_worldExtent.y(), m_worldExtent.z() };
	hash.feedBuffer(extent, sizeof(extent));
	hash.feedBuffer(&m_size, sizeof(m_size));

	AlignedVector< std::wstring > dataNames;
	m_instance->getDataNames(dataNames);
	for (const auto& dataName : dataNames)
	{
		DateTime lastWriteTime;
		if (!startsWith(dataName, c_name) || !m_instance->getDataLastWriteTime(dataName, lastWriteTime))
			continue;

		const uint64_t seconds = lastWriteTime.getSecondsSinceEpoch();
		hash.feedBuffer(dataName.c_str(), dataName.length() * sizeof(wchar_t));
		hash.feedBuffer(&seconds, sizeof(seconds));
	}

	hash.end();
	return hash.get();
}

void VirtualHeightfield::setRegion(const Region& region)
{
	m_region = {
		clamp(region.x0, 0, m_size),
		clamp(region.z0, 0, m_size),
		clamp(region.x1, 0, m_size),
		clamp(region.z1, 0, m_size)
	};
}

const VirtualHeightfield* VirtualHeightfield::getOverview() const
{
	// Tiles are filtered one at a time, thus samples filtered into one must divide a tile.
	int32_t step = (m_size > 0) ? m_size / HeightfieldOverview::calculateSize(m_size, m_worldExtent.x()) : 1;
	while ((m_tileSize % step) != 0)
		step /= 2;

	// Overview of same size as heightfield is the heightfield.
	if (step <= 1)
		return this;

	if (!m_overview)
	{
		m_overview = new VirtualHeightfield(m_instance, c_overviewName, m_worldExtent, 1, m_size / step, m_empty, false);
		if (!m_overview->haveSamples(0, 0))
		{
			for (int32_t i = 0; i < m_tileCount * m_tileCount; ++i)
				filterOverview(i % m_tileCount, i / m_tileCount, { 0, 0, m_tileSize, m_tileSize });
		}
	}
	return m_overview;
}

bool VirtualHeightfield::haveSamples(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	return tile.mapped || tile.heightfield;
}

bool VirtualHeightfield::haveGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->haveAttribute(attribute);
	return tile.heightfield && tile.heightfield->getAttributes(attribute) != nullptr;
}

bool VirtualHeightfield::haveGridMaterials(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->haveMaterials();
	return tile.heightfield && tile.heightfield->getSplats() != nullptr;
}

bool VirtualHeightfield::haveGridColor(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->haveColor();
	return tile.heightfield && tile.heightfield->getColors() != nullptr;
}

float VirtualHeightfield::getGridHeightNearest(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->getGridHeight(gridX, gridZ);
	return tile.heightfield ? tile.heightfield->getGridHeightNearestUnsafe(gridX, gridZ) : 0.5f;
}

float VirtualHeightfield::getGridHeightBilinear(float gridX, float gridZ) const
{
	const int32_t igridX = clamp((int32_t)gridX, 0, m_size - 2);
	const int32_t igridZ = clamp((int32_t)gridZ, 0, m_size - 2);

	float hts[] = {
		getGridHeightNearest(igridX, igridZ),
		getGridHeightNearest(igridX + 1, igridZ),
		getGridHeightNearest(igridX, igridZ + 1),
		getGridHeightNearest(igridX + 1, igridZ + 1)
	};

	const float fgridX = gridX - igridX;
	const float fgridZ = gridZ - igridZ;

	// Same triangulation as heightfield.
	if (fgridX - fgridZ < 0.0f)
		hts[1] = hts[0] + (hts[3] - hts[2]);
	else
		hts[2] = hts[3] + (hts[0] - hts[1]);

	const float hl = hts[0] + (hts[2] - hts[0]) * fgridZ;
	const float hr = hts[1] + (hts[3] - hts[1]) * fgridZ;
	return hl + (hr - hl) * fgridX;
}

float VirtualHeightfield::getWorldHeight(float worldX, float worldZ) const
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	return unitToWorld(getGridHeightBilinear(gridX, gridZ));
}

bool VirtualHeightfield::getGridCut(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->getGridCut(gridX, gridZ);
	return tile.heightfield ? tile.heightfield->getGridCut(gridX, gridZ) : true;
}

bool VirtualHeightfield::getWorldCut(float worldX, float worldZ) const
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	return getGridCut((int32_t)gridX, (int32_t)gridZ);
}

uint8_t VirtualHeightfield::getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->getGridAttributeDensity(gridX, gridZ, attribute);
	return tile.heightfield ? tile.heightfield->getGridAttributeDensity(gridX, gridZ, attribute) : 0;
}

float VirtualHeightfield::getWorldAttributeDensity(float worldX, float worldZ, uint8_t attribute) const
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);

	// Densities are defined at cell centers.
	gridX -= 0.5f;
	gridZ -= 0.5f;

	const int32_t ix = (int32_t)std::floor(gridX);
	const int32_t iz = (int32_t)std::floor(gridZ);
	const float fx = gridX - (float)ix;
	const float fz = gridZ - (float)iz;

	const float d00 = getGridAttributeDensity(ix, iz, attribute);
	const float d10 = getGridAttributeDensity(ix + 1, iz, attribute);
	const float d01 = getGridAttributeDensity(ix, iz + 1, attribute);
	const float d11 = getGridAttributeDensity(ix + 1, iz + 1, attribute);
	return ((d00 * (1.0f - fx) + d10 * fx) * (1.0f - fz) + (d01 * (1.0f - fx) + d11 * fx) * fz) / 255.0f;
}

void VirtualHeightfield::getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		tile.mapped->getGridMaterials(gridX, gridZ, outWeights);
	else if (tile.heightfield)
		tile.heightfield->getGridMaterials(gridX, gridZ, outWeights);
	else
	{
		std::fill_n(outWeights, (int32_t)Heightfield::MaxMaterials, 0.0f);
		outWeights[0] = 1.0f;
	}
}

Color4f VirtualHeightfield::getGridColor(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	if (tile.mapped)
		return tile.mapped->getGridColor(gridX, gridZ);
	return tile.heightfield ? tile.heightfield->getGridColor(gridX, gridZ) : Color4f(0.5f, 0.5f, 0.5f, 1.0f);
}

Vector4 VirtualHeightfield::normalAt(float gridX, float gridZ) const
{
	const float c_distance = 0.5f;
	const float directions[][2] = {
		{ -c_distance, -c_distance },
		{ 0.0f, -c_distance },
		{ c_distance, -c_distance },
		{ c_distance, 0.0f },
		{ c_distance, c_distance },
		{ 0.0f, 0.0f },
		{ -c_distance, c_distance },
		{ -c_distance, 0.0f }
	};

	const float h0 = getGridHeightBilinear(gridX, gridZ);

	float h[sizeof_array(directions)];
	for (uint32_t i = 0; i < sizeof_array(directions); ++i)
		h[i] = getGridHeightBilinear(gridX + directions[i][0], gridZ + directions[i][1]);

	const float sx = m_worldExtent.x() / m_size;
	const float sy = m_worldExtent.y();
	const float sz = m_worldExtent.z() / m_size;

	Vector4 N = Vector4::zero();
	for (uint32_t i = 0; i < sizeof_array(directions); ++i)
	{
		const uint32_t j = (i + 1) % sizeof_array(directions);
		const Vector4 d1(directions[i][0] * sx, (h[i] - h0) * sy, directions[i][1] * sz);
		const Vector4 d2(directions[j][0] * sx, (h[j] - h0) * sy, directions[j][1] * sz);
		N += cross(d2, d1);
	}
	return N.normalized();
}

void VirtualHeightfield::setGridHeight(int32_t gridX, int32_t gridZ, float unitY)
{
	if (Heightfield* tile = modifyTile(gridX, gridZ))
		tile->setGridHeight(gridX, gridZ, unitY);
}

void VirtualHeightfield::setGridCut(int32_t gridX, int32_t gridZ, bool cut)
{
	if (Heightfield* tile = modifyTile(gridX, gridZ))
		tile->setGridCut(gridX, gridZ, cut);
}

void VirtualHeightfield::setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density)
{
	if (Heightfield* tile = modifyTile(gridX, gridZ))
		tile->setGridAttribute(gridX, gridZ, attribute, density);
}

void VirtualHeightfield::setGridMaterials(int32_t gridX, int32_t gridZ, const float* weights)
{
	if (Heightfield* tile = modifyTile(gridX, gridZ))
		tile->setGridMaterials(gridX, gridZ, weights);
}

void VirtualHeightfield::setGridColor(int32_t gridX, int32_t gridZ, const Color4f& color)
{
	if (Heightfield* tile = modifyTile(gridX, gridZ))
		tile->setGridColor(gridX, gridZ, color);
}

void VirtualHeightfield::clear()
{
	if (m_region.x0 >= m_region.x1 || m_region.z0 >= m_region.z1)
		return;

	Ref< const Heightfield > empty = m_storage->createTile(m_tileSize, 0, 0);
	for (int32_t tileZ = m_region.z0 / m_tileSize; tileZ <= (m_region.z1 - 1) / m_tileSize; ++tileZ)
	{
		for (int32_t tileX = m_region.x0 / m_tileSize; tileX <= (m_region.x1 - 1) / m_tileSize; ++tileX)
		{
			const int32_t x0 = std::max(m_region.x0 - tileX * m_tileSize, 0);
			const int32_t z0 = std::max(m_region.z0 - tileZ * m_tileSize, 0);
			const int32_t x1 = std::min(m_region.x1 - tileX * m_tileSize, m_tileSize);
			const int32_t z1 = std::min(m_region.z1 - tileZ * m_tileSize, m_tileSize);

			Tile& tile = loadTile(tileX, tileZ, true);
			if (!tile.heightfield || (x1 - x0 == m_tileSize && z1 - z0 == m_tileSize))
			{
				tile.heightfield = m_storage->createTile(m_tileSize, tileX, tileZ);
				tile.region = { 0, 0, m_tileSize, m_tileSize };
			}
			else
			{
				copySamples(empty, 0, 0, tile.heightfield, x0, z0, x1 - x0, z1 - z0);
				tile.region = { std::min(tile.region.x0, x0), std::min(tile.region.z0, z0), std::max(tile.region.x1, x1), std::max(tile.region.z1, z1) };
			}
			tile.modified = true;
		}
	}
}

void VirtualHeightfield::forEachTile(const std::function< void(const Region&) >& fn)
{
	if (m_region.x0 >= m_region.x1 || m_region.z0 >= m_region.z1)
		return;

	const int32_t tileX0 = m_region.x0 / m_tileSize;
	const int32_t tileZ0 = m_region.z0 / m_tileSize;
	const int32_t tileX1 = (m_region.x1 - 1) / m_tileSize;
	const int32_t tileZ1 = (m_region.z1 - 1) / m_tileSize;

	// Tiles, also those next to region, are loaded first since loading isn't thread safe.
	m_keepTiles = true;
	for (int32_t tileZ = std::max(tileZ0 - 1, 0); tileZ <= std::min(tileZ1 + 1, m_tileCount - 1); ++tileZ)
	{
		for (int32_t tileX = std::max(tileX0 - 1, 0); tileX <= std::min(tileX1 + 1, m_tileCount - 1); ++tileX)
		{
			const bool modify = tileX >= tileX0 && tileX <= tileX1 && tileZ >= tileZ0 && tileZ <= tileZ1;
			Tile& tile = loadTile(tileX, tileZ, modify);
			if (modify && !tile.heightfield)
			{
				tile.heightfield = m_storage->createTile(m_tileSize, tileX, tileZ);
				tile.region = { 0, 0, m_tileSize, m_tileSize };
			}
		}
	}

	AlignedVector< Job::task_t > tasks;
	for (int32_t tileZ = tileZ0; tileZ <= tileZ1; ++tileZ)
	{
		for (int32_t tileX = tileX0; tileX <= tileX1; ++tileX)
		{
			const Region part = {
				std::max(m_region.x0, tileX * m_tileSize),
				std::max(m_region.z0, tileZ * m_tileSize),
				std::min(m_region.x1, (tileX + 1) * m_tileSize),
				std::min(m_region.z1, (tileZ + 1) * m_tileSize)
			};
			tasks.push_back([&fn, part]() {
				fn(part);
			});
		}
	}
	JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());
	m_keepTiles = false;
}

void VirtualHeightfield::gridToWorld(float gridX, float gridZ, float& outWorldX, float& outWorldZ) const
{
	// Samples are located at texel centers.
	outWorldX = (gridX + 0.5f - m_size * 0.5f) * (m_worldExtent.x() / m_size);
	outWorldZ = (gridZ + 0.5f - m_size * 0.5f) * (m_worldExtent.z() / m_size);
}

void VirtualHeightfield::worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const
{
	outGridX = m_size * (worldX + m_worldExtent.x() * 0.5f) / m_worldExtent.x() - 0.5f;
	outGridZ = m_size * (worldZ + m_worldExtent.z() * 0.5f) / m_worldExtent.z() - 0.5f;
}

float VirtualHeightfield::unitToWorld(float unitY) const
{
	return -m_worldExtent.y() * 0.5f + unitY * m_worldExtent.y();
}

float VirtualHeightfield::worldToUnit(float worldY) const
{
	return (worldY + m_worldExtent.y() * 0.5f) / m_worldExtent.y();
}

bool VirtualHeightfield::save()
{
	const VirtualHeightfield* overview = m_overviewed ? getOverview() : this;
	for (int32_t i = 0; i < m_tileCount * m_tileCount; ++i)
	{
		Tile& tile = m_tiles[i];
		if (!tile.modified)
			continue;

		if (!m_storage->writeTile(i % m_tileCount, i / m_tileCount, tile.heightfield))
			return false;

		if (overview != this)
			filterOverview(i % m_tileCount, i / m_tileCount, tile.region);
		tile.modified = false;
		tile.region = Tile().region;
	}

	m_empty = false;
	return overview == this || m_overview->save();
}

VirtualHeightfield::VirtualHeightfield(const db::Instance* instance, const std::wstring& name, const Vector4& worldExtent, int32_t tileCount, int32_t tileSize, bool empty, bool overviewed)
	: m_instance(instance)
	, m_storage(new TileStorage(instance, name, worldExtent, tileCount, overviewed))
	, m_worldExtent(worldExtent)
	, m_tileCount(tileCount)
	, m_tileSize(tileSize)
	, m_size(tileCount * tileSize)
	, m_empty(empty)
	, m_overviewed(overviewed)
	, m_region({ 0, 0, tileCount * tileSize, tileCount * tileSize })
{
	m_tiles.resize(tileCount * tileCount);
}

const VirtualHeightfield::Tile& VirtualHeightfield::getTile(int32_t& inoutX, int32_t& inoutZ) const
{
	static const Tile c_noTile;
	if (m_size <= 0)
		return c_noTile;

	const int32_t x = clamp(inoutX, 0, m_size - 1);
	const int32_t z = clamp(inoutZ, 0, m_size - 1);
	const int32_t tileX = x / m_tileSize;
	const int32_t tileZ = z / m_tileSize;
	inoutX = x - tileX * m_tileSize;
	inoutZ = z - tileZ * m_tileSize;
	return loadTile(tileX, tileZ, false);
}

Heightfield* VirtualHeightfield::modifyTile(int32_t& inoutX, int32_t& inoutZ)
{
	if (inoutX < 0 || inoutX >= m_size || inoutZ < 0 || inoutZ >= m_size)
		return nullptr;

	const int32_t tileX = inoutX / m_tileSize;
	const int32_t tileZ = inoutZ / m_tileSize;
	inoutX -= tileX * m_tileSize;
	inoutZ -= tileZ * m_tileSize;

	Tile& tile = loadTile(tileX, tileZ, true);
	if (!tile.heightfield)
	{
		tile.heightfield = m_storage->createTile(m_tileSize, tileX, tileZ);
		tile.region = { 0, 0, m_tileSize, m_tileSize };
	}

	// Only written when changed, since tiles modified by other threads are adjacent in memory.
	if (!tile.modified)
		tile.modified = true;
	if (inoutX < tile.region.x0)
		tile.region.x0 = inoutX;
	if (inoutZ < tile.region.z0)
		tile.region.z0 = inoutZ;
	if (inoutX >= tile.region.x1)
		tile.region.x1 = inoutX + 1;
	if (inoutZ >= tile.region.z1)
		tile.region.z1 = inoutZ + 1;
	return tile.heightfield;
}

VirtualHeightfield::Tile& VirtualHeightfield::loadTile(int32_t tileX, int32_t tileZ, bool copy) const
{
	const int32_t index = tileX + tileZ * m_tileCount;
	Tile& tile = m_tiles[index];
	if (tile.loaded && !(copy && tile.mapped))
		return tile;

	tile.loaded = true;
	tile.mapped = (!m_empty && !copy) ? m_storage->mapTile(m_tileSize, tileX, tileZ) : nullptr;
	if (tile.mapped)
		return tile;

	tile.heightfield = !m_empty ? m_storage->readTile(tileX, tileZ) : nullptr;
	if (tile.heightfield && tile.heightfield->getSize() != m_tileSize)
	{
		log::error << L"Unable to read heightfield; size of tile " << tileX << L", " << tileZ << L" mismatch." << Endl;
		tile.heightfield = nullptr;
	}

	for (size_t i = 0; !m_keepTiles && m_loaded.size() >= c_maxTiles && i < m_loaded.size();)
	{
		if (m_tiles[m_loaded[i]].modified)
			++i;
		else
		{
			m_tiles[m_loaded[i]] = Tile();
			m_loaded.erase(m_loaded.begin() + i);
		}
	}
	m_loaded.push_back(index);
	return tile;
}

void VirtualHeightfield::filterOverview(int32_t tileX, int32_t tileZ, const Region& region) const
{
	const Tile& tile = loadTile(tileX, tileZ, true);
	if (!tile.heightfield)
		return;

	int32_t x = 0, z = 0;
	Heightfield* overview = m_overview->modifyTile(x, z);
	const int32_t step = m_size / overview->getSize();
	HeightfieldOverview::filter(tile.heightfield, region, step, overview, tileX * m_tileSize / step, tileZ * m_tileSize / step);
}

}

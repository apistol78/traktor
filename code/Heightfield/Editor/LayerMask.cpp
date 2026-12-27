/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/LayerMask.h"

#include "Compress/Lzf/DeflateStreamLzf.h"
#include "Compress/Lzf/InflateStreamLzf.h"
#include "Core/Io/IStream.h"
#include "Core/Io/Reader.h"
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Math/MathUtils.h"
#include "Core/Misc/String.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/VirtualHeightfield.h"

namespace traktor::hf
{
namespace
{

const int32_t c_version = 4; //!< Version followed by LZF compressed data.
const uint32_t c_bufferSize = 65536;

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.LayerMask", LayerMask, Object)

LayerMask::LayerMask(const VirtualHeightfield* heightfield, int32_t layerId, bool empty)
	: m_instance(heightfield->getInstance())
	, m_name(L"L" + toString(layerId) + L"_Mask_")
	, m_tileCount(heightfield->getTileCount())
	, m_tileSize(heightfield->getSize() / heightfield->getTileCount())
	, m_empty(empty)
{
	m_tiles.resize(m_tileCount * m_tileCount);
}

bool LayerMask::haveMask(int32_t gridX, int32_t gridZ) const
{
	return !getTile(gridX, gridZ).mask.empty();
}

uint16_t LayerMask::get(int32_t gridX, int32_t gridZ) const
{
	const Tile& tile = getTile(gridX, gridZ);
	return !tile.mask.empty() ? tile.mask[(gridX % m_tileSize) + (size_t)(gridZ % m_tileSize) * m_tileSize] : 65535;
}

void LayerMask::set(int32_t gridX, int32_t gridZ, uint16_t mask, uint16_t others)
{
	Tile& tile = getTile(gridX, gridZ);
	if (tile.mask.empty())
		tile.mask.resize((size_t)m_tileSize * m_tileSize, others);
	tile.mask[(gridX % m_tileSize) + (size_t)(gridZ % m_tileSize) * m_tileSize] = mask;
	tile.modified = true;
}

bool LayerMask::save()
{
	for (int32_t i = 0; i < (int32_t)m_tiles.size(); ++i)
	{
		Tile& tile = m_tiles[i];
		if (!tile.modified)
			continue;

		const std::wstring name = m_name + toString(i % m_tileCount) + L"_" + toString(i / m_tileCount);
		Ref< IStream > stream = const_cast< db::Instance* >(m_instance.ptr())->writeData(name);
		if (!stream)
		{
			log::error << L"Unable to write mask of layer; failed to create \"" << name << L"\" in instance." << Endl;
			return false;
		}

		Writer(stream) << c_version;

		Ref< IStream > deflate = new compress::DeflateStreamLzf(stream, c_bufferSize);
		Writer writer(deflate);
		writer << m_tileSize;
		writer << (uint64_t)0;
		const int64_t bytes = tile.mask.size() * sizeof(uint16_t);
		const bool written = (writer.write(tile.mask.c_ptr(), bytes) == bytes);
		deflate->close();
		stream->close();
		if (!written)
			return false;

		tile.modified = false;
	}

	m_empty = false;
	return true;
}

LayerMask::Tile& LayerMask::getTile(int32_t gridX, int32_t gridZ) const
{
	const int32_t tileX = gridX / m_tileSize;
	const int32_t tileZ = gridZ / m_tileSize;
	Tile& tile = m_tiles[tileX + tileZ * m_tileCount];
	if (tile.loaded)
		return tile;

	tile.loaded = true;

	Ref< IStream > stream = !m_empty ? m_instance->readData(m_name + toString(tileX) + L"_" + toString(tileZ)) : nullptr;
	if (!stream)
		return tile;

	int32_t version = 0;
	int32_t size = 0;
	uint64_t unused = 0;
	Reader(stream) >> version;
	if (version != c_version)
	{
		log::error << L"Unable to read mask of layer; unsupported version of \"" << m_name << tileX << L"_" << tileZ << L"\"." << Endl;
		stream->close();
		return tile;
	}

	Ref< IStream > inflate = new compress::InflateStreamLzf(stream, c_bufferSize);
	Reader reader(inflate);
	reader >> size;
	reader >> unused;

	AlignedVector< uint16_t > mask;
	mask.resize((size_t)m_tileSize * m_tileSize);
	const int64_t bytes = mask.size() * sizeof(uint16_t);
	if (size == m_tileSize && reader.read(mask.ptr(), bytes) == bytes)
		tile.mask.swap(mask);
	else
		log::error << L"Unable to read mask of layer; corrupt \"" << m_name << tileX << L"_" << tileZ << L"\"." << Endl;

	inflate->close();
	stream->close();
	return tile;
}

}

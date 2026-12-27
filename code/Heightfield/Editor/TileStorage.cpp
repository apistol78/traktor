/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/TileStorage.h"

#include "Compress/Lzf/DeflateStreamLzf.h"
#include "Compress/Lzf/InflateStreamLzf.h"
#include "Core/Containers/AlignedVector.h"
#include "Core/Io/IMappedFile.h"
#include "Core/Io/IStream.h"
#include "Core/Io/Reader.h"
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Misc/String.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/MappedTile.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>
#include <cstring>

namespace traktor::hf
{
namespace
{

const int32_t c_streamVersionLzf = 4;	//!< Version followed by LZF compressed data.
const int32_t c_streamVersion = 5;		//!< Version followed by uncompressed data.
const int32_t c_headerSize = 16;
const uint32_t c_bufferSize = 65536;
const uint32_t c_channels[] = { Heightfield::LySplat, Heightfield::LyColor, Heightfield::LyIndex };

//! Data streams of a heightfield; one stream for each attribute follow indices.
enum Stream
{
	StHeights,
	StCuts,
	StSplats,
	StColors,
	StIndices,
	StAttributes
};

const wchar_t* c_streamNames[] = { L"Heights", L"Cuts", L"Splats", L"Colors", L"Indices" };

//! Data stream of instance, closed when destroyed.
struct ReadStream
{
	Ref< IStream > data;
	Ref< IStream > inflate;

	~ReadStream()
	{
		safeClose(inflate);
		safeClose(data);
	}

	//! Open stream and read its header.
	bool open(const db::Instance* instance, const std::wstring& name, int32_t& outSize)
	{
		if ((data = instance->readData(name)) == nullptr)
			return false;

		int32_t version = 0;
		uint64_t unused = 0;
		Reader(data) >> version;
		if (version == c_streamVersion)
			inflate = data;
		else if (version == c_streamVersionLzf)
			inflate = new compress::InflateStreamLzf(data, c_bufferSize);
		else
		{
			log::error << L"Unable to read heightfield; unsupported version of \"" << name << L"\"." << Endl;
			return false;
		}
		Reader(inflate) >> outSize;
		Reader(inflate) >> unused;
		return outSize > 0;
	}

	bool read(void* block, int64_t bytes)
	{
		return Reader(inflate).read(block, bytes) == bytes;
	}
};

std::wstring getStreamName(int32_t stream)
{
	return (stream < StAttributes) ? std::wstring(c_streamNames[stream]) : L"Attribute" + toString(stream - StAttributes);
}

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

int32_t getChannelStream(uint32_t channel)
{
	if (channel == Heightfield::LySplat)
		return StSplats;
	else if (channel == Heightfield::LyColor)
		return StColors;
	else
		return StIndices;
}

//! End of names of streams of tile.
std::wstring getTileSuffix(int32_t tileX, int32_t tileZ)
{
	return L"_" + toString(tileX) + L"_" + toString(tileZ);
}

Vector4 getTileExtent(const Vector4& worldExtent, int32_t count)
{
	return worldExtent * Vector4(1.0f / count, 1.0f, 1.0f / count, 0.0f);
}

Vector4 getTileCenter(const Vector4& worldExtent, int32_t count, int32_t tileX, int32_t tileZ)
{
	return worldExtent * Vector4((tileX + 0.5f) / count - 0.5f, 0.0f, (tileZ + 0.5f) / count - 0.5f, 0.0f);
}

//! Read data of stream which header match size.
bool readStream(const db::Instance* instance, const std::wstring& name, int32_t size, void* data, int64_t bytes)
{
	ReadStream stream;
	int32_t streamSize;
	return stream.open(instance, name, streamSize) && streamSize == size && stream.read(data, bytes);
}

//! Map uncompressed stream which header match size; return data, which is last in stream.
const uint8_t* mapStream(const db::Instance* instance, const std::wstring& name, int32_t size, int64_t bytes, RefArray< IMappedFile >& outFiles)
{
	Ref< IMappedFile > file = instance->mapData(name);
	if (!file || file->getSize() < c_headerSize + bytes)
		return nullptr;

	const int32_t* header = (const int32_t*)file->getBase();
	if (header[0] != c_streamVersion || header[1] != size)
		return nullptr;

	outFiles.push_back(file);
	return (const uint8_t*)file->getBase() + file->getSize() - bytes;
}

//! Write stream of heightfield; heights also carry which optional channels and attributes it has.
bool writeStream(IStream* stream, const Heightfield* heightfield, int32_t which, bool uncompressed)
{
	const int32_t size = heightfield->getSize();
	const int64_t samples = (int64_t)size * size;

	Writer(stream) << (uncompressed ? c_streamVersion : c_streamVersionLzf);

	Ref< IStream > deflate = uncompressed ? stream : new compress::DeflateStreamLzf(stream, c_bufferSize);
	Writer writer(deflate);
	writer << size;
	writer << (uint64_t)0;

	int64_t bytes = 0;
	int64_t written = 0;
	if (which == StHeights)
	{
		uint32_t channels = 0;
		uint32_t attributes = 0;
		for (const uint32_t channel : c_channels)
			channels |= getChannel(heightfield, channel) ? channel : 0;
		for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
			attributes |= heightfield->haveAttribute(a) ? (1 << a) : 0;

		writer << channels;
		writer << attributes;
		bytes = samples * sizeof(height_t);
		written = writer.write(heightfield->getHeights(), bytes);
	}
	else if (which == StCuts)
	{
		bytes = (samples + 7) / 8;
		written = writer.write(heightfield->getCuts(), bytes);
	}
	else if (which == StSplats || which == StColors || which == StIndices)
	{
		bytes = samples * 4;
		written = writer.write((which == StSplats) ? heightfield->getSplats() : ((which == StColors) ? heightfield->getColors() : heightfield->getIndices()), bytes);
	}
	else
	{
		bytes = samples;
		written = writer.write(heightfield->getAttributes((uint8_t)(which - StAttributes)), bytes);
	}

	deflate->close();
	stream->close();
	return written == bytes;
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.TileStorage", TileStorage, Object)

TileStorage::TileStorage(const db::Instance* instance, const std::wstring& name, const Vector4& worldExtent, int32_t tileCount, bool uncompressed)
	: m_instance(const_cast< db::Instance* >(instance))
	, m_name(name)
	, m_worldExtent(worldExtent)
	, m_tileCount(tileCount)
	, m_uncompressed(uncompressed)
{
}

int32_t TileStorage::readTileSize() const
{
	for (int32_t i = 0; i < m_tileCount * m_tileCount; ++i)
	{
		ReadStream heights;
		int32_t size;
		if (heights.open(m_instance, m_name + c_streamNames[StHeights] + getTileSuffix(i % m_tileCount, i / m_tileCount), size))
			return size;
	}
	return 0;
}

Ref< Heightfield > TileStorage::createTile(int32_t tileSize, int32_t tileX, int32_t tileZ) const
{
	Ref< Heightfield > tile = new Heightfield(tileSize, getTileExtent(m_worldExtent, m_tileCount), getTileCenter(m_worldExtent, m_tileCount, tileX, tileZ));
	tile->setGridHeight(0, 0, 0.5f);
	std::fill_n(tile->getHeights(), (size_t)tileSize * tileSize, tile->getHeights()[0]);
	std::memset(tile->getCuts(), 0xff, ((size_t)tileSize * tileSize + 7) / 8);
	return tile;
}

Ref< MappedTile > TileStorage::mapTile(int32_t tileSize, int32_t tileX, int32_t tileZ) const
{
	if (!m_uncompressed)
		return nullptr;

	const std::wstring suffix = getTileSuffix(tileX, tileZ);
	const int64_t samples = (int64_t)tileSize * tileSize;

	Ref< MappedTile > tile = new MappedTile(tileSize);
	tile->m_heights = (const height_t*)mapStream(m_instance, m_name + c_streamNames[StHeights] + suffix, tileSize, samples * sizeof(height_t), tile->m_files);
	if (!tile->m_heights)
		return nullptr;

	// Channels and attributes follow header of heights.
	const uint32_t* contents = (const uint32_t*)((const uint8_t*)tile->m_files[0]->getBase() + c_headerSize);

	bool result = (tile->m_cuts = mapStream(m_instance, m_name + c_streamNames[StCuts] + suffix, tileSize, (samples + 7) / 8, tile->m_files)) != nullptr;

	for (uint8_t a = 0; a < Heightfield::MaxAttributes && result; ++a)
		if ((contents[1] & (1 << a)) != 0)
			result = (tile->m_attributes[a] = mapStream(m_instance, m_name + getStreamName(StAttributes + a) + suffix, tileSize, samples, tile->m_files)) != nullptr;

	for (const uint32_t channel : c_channels)
	{
		if (!result || (contents[0] & channel) == 0)
			continue;

		const uint8_t*& data = (channel == Heightfield::LySplat) ? tile->m_splats : ((channel == Heightfield::LyColor) ? tile->m_colors : tile->m_indices);
		result = (data = mapStream(m_instance, m_name + getStreamName(getChannelStream(channel)) + suffix, tileSize, samples * 4, tile->m_files)) != nullptr;
	}

	return result ? tile : nullptr;
}

Ref< Heightfield > TileStorage::readTile(int32_t tileX, int32_t tileZ) const
{
	const std::wstring suffix = getTileSuffix(tileX, tileZ);

	ReadStream heights;
	int32_t size;
	if (!heights.open(m_instance, m_name + c_streamNames[StHeights] + suffix, size))
		return nullptr;

	uint32_t channels = 0;
	uint32_t attributes = 0;
	Reader(heights.inflate) >> channels;
	Reader(heights.inflate) >> attributes;

	const int64_t samples = (int64_t)size * size;
	Ref< Heightfield > tile = new Heightfield(size, getTileExtent(m_worldExtent, m_tileCount), getTileCenter(m_worldExtent, m_tileCount, tileX, tileZ));

	bool result =
		heights.read(tile->getHeights(), samples * sizeof(height_t)) &&
		readStream(m_instance, m_name + c_streamNames[StCuts] + suffix, size, tile->getCuts(), (samples + 7) / 8);

	for (uint8_t a = 0; a < Heightfield::MaxAttributes && result; ++a)
		if ((attributes & (1 << a)) != 0)
			result = readStream(m_instance, m_name + getStreamName(StAttributes + a) + suffix, size, tile->createAttributes(a), samples);

	for (const uint32_t channel : c_channels)
		if (result && (channels & channel) != 0)
			result = readStream(m_instance, m_name + getStreamName(getChannelStream(channel)) + suffix, size, createChannel(tile, channel), samples * 4);

	if (!result)
	{
		log::error << L"Unable to read heightfield; corrupt \"" << m_name << c_streamNames[StHeights] << suffix << L"\"." << Endl;
		return nullptr;
	}
	return tile;
}

bool TileStorage::writeTile(int32_t tileX, int32_t tileZ, const Heightfield* tile) const
{
	AlignedVector< int32_t > which = { StHeights, StCuts };
	for (const uint32_t channel : c_channels)
		if (getChannel(tile, channel))
			which.push_back(getChannelStream(channel));
	for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
		if (tile->haveAttribute(a))
			which.push_back(StAttributes + a);

	for (const int32_t w : which)
	{
		const std::wstring name = m_name + getStreamName(w) + getTileSuffix(tileX, tileZ);
		Ref< IStream > stream = m_instance->writeData(name);
		if (!stream || !writeStream(stream, tile, w, m_uncompressed))
		{
			log::error << L"Unable to write heightfield; failed to write \"" << name << L"\" in instance." << Endl;
			return false;
		}
	}
	return true;
}

}

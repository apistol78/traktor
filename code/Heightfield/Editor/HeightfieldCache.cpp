/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/HeightfieldCache.h"

#include "Compress/Zip/DeflateStreamZip.h"
#include "Compress/Zip/InflateStreamZip.h"
#include "Core/Containers/AlignedVector.h"
#include "Core/Io/IStream.h"
#include "Core/Io/Reader.h"
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Misc/IPersistentCache.h"
#include "Core/Misc/Murmur3.h"
#include "Core/Singleton/SingletonManager.h"
#include "Core/Thread/Acquire.h"
#include "Heightfield/Heightfield.h"

namespace traktor::hf
{
namespace
{

const int32_t c_cacheVersion = 5; //!< Bump when evaluation of layers, or how tiles are cached, change.
const uint32_t c_zipBufferSize = 65536;

//! Channels of cached tiles; one channel for each attribute follow.
enum Channel : uint32_t
{
	ChHeights,
	ChCuts,
	ChSplats,
	ChColors,
	ChIndices,
	ChAttributes,
	ChCount = ChAttributes + Heightfield::MaxAttributes
};

HeightfieldCache* createInstance()
{
	HeightfieldCache* instance = new HeightfieldCache();
	SingletonManager::getInstance().add(instance);
	return instance;
}

int64_t getChannelBytes(uint32_t channel, int32_t size)
{
	const int64_t samples = (int64_t)size * size;
	if (channel == ChHeights)
		return samples * sizeof(height_t);
	else if (channel == ChCuts)
		return (samples + 7) / 8;
	else if (channel < ChAttributes)
		return samples * 4;
	else
		return samples;
}

//! Data of channel in tile; null if tile doesn't have channel, or attribute doesn't carry any density.
const uint8_t* getChannel(const Heightfield* tile, uint32_t channel)
{
	if (channel == ChHeights)
		return (const uint8_t*)tile->getHeights();
	else if (channel == ChCuts)
		return tile->getCuts();
	else if (channel == ChSplats)
		return tile->getSplats();
	else if (channel == ChColors)
		return tile->getColors();
	else if (channel == ChIndices)
		return tile->getIndices();
	else
		return tile->haveAttribute((uint8_t)(channel - ChAttributes)) ? tile->getAttributes((uint8_t)(channel - ChAttributes)) : nullptr;
}

//! Data of channel in tile, created if missing; null if channel is invalid.
uint8_t* createChannel(Heightfield* tile, uint32_t channel)
{
	if (channel == ChHeights)
		return (uint8_t*)tile->getHeights();
	else if (channel == ChCuts)
		return tile->getCuts();
	else if (channel == ChSplats)
		return tile->createSplats();
	else if (channel == ChColors)
		return tile->createColors();
	else if (channel == ChIndices)
		return tile->createIndices();
	else if (channel < ChCount)
		return tile->createAttributes((uint8_t)(channel - ChAttributes));
	else
		return nullptr;
}

//! Key of channel data; identical data, of any tile, has same key.
Key getChannelKey(const void* data, int64_t bytes)
{
	Murmur3 low(0), high(1);
	for (Murmur3* hash : { &low, &high })
	{
		hash->begin();
		hash->feedBuffer(data, bytes);
		hash->end();
	}
	return Key(0x00000501, c_cacheVersion, high.get(), low.get());
}

}

HeightfieldCache& HeightfieldCache::getInstance()
{
	// Initialized once even when first used by several jobs at once.
	static HeightfieldCache* s_instance = createInstance();
	return *s_instance;
}

void HeightfieldCache::destroy()
{
	delete this;
}

Ref< Heightfield > HeightfieldCache::get(IPersistentCache* cache, const std::wstring& name, uint64_t stamp, const Vector4& worldExtent, const Vector4& worldCenter, const std::function< Ref< Heightfield >() >& create)
{
	if (!cache)
		return create();

	Murmur3 nameHash;
	nameHash.begin();
	nameHash.feed(name);
	nameHash.feed(c_cacheVersion);
	nameHash.end();

	const Key key(0x00000500, nameHash.get(), (uint32_t)(stamp >> 32), (uint32_t)stamp);

	Semaphore* lock;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		lock = &m_locks[name];
	}

	// Concurrent requests of same tile wait for first to read or create it.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(*lock);

	Ref< Heightfield > tile = read(cache, key, worldExtent, worldCenter);
	if (tile)
		return tile;

	tile = create();
	if (tile && !write(cache, key, tile))
		log::warning << L"Unable to write heightfield tile \"" << name << L"\" into cache." << Endl;

	return tile;
}

Ref< Heightfield > HeightfieldCache::read(IPersistentCache* cache, const Key& key, const Vector4& worldExtent, const Vector4& worldCenter)
{
	Ref< IStream > stream = cache->get(key);
	if (!stream)
		return nullptr;

	// Tile is size and key of each channel it has.
	int32_t size = 0;
	uint32_t count = 0;
	Reader(stream) >> size;
	Reader(stream) >> count;

	AlignedVector< std::pair< uint32_t, Key > > channels;
	if (size > 0 && count <= ChCount)
	{
		channels.resize(count);
		for (auto& channel : channels)
		{
			Reader(stream) >> channel.first;
			channel.second = Key::read(stream);
		}
	}
	stream->close();

	if (channels.empty())
		return nullptr;

	Ref< Heightfield > tile = new Heightfield(size, worldExtent, worldCenter);
	for (const auto& channel : channels)
	{
		uint8_t* data = createChannel(tile, channel.first);
		Ref< IStream > channelStream = data ? cache->get(channel.second) : nullptr;

		bool result = false;
		if (channelStream)
		{
			const int64_t bytes = getChannelBytes(channel.first, size);
			Ref< IStream > inflate = new compress::InflateStreamZip(channelStream, c_zipBufferSize);
			result = (Reader(inflate).read(data, bytes) == bytes);
			inflate->close();
			channelStream->close();
		}

		// Channel might have been evicted, thus it's written again when tile is created again.
		if (!result)
		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
			m_stored.erase({ cache, channel.second });
			return nullptr;
		}
	}

	// Heights are stored as difference to previous height of row.
	height_t* heights = tile->getHeights();
	for (int32_t z = 0; z < size; ++z)
		for (int32_t x = 1; x < size; ++x)
			heights[x + z * size] = (height_t)(heights[x + z * size] + heights[x - 1 + z * size]);

	tile->updateCellBounds();

	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
	for (const auto& channel : channels)
		m_stored.insert({ cache, channel.second });

	return tile;
}

bool HeightfieldCache::write(IPersistentCache* cache, const Key& key, const Heightfield* tile)
{
	const int32_t size = tile->getSize();
	const height_t* heights = tile->getHeights();

	// Heights are stored as difference to previous height of row, as neighbouring heights are close.
	AlignedVector< height_t > heightDeltas((size_t)size * size);
	for (int32_t z = 0; z < size; ++z)
		for (int32_t x = 0; x < size; ++x)
			heightDeltas[x + z * size] = (height_t)(heights[x + z * size] - ((x > 0) ? heights[x - 1 + z * size] : 0));

	// Channels are written before tile so tile never refer to channels not yet stored.
	AlignedVector< std::pair< uint32_t, Key > > channels;
	for (uint32_t channel = 0; channel < ChCount; ++channel)
	{
		const uint8_t* data = (channel == ChHeights) ? (const uint8_t*)heightDeltas.c_ptr() : getChannel(tile, channel);
		if (!data)
			continue;

		const int64_t bytes = getChannelBytes(channel, size);
		const Key channelKey = getChannelKey(data, bytes);
		channels.push_back({ channel, channelKey });

		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
			if (!m_stored.insert({ cache, channelKey }).second)
				continue;
		}

		// Channel might be stored already, by another process, thus refused.
		Ref< IStream > stream = cache->put(channelKey);
		if (!stream)
			continue;

		Ref< IStream > deflate = new compress::DeflateStreamZip(stream, c_zipBufferSize);
		const bool written = (deflate->write(data, bytes) == bytes);
		deflate->close();
		if (!written)
		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
			m_stored.erase({ cache, channelKey });
			return false;
		}
		stream->close();
	}

	Ref< IStream > stream = cache->put(key);
	if (!stream)
		return true;

	Writer writer(stream);
	writer << size;
	writer << (uint32_t)channels.size();
	for (const auto& channel : channels)
	{
		writer << channel.first;
		if (!channel.second.write(stream))
			return false;
	}

	stream->close();
	return true;
}

}

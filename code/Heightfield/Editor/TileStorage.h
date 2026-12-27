/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Math/Vector4.h"
#include "Core/Object.h"
#include "Core/Ref.h"

#include <string>

namespace traktor::db
{

class Instance;

}

namespace traktor::hf
{

class Heightfield;
class MappedTile;

/*! Reads and writes tiles of a heightfield as data streams of its instance.
 * \ingroup Heightfield
 *
 * Tiles are named by name of heightfield and by their position in it.
 * Only used by VirtualHeightfield.
 */
class TileStorage : public Object
{
	T_RTTI_CLASS;

public:
	/*!
	 * \param name Start of names of every stream of heightfield.
	 * \param uncompressed Tiles are written uncompressed so they can be mapped.
	 */
	explicit TileStorage(const db::Instance* instance, const std::wstring& name, const Vector4& worldExtent, int32_t tileCount, bool uncompressed = false);

	//! Samples along each side of tiles, read from first stored tile; zero if no tile is stored.
	int32_t readTileSize() const;

	//! Tile without samples, positioned in world.
	Ref< Heightfield > createTile(int32_t tileSize, int32_t tileX, int32_t tileZ) const;

	//! Map tile; null if tile isn't stored uncompressed or can't be mapped, then it must be read.
	Ref< MappedTile > mapTile(int32_t tileSize, int32_t tileX, int32_t tileZ) const;

	//! Read tile, positioned in world; null if tile isn't stored.
	Ref< Heightfield > readTile(int32_t tileX, int32_t tileZ) const;

	bool writeTile(int32_t tileX, int32_t tileZ, const Heightfield* tile) const;

private:
	Ref< db::Instance > m_instance;
	std::wstring m_name;
	Vector4 m_worldExtent;
	int32_t m_tileCount;
	bool m_uncompressed;
};

}

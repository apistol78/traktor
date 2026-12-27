/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Core/Object.h"
#include "Core/Ref.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::db
{

class Instance;

}

namespace traktor::hf
{

class VirtualHeightfield;

/*! Mask of a layer, a data channel of its own in instance of heightfield.
 * \ingroup Heightfield
 */
class T_DLLCLASS LayerMask : public Object
{
	T_RTTI_CLASS;

public:
	/*!
	 * \param heightfield Heightfield which samples mask cover.
	 * \param empty Start without mask, thus nothing is read until saved.
	 */
	explicit LayerMask(const VirtualHeightfield* heightfield, int32_t layerId, bool empty = false);

	//! True if mask is stored for sample.
	bool haveMask(int32_t gridX, int32_t gridZ) const;

	//! Coverage of sample, 0 to 65535; everything is covered where mask isn't stored.
	uint16_t get(int32_t gridX, int32_t gridZ) const;

	//! Set coverage of sample; coverage of samples stored together with sample is first set to given value if mask isn't stored.
	void set(int32_t gridX, int32_t gridZ, uint16_t mask, uint16_t others = 65535);

	bool save();

private:
	struct Tile
	{
		AlignedVector< uint16_t > mask; //!< Empty if mask isn't stored.
		bool loaded = false;
		bool modified = false;
	};

	Ref< const db::Instance > m_instance;
	std::wstring m_name;
	int32_t m_tileCount;
	int32_t m_tileSize;
	bool m_empty;
	mutable AlignedVector< Tile > m_tiles;

	Tile& getTile(int32_t gridX, int32_t gridZ) const;
};

}

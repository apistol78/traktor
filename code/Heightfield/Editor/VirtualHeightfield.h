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
#include "Core/Math/Color4f.h"
#include "Core/Math/Vector4.h"
#include "Core/Object.h"
#include "Core/Ref.h"

#include <functional>
#include <limits>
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

class Heightfield;
class HeightfieldAsset;
class MappedTile;
class TileStorage;

/*! Heightfield stored in an instance, the only access tools have to its samples.
 * \ingroup Heightfield
 *
 * Samples are accessed by their position in the whole heightfield; how they are
 * stored is hidden. Must only be used by one thread at a time.
 */
class T_DLLCLASS VirtualHeightfield : public Object
{
	T_RTTI_CLASS;

public:
	//! Rectangle of samples; end isn't included.
	struct Region
	{
		int32_t x0;
		int32_t z0;
		int32_t x1;
		int32_t z1;
	};

	//! Heightfield of asset, flat if never evaluated.
	explicit VirtualHeightfield(const db::Instance* instance, const HeightfieldAsset* asset);

	//! Heightfield of asset saved as given number and size of tiles.
	explicit VirtualHeightfield(const db::Instance* instance, const HeightfieldAsset* asset, int32_t tileCount, int32_t tileSize);

	/*! Another heightfield, of same size, stored under a name of its own in same instance.
	 * \param empty Start without samples, thus nothing is read until saved.
	 */
	explicit VirtualHeightfield(const VirtualHeightfield* heightfield, const std::wstring& name, bool empty = false);

	virtual ~VirtualHeightfield();

	const db::Instance* getInstance() const { return m_instance; }

	//! Number of samples along each side; 0 if heightfield has no samples.
	int32_t getSize() const { return m_size; }

	//! Number of tiles along each side which data stored alongside heightfield should be divided into.
	int32_t getTileCount() const { return m_tileCount; }

	const Vector4& getWorldExtent() const { return m_worldExtent; }

	//! Hash of extent and when samples were last saved; differ if samples might have changed.
	uint32_t calculateHash() const;

	//! Limit region, clamped to heightfield, which layers modify; whole heightfield by default.
	void setRegion(const Region& region);

	const Region& getRegion() const { return m_region; }

	//! Whole heightfield with fewer samples, owned by this; read only.
	const VirtualHeightfield* getOverview() const;

	//! True if any sample stored together with sample has been set.
	bool haveSamples(int32_t gridX, int32_t gridZ) const;

	//! True if attribute of any sample stored together with sample has been set, otherwise it's zero.
	bool haveGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute) const;

	//! True if materials of any sample stored together with sample has been set, otherwise it's first material.
	bool haveGridMaterials(int32_t gridX, int32_t gridZ) const;

	//! True if color of any sample stored together with sample has been set, otherwise it's default color.
	bool haveGridColor(int32_t gridX, int32_t gridZ) const;

	float getGridHeightNearest(int32_t gridX, int32_t gridZ) const;

	float getGridHeightBilinear(float gridX, float gridZ) const;

	float getWorldHeight(float worldX, float worldZ) const;

	bool getGridCut(int32_t gridX, int32_t gridZ) const;

	bool getWorldCut(float worldX, float worldZ) const;

	//! Density of a single attribute in a grid sample, 0 to 255.
	uint8_t getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const;

	//! Bilinear filtered density of a single attribute at a world position, 0 to 1.
	float getWorldAttributeDensity(float worldX, float worldZ, uint8_t attribute) const;

	//! Weights, Heightfield::MaxMaterials, of all materials in a grid sample.
	void getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const;

	Color4f getGridColor(int32_t gridX, int32_t gridZ) const;

	Vector4 normalAt(float gridX, float gridZ) const;

	void setGridHeight(int32_t gridX, int32_t gridZ, float unitY);

	void setGridCut(int32_t gridX, int32_t gridZ, bool cut);

	void setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density);

	void setGridMaterials(int32_t gridX, int32_t gridZ, const float* weights);

	void setGridColor(int32_t gridX, int32_t gridZ, const Color4f& color);

	//! Set all samples in region to those of a heightfield without samples.
	void clear();

	/*! Call function with part of region in each tile, in parallel.
	 * Function may only modify samples of its part, and read samples up to one sample outside of it.
	 */
	void forEachTile(const std::function< void(const Region&) >& fn);

	void gridToWorld(float gridX, float gridZ, float& outWorldX, float& outWorldZ) const;

	void worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const;

	float unitToWorld(float unitY) const;

	float worldToUnit(float worldY) const;

	//! Save samples which have been set, and overview of them; by thread which own transaction of instance.
	bool save();

private:
	struct Tile
	{
		Ref< const MappedTile > mapped;
		Ref< Heightfield > heightfield; //!< Null if tile is mapped, or has no samples.
		bool loaded = false;
		bool modified = false;
		Region region = { std::numeric_limits< int32_t >::max(), std::numeric_limits< int32_t >::max(), 0, 0 }; //!< Samples modified since overview was filtered.
	};

	Ref< const db::Instance > m_instance;
	Ref< const TileStorage > m_storage;
	Vector4 m_worldExtent;
	int32_t m_tileCount;
	int32_t m_tileSize;
	int32_t m_size;
	bool m_empty;		//!< Nothing is read from storage.
	bool m_overviewed;	//!< An overview is stored with heightfield, and tiles are mapped.
	bool m_keepTiles = false; //!< No tiles are released when others are loaded.
	Region m_region;
	mutable AlignedVector< Tile > m_tiles;
	mutable AlignedVector< int32_t > m_loaded; //!< Loaded tiles which aren't mapped, first loaded first.
	mutable Ref< VirtualHeightfield > m_overview;

	explicit VirtualHeightfield(const db::Instance* instance, const std::wstring& name, const Vector4& worldExtent, int32_t tileCount, int32_t tileSize, bool empty, bool overviewed);

	//! Tile of sample clamped into heightfield, loaded; coordinate is converted into tile's coordinate.
	const Tile& getTile(int32_t& inoutX, int32_t& inoutZ) const;

	//! Tile of sample to modify, created if it has no samples; null if sample is outside heightfield.
	Heightfield* modifyTile(int32_t& inoutX, int32_t& inoutZ);

	/*! Tile, loaded; tiles loaded first are released when many are loaded, unless modified.
	 * \param copy Tile must not be mapped, such as when it's modified.
	 */
	Tile& loadTile(int32_t tileX, int32_t tileZ, bool copy) const;

	//! Filter region of tile, in tile's coordinates, into overview.
	void filterOverview(int32_t tileX, int32_t tileZ, const Region& region) const;
};

}

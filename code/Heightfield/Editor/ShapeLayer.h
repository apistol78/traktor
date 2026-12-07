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
#include "Core/Io/Path.h"
#include "Core/Math/Vector2.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"

#include <functional>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::svg
{

class Shape;

}

namespace traktor::hf
{

/*! Layer which set heights of layer below from shapes of an SVG map design, imported into layer.
 * \ingroup Heightfield
 *
 * View box span heightfield as seen from above, top is +Z; "traktor:height" set area of shape, "traktor:startHeight" and "traktor:endHeight"
 * set path of shape, stroke wide. "traktor:offsetHeight" set path of shape as offset from heights below path, smoothed along path,
 * thus path follow terrain but is flat across. Shapes are drawn in document order and fade out over falloff; heights of a path are
 * averaged along path, over a span growing with distance from path, and between outlines where they meet.
 * "traktor:kind" set which layers use shape, shapes are of kind "paint" by default which this layer use.
 */
class T_DLLCLASS ShapeLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	//! Shape imported from SVG; area set to height, or path set to height from start to end.
	struct Shape
	{
		bool path = false;				 //!< Path stroked by width, otherwise area filled.
		AlignedVector< Vector2 > points; //!< Outlines as cubic curves, start point then three points per curve, in view box normalized to 0-1.
		AlignedVector< int32_t > curves; //!< Number of curves of each outline.
		float startHeight = 0.0f;		 //!< Height, in metres, of area or at start of path.
		float endHeight = 0.0f;			 //!< Height, in metres, at end of path.
		float width = 0.0f;				 //!< Width of path, in view box width normalized to 0-1.
		bool relative = false;			 //!< Heights of path are offsets from heights below path; only stored by shape layer.

		void serialize(ISerializer& s);
	};

	virtual bool apply(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, Heightfield* inoutTile) const override final;

	virtual Ref< Heightfield > read(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >* outMask) const override final;

	virtual bool isGlobal() const override final;

	virtual void serialize(ISerializer& s) override final;

	/*! Import shapes from SVG file, replacing shapes of layer.
	 * \param assetPath Path which relative file name is relative to.
	 */
	bool importShapes(const Path& assetPath);

	//! SVG file, relative to asset path.
	const Path& getFileName() const { return m_fileName; }

	/*! Read shapes of kind from SVG file; no file has no shapes.
	 * \param assetPath Path which relative file name is relative to.
	 */
	static bool readShapes(const Path& assetPath, const Path& fileName, const std::wstring& kind, AlignedVector< Shape >& outShapes);

	/*! Read outline, with width of stroke, of each path shape of SVG file in document order; no file has no shapes.
	 * \param assetPath Path which relative file name is relative to.
	 */
	static bool readOutlines(const Path& assetPath, const Path& fileName, const std::function< void(const svg::Shape*, const Shape&) >& visit);

	/*! Height of shapes, premultiplied by coverage, and coverage of shapes, fading out over falloff, at each sample of tile.
	 * \param profiles Optional heights below each outline of shapes, at even spacing along outline, which heights of relative paths are offset from.
	 */
	static void rasterize(const AlignedVector< Shape >& shapes, float falloff, const Vector4& worldExtent, const Heightfield* tile, AlignedVector< float >& outHeights, AlignedVector< float >& outCoverage, const AlignedVector< float >* profiles = nullptr);

	//! Signed distance, in metres, to outlines of shapes within heightfield at each sample of tile; positive inside of shapes.
	static void signedDistance(const AlignedVector< Shape >& shapes, const Vector4& worldExtent, const Heightfield* tile, AlignedVector< float >& outDistances);

private:
	Path m_fileName;		 //!< SVG file, relative to asset path.
	float m_falloff = 20.0f;	//!< Distance, in metres, outside of shapes over which heights fade out.
	float m_smoothing = 100.0f; //!< Distance, in metres, along relative paths over which heights below are averaged.
	AlignedVector< Shape > m_shapes;

	//! Heights below each outline of shapes, smoothed, at even spacing along outline; empty unless outline is of a relative path.
	bool readProfiles(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, AlignedVector< AlignedVector< float > >& outProfiles) const;
};

}

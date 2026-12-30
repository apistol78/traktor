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
 * "traktor:falloff" set falloff of shape, in metres, otherwise falloff of layer is used.
 * "traktor:kind" set which layers use shape, shapes are of kind "paint" by default which this layer use.
 */
class T_DLLCLASS ShapeLayer : public HeightfieldAssetLayer
{
	T_RTTI_CLASS;

public:
	//! Samples along each side of blocks shapes are rasterized in.
	static constexpr int32_t BlockSize = 512;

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
		float falloff = -1.0f;			 //!< Distance, in metres, outside of shape over which heights fade out; negative use falloff of layer, only stored by shape layer.

		void serialize(ISerializer& s);
	};

	virtual void apply(const db::Instance* assetInstance, const HeightfieldAsset* asset, VirtualHeightfield* inoutHeightfield) const override final;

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

	/*! Height of shapes, premultiplied by coverage, and coverage of shapes, fading out over falloff of shape or else falloff, at each sample of block starting at blockX, blockZ.
	 * \param profiles Optional heights below each outline of shapes, at even spacing along outline, which heights of relative paths are offset from.
	 */
	static void rasterize(const AlignedVector< Shape >& shapes, float falloff, const VirtualHeightfield* heightfield, int32_t blockX, int32_t blockZ, AlignedVector< float >& outHeights, AlignedVector< float >& outCoverage, const AlignedVector< float >* profiles = nullptr);

	/*! Signed distance, in metres, to outlines of shapes within heightfield at samples of block; positive inside of shapes.
	 * \param width Samples along x, from start of block, which are evaluated.
	 * \param height Samples along z, from start of block, which are evaluated.
	 */
	static void signedDistance(const AlignedVector< Shape >& shapes, const VirtualHeightfield* heightfield, int32_t blockX, int32_t blockZ, int32_t width, int32_t height, AlignedVector< float >& outDistances);

private:
	Path m_fileName;		 //!< SVG file, relative to asset path.
	float m_falloff = 20.0f;	//!< Distance, in metres, outside of shapes over which heights fade out.
	float m_smoothing = 100.0f; //!< Distance, in metres, along relative paths over which heights below are averaged.
	AlignedVector< Shape > m_shapes;

	//! Heights of input along each outline of shapes, smoothed, at even spacing; empty unless outline is of a relative path within reach of region.
	void readProfiles(const VirtualHeightfield* input, AlignedVector< AlignedVector< float > >& outProfiles) const;
};

}

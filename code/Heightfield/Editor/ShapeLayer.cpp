/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/ShapeLayer.h"

#include "Core/Io/FileSystem.h"
#include "Core/Log/Log.h"
#include "Core/Math/Aabb2.h"
#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Core/Math/Matrix33.h"
#include "Core/Serialization/AttributePrivate.h"
#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/AttributeUnit.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberComposite.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Svg/Document.h"
#include "Svg/IShapeVisitor.h"
#include "Svg/Parser.h"
#include "Svg/PathShape.h"
#include "Svg/Style.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace traktor::hf
{
namespace
{

const float c_flatness = 0.1f; //!< Metres which flattened curves may deviate from curves.
const float c_border = 1.0f;   //!< Metres inside of heightfield border which outlines are on border.
const float c_spacing = 1.0f;  //!< Metres between samples of profiles along paths.
const float c_blend = 1.0f;    //!< Metres along path, per metre from path, over which heights of path are averaged.

//! Square of samples of heightfield; coordinates are relative to its first sample.
struct Block
{
	const VirtualHeightfield* heightfield;
	int32_t x;
	int32_t z;

	int32_t getSize() const { return ShapeLayer::BlockSize; }

	void gridToWorld(float gridX, float gridZ, float& outWorldX, float& outWorldZ) const { heightfield->gridToWorld(x + gridX, z + gridZ, outWorldX, outWorldZ); }

	void worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const
	{
		heightfield->worldToGrid(worldX, worldZ, outGridX, outGridZ);
		outGridX -= x;
		outGridZ -= z;
	}
};

//! Visit every shape of SVG, in document order.
class ShapeVisitor : public svg::IShapeVisitor
{
public:
	explicit ShapeVisitor(const std::function< void(svg::Shape*) >& visit)
		: m_visit(visit)
	{
	}

	virtual bool enter(svg::Shape* shape) override final
	{
		m_visit(shape);
		return true;
	}

	virtual void leave(svg::Shape* shape) override final
	{
	}

private:
	std::function< void(svg::Shape*) > m_visit;
};

//! Add line, as cubic curve, from end of outline to point.
void addLine(ShapeLayer::Shape& shape, const Vector2& to)
{
	const Vector2 from = shape.points.back();
	shape.points.push_back(from + (to - from) * (1.0f / 3.0f));
	shape.points.push_back(from + (to - from) * (2.0f / 3.0f));
	shape.points.push_back(to);
	shape.curves.back()++;
}

//! Point on cubic curve at t.
Vector2 cubic(const Vector2& p0, const Vector2& p1, const Vector2& p2, const Vector2& p3, float t)
{
	const float s = 1.0f - t;
	return p0 * (s * s * s) + p1 * (3.0f * s * s * t) + p2 * (3.0f * s * t * t) + p3 * (t * t * t);
}

//! Flatten outlines of shape into polylines in world; number of points of each polyline is added to outCounts.
void flatten(const ShapeLayer::Shape& shape, const Vector2& worldSize, AlignedVector< Vector2 >& outPoints, AlignedVector< int32_t >& outCounts)
{
	outPoints.resize(0);
	outCounts.resize(0);

	// View box is seen from above, thus Y of view box is down along -Z.
	const Vector2 scale(worldSize.x, -worldSize.y);

	const Vector2* p = shape.points.c_ptr();
	for (const int32_t curves : shape.curves)
	{
		const size_t first = outPoints.size();
		outPoints.push_back((p[0] - 0.5f) * scale);
		for (int32_t i = 0; i < curves; ++i, p += 3)
		{
			const Vector2 p0 = (p[0] - 0.5f) * scale;
			const Vector2 p1 = (p[1] - 0.5f) * scale;
			const Vector2 p2 = (p[2] - 0.5f) * scale;
			const Vector2 p3 = (p[3] - 0.5f) * scale;

			// Number of segments which keep curve within flatness, by Wang's formula.
			const float dd = std::max((p0 - p1 * 2.0f + p2).length(), (p1 - p2 * 2.0f + p3).length());
			const int32_t segments = clamp((int32_t)std::ceil(std::sqrt(0.75f * dd / c_flatness)), 1, 256);
			for (int32_t j = 1; j <= segments; ++j)
				outPoints.push_back(cubic(p0, p1, p2, p3, (float)j / segments));
		}
		outCounts.push_back((int32_t)(outPoints.size() - first));
		++p;
	}
}

//! Distance from point to segment a-b, and fraction along segment of closest point.
float segmentDistance(const Vector2& a, const Vector2& b, const Vector2& p, float& outT)
{
	const Vector2 ab = b - a;
	const float ln2 = dot(ab, ab);
	outT = (ln2 > 0.0f) ? clamp(dot(p - a, ab) / ln2, 0.0f, 1.0f) : 0.0f;
	return (a + ab * outT - p).length();
}

//! Sorted positions along row at Z where closed outlines cross row.
void rowCrossings(const AlignedVector< Vector2 >& points, const AlignedVector< int32_t >& counts, float worldZ, AlignedVector< float >& outCrossings)
{
	outCrossings.resize(0);
	const Vector2* line = points.c_ptr();
	for (const int32_t count : counts)
	{
		for (int32_t i = 0; i < count; ++i)
		{
			const Vector2& a = line[i];
			const Vector2& b = line[(i + 1) % count];
			if ((a.y <= worldZ) != (b.y <= worldZ))
				outCrossings.push_back(a.x + (worldZ - a.y) * (b.x - a.x) / (b.y - a.y));
		}
		line += count;
	}
	std::sort(outCrossings.begin(), outCrossings.end());
}

//! Clip segment a-b to bounds; false if segment is entirely outside of bounds.
bool clipSegment(const Aabb2& bounds, Vector2& inoutA, Vector2& inoutB)
{
	const Vector2 a = inoutA;
	const Vector2 d = inoutB - inoutA;
	const float p[] = { -d.x, d.x, -d.y, d.y };
	const float q[] = { a.x - bounds.mn.x, bounds.mx.x - a.x, a.y - bounds.mn.y, bounds.mx.y - a.y };

	float t0 = 0.0f, t1 = 1.0f;
	for (int32_t i = 0; i < 4; ++i)
	{
		if (p[i] == 0.0f)
		{
			if (q[i] < 0.0f)
				return false;
		}
		else if (p[i] < 0.0f)
			t0 = std::max(t0, q[i] / p[i]);
		else
			t1 = std::min(t1, q[i] / p[i]);
	}
	if (t0 > t1)
		return false;

	inoutA = a + d * t0;
	inoutB = a + d * t1;
	return true;
}

//! Range of samples of tile within radius of points; empty if none.
void reachRange(const Block* tile, const Vector2* points, size_t count, float radius, int32_t& outX0, int32_t& outZ0, int32_t& outX1, int32_t& outZ1)
{
	Aabb2 bounds;
	for (size_t i = 0; i < count; ++i)
		bounds.contain(points[i]);

	const int32_t size = tile->getSize();
	float gx0, gz0, gx1, gz1;
	tile->worldToGrid(bounds.mn.x - radius, bounds.mn.y - radius, gx0, gz0);
	tile->worldToGrid(bounds.mx.x + radius, bounds.mx.y + radius, gx1, gz1);
	outX0 = std::max((int32_t)std::ceil(std::max(gx0, -1.0f)), 0);
	outZ0 = std::max((int32_t)std::ceil(std::max(gz0, -1.0f)), 0);
	outX1 = std::min((int32_t)std::floor(std::min(gx1, (float)size)), size - 1);
	outZ1 = std::min((int32_t)std::floor(std::min(gz1, (float)size)), size - 1);
}

//! Height of profile at distance along path, between samples.
float sampleProfile(const AlignedVector< float >& profile, float distance)
{
	const float f = clamp(distance / c_spacing, 0.0f, (float)(profile.size() - 1));
	const int32_t i = (int32_t)f;
	const int32_t j = std::min(i + 1, (int32_t)profile.size() - 1);
	return lerp(profile[i], profile[j], f - i);
}

//! Smooth weight; one inside of shape, fading to zero at falloff distance outside.
float falloffWeight(float distance, float falloff)
{
	if (distance <= 0.0f)
		return 1.0f;
	if (distance >= falloff)
		return 0.0f;
	const float t = 1.0f - distance / falloff;
	return t * t * (3.0f - 2.0f * t);
}

//! Integral of kernel (xx - x^2)^2 from x0 to x1, and of its first moment.
void kernelIntegral(float xx, float x0, float x1, float& outWeight, float& outMoment)
{
	const float a0 = x0 * x0;
	const float a1 = x1 * x1;
	outWeight = x1 * (xx * xx - a1 * (xx * (2.0f / 3.0f) - a1 * 0.2f)) - x0 * (xx * xx - a0 * (xx * (2.0f / 3.0f) - a0 * 0.2f));
	const float b0 = xx - a0;
	const float b1 = xx - a1;
	outMoment = (b0 * b0 * b0 - b1 * b1 * b1) * (1.0f / 6.0f);
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.ShapeLayer", 3, ShapeLayer, HeightfieldAssetLayer)

void ShapeLayer::Shape::serialize(ISerializer& s)
{
	s >> Member< bool >(L"path", path);
	s >> MemberAlignedVector< Vector2 >(L"points", points);
	s >> MemberAlignedVector< int32_t >(L"curves", curves);
	s >> Member< float >(L"startHeight", startHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"endHeight", endHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"width", width, AttributeRange(0.0f));

	// Only shapes of shape layer have these, version is zero in other layers.
	if (s.getVersion< ShapeLayer >() > 0)
	{
		s >> Member< bool >(L"relative", relative);
		s >> Member< float >(L"falloff", falloff, AttributeUnit(UnitType::Metres));
	}
}

void ShapeLayer::apply(const db::Instance* assetInstance, const HeightfieldAsset* asset, VirtualHeightfield* inoutHeightfield) const
{
	// Profiles are read before any height is modified.
	AlignedVector< AlignedVector< float > > profiles;
	readProfiles(inoutHeightfield, profiles);

	// Shapes are blended over heights of layer below by coverage.
	inoutHeightfield->forEachTile([&](const VirtualHeightfield::Region& region) {
		AlignedVector< float > heights;
		AlignedVector< float > coverage;
		for (int32_t bz = region.z0; bz < region.z1; bz += BlockSize)
		{
			for (int32_t bx = region.x0; bx < region.x1; bx += BlockSize)
			{
				rasterize(m_shapes, m_falloff, inoutHeightfield, bx, bz, heights, coverage, profiles.c_ptr());

				for (int32_t z = bz; z < std::min(bz + BlockSize, region.z1); ++z)
				{
					for (int32_t x = bx; x < std::min(bx + BlockSize, region.x1); ++x)
					{
						const size_t i = (x - bx) + (size_t)(z - bz) * BlockSize;
						if (coverage[i] <= 0.0f)
							continue;

						const float height = inoutHeightfield->unitToWorld(inoutHeightfield->getGridHeightNearest(x, z));
						inoutHeightfield->setGridHeight(x, z, inoutHeightfield->worldToUnit(height * (1.0f - coverage[i]) + heights[i]));
					}
				}
			}
		}
	});
}

void ShapeLayer::serialize(ISerializer& s)
{
	T_ASSERT(s.getVersion< ShapeLayer >() >= 3);
	HeightfieldAssetLayer::serialize(s);
	s >> Member< Path >(L"fileName", m_fileName);
	s >> Member< float >(L"falloff", m_falloff, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"smoothing", m_smoothing, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));
	s >> MemberAlignedVector< Shape, MemberComposite< Shape > >(L"shapes", m_shapes, AttributePrivate());
}

bool ShapeLayer::importShapes(const Path& assetPath)
{
	return readShapes(assetPath, m_fileName, L"paint", m_shapes);
}

bool ShapeLayer::readShapes(const Path& assetPath, const Path& fileName, const std::wstring& kind, AlignedVector< Shape >& outShapes)
{
	AlignedVector< Shape > shapes;
	const bool result = readOutlines(assetPath, fileName, [&](const svg::Shape* svgShape, const Shape& outline) {
		if (svgShape->getAttribute(L"traktor:kind", Any::fromString(L"paint")).getWideString() != kind)
			return;

		// Shape with kind but without heights is an area.
		const bool relative = svgShape->hasAttribute(L"traktor:offsetHeight");
		const bool path = relative || svgShape->hasAttribute(L"traktor:startHeight") || svgShape->hasAttribute(L"traktor:endHeight");
		const bool area = svgShape->hasAttribute(L"traktor:height") || (!path && svgShape->hasAttribute(L"traktor:kind"));

		// Only shape layer has falloff of each shape.
		const float falloff = (kind == L"paint" && svgShape->hasAttribute(L"traktor:falloff")) ? std::max(svgShape->getAttribute(L"traktor:falloff").getFloat(), 0.0f) : -1.0f;

		if (area)
		{
			Shape shape = outline;
			shape.width = 0.0f;
			shape.falloff = falloff;
			shape.startHeight = shape.endHeight = svgShape->getAttribute(L"traktor:height").getFloat();
			shapes.push_back(shape);
		}

		// Missing start or end height of path is same as the other; offset height is both start and end height.
		if (path)
		{
			Shape shape = outline;
			shape.path = true;
			shape.relative = relative;
			shape.falloff = falloff;
			if (relative)
				shape.startHeight = shape.endHeight = svgShape->getAttribute(L"traktor:offsetHeight").getFloat();
			else
			{
				shape.startHeight = svgShape->getAttribute(L"traktor:startHeight", svgShape->getAttribute(L"traktor:endHeight")).getFloat();
				shape.endHeight = svgShape->getAttribute(L"traktor:endHeight", svgShape->getAttribute(L"traktor:startHeight")).getFloat();
			}
			shapes.push_back(shape);
		}
	});
	if (!result)
		return false;

	if (!fileName.empty())
		log::info << L"Imported " << (int32_t)shapes.size() << L" shape(s) of kind \"" << kind << L"\" from \"" << fileName.getPathName() << L"\"." << Endl;

	outShapes = shapes;
	return true;
}

bool ShapeLayer::readOutlines(const Path& assetPath, const Path& fileName, const std::function< void(const svg::Shape*, const Shape&) >& visit)
{
	if (fileName.empty())
		return true;

	const Path filePath = FileSystem::getInstance().getAbsolutePath(fileName.isRelative() ? assetPath + fileName : fileName);
	Ref< svg::Document > document = dynamic_type_cast< svg::Document* >(svg::Parser().parse(filePath));
	if (!document)
	{
		log::error << L"Unable to import shapes; failed to parse SVG \"" << filePath.getPathName() << L"\"." << Endl;
		return false;
	}

	// Shapes are normalized into view box, or into size of document if it has no view box.
	const Aabb2 viewBox = !document->getViewBox().empty() ? document->getViewBox() : Aabb2(Vector2::zero(), document->getSize());
	const Vector2 viewSize = viewBox.getSize();
	if (viewSize.x <= 0.0f || viewSize.y <= 0.0f)
	{
		log::error << L"Unable to import shapes; SVG \"" << filePath.getPathName() << L"\" has no view box or size." << Endl;
		return false;
	}

	ShapeVisitor visitor([&](svg::Shape* svgShape) {
		const svg::PathShape* pathShape = dynamic_type_cast< const svg::PathShape* >(svgShape);
		if (!pathShape)
			return;

		const Matrix33 transform = svgShape->getGlobalTransform();
		const auto toView = [&](const Vector2& point) {
			return (transform * point - viewBox.mn) / viewSize;
		};

		// Outlines are delimited by closed sub paths and by origin of sub paths; lines and quadric curves become cubic curves.
		Shape shape;
		const svg::SubPath* previous = nullptr;
		for (const auto& subPath : pathShape->getPath().getSubPaths())
		{
			const auto& points = subPath.points;
			if (!previous || previous->closed || subPath.origin != previous->origin)
			{
				shape.points.push_back(toView(points[0]));
				shape.curves.push_back(0);
			}

			if (subPath.type == svg::SubPathType::Linear)
			{
				for (size_t i = 1; i < points.size(); ++i)
					addLine(shape, toView(points[i]));
			}
			else if (subPath.type == svg::SubPathType::Quadric)
			{
				for (size_t i = 1; i + 1 < points.size(); i += 2)
				{
					const Vector2 p0 = toView(points[i - 1]);
					const Vector2 p1 = toView(points[i]);
					const Vector2 p2 = toView(points[i + 1]);
					shape.points.push_back(p0 + (p1 - p0) * (2.0f / 3.0f));
					shape.points.push_back(p2 + (p1 - p2) * (2.0f / 3.0f));
					shape.points.push_back(p2);
					shape.curves.back()++;
				}
			}
			else if (subPath.type == svg::SubPathType::Cubic)
			{
				for (size_t i = 1; i + 2 < points.size(); i += 3)
				{
					shape.points.push_back(toView(points[i]));
					shape.points.push_back(toView(points[i + 1]));
					shape.points.push_back(toView(points[i + 2]));
					shape.curves.back()++;
				}
			}

			if (subPath.closed)
				addLine(shape, toView(subPath.origin));

			previous = &subPath;
		}

		// Width is stroke width scaled by transform.
		const svg::Style* style = svgShape->getStyle();
		shape.width = style ? style->getStrokeWidth() * std::sqrt(std::abs(transform.determinant())) / viewSize.x : 0.0f;
		visit(svgShape, shape);
	});
	document->visit(&visitor);
	return true;
}

void ShapeLayer::rasterize(const AlignedVector< Shape >& shapes, float falloff, const VirtualHeightfield* heightfield, int32_t blockX, int32_t blockZ, AlignedVector< float >& outHeights, AlignedVector< float >& outCoverage, const AlignedVector< float >* profiles)
{
	const Vector4& worldExtent = heightfield->getWorldExtent();
	const Block block = { heightfield, blockX, blockZ };
	const Block* tile = &block;
	const int32_t size = BlockSize;
	outHeights.resize(0);
	outHeights.resize((size_t)size * size, 0.0f);
	outCoverage.resize(0);
	outCoverage.resize((size_t)size * size, 0.0f);

	const Vector2 worldSize(worldExtent.x(), worldExtent.z());
	AlignedVector< Vector2 > points;
	AlignedVector< int32_t > counts;
	AlignedVector< float > starts;
	AlignedVector< float > distances;
	AlignedVector< float > heights;
	AlignedVector< float > weightSums;
	AlignedVector< float > heightSums;
	AlignedVector< float > weights;
	AlignedVector< float > heightWeights;
	AlignedVector< float > crossings;
	size_t outline = 0;

	for (const Shape& shape : shapes)
	{
		flatten(shape, worldSize, points, counts);
		const size_t first = outline;
		outline += counts.size();
		if (points.empty())
			continue;

		const float halfWidth = shape.path ? shape.width * worldSize.x * 0.5f : 0.0f;
		const float shapeFalloff = (shape.falloff >= 0.0f) ? shape.falloff : falloff;
		const float radius = halfWidth + shapeFalloff;
		const float radiusSpan = c_spacing + c_blend * radius;
		const float blendRadius = std::sqrt(radius * radius + radiusSpan * radiusSpan);

		// Only samples of tile within reach of shape are evaluated.
		int32_t x0, z0, x1, z1;
		reachRange(tile, points.c_ptr(), points.size(), radius, x0, z0, x1, z1);
		if (x0 > x1 || z0 > z1)
			continue;

		const int32_t width = x1 - x0 + 1;
		const int32_t rows = z1 - z0 + 1;
		distances.resize((size_t)width * rows);
		heights.resize((size_t)width * rows);
		weightSums.resize(0);
		weightSums.resize((size_t)width * rows, 0.0f);
		heightSums.resize(0);
		heightSums.resize((size_t)width * rows, 0.0f);
		weights.resize(0);
		weights.resize((size_t)width * rows, 0.0f);
		heightWeights.resize((size_t)width * rows);

		// Length of polylines of path, and distance along path at start of each outline; outlines of areas are closed, paths are not.
		starts.resize(0);
		float length = 0.0f;
		const Vector2* line = points.c_ptr();
		for (const int32_t count : counts)
		{
			starts.push_back(length);
			for (int32_t i = 0; i + 1 < count; ++i)
				length += (line[i + 1] - line[i]).length();
			line += count;
		}

		// Outlines of path are blended by weight, thus heights are continuous where outlines meet; outlines of area are filled together.
		const int32_t parts = shape.path ? (int32_t)counts.size() : 1;
		line = points.c_ptr();
		for (int32_t part = 0; part < parts; ++part)
		{
			const int32_t outlines = shape.path ? 1 : (int32_t)counts.size();
			const size_t partSize = shape.path ? counts[part] : points.size();
			const Vector2* partPoints = line;
			line += partSize;

			int32_t px0, pz0, px1, pz1;
			reachRange(tile, partPoints, partSize, radius, px0, pz0, px1, pz1);
			if (px0 > px1 || pz0 > pz1)
				continue;

			// Height varies along path by profile, or from start to end height.
			const AlignedVector< float >* profile = (profiles && shape.path && shape.relative && !profiles[first + part].empty()) ? &profiles[first + part] : nullptr;
			const bool varying = profile || (shape.path && shape.startHeight != shape.endHeight && length > 0.0f);

			for (int32_t z = pz0; z <= pz1; ++z)
			{
				for (int32_t x = px0; x <= px1; ++x)
				{
					const size_t j = (x - x0) + (size_t)(z - z0) * width;
					distances[j] = std::numeric_limits< float >::max();
					heights[j] = varying ? 0.0f : shape.startHeight;
					heightWeights[j] = 0.0f;
				}
			}

			// Distance to closest segment.
			const Vector2* outlinePoints = partPoints;
			for (int32_t o = part; o < part + outlines; ++o)
			{
				const int32_t count = counts[o];
				const int32_t segments = shape.path ? count - 1 : count;
				for (int32_t i = 0; i < segments; ++i)
				{
					const Vector2& a = outlinePoints[i];
					const Vector2& b = outlinePoints[(i + 1) % count];

					float sx0, sz0, sx1, sz1;
					tile->worldToGrid(std::min(a.x, b.x) - radius, std::min(a.y, b.y) - radius, sx0, sz0);
					tile->worldToGrid(std::max(a.x, b.x) + radius, std::max(a.y, b.y) + radius, sx1, sz1);
					const int32_t ix0 = std::max((int32_t)std::ceil(std::max(sx0, -1.0f)), px0);
					const int32_t iz0 = std::max((int32_t)std::ceil(std::max(sz0, -1.0f)), pz0);
					const int32_t ix1 = std::min((int32_t)std::floor(std::min(sx1, (float)size)), px1);
					const int32_t iz1 = std::min((int32_t)std::floor(std::min(sz1, (float)size)), pz1);

					for (int32_t z = iz0; z <= iz1; ++z)
					{
						for (int32_t x = ix0; x <= ix1; ++x)
						{
							float worldX, worldZ;
							tile->gridToWorld(x, z, worldX, worldZ);

							float t;
							const float distance = segmentDistance(a, b, Vector2(worldX, worldZ), t);
							const size_t j = (x - x0) + (size_t)(z - z0) * width;
							distances[j] = std::min(distances[j], distance);
						}
					}
				}
				outlinePoints += count;
			}

			// Samples between pairs of crossings of outlines along row are inside of area, even-odd.
			if (!shape.path)
			{
				for (int32_t z = pz0; z <= pz1; ++z)
				{
					float worldX, worldZ;
					tile->gridToWorld(px0, z, worldX, worldZ);
					rowCrossings(points, counts, worldZ, crossings);

					for (size_t i = 0; i + 1 < crossings.size(); i += 2)
					{
						float cx0, cx1, cz;
						tile->worldToGrid(crossings[i], worldZ, cx0, cz);
						tile->worldToGrid(crossings[i + 1], worldZ, cx1, cz);
						const int32_t ix0 = std::max((int32_t)std::ceil(std::max(cx0, -1.0f)), px0);
						const int32_t ix1 = std::min((int32_t)std::floor(std::min(cx1, (float)size)), px1);
						for (int32_t x = ix0; x <= ix1; ++x)
							distances[(x - x0) + (size_t)(z - z0) * width] = 0.0f;
					}
				}
			}

			// Heights along path are averaged by kernel (1 - q)^2, q = (r^2 - d^2) / span^2, span growing with distance d; thus continuous where closest point jumps.
			if (varying)
			{
				float along = 0.0f;
				for (size_t i = 0; i + 1 < partSize; ++i)
				{
					const Vector2& a = partPoints[i];
					const Vector2& b = partPoints[i + 1];
					const float segmentLength = (b - a).length();
					if (segmentLength <= 0.0f)
						continue;

					const Vector2 direction = (b - a) / segmentLength;

					float sx0, sz0, sx1, sz1;
					tile->worldToGrid(std::min(a.x, b.x) - blendRadius, std::min(a.y, b.y) - blendRadius, sx0, sz0);
					tile->worldToGrid(std::max(a.x, b.x) + blendRadius, std::max(a.y, b.y) + blendRadius, sx1, sz1);
					const int32_t ix0 = std::max((int32_t)std::ceil(std::max(sx0, -1.0f)), px0);
					const int32_t iz0 = std::max((int32_t)std::ceil(std::max(sz0, -1.0f)), pz0);
					const int32_t ix1 = std::min((int32_t)std::floor(std::min(sx1, (float)size)), px1);
					const int32_t iz1 = std::min((int32_t)std::floor(std::min(sz1, (float)size)), pz1);

					for (int32_t z = iz0; z <= iz1; ++z)
					{
						for (int32_t x = ix0; x <= ix1; ++x)
						{
							const size_t j = (x - x0) + (size_t)(z - z0) * width;
							const float distance = distances[j];
							if (distance >= radius)
								continue;

							float worldX, worldZ;
							tile->gridToWorld(x, z, worldX, worldZ);

							// Kernel is non-zero within offset u on either side of foot of sample on line of segment.
							const Vector2 ap = Vector2(worldX, worldZ) - a;
							const float foot = dot(ap, direction);
							const float span = c_spacing + c_blend * distance;
							const float uu = span * span + distance * distance - (dot(ap, ap) - foot * foot);
							if (uu <= 0.0f)
								continue;

							const float u = std::sqrt(uu);
							const float u0 = std::max(-foot, -u);
							const float u1 = std::min(segmentLength - foot, u);
							if (u0 >= u1)
								continue;

							float weight, moment;
							kernelIntegral(uu / (span * span), u0 / span, u1 / span, weight, moment);
							if (weight <= 0.0f)
								continue;

							const float s = along + foot + clamp(moment / weight, u0 / span, u1 / span) * span;
							const float height = profile ? shape.startHeight + sampleProfile(*profile, s) : lerp(shape.startHeight, shape.endHeight, (starts[part] + s) / length);
							heightWeights[j] += weight;
							heights[j] += height * weight;
						}
					}

					along += segmentLength;
				}

				for (int32_t z = pz0; z <= pz1; ++z)
				{
					for (int32_t x = px0; x <= px1; ++x)
					{
						const size_t j = (x - x0) + (size_t)(z - z0) * width;
						heights[j] = (heightWeights[j] > 0.0f) ? heights[j] / heightWeights[j] : shape.startHeight;
					}
				}
			}

			// Heights of outlines are averaged by weight; weights of outlines are combined as coverage of shapes, thus smoothly.
			for (int32_t z = pz0; z <= pz1; ++z)
			{
				for (int32_t x = px0; x <= px1; ++x)
				{
					const size_t j = (x - x0) + (size_t)(z - z0) * width;
					const float weight = falloffWeight(distances[j] - halfWidth, shapeFalloff);
					weightSums[j] += weight;
					heightSums[j] += heights[j] * weight;
					weights[j] = weight + weights[j] * (1.0f - weight);
				}
			}
		}

		// Shape is blended over shapes before it, heights premultiplied by coverage.
		for (int32_t z = z0; z <= z1; ++z)
		{
			for (int32_t x = x0; x <= x1; ++x)
			{
				const size_t j = (x - x0) + (size_t)(z - z0) * width;
				const float weight = weights[j];
				if (weight <= 0.0f)
					continue;

				const size_t i = x + (size_t)z * size;
				outHeights[i] = (heightSums[j] / weightSums[j]) * weight + outHeights[i] * (1.0f - weight);
				outCoverage[i] = weight + outCoverage[i] * (1.0f - weight);
			}
		}
	}
}

void ShapeLayer::signedDistance(const AlignedVector< Shape >& shapes, const VirtualHeightfield* heightfield, int32_t blockX, int32_t blockZ, int32_t width, int32_t height, AlignedVector< float >& outDistances)
{
	const Vector4& worldExtent = heightfield->getWorldExtent();
	const Block block = { heightfield, blockX, blockZ };
	const Block* tile = &block;
	const int32_t size = BlockSize;
	outDistances.resize(0);
	outDistances.resize((size_t)size * size, -std::numeric_limits< float >::max());

	Vector2 corners[4];
	Aabb2 tileBounds;
	for (int32_t i = 0; i < 4; ++i)
	{
		tile->gridToWorld((i & 1) * (width - 1), (i >> 1) * (height - 1), corners[i].x, corners[i].y);
		tileBounds.contain(corners[i]);
	}

	const Vector2 worldSize(worldExtent.x(), worldExtent.z());
	const Aabb2 worldBounds(-worldSize * 0.5f + Vector2(c_border, c_border), worldSize * 0.5f - Vector2(c_border, c_border));
	const float maxDistance = worldSize.length();
	AlignedVector< Vector2 > points;
	AlignedVector< int32_t > counts;
	AlignedVector< Vector2 > segments;
	AlignedVector< Vector2 > nearby;
	AlignedVector< float > crossings;

	for (const auto& shape : shapes)
	{
		flatten(shape, worldSize, points, counts);
		if (points.empty())
			continue;

		// Segments as pairs of points, outlines of areas are closed, paths are not; outlines outside of heightfield, or on its border, are not edges.
		segments.resize(0);
		const Vector2* line = points.c_ptr();
		for (const int32_t count : counts)
		{
			const int32_t segmentCount = shape.path ? count - 1 : count;
			for (int32_t i = 0; i < segmentCount; ++i)
			{
				Vector2 a = line[i];
				Vector2 b = line[(i + 1) % count];
				if (clipSegment(worldBounds, a, b))
				{
					segments.push_back(a);
					segments.push_back(b);
				}
			}
			line += count;
		}

		// Distance to segment is largest at a corner of tile, thus segments farther from tile than reach are never closest.
		float reach = std::numeric_limits< float >::max();
		for (size_t i = 0; i < segments.size(); i += 2)
		{
			float farthest = 0.0f, t;
			for (const auto& corner : corners)
				farthest = std::max(farthest, segmentDistance(segments[i], segments[i + 1], corner, t));
			reach = std::min(reach, farthest);
		}

		nearby.resize(0);
		for (size_t i = 0; i < segments.size(); i += 2)
		{
			const Vector2& a = segments[i];
			const Vector2& b = segments[i + 1];
			const float gx = std::max(std::max(std::min(a.x, b.x) - tileBounds.mx.x, tileBounds.mn.x - std::max(a.x, b.x)), 0.0f);
			const float gz = std::max(std::max(std::min(a.y, b.y) - tileBounds.mx.y, tileBounds.mn.y - std::max(a.y, b.y)), 0.0f);
			if (gx * gx + gz * gz <= reach * reach)
			{
				nearby.push_back(a);
				nearby.push_back(b);
			}
		}

		const float halfWidth = shape.path ? shape.width * worldSize.x * 0.5f : 0.0f;
		for (int32_t z = 0; z < height; ++z)
		{
			float worldX, worldZ;
			tile->gridToWorld(0, z, worldX, worldZ);
			if (!shape.path)
				rowCrossings(points, counts, worldZ, crossings);
			else
				crossings.resize(0);

			// Samples between pairs of crossings of outlines along row are inside of area, even-odd.
			size_t crossing = 0;
			bool inside = false;
			for (int32_t x = 0; x < width; ++x)
			{
				tile->gridToWorld(x, z, worldX, worldZ);
				const Vector2 p(worldX, worldZ);
				while (crossing < crossings.size() && crossings[crossing] <= worldX)
				{
					inside = !inside;
					++crossing;
				}

				float distance2 = std::numeric_limits< float >::max();
				for (size_t i = 0; i < nearby.size(); i += 2)
				{
					const Vector2 ab = nearby[i + 1] - nearby[i];
					const float ln2 = dot(ab, ab);
					const float t = (ln2 > 0.0f) ? clamp(dot(p - nearby[i], ab) / ln2, 0.0f, 1.0f) : 0.0f;
					distance2 = std::min(distance2, (nearby[i] + ab * t - p).length2());
				}

				const float distance = std::min(std::sqrt(distance2), maxDistance);
				float& outDistance = outDistances[x + (size_t)z * size];
				outDistance = std::max(outDistance, shape.path ? halfWidth - distance : (inside ? distance : -distance));
			}
		}
	}
}

void ShapeLayer::readProfiles(const VirtualHeightfield* input, AlignedVector< AlignedVector< float > >& outProfiles) const
{
	const Vector2 worldSize(input->getWorldExtent().x(), input->getWorldExtent().z());
	AlignedVector< AlignedVector< float > >& profiles = outProfiles;
	AlignedVector< Vector2 > points;
	AlignedVector< int32_t > counts;
	AlignedVector< double > sums;

	profiles.resize(0);
	for (const Shape& shape : m_shapes)
	{
		const size_t first = profiles.size();
		profiles.resize(first + shape.curves.size());
		if (!shape.path || !shape.relative)
			continue;

		flatten(shape, worldSize, points, counts);

		// Heights below at even spacing of distance along each outline.
		const Vector2* line = points.c_ptr();
		for (size_t o = 0; o < counts.size(); ++o)
		{
			// Outlines out of reach of region don't affect it.
			const float reach = shape.width * worldSize.x * 0.5f + ((shape.falloff >= 0.0f) ? shape.falloff : m_falloff);
			Aabb2 bounds;
			for (int32_t i = 0; i < counts[o]; ++i)
				bounds.contain(line[i]);

			float x0, z0, x1, z1;
			input->worldToGrid(bounds.mn.x - reach, bounds.mn.y - reach, x0, z0);
			input->worldToGrid(bounds.mx.x + reach, bounds.mx.y + reach, x1, z1);
			const VirtualHeightfield::Region& region = input->getRegion();
			if (x0 > region.x1 || z0 > region.z1 || x1 < region.x0 || z1 < region.z0)
			{
				line += counts[o];
				continue;
			}

			AlignedVector< float >& profile = profiles[first + o];
			float along = 0.0f;
			for (int32_t i = 0; i + 1 < counts[o]; ++i)
			{
				const Vector2& a = line[i];
				const Vector2& b = line[i + 1];
				const float segmentLength = (b - a).length();
				while (profile.size() * c_spacing < along + segmentLength)
				{
					const Vector2 p = a + (b - a) * ((profile.size() * c_spacing - along) / segmentLength);
					profile.push_back(input->getWorldHeight(p.x, p.y));
				}
				along += segmentLength;
			}
			line += counts[o];

			// Heights are averaged along outline twice, thus path is flattened smoothly.
			const int32_t n = (int32_t)profile.size();
			const int32_t radius = (int32_t)(m_smoothing * 0.5f / c_spacing);
			for (int32_t pass = 0; pass < 2 && radius > 0 && n > 1; ++pass)
			{
				sums.resize(n + 1);
				sums[0] = 0.0;
				for (int32_t i = 0; i < n; ++i)
					sums[i + 1] = sums[i] + profile[i];

				for (int32_t i = 0; i < n; ++i)
				{
					const int32_t i0 = std::max(i - radius, 0);
					const int32_t i1 = std::min(i + radius, n - 1);
					profile[i] = (float)((sums[i1 + 1] - sums[i0]) / (i1 - i0 + 1));
				}
			}
		}
	}

}

}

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
#include "Heightfield/Editor/TileStorage.h"
#include "Heightfield/Heightfield.h"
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

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.ShapeLayer", 1, ShapeLayer, HeightfieldAssetLayer)

void ShapeLayer::Shape::serialize(ISerializer& s)
{
	s >> Member< bool >(L"path", path);
	s >> MemberAlignedVector< Vector2 >(L"points", points);
	s >> MemberAlignedVector< int32_t >(L"curves", curves);
	s >> Member< float >(L"startHeight", startHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"endHeight", endHeight, AttributeUnit(UnitType::Metres));
	s >> Member< float >(L"width", width, AttributeRange(0.0f));
}

bool ShapeLayer::apply(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, Heightfield* inoutTile) const
{
	AlignedVector< float > heights;
	AlignedVector< float > coverage;
	rasterize(m_shapes, m_falloff, worldExtent, inoutTile, heights, coverage);

	// Shapes are blended over heights of layer below by coverage.
	const int32_t size = inoutTile->getSize();
	for (int32_t z = 0; z < size; ++z)
	{
		for (int32_t x = 0; x < size; ++x)
		{
			const size_t i = x + (size_t)z * size;
			if (coverage[i] <= 0.0f)
				continue;

			const float below = inoutTile->unitToWorld(inoutTile->getGridHeightNearestUnsafe(x, z));
			inoutTile->setGridHeight(x, z, inoutTile->worldToUnit(below * (1.0f - coverage[i]) + heights[i]));
		}
	}

	return true;
}

Ref< Heightfield > ShapeLayer::read(const TileStorage* storage, int32_t layer, const Vector4& worldExtent, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >* outMask) const
{
	// Shapes are set onto an empty tile; mask is coverage of shapes.
	Ref< Heightfield > tile = storage->createTile(worldExtent, tileX, tileZ);
	if (!tile)
		return nullptr;

	AlignedVector< float > heights;
	AlignedVector< float > coverage;
	rasterize(m_shapes, m_falloff, worldExtent, tile, heights, coverage);

	const int32_t size = tile->getSize();
	for (int32_t z = 0; z < size; ++z)
	{
		for (int32_t x = 0; x < size; ++x)
		{
			const size_t i = x + (size_t)z * size;
			if (coverage[i] > 0.0f)
				tile->setGridHeight(x, z, tile->worldToUnit(heights[i] / coverage[i]));
		}
	}
	tile->updateCellBounds();

	if (outMask)
	{
		outMask->resize(coverage.size());
		for (size_t i = 0; i < coverage.size(); ++i)
			(*outMask)[i] = (uint16_t)(coverage[i] * 65535.0f + 0.5f);
	}

	return tile;
}

void ShapeLayer::serialize(ISerializer& s)
{
	HeightfieldAssetLayer::serialize(s);

	// Path through keys is replaced by shapes, thus keys are discarded.
	if (s.getVersion< ShapeLayer >() < 1)
	{
		AlignedVector< Vector4 > keys;
		float width = 0.0f;
		s >> MemberAlignedVector< Vector4 >(L"keys", keys);
		s >> Member< float >(L"width", width);
	}
	else
		s >> Member< Path >(L"fileName", m_fileName);

	s >> Member< float >(L"falloff", m_falloff, AttributeRange(0.0f) | AttributeUnit(UnitType::Metres));

	if (s.getVersion< ShapeLayer >() >= 1)
		s >> MemberAlignedVector< Shape, MemberComposite< Shape > >(L"shapes", m_shapes, AttributePrivate());
}

bool ShapeLayer::importShapes(const Path& assetPath)
{
	return readShapes(assetPath, m_fileName, L"paint", m_shapes);
}

bool ShapeLayer::readShapes(const Path& assetPath, const Path& fileName, const std::wstring& kind, AlignedVector< Shape >& outShapes)
{
	if (fileName.empty())
	{
		outShapes.clear();
		return true;
	}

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

	AlignedVector< Shape > shapes;
	ShapeVisitor visitor([&](svg::Shape* svgShape) {
		const svg::PathShape* pathShape = dynamic_type_cast< const svg::PathShape* >(svgShape);
		if (!pathShape || svgShape->getAttribute(L"traktor:kind", Any::fromString(L"paint")).getWideString() != kind)
			return;

		// Shape with kind but without heights is an area.
		const bool path = svgShape->hasAttribute(L"traktor:startHeight") || svgShape->hasAttribute(L"traktor:endHeight");
		const bool area = svgShape->hasAttribute(L"traktor:height") || (!path && svgShape->hasAttribute(L"traktor:kind"));
		if (!area && !path)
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

		if (area)
		{
			shape.startHeight = shape.endHeight = svgShape->getAttribute(L"traktor:height").getFloat();
			shapes.push_back(shape);
		}

		// Missing start or end height of path is same as the other; width is stroke width scaled by transform.
		if (path)
		{
			const svg::Style* style = svgShape->getStyle();
			shape.path = true;
			shape.startHeight = svgShape->getAttribute(L"traktor:startHeight", svgShape->getAttribute(L"traktor:endHeight")).getFloat();
			shape.endHeight = svgShape->getAttribute(L"traktor:endHeight", svgShape->getAttribute(L"traktor:startHeight")).getFloat();
			shape.width = style ? style->getStrokeWidth() * std::sqrt(std::abs(transform.determinant())) / viewSize.x : 0.0f;
			shapes.push_back(shape);
		}
	});
	document->visit(&visitor);

	log::info << L"Imported " << (int32_t)shapes.size() << L" shape(s) of kind \"" << kind << L"\" from \"" << filePath.getPathName() << L"\"." << Endl;
	outShapes = shapes;
	return true;
}

void ShapeLayer::rasterize(const AlignedVector< Shape >& shapes, float falloff, const Vector4& worldExtent, const Heightfield* tile, AlignedVector< float >& outHeights, AlignedVector< float >& outCoverage)
{
	const int32_t size = tile->getSize();
	outHeights.resize(0);
	outHeights.resize((size_t)size * size, 0.0f);
	outCoverage.resize(0);
	outCoverage.resize((size_t)size * size, 0.0f);

	const Vector2 worldSize(worldExtent.x(), worldExtent.z());
	AlignedVector< Vector2 > points;
	AlignedVector< int32_t > counts;
	AlignedVector< float > distances;
	AlignedVector< float > heights;
	AlignedVector< float > crossings;

	for (const auto& shape : shapes)
	{
		flatten(shape, worldSize, points, counts);
		if (points.empty())
			continue;

		const float halfWidth = shape.path ? shape.width * worldSize.x * 0.5f : 0.0f;
		const float radius = halfWidth + falloff;

		// Only samples of tile within reach of shape are evaluated.
		Aabb2 bounds;
		for (const auto& point : points)
			bounds.contain(point);

		float gx0, gz0, gx1, gz1;
		tile->worldToGrid(bounds.mn.x - radius, bounds.mn.y - radius, gx0, gz0);
		tile->worldToGrid(bounds.mx.x + radius, bounds.mx.y + radius, gx1, gz1);
		const int32_t x0 = std::max((int32_t)std::ceil(std::max(gx0, -1.0f)), 0);
		const int32_t z0 = std::max((int32_t)std::ceil(std::max(gz0, -1.0f)), 0);
		const int32_t x1 = std::min((int32_t)std::floor(std::min(gx1, (float)size)), size - 1);
		const int32_t z1 = std::min((int32_t)std::floor(std::min(gz1, (float)size)), size - 1);
		if (x0 > x1 || z0 > z1)
			continue;

		const int32_t width = x1 - x0 + 1;
		const int32_t rows = z1 - z0 + 1;
		distances.resize(0);
		distances.resize((size_t)width * rows, std::numeric_limits< float >::max());
		heights.resize(0);
		heights.resize((size_t)width * rows, shape.startHeight);

		// Length of polylines of path; outlines of areas are closed, paths are not.
		float length = 0.0f;
		const Vector2* line = points.c_ptr();
		for (const int32_t count : counts)
		{
			for (int32_t i = 0; i + 1 < count; ++i)
				length += (line[i + 1] - line[i]).length();
			line += count;
		}

		// Distance to closest segment, and height of path at closest point by distance along path.
		float along = 0.0f;
		line = points.c_ptr();
		for (const int32_t count : counts)
		{
			const int32_t segments = shape.path ? count - 1 : count;
			for (int32_t i = 0; i < segments; ++i)
			{
				const Vector2& a = line[i];
				const Vector2& b = line[(i + 1) % count];
				const float segmentLength = (b - a).length();

				float sx0, sz0, sx1, sz1;
				tile->worldToGrid(std::min(a.x, b.x) - radius, std::min(a.y, b.y) - radius, sx0, sz0);
				tile->worldToGrid(std::max(a.x, b.x) + radius, std::max(a.y, b.y) + radius, sx1, sz1);
				const int32_t ix0 = std::max((int32_t)std::ceil(std::max(sx0, -1.0f)), x0);
				const int32_t iz0 = std::max((int32_t)std::ceil(std::max(sz0, -1.0f)), z0);
				const int32_t ix1 = std::min((int32_t)std::floor(std::min(sx1, (float)size)), x1);
				const int32_t iz1 = std::min((int32_t)std::floor(std::min(sz1, (float)size)), z1);

				for (int32_t z = iz0; z <= iz1; ++z)
				{
					for (int32_t x = ix0; x <= ix1; ++x)
					{
						float worldX, worldZ;
						tile->gridToWorld(x, z, worldX, worldZ);

						float t;
						const float distance = segmentDistance(a, b, Vector2(worldX, worldZ), t);
						const size_t j = (x - x0) + (size_t)(z - z0) * width;
						if (distance < distances[j])
						{
							distances[j] = distance;
							if (shape.path && length > 0.0f)
								heights[j] = lerp(shape.startHeight, shape.endHeight, (along + t * segmentLength) / length);
						}
					}
				}

				along += segmentLength;
			}
			line += count;
		}

		// Samples between pairs of crossings of outlines along row are inside of area, even-odd.
		if (!shape.path)
		{
			for (int32_t z = z0; z <= z1; ++z)
			{
				float worldX, worldZ;
				tile->gridToWorld(x0, z, worldX, worldZ);
				rowCrossings(points, counts, worldZ, crossings);

				for (size_t i = 0; i + 1 < crossings.size(); i += 2)
				{
					float cx0, cx1, cz;
					tile->worldToGrid(crossings[i], worldZ, cx0, cz);
					tile->worldToGrid(crossings[i + 1], worldZ, cx1, cz);
					const int32_t ix0 = std::max((int32_t)std::ceil(std::max(cx0, -1.0f)), x0);
					const int32_t ix1 = std::min((int32_t)std::floor(std::min(cx1, (float)size)), x1);
					for (int32_t x = ix0; x <= ix1; ++x)
						distances[(x - x0) + (size_t)(z - z0) * width] = 0.0f;
				}
			}
		}

		// Shape is blended over shapes before it, heights premultiplied by coverage.
		for (int32_t z = z0; z <= z1; ++z)
		{
			for (int32_t x = x0; x <= x1; ++x)
			{
				const size_t j = (x - x0) + (size_t)(z - z0) * width;
				const float weight = falloffWeight(distances[j] - halfWidth, falloff);
				if (weight <= 0.0f)
					continue;

				const size_t i = x + (size_t)z * size;
				outHeights[i] = heights[j] * weight + outHeights[i] * (1.0f - weight);
				outCoverage[i] = weight + outCoverage[i] * (1.0f - weight);
			}
		}
	}
}

void ShapeLayer::signedDistance(const AlignedVector< Shape >& shapes, const Vector4& worldExtent, const Heightfield* tile, AlignedVector< float >& outDistances)
{
	const int32_t size = tile->getSize();
	outDistances.resize(0);
	outDistances.resize((size_t)size * size, -std::numeric_limits< float >::max());

	Vector2 corners[4];
	Aabb2 tileBounds;
	for (int32_t i = 0; i < 4; ++i)
	{
		tile->gridToWorld((i & 1) * (size - 1), (i >> 1) * (size - 1), corners[i].x, corners[i].y);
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
		for (int32_t z = 0; z < size; ++z)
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
			for (int32_t x = 0; x < size; ++x)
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

}

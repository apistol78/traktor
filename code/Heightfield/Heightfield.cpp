/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Heightfield.h"

#include "Core/Math/MathUtils.h"
#include "Core/Math/Winding3.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace traktor::hf
{
namespace
{

constexpr int32_t c_cellSize = 64;
constexpr int32_t c_skip = 1;

const uint8_t c_defaultSplat[] = { 255, 0, 0, 0 };
const uint8_t c_defaultColor[] = { 128, 128, 128, 0 };
const uint8_t c_defaultIndices[] = { 0, 1, 2, 3 };

//! Allocate layer of four 8-bit channels per sample, cleared to value, unless it already exist.
uint8_t* createLayer(AutoArrayPtr< uint8_t >& layer, int32_t size, const uint8_t* value)
{
	if (layer.c_ptr() == nullptr)
	{
		const size_t count = (size_t)size * size;
		layer.reset(new uint8_t[count * 4]);
		for (size_t i = 0; i < count; ++i)
			std::memcpy(layer.ptr() + i * 4, value, 4);
	}
	return layer.ptr();
}

void encodeSample(const Color4f& value, uint8_t* outSample)
{
	float rgba[4];
	value.saturated().storeUnaligned(rgba);
	for (int32_t i = 0; i < 4; ++i)
		outSample[i] = (uint8_t)(rgba[i] * 255.0f + 0.5f);
}

Color4f decodeSample(const uint8_t* sample)
{
	return Color4f(sample[0] / 255.0f, sample[1] / 255.0f, sample[2] / 255.0f, sample[3] / 255.0f);
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.Heightfield", Heightfield, Object)

Heightfield::Heightfield(
	int32_t size,
	const Vector4& worldExtent,
	const Vector4& worldCenter)
	: m_size(size)
	, m_worldExtent(worldExtent)
	, m_worldCenter(worldCenter * Vector4(1.0f, 0.0f, 1.0f, 0.0f))
{
	m_cellBoundsPitch = (m_size + c_cellSize - 1) / c_cellSize;

	m_heights.reset(new height_t[m_size * m_size]);
	m_cuts.reset(new uint8_t[(m_size * m_size + 7) / 8]());
	m_cellBounds.reset(new Aabb3[m_cellBoundsPitch * m_cellBoundsPitch]);

	// Attribute layers are allocated on demand; a terrain rarely use more than a few.
	m_worldExtent.storeUnaligned(m_worldExtentFloats);
	m_worldCenter.storeUnaligned(m_worldCenterFloats);
}

void Heightfield::setWorldExtent(const Vector4& worldExtent)
{
	m_worldExtent = worldExtent;
	m_worldExtent.storeUnaligned(m_worldExtentFloats);
	updateCellBounds();
}

void Heightfield::setWorldCenter(const Vector4& worldCenter)
{
	m_worldCenter = worldCenter * Vector4(1.0f, 0.0f, 1.0f, 0.0f);
	m_worldCenter.storeUnaligned(m_worldCenterFloats);
	updateCellBounds();
}

void Heightfield::setGridHeight(int32_t gridX, int32_t gridZ, float unitY)
{
	if (gridX < 0 || gridX >= (int32_t)m_size)
		return;
	if (gridZ < 0 || gridZ >= (int32_t)m_size)
		return;
	m_heights[gridX + gridZ * m_size] = height_t(clamp(unitY, 0.0f, 1.0f) * 65535.0f + 0.5f);
}

void Heightfield::setGridCut(int32_t gridX, int32_t gridZ, bool cut)
{
	if (gridX < 0 || gridX >= (int32_t)m_size)
		return;
	if (gridZ < 0 || gridZ >= (int32_t)m_size)
		return;

	const int32_t offset = gridX + gridZ * m_size;
	if (cut)
		m_cuts[offset / 8] |= (1 << (offset & 7));
	else
		m_cuts[offset / 8] &= ~(1 << (offset & 7));
}

void Heightfield::setGridAttribute(int32_t gridX, int32_t gridZ, uint8_t attribute, uint8_t density)
{
	if (gridX < 0 || gridX >= (int32_t)m_size)
		return;
	if (gridZ < 0 || gridZ >= (int32_t)m_size)
		return;
	if (attribute >= MaxAttributes)
		return;

	uint8_t* attributes = m_attributes[attribute].ptr();
	if (attributes == nullptr)
	{
		// Don't allocate a layer just to store the default density.
		if (density == 0)
			return;
		attributes = createAttributes(attribute);
	}

	const int32_t offset = gridX + gridZ * m_size;
	attributes[offset] = density;
}

void Heightfield::setGridMaterials(int32_t gridX, int32_t gridZ, const float* weights)
{
	if (gridX < 0 || gridX >= m_size || gridZ < 0 || gridZ >= m_size)
		return;

	// Select four largest weights.
	bool keep[MaxMaterials] = { false };
	int32_t unused = 4;
	float total = 0.0f;
	float kept = 0.0f;
	for (int32_t i = 0; i < MaxMaterials; ++i)
		total += std::max(weights[i], 0.0f);
	for (; unused > 0; --unused)
	{
		int32_t largest = -1;
		for (int32_t i = 0; i < MaxMaterials; ++i)
			if (!keep[i] && weights[i] > 0.0f && (largest < 0 || weights[i] > weights[largest]))
				largest = i;
		if (largest < 0)
			break;
		keep[largest] = true;
		kept += weights[largest];
	}

	// Channels are kept materials and lowest unused materials in ascending order, thus first four materials need no indices.
	const float scale = (kept > 0.0f) ? total / kept : 0.0f;
	uint8_t indices[4];
	float splat[4];
	int32_t channel = 0;
	for (int32_t i = 0; i < MaxMaterials && channel < 4; ++i)
	{
		if (!keep[i] && unused <= 0)
			continue;
		if (!keep[i])
			--unused;
		indices[channel] = (uint8_t)i;
		splat[channel] = keep[i] ? weights[i] * scale : 0.0f;
		++channel;
	}

	const size_t offset = ((size_t)gridX + (size_t)gridZ * m_size) * 4;
	encodeSample(Color4f(splat[0], splat[1], splat[2], splat[3]), createSplats() + offset);
	if (m_indices.c_ptr() != nullptr || std::memcmp(indices, c_defaultIndices, 4) != 0)
		std::memcpy(createIndices() + offset, indices, 4);
}

void Heightfield::setGridColor(int32_t gridX, int32_t gridZ, const Color4f& color)
{
	if (gridX < 0 || gridX >= m_size || gridZ < 0 || gridZ >= m_size)
		return;
	encodeSample(color, createColors() + ((size_t)gridX + (size_t)gridZ * m_size) * 4);
}

float Heightfield::getGridHeightNearest(int32_t gridX, int32_t gridZ) const
{
	if (gridX < 0)
		gridX = 0;
	else if (gridX >= (int32_t)m_size)
		gridX = (int32_t)m_size - 1;

	if (gridZ < 0)
		gridZ = 0;
	else if (gridZ >= (int32_t)m_size)
		gridZ = (int32_t)m_size - 1;

	return m_heights[gridX + gridZ * m_size] / 65535.0f;
}

float Heightfield::getGridHeightBilinear(float gridX, float gridZ) const
{
	int32_t igridX = (int32_t)gridX;
	int32_t igridZ = (int32_t)gridZ;

	if (igridX < 0)
		igridX = 0;
	else if (igridX >= (int32_t)m_size - 1)
		igridX = (int32_t)m_size - 2;

	if (igridZ < 0)
		igridZ = 0;
	else if (igridZ >= (int32_t)m_size - 1)
		igridZ = (int32_t)m_size - 2;

	const int32_t offset = igridX + igridZ * m_size;

	int32_t hts[] = {
		m_heights[offset],
		m_heights[offset + 1],
		m_heights[offset + m_size],
		m_heights[offset + 1 + m_size]
	};

	const float fgridX = gridX - igridX;
	const float fgridZ = gridZ - igridZ;

#if 0
/*
0,1(2)  1,1(3)
   +----+
   |\   |
   | \  |
   |  \ |
   |   \|
   +----+
0,0(0)  1,0(1)
*/
	const float k = 1.0f - (fgridX + fgridZ);
	if (k >= 0.0f)
	{
		// Left
		hts[3] = hts[2] + (hts[1] - hts[0]);
	}
	else
	{
		// Right
		hts[0] = hts[1] + (hts[2] - hts[3]);
	}
#else
	/*
	0,1(2)  1,1(3)
	   +----+
	   |   /|
	   |  / |
	   | /  |
	   |/   |
	   +----+
	0,0(0)  1,0(1)
	*/
	const float k = fgridX - fgridZ;
	if (k < 0.0f)
	{
		// Left
		hts[1] = hts[0] + (hts[3] - hts[2]);
	}
	else
	{
		// Right
		hts[2] = hts[3] + (hts[0] - hts[1]);
	}
#endif

	const float hl = hts[0] + (hts[2] - hts[0]) * fgridZ;
	const float hr = hts[1] + (hts[3] - hts[1]) * fgridZ;

	return (hl + (hr - hl) * fgridX) / 65535.0f;
}

float Heightfield::getWorldHeight(float worldX, float worldZ) const
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	const float gridY = getGridHeightBilinear(gridX, gridZ);
	return -m_worldExtentFloats[1] * 0.5f + gridY * m_worldExtentFloats[1];
}

bool Heightfield::getGridCut(int32_t gridX, int32_t gridZ) const
{
	if (gridX < 0)
		gridX = 0;
	else if (gridX >= (int32_t)m_size)
		gridX = (int32_t)m_size - 1;

	if (gridZ < 0)
		gridZ = 0;
	else if (gridZ >= (int32_t)m_size)
		gridZ = (int32_t)m_size - 1;

	const int32_t offset = gridX + gridZ * m_size;
	return (m_cuts[offset / 8] & (1 << (offset & 7))) != 0;
}

bool Heightfield::getWorldCut(float worldX, float worldZ) const
{
	int32_t gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	return getGridCut(gridX, gridZ);
}

uint8_t Heightfield::getGridAttributeDensity(int32_t gridX, int32_t gridZ, uint8_t attribute) const
{
	if (attribute >= MaxAttributes)
		return 0;

	const uint8_t* attributes = m_attributes[attribute].c_ptr();
	if (attributes == nullptr)
		return 0;

	if (gridX < 0)
		gridX = 0;
	else if (gridX >= (int32_t)m_size)
		gridX = (int32_t)m_size - 1;

	if (gridZ < 0)
		gridZ = 0;
	else if (gridZ >= (int32_t)m_size)
		gridZ = (int32_t)m_size - 1;

	const int32_t offset = gridX + gridZ * m_size;
	return attributes[offset];
}

float Heightfield::getWorldAttributeDensity(float worldX, float worldZ, uint8_t attribute) const
{
	if (attribute >= MaxAttributes || m_attributes[attribute].c_ptr() == nullptr)
		return 0.0f;

	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);

	// Densities are defined at cell centers.
	gridX -= 0.5f;
	gridZ -= 0.5f;

	const int32_t ix = (int32_t)std::floor(gridX);
	const int32_t iz = (int32_t)std::floor(gridZ);
	const float fx = gridX - (float)ix;
	const float fz = gridZ - (float)iz;

	const float d00 = getGridAttributeDensity(ix, iz, attribute);
	const float d10 = getGridAttributeDensity(ix + 1, iz, attribute);
	const float d01 = getGridAttributeDensity(ix, iz + 1, attribute);
	const float d11 = getGridAttributeDensity(ix + 1, iz + 1, attribute);

	return (
		(d00 * (1.0f - fx) + d10 * fx) * (1.0f - fz) +
		(d01 * (1.0f - fx) + d11 * fx) * fz
	) / 255.0f;
}

void Heightfield::getGridMaterials(int32_t gridX, int32_t gridZ, float* outWeights) const
{
	gridX = clamp(gridX, 0, m_size - 1);
	gridZ = clamp(gridZ, 0, m_size - 1);

	const size_t offset = ((size_t)gridX + (size_t)gridZ * m_size) * 4;
	const uint8_t* splat = m_splats.c_ptr() ? m_splats.c_ptr() + offset : c_defaultSplat;
	const uint8_t* indices = m_indices.c_ptr() ? m_indices.c_ptr() + offset : c_defaultIndices;

	std::fill_n(outWeights, (int32_t)MaxMaterials, 0.0f);
	for (int32_t i = 0; i < 4; ++i)
		if (indices[i] < MaxMaterials)
			outWeights[indices[i]] += splat[i] / 255.0f;
}

Color4f Heightfield::getGridColor(int32_t gridX, int32_t gridZ) const
{
	if (m_colors.c_ptr() == nullptr)
		return decodeSample(c_defaultColor);
	gridX = clamp(gridX, 0, m_size - 1);
	gridZ = clamp(gridZ, 0, m_size - 1);
	return decodeSample(m_colors.c_ptr() + ((size_t)gridX + (size_t)gridZ * m_size) * 4);
}

uint8_t* Heightfield::createAttributes(uint8_t attribute)
{
	if (attribute >= MaxAttributes)
		return nullptr;

	if (m_attributes[attribute].c_ptr() == nullptr)
	{
		m_attributes[attribute].reset(new uint8_t[m_size * m_size]);
		std::memset(m_attributes[attribute].ptr(), 0, m_size * m_size);
	}

	return m_attributes[attribute].ptr();
}

const uint8_t* Heightfield::getAttributes(uint8_t attribute) const
{
	return (attribute < MaxAttributes) ? m_attributes[attribute].c_ptr() : nullptr;
}

bool Heightfield::haveAttribute(uint8_t attribute) const
{
	const uint8_t* attributes = getAttributes(attribute);
	if (attributes == nullptr)
		return false;

	// A layer which has been fully erased is no different from one never written.
	for (int32_t i = 0; i < m_size * m_size; ++i)
	{
		if (attributes[i] != 0)
			return true;
	}

	return false;
}

uint8_t* Heightfield::createSplats()
{
	return createLayer(m_splats, m_size, c_defaultSplat);
}

uint8_t* Heightfield::createIndices()
{
	return createLayer(m_indices, m_size, c_defaultIndices);
}

uint8_t* Heightfield::createColors()
{
	return createLayer(m_colors, m_size, c_defaultColor);
}

void Heightfield::gridToWorld(int32_t gridX, int32_t gridZ, float& outWorldX, float& outWorldZ) const
{
	gridToWorld(float(gridX), float(gridZ), outWorldX, outWorldZ);
}

void Heightfield::gridToWorld(float gridX, float gridZ, float& outWorldX, float& outWorldZ) const
{
	// Samples are located at texel centers, same as the terrain height map is sampled by the GPU.
	outWorldX = m_worldCenterFloats[0] + (gridX + 0.5f - m_size * 0.5f) * (m_worldExtentFloats[0] / m_size);
	outWorldZ = m_worldCenterFloats[2] + (gridZ + 0.5f - m_size * 0.5f) * (m_worldExtentFloats[2] / m_size);
}

Vector4 Heightfield::gridToWorld(float gridX, float gridZ) const
{
	float worldX, worldZ;
	gridToWorld(gridX, gridZ, worldX, worldZ);
	return Vector4(
		worldX,
		getWorldHeight(worldX, worldZ),
		worldZ,
		1.0f);
}

void Heightfield::worldToGrid(float worldX, float worldZ, int32_t& outGridX, int32_t& outGridZ) const
{
	float gridX, gridZ;
	worldToGrid(worldX, worldZ, gridX, gridZ);
	outGridX = (int32_t)gridX;
	outGridZ = (int32_t)gridZ;
}

void Heightfield::worldToGrid(float worldX, float worldZ, float& outGridX, float& outGridZ) const
{
	outGridX = m_size * (worldX - m_worldCenterFloats[0] + m_worldExtentFloats[0] * 0.5f) / m_worldExtentFloats[0] - 0.5f;
	outGridZ = m_size * (worldZ - m_worldCenterFloats[2] + m_worldExtentFloats[2] * 0.5f) / m_worldExtentFloats[2] - 0.5f;
}

float Heightfield::unitToWorld(float unitY) const
{
	const float wexy = m_worldExtentFloats[1];
	return -wexy * 0.5f + unitY * wexy;
}

float Heightfield::worldToUnit(float worldY) const
{
	const float wexy = m_worldExtentFloats[1];
	return (worldY + wexy * 0.5f) / wexy;
}

Vector4 Heightfield::normalAt(float gridX, float gridZ) const
{
	const float c_distance = 0.5f;
	const float directions[][2] = {
		{ -c_distance, -c_distance },
		{ 0.0f, -c_distance },
		{ c_distance, -c_distance },
		{ c_distance, 0.0f },
		{ c_distance, c_distance },
		{ 0.0f, 0.0f },
		{ -c_distance, c_distance },
		{ -c_distance, 0.0f }
	};

	const float h0 = getGridHeightBilinear(gridX, gridZ);

	float h[sizeof_array(directions)];
	for (uint32_t i = 0; i < sizeof_array(directions); ++i)
		h[i] = getGridHeightBilinear(gridX + directions[i][0], gridZ + directions[i][1]);

	const Vector4& worldExtent = getWorldExtent();
	const float sx = worldExtent.x() / getSize();
	const float sy = worldExtent.y();
	const float sz = worldExtent.z() / getSize();

	Vector4 N = Vector4::zero();

	for (uint32_t i = 0; i < sizeof_array(directions); ++i)
	{
		const uint32_t j = (i + 1) % sizeof_array(directions);

		const float dx1 = directions[i][0] * sx;
		const float dy1 = (h[i] - h0) * sy;
		const float dz1 = directions[i][1] * sz;

		const float dx2 = directions[j][0] * sx;
		const float dy2 = (h[j] - h0) * sy;
		const float dz2 = directions[j][1] * sz;

		const Vector4 n = cross(
			Vector4(dx2, dy2, dz2),
			Vector4(dx1, dy1, dz1));

		N += n;
	}

	return N.normalized();
}

bool Heightfield::queryRay(const Vector4& worldRayOrigin, const Vector4& worldRayDirection, Scalar& outDistance) const
{
	Scalar k;
	Scalar kIn, kOut;
	Winding3 w;

	const Aabb3 boundingBox(m_worldCenter - m_worldExtent * 0.5_simd, m_worldCenter + m_worldExtent * 0.5_simd);
	if (!boundingBox.intersectRay(worldRayOrigin, worldRayDirection, kIn, kOut))
		return false;

	struct Cell
	{
		float distance;
		int32_t x;
		int32_t z;
	};

	// Collect cells in front of ray which bounding box intersect.
	AlignedVector< Cell > cells;
	for (int32_t cz = 0; cz < m_size; cz += c_cellSize)
	{
		for (int32_t cx = 0; cx < m_size; cx += c_cellSize)
		{
			const Aabb3& bb = m_cellBounds[gridToCell(cx) + gridToCell(cz) * m_cellBoundsPitch];
			if (bb.intersectRay(worldRayOrigin, worldRayDirection, kIn, kOut) && kOut >= 0.0_simd)
				cells.push_back({ (float)kIn, cx, cz });
		}
	}
	std::sort(cells.begin(), cells.end(), [](const Cell& lh, const Cell& rh) {
		return lh.distance < rh.distance;
	});

	bool foundIntersection = false;

	outDistance = Scalar(std::numeric_limits< float >::max());
	w.resize(3);

	for (const Cell& cell : cells)
	{
		// Remaining cells are further away than intersection.
		if (cell.distance > (float)outDistance)
			break;

		// Construct and trace triangles.
		const int32_t x1 = std::min(cell.x + c_cellSize, m_size - 1);
		const int32_t z1 = std::min(cell.z + c_cellSize, m_size - 1);
		for (int32_t iz = cell.z; iz < z1; iz += c_skip)
		{
			for (int32_t ix = cell.x; ix < x1; ix += c_skip)
			{
				float x1w, z1w;
				float x2w, z2w;

				gridToWorld(float(ix), float(iz), x1w, z1w);
				gridToWorld(float(ix + c_skip), float(iz + c_skip), x2w, z2w);

				const float yw[] = {
					unitToWorld(getGridHeightNearest(ix, iz)),
					unitToWorld(getGridHeightNearest(ix + c_skip, iz)),
					unitToWorld(getGridHeightNearest(ix, iz + c_skip)),
					unitToWorld(getGridHeightNearest(ix + c_skip, iz + c_skip))
				};

				const Vector4 vw[] = {
					Vector4(x1w, yw[0], z1w, 1.0f),
					Vector4(x2w, yw[1], z1w, 1.0f),
					Vector4(x1w, yw[2], z2w, 1.0f),
					Vector4(x2w, yw[3], z2w, 1.0f)
				};

				w[0] = vw[0];
				w[1] = vw[1];
				w[2] = vw[2];
				if (w.rayIntersection(worldRayOrigin, worldRayDirection, k))
				{
					if (k < outDistance)
					{
						outDistance = k;
						foundIntersection = true;
					}
				}

				w[0] = vw[1];
				w[1] = vw[3];
				w[2] = vw[2];
				if (w.rayIntersection(worldRayOrigin, worldRayDirection, k))
				{
					if (k < outDistance)
					{
						outDistance = k;
						foundIntersection = true;
					}
				}
			}
		}
	}

	return foundIntersection;
}

int32_t Heightfield::gridToCell(int32_t grid) const
{
	return grid / c_cellSize;
}

void Heightfield::updateCellBounds()
{
	for (int32_t cz = 0; cz < m_size; cz += c_cellSize)
		for (int32_t cx = 0; cx < m_size; cx += c_cellSize)
			updateCellBounds(cx, cz);
}

void Heightfield::updateCellBounds(int32_t gridX, int32_t gridZ)
{
	if (gridX < 0 || gridZ < 0 || gridX >= m_size || gridZ >= m_size)
		return;

	const int32_t icx = gridToCell(gridX);
	const int32_t icz = gridToCell(gridZ);

	const int32_t cx = icx * c_cellSize;
	const int32_t cz = icz * c_cellSize;

	// Calculate bounding box of cell.
	float cx1w, cz1w;
	float cx2w, cz2w;

	gridToWorld(float(cx), float(cz), cx1w, cz1w);
	gridToWorld(float(cx + c_cellSize), float(cz + c_cellSize), cx2w, cz2w);

	float cy1w = std::numeric_limits< float >::max();
	float cy2w = -std::numeric_limits< float >::max();

	for (int32_t iz = cz; iz <= cz + c_cellSize; iz += c_skip)
	{
		for (int32_t ix = cx; ix <= cx + c_cellSize; ix += c_skip)
		{
			const float wy = unitToWorld(getGridHeightNearest(ix, iz));
			cy1w = std::min(cy1w, wy);
			cy2w = std::max(cy2w, wy);
		}
	}

	Aabb3& bb = m_cellBounds[icx + icz * m_cellBoundsPitch];
	bb.mn = Vector4(cx1w, cy1w, cz1w, 1.0f);
	bb.mx = Vector4(cx2w, cy2w, cz2w, 1.0f);
}

void Heightfield::updateCellBounds(int32_t gridX0, int32_t gridY0, int32_t gridX1, int32_t gridY1)
{
	gridX0 = gridToCell(gridX0) * c_cellSize;
	gridY0 = gridToCell(gridY0) * c_cellSize;
	gridX1 = gridToCell(gridX1) * c_cellSize;
	gridY1 = gridToCell(gridY1) * c_cellSize;

	for (int32_t y = gridY0; y <= gridY1; y += c_cellSize)
		for (int32_t x = gridX0; x <= gridX1; x += c_cellSize)
			updateCellBounds(x, y);
}

}

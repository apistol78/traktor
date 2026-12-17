/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Model/Operations/Reduce.h"

#include "Core/Math/Const.h"
#include "Core/Math/MathUtils.h"
#include "Model/Model.h"
#include "Model/Operations/CleanDuplicates.h"
#include "Model/Operations/Triangulate.h"

#include <limits>
#include <meshoptimizer.h>
#include <unordered_map>

namespace traktor::model
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.model.Reduce", Reduce, IModelOperation)

Reduce::Reduce(float target)
	: m_target(target)
{
}

bool Reduce::apply(Model& model) const
{
	struct SourceVertex
	{
		uint32_t vertex;
		uint32_t material;
	};

	// Model must be triangulated.
	model.apply(Triangulate());

	const uint32_t polygonCount = model.getPolygonCount();
	if (polygonCount == 0)
		return true;

	// Split vertices by material, so material of a reduced triangle is known from its vertices.
	AlignedVector< SourceVertex > sourceVertices;
	AlignedVector< uint32_t > indices;
	std::unordered_map< uint64_t, uint32_t > sourceVertexMap;

	sourceVertices.reserve(model.getVertexCount());
	indices.reserve(polygonCount * 3);
	sourceVertexMap.reserve(model.getVertexCount());

	for (const auto& polygon : model.getPolygons())
	{
		const uint32_t material = polygon.getMaterial();
		for (const uint32_t vertex : polygon.getVertices())
		{
			const auto result = sourceVertexMap.insert({ ((uint64_t)material << 32) | vertex, (uint32_t)sourceVertices.size() });
			if (result.second)
				sourceVertices.push_back({ vertex, material });
			indices.push_back(result.first->second);
		}
	}

	const size_t vertexCount = sourceVertices.size();

	AlignedVector< float > positions;
	AlignedVector< float > normals;
	positions.reserve(vertexCount * 3);
	normals.reserve(vertexCount * 3);
	for (const auto& sourceVertex : sourceVertices)
	{
		const Vertex& vertex = model.getVertex(sourceVertex.vertex);
		const Vector4& position = model.getPosition(vertex.getPosition());
		const Vector4& normal = model.getNormal(vertex.getNormal());
		for (int32_t i = 0; i < 3; ++i)
		{
			positions.push_back(position[i]);
			normals.push_back(normal[i]);
		}
	}

	// Protect seams between materials.
	AlignedVector< uint32_t > positionRemap(vertexCount);
	meshopt_generatePositionRemap(positionRemap.ptr(), positions.c_ptr(), vertexCount, 3 * sizeof(float));

	AlignedVector< uint8_t > vertexFlags(vertexCount, 0);
	for (size_t i = 0; i < vertexCount; ++i)
	{
		if (sourceVertices[i].material != sourceVertices[positionRemap[i]].material)
			vertexFlags[i] = meshopt_SimplifyVertex_Protect;
	}

	// Collapse edges until target is met, or no more edges can be collapsed.
	const size_t targetPolygonCount = (size_t)(polygonCount * clamp(m_target, 0.0f, 1.0f) + 0.5f);
	const float normalWeights[] = { 0.1f, 0.1f, 0.1f };

	AlignedVector< uint32_t > reducedIndices(indices.size());
	const size_t reducedIndexCount = meshopt_simplifyWithAttributes(
		reducedIndices.ptr(),
		indices.c_ptr(),
		indices.size(),
		positions.c_ptr(),
		vertexCount,
		3 * sizeof(float),
		normals.c_ptr(),
		3 * sizeof(float),
		normalWeights,
		sizeof_array(normalWeights),
		vertexFlags.c_ptr(),
		targetPolygonCount * 3,
		std::numeric_limits< float >::max(),
		meshopt_SimplifyPermissive,
		nullptr);

	AlignedVector< Polygon > reducedPolygons;
	reducedPolygons.reserve(reducedIndexCount / 3);
	for (size_t i = 0; i < reducedIndexCount; i += 3)
	{
		const SourceVertex& sourceVertex = sourceVertices[reducedIndices[i]];
		reducedPolygons.push_back(Polygon(
			sourceVertex.material,
			sourceVertex.vertex,
			sourceVertices[reducedIndices[i + 1]].vertex,
			sourceVertices[reducedIndices[i + 2]].vertex));
	}
	model.setPolygons(reducedPolygons);

	// Remove unused vertices etc which will be a left over from reducing.
	model.apply(CleanDuplicates(FUZZY_EPSILON));
	return true;
}

}

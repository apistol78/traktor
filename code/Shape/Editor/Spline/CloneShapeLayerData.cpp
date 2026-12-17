/*
 * TRAKTOR
 * Copyright (c) 2024-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <numeric>
#include "Core/Math/TransformPath.h"
#include "Core/Serialization/AttributeType.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Mesh/Editor/MeshAsset.h"
#include "Mesh/Editor/MeshAssetImporter.h"
#include "Model/Model.h"
#include "Shape/Editor/Spline/CloneShapeLayer.h"
#include "Shape/Editor/Spline/CloneShapeLayerData.h"

namespace traktor::shape
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.shape.CloneShapeLayerData", 1, CloneShapeLayerData, SplineLayerComponentData)

CloneShapeLayerData::CloneShapeLayerData()
:	m_automaticOrientation(false)
,	m_distance(1.0f)
,	m_startEndOffset(0.0f)
{
}

Ref< SplineLayerComponent > CloneShapeLayerData::createComponent(db::Database* database) const
{
	Ref< mesh::MeshAsset > mesh;
	Ref< model::Model > model;

	mesh = database->getObjectReadOnly< mesh::MeshAsset >(m_mesh);
	if (!mesh)
		return nullptr;
	model = mesh::MeshAssetImporter::readModel(database->getInstance(m_mesh));
	if (!model)
		return nullptr;
		
	return new CloneShapeLayer(
		this,
		mesh,
		model
	);
}

void CloneShapeLayerData::serialize(ISerializer& s)
{
	s >> Member< Guid >(L"mesh", m_mesh, AttributeType(type_of< mesh::MeshAsset >()));
	s >> Member< bool >(L"automaticOrientation", m_automaticOrientation);
	s >> Member< float >(L"distance", m_distance);

	if (s.getVersion< CloneShapeLayerData >() >= 1)
		s >> Member< float >(L"startEndOffset", m_startEndOffset);
}

}

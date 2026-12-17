/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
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
#include "Shape/Editor/Spline/ExtrudeShapeLayer.h"
#include "Shape/Editor/Spline/ExtrudeShapeLayerData.h"

namespace traktor::shape
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.shape.ExtrudeShapeLayerData", 1, ExtrudeShapeLayerData, SplineLayerComponentData)

ExtrudeShapeLayerData::ExtrudeShapeLayerData()
:	m_automaticOrientation(false)
,	m_offset(0.0f)
,	m_detail(10.0f)
{
}

Ref< SplineLayerComponent > ExtrudeShapeLayerData::createComponent(db::Database* database) const
{
	Ref< mesh::MeshAsset > meshStart;
	Ref< mesh::MeshAsset > meshRepeat;
	Ref< mesh::MeshAsset > meshEnd;

	Ref< model::Model > modelStart;
	Ref< model::Model > modelRepeat;
	Ref< model::Model > modelEnd;

	meshRepeat = database->getObjectReadOnly< mesh::MeshAsset >(m_meshRepeat);
	if (!meshRepeat)
		return nullptr;
	modelRepeat = mesh::MeshAssetImporter::readModel(database->getInstance(m_meshRepeat));
	if (!modelRepeat)
		return nullptr;

	if (m_meshStart.isNotNull())
	{
		meshStart = database->getObjectReadOnly< mesh::MeshAsset >(m_meshStart);
		if (!meshStart)
			return nullptr;
		modelStart = mesh::MeshAssetImporter::readModel(database->getInstance(m_meshStart));
		if (!modelStart)
			return nullptr;
	}
	if (m_meshEnd.isNotNull())
	{
		meshEnd = database->getObjectReadOnly< mesh::MeshAsset >(m_meshEnd);
		if (!meshEnd)
			return nullptr;
		modelEnd = mesh::MeshAssetImporter::readModel(database->getInstance(m_meshEnd));
		if (!modelEnd)
			return nullptr;
	}

	if (!modelStart)
	{
		meshStart = meshRepeat;
		modelStart = modelRepeat;
	}
	if (!modelEnd)
	{
		meshEnd = meshRepeat;
		modelEnd = modelRepeat;
	}
		
	return new ExtrudeShapeLayer(
		this,
		meshStart, modelStart,
		meshRepeat, modelRepeat,
		meshEnd, modelEnd
	);
}

void ExtrudeShapeLayerData::serialize(ISerializer& s)
{
	s >> Member< Guid >(L"meshStart", m_meshStart, AttributeType(type_of< mesh::MeshAsset >()));
	s >> Member< Guid >(L"meshRepeat", m_meshRepeat, AttributeType(type_of< mesh::MeshAsset >()));
	s >> Member< Guid >(L"meshEnd", m_meshEnd, AttributeType(type_of< mesh::MeshAsset >()));
	s >> Member< bool >(L"automaticOrientation", m_automaticOrientation);

	if (s.getVersion< ExtrudeShapeLayerData >() >= 1)
		s >> Member< float >(L"offset", m_offset);

	s >> Member< float >(L"detail", m_detail);
}

}

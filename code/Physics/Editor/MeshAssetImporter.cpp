/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Physics/Editor/MeshAssetImporter.h"

#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Database/Instance.h"
#include "Drawing/Image.h"
#include "Model/Formats/Tmd/ModelFormatTmd.h"
#include "Model/Model.h"
#include "Model/Operations/CleanDuplicates.h"
#include "Model/Operations/Reduce.h"
#include "Model/Operations/Transform.h"
#include "Physics/Editor/MeshAsset.h"

namespace traktor::physics
{
namespace
{

const wchar_t* const c_modelDataName = L"Model";

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.physics.MeshAssetImporter", 0, MeshAssetImporter, editor::IAssetImporter)

TypeInfoSet MeshAssetImporter::getAssetTypes() const
{
	return makeTypeInfoSet< MeshAsset >();
}

bool MeshAssetImporter::import(const Path& fileName, db::Instance* instance, const editor::Asset* asset) const
{
	const MeshAsset* meshAsset = mandatory_non_null_type_cast< const MeshAsset* >(asset);

	Ref< model::Model > model = model::ModelFormat::readAny(fileName, meshAsset->getImportFilter());
	if (!model)
	{
		log::error << L"Unable to import physics mesh; failed to read source model \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}
	if (model->getPolygonCount() == 0)
	{
		log::error << L"Unable to import physics mesh; no polygons in source model \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}

	// Only names of materials are used, drop all maps.
	for (auto& material : model->getMaterials())
	{
		material.setDiffuseMap({});
		material.setSpecularMap({});
		material.setRoughnessMap({});
		material.setMetalnessMap({});
		material.setTransparencyMap({});
		material.setEmissiveMap({});
		material.setReflectiveMap({});
		material.setNormalMap({});
	}

	prepare(meshAsset, model);

	Ref< IStream > stream = instance->writeData(c_modelDataName);
	if (!stream)
		return false;

	const bool result = model::ModelFormatTmd().write(stream, model);
	stream->close();
	return result;
}

void MeshAssetImporter::prepare(const MeshAsset* asset, model::Model* model)
{
	model->clear(model::Model::CfColors | model::Model::CfNormals | model::Model::CfTexCoords | model::Model::CfJoints);
	model->apply(model::CleanDuplicates(0.01f));

	if (asset->getReduce() < 1.0f)
		model->apply(model::Reduce(asset->getReduce()));

	model->apply(model::Transform(
		scale(asset->getScaleFactor())));

	switch (asset->getCenter())
	{
	case MeshAsset::CenterMode::XZ:
		{
			const Aabb3 boundingBox = model->getBoundingBox();
			model->apply(model::Transform(translate(-boundingBox.getCenter() * Vector4(1.0f, 0.0f, 1.0f))));
		}
		break;

	case MeshAsset::CenterMode::XYZ:
		{
			const Aabb3 boundingBox = model->getBoundingBox();
			model->apply(model::Transform(translate(-boundingBox.getCenter())));
		}
		break;

	default:
		break;
	}

	if (asset->getGrounded())
	{
		const Aabb3 boundingBox = model->getBoundingBox();
		model->apply(model::Transform(translate(Vector4(0.0f, -boundingBox.mn.y(), 0.0f))));
	}
}

Ref< model::Model > MeshAssetImporter::readModel(const db::Instance* instance)
{
	Ref< IStream > stream = instance->readData(c_modelDataName);
	if (!stream)
		return nullptr;

	Ref< model::Model > model = model::ModelFormatTmd().read(stream);
	stream->close();
	return model;
}

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Mesh/Editor/MeshAssetImporter.h"

#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Serialization/DeepClone.h"
#include "Database/Instance.h"
#include "Drawing/Image.h"
#include "Mesh/Editor/MeshAsset.h"
#include "Model/Formats/Tmd/ModelFormatTmd.h"
#include "Model/Model.h"
#include "Model/Operations/CalculateNormals.h"
#include "Model/Operations/CalculateTangents.h"
#include "Model/Operations/Reduce.h"
#include "Model/Operations/Transform.h"
#include "Model/Operations/Triangulate.h"

namespace traktor::mesh
{
namespace
{

const wchar_t* const c_modelDataName = L"Model";
const wchar_t* const c_rayTracingModelDataName = L"RayTracingModel";

Ref< model::Model > readModelData(const db::Instance* instance, const std::wstring& dataName, bool includeImages)
{
	Ref< IStream > stream = instance->readData(dataName);
	if (!stream)
		return nullptr;

	Ref< model::Model > model = model::ModelFormatTmd().read(stream, includeImages);
	stream->close();
	return model;
}

bool writeModelData(db::Instance* instance, const std::wstring& dataName, const model::Model* model)
{
	Ref< IStream > stream = instance->writeData(dataName);
	if (!stream)
		return false;

	const bool result = model::ModelFormatTmd().write(stream, model);
	stream->close();
	return result;
}

/*! Bind textures assigned in asset, embedded images which are never used are dropped. */
void bindTextures(const MeshAsset* asset, model::Model* model)
{
	const auto& materialShaders = asset->getMaterialShaders();
	const auto& materialTextures = asset->getMaterialTextures();

	for (auto& material : model->getMaterials())
	{
		const bool haveShader = (bool)(materialShaders.find(material.getName()) != materialShaders.end());

		model::Material::Map* maps[] = {
			&material.getDiffuseMap(),
			&material.getSpecularMap(),
			&material.getRoughnessMap(),
			&material.getMetalnessMap(),
			&material.getTransparencyMap(),
			&material.getEmissiveMap(),
			&material.getReflectiveMap(),
			&material.getNormalMap()
		};
		for (auto map : maps)
		{
			const auto it = materialTextures.find(map->name);
			if (it != materialTextures.end())
				map->texture = it->second;

			// Diffuse image is sampled when baking or cutting alpha, even if a texture is assigned.
			if (haveShader || (it != materialTextures.end() && map != &material.getDiffuseMap()))
				map->image = nullptr;
		}
	}
}

void prepareGeometry(const MeshAsset* asset, float reduce, bool renormalize, model::Model* model)
{
	if (reduce < 1.0f)
		model->apply(model::Reduce(reduce));

	model->apply(model::CalculateNormals(renormalize));
	model->apply(model::CalculateTangents(renormalize));
	model->apply(model::Triangulate());
	model->apply(model::Transform(
		translate(asset->getOffset()) *
		scale(asset->getScaleFactor())));
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.mesh.MeshAssetImporter", 1, MeshAssetImporter, editor::IAssetImporter)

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
		log::error << L"Unable to import mesh; failed to read source model \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}
	if (model->getPolygonCount() == 0)
	{
		log::error << L"Unable to import mesh; no polygons in source model \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}

	bindTextures(meshAsset, model);

	Ref< model::Model > rayTracingModel;
	prepare(meshAsset, model, rayTracingModel);

	if (!writeModelData(instance, c_modelDataName, model))
		return false;

	if (rayTracingModel)
	{
		// Materials are shared with raster model.
		rayTracingModel->setMaterials({});
		if (!writeModelData(instance, c_rayTracingModelDataName, rayTracingModel))
			return false;
	}

	return true;
}

void MeshAssetImporter::prepare(const MeshAsset* asset, model::Model* model, Ref< model::Model >& outRayTracingModel)
{
	const float reduce = asset->getReduce();
	const float rayTracingReduce = asset->getRaytracingReduce();

	// Ray tracing model is reduced from source model, not from the already reduced raster model.
	outRayTracingModel = nullptr;
	if (asset->getEnableRaytracing() && (reduce < 1.0f || rayTracingReduce < 1.0f))
		outRayTracingModel = DeepClone(model).create< model::Model >();

	prepareGeometry(asset, reduce, asset->getRenormalize(), model);
	if (outRayTracingModel)
		prepareGeometry(asset, rayTracingReduce, rayTracingReduce < 1.0f || asset->getRenormalize(), outRayTracingModel);

	// Center and ground from bounds of raster model so both models stay aligned even when reduced differently.
	Vector4 centerTranslate = Vector4::zero();
	if (asset->getCenter() == MeshAsset::CenterMode::XZ)
		centerTranslate = -model->getBoundingBox().getCenter() * Vector4(1.0f, 0.0f, 1.0f);
	else if (asset->getCenter() == MeshAsset::CenterMode::XYZ)
		centerTranslate = -model->getBoundingBox().getCenter();

	if (asset->getCenter() != MeshAsset::CenterMode::None)
	{
		model->apply(model::Transform(translate(centerTranslate)));
		if (outRayTracingModel)
			outRayTracingModel->apply(model::Transform(translate(centerTranslate)));
	}

	if (asset->getGrounded())
	{
		const Vector4 groundTranslate(0.0f, -model->getBoundingBox().mn.y(), 0.0f);
		model->apply(model::Transform(translate(groundTranslate)));
		if (outRayTracingModel)
			outRayTracingModel->apply(model::Transform(translate(groundTranslate)));
	}
}

Ref< model::Model > MeshAssetImporter::readModel(const db::Instance* instance, bool includeImages)
{
	return readModelData(instance, c_modelDataName, includeImages);
}

Ref< model::Model > MeshAssetImporter::readRayTracingModel(const db::Instance* instance)
{
	return readModelData(instance, c_rayTracingModelDataName, true);
}

}

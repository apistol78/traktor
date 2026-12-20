/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Ref.h"
#include "Editor/IAssetImporter.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_MESH_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::model
{

class Model;

}

namespace traktor::mesh
{

class MeshAsset;

/*! Mesh asset importer.
 * \ingroup Mesh
 */
class T_DLLCLASS MeshAssetImporter : public editor::IAssetImporter
{
	T_RTTI_CLASS;

public:
	virtual TypeInfoSet getAssetTypes() const override final;

	virtual bool import(const Path& fileName, db::Instance* instance, const editor::Asset* asset) const override final;

	/*! Prepare source model according to asset.
	 *
	 * \param asset Mesh asset.
	 * \param model Source model, modified into a triangulated, reduced and transformed raster model.
	 * \param outRayTracingModel Ray tracing model, null if not different from raster model.
	 */
	static void prepare(const MeshAsset* asset, model::Model* model, Ref< model::Model >& outRayTracingModel);

	/*! Read imported raster model.
	 *
	 * \param instance Mesh asset instance.
	 * \param includeImages Read embedded images of materials.
	 * \return Prepared model, null if asset hasn't been imported.
	 */
	static Ref< model::Model > readModel(const db::Instance* instance, bool includeImages = true);

	/*! Read imported ray tracing model.
	 *
	 * \param instance Mesh asset instance.
	 * \return Prepared model without materials, null if not different from raster model.
	 */
	static Ref< model::Model > readRayTracingModel(const db::Instance* instance);
};

}

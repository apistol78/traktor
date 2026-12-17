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
#if defined(T_PHYSICS_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::model
{

class Model;

}

namespace traktor::physics
{

class MeshAsset;

/*! Physics mesh asset importer.
 * \ingroup Physics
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
	 * \param model Source model, modified into a reduced and transformed model with only positions.
	 */
	static void prepare(const MeshAsset* asset, model::Model* model);

	/*! Read imported model.
	 *
	 * \param instance Mesh asset instance.
	 * \return Prepared model, not yet triangulated, null if asset hasn't been imported.
	 */
	static Ref< model::Model > readModel(const db::Instance* instance);
};

}

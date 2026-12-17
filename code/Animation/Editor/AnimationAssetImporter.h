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
#if defined(T_ANIMATION_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::model
{

class Model;

}

namespace traktor::animation
{

/*! Importer of animation, skeleton and cloth assets.
 * \ingroup Animation
 */
class T_DLLCLASS AnimationAssetImporter : public editor::IAssetImporter
{
	T_RTTI_CLASS;

public:
	virtual TypeInfoSet getAssetTypes() const override final;

	virtual bool import(const Path& fileName, db::Instance* instance, const editor::Asset* asset) const override final;

	/*! Read imported model.
	 *
	 * \param instance Asset instance.
	 * \return Model with only data relevant to the asset, scaled by asset, null if asset hasn't been imported.
	 */
	static Ref< model::Model > readModel(const db::Instance* instance);
};

}

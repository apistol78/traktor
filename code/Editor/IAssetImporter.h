/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Object.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class Path;

}

namespace traktor::db
{

class Instance;

}

namespace traktor::editor
{

class Asset;

/*! Asset importer.
 * \ingroup Editor
 *
 * An importer reads the source file of an asset and stores it, prepared for
 * quick access by pipelines, in data streams of the asset's instance.
 *
 * Editor automatically import assets when their source file is modified or when
 * edited through a dialog; anything else creating or modifying assets must call
 * importAny before committing the instance.
 */
class T_DLLCLASS IAssetImporter : public Object
{
	T_RTTI_CLASS;

public:
	/*! Get types of assets handled by this importer. */
	virtual TypeInfoSet getAssetTypes() const = 0;

	/*! Import source file into asset's instance.
	 *
	 * \param fileName Absolute path to source file.
	 * \param instance Checked out instance; caller is responsible for commit.
	 * \param asset Asset to import.
	 * \return True if imported successfully.
	 */
	virtual bool import(const Path& fileName, db::Instance* instance, const Asset* asset) const = 0;

	/*! Automatically import asset using appropriate importer.
	 *
	 * \param assetPath Path to source files.
	 * \param instance Checked out instance; caller is responsible for commit.
	 * \param asset Asset to import; source hash is updated and asset is written to instance.
	 * \return True if imported successfully, or if there is nothing to import.
	 */
	static bool importAny(const Path& assetPath, db::Instance* instance, Asset* asset);

	/*! Check if source file has been modified since last import.
	 *
	 * \param assetPath Path to source files.
	 * \param instance Asset instance.
	 * \param asset Asset to check.
	 * \return True if asset need to be imported.
	 */
	static bool needImport(const Path& assetPath, const db::Instance* instance, const Asset* asset);
};

}

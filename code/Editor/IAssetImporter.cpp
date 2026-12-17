/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/IAssetImporter.h"

#include "Core/Containers/AlignedVector.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/IMappedFile.h"
#include "Core/Misc/Murmur3.h"
#include "Database/Instance.h"
#include "Editor/Asset.h"

#include <cstring>

namespace traktor::editor
{
namespace
{

Ref< const IAssetImporter > createImporter(const TypeInfo& assetType)
{
	for (const auto importerType : type_of< IAssetImporter >().findAllOf(false))
	{
		Ref< const IAssetImporter > importer = mandatory_non_null_type_cast< const IAssetImporter* >(importerType->createInstance());
		const TypeInfoSet assetTypes = importer->getAssetTypes();
		if (assetTypes.find(&assetType) != assetTypes.end())
			return importer;
	}
	return nullptr;
}

/*! Hash of source file's content and version of importer. */
bool calculateSourceHash(const IAssetImporter* importer, const Path& fileName, uint32_t& outHash)
{
	Ref< IMappedFile > file = FileSystem::getInstance().map(fileName);
	if (!file)
		return false;

	Murmur3 cs;
	cs.begin();
	cs.feed(type_of(importer).getVersion());

	// Skip carriage returns since line endings of text formats might differ between checkouts.
	const uint8_t* ptr = (const uint8_t*)file->getBase();
	const uint8_t* end = ptr + file->getSize();
	while (ptr < end)
	{
		const uint8_t* cr = (const uint8_t*)std::memchr(ptr, '\r', end - ptr);
		const uint8_t* to = (cr != nullptr) ? cr : end;
		cs.feedBuffer(ptr, to - ptr);
		ptr = to + 1;
	}

	cs.end();

	outHash = cs.get();
	return true;
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.IAssetImporter", IAssetImporter, Object)

bool IAssetImporter::importAny(const Path& assetPath, db::Instance* instance, Asset* asset)
{
	Ref< const IAssetImporter > importer = createImporter(type_of(asset));
	if (!importer)
		return true;

	// Remove previous data and hash, must not be mistaken for being up-to-date if import fails.
	asset->setSourceHash(0);
	if (!instance->removeAllData() || !instance->setObject(asset))
		return false;

	if (asset->getFileName().empty())
		return true;

	// Calculate hash first in case source file is modified while being imported.
	const Path fileName = FileSystem::getInstance().getAbsolutePath(assetPath, asset->getFileName());
	uint32_t hash;
	if (!calculateSourceHash(importer, fileName, hash))
		return false;

	if (!importer->import(fileName, instance, asset))
		return false;

	asset->setSourceHash(hash);
	return instance->setObject(asset);
}

bool IAssetImporter::needImport(const Path& assetPath, const db::Instance* instance, const Asset* asset)
{
	Ref< const IAssetImporter > importer = createImporter(type_of(asset));
	if (!importer || asset->getFileName().empty())
		return false;

	// Already imported data is still valid even if source file isn't available.
	uint32_t hash;
	if (!calculateSourceHash(importer, FileSystem::getInstance().getAbsolutePath(assetPath, asset->getFileName()), hash))
		return false;

	// Hash might originate from a copied asset, thus also ensure there is data.
	AlignedVector< std::wstring > dataNames;
	return asset->getSourceHash() != hash || instance->getDataNames(dataNames) == 0;
}

}

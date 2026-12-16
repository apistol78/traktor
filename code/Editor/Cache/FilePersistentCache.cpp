/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Editor/Cache/FilePersistentCache.h"

#include "Core/Io/BufferedStream.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/OutputStream.h"
#include "Core/Log/Log.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Settings/PropertyString.h"
#include "Editor/Cache/FilePersistentPutStream.h"

namespace traktor::editor
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.FilePersistentCache", FilePersistentCache, IPersistentCache)

bool FilePersistentCache::create(const PropertyGroup* settings)
{
	m_accessRead = settings->getProperty< bool >(L"Pipeline.FileCache.Read", true);
	m_accessWrite = settings->getProperty< bool >(L"Pipeline.FileCache.Write", true);
	m_path = settings->getProperty< std::wstring >(L"Pipeline.FileCache.Path");
	return true;
}

void FilePersistentCache::destroy()
{
}

Ref< IStream > FilePersistentCache::get(const Key& key)
{
	if (!m_accessRead)
		return nullptr;

	Ref< IStream > fileStream = FileSystem::getInstance().open(getFileName(key), File::FmRead | File::FmMapped);
	if (!fileStream)
	{
		m_misses++;
		return nullptr;
	}

	m_hits++;
	return fileStream;
}

Ref< IStream > FilePersistentCache::put(const Key& key)
{
	if (!m_accessWrite)
		return nullptr;

	const Path p(getFileName(key));

	// Ensure output path exists.
	if (!FileSystem::getInstance().makeAllDirectories(p.getPathOnly()))
	{
		log::error << L"File persistent cache failed; unable to create cache directory for " << p.getPathName() << L"." << Endl;
		return nullptr;
	}

	// Create cached file, will be renamed when stream has been closed.
	Ref< IStream > fileStream = FileSystem::getInstance().open(p.getPathName() + L"~", File::FmWrite);
	if (!fileStream)
	{
		log::error << L"File persistent cache failed; unable to create cache entry " << p.getPathName() << L"." << Endl;
		return nullptr;
	}

	return new FilePersistentPutStream(
		new BufferedStream(fileStream),
		p.getPathName()
	);
}

void FilePersistentCache::getInformation(OutputStream& os)
{
	os << L"File cache (";
	if (m_accessRead && !m_accessWrite)
		os << L"read";
	else if (!m_accessRead && m_accessWrite)
		os << L"write";
	else if (m_accessRead && m_accessWrite)
		os << L"read+write";
	else
		os << L"disabled";
	if (m_accessRead)
		os << L", " << m_hits << L" hits, " << m_misses << L" misses";
	os << L")";
}

std::wstring FilePersistentCache::getFileName(const Key& key) const
{
	// Use first two bytes of key as subfolders.
	const std::wstring ks = key.format();
	return m_path + L"/" + ks.substr(0, 2) + L"/" + ks.substr(2, 2) + L"/" + ks + L".cache";
}

}

/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <algorithm>
#include "Avalanche/BlobFile.h"
#include "Avalanche/BlobMemory.h"
#include "Avalanche/Dictionary.h"
#include "Core/Io/FileSystem.h"
#include "Core/Log/Log.h"
#include "Core/Thread/Acquire.h"

namespace traktor::avalanche
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.Dictionary", Dictionary, Object)

bool Dictionary::create(const Path& blobsPath)
{
	if (!blobsPath.empty())
	{
		log::info << L"Loading dictionary..." << Endl;

		if (!FileSystem::getInstance().makeAllDirectories(blobsPath))
			return false;

		RefArray< File > blobFiles = FileSystem::getInstance().find(blobsPath.getPathName() + L"/*.blob");

		log::info << L"Loading " << blobFiles.size() << L" blobs..." << Endl;
		for (auto blobFile : blobFiles)
		{
			const std::wstring blobFileName = blobFile->getPath().getFileNameNoExtension();

			const Key blobKey = Key::parse(blobFileName);
			if (!blobKey.valid())
				continue;

			Ref< BlobFile > blob = new BlobFile(blobFile->getPath(), blobFile->getSize(), blobFile->getLastAccessTime());
			m_blobs[blobKey] = blob;
			m_stats.blobCount++;
			m_stats.diskBlobCount++;
			m_stats.memoryUsage += blob->size();
			m_blobSizes.insert(blob->size());
		}
	}

	m_blobsPath = blobsPath;
	return true;
}

Ref< IBlob > Dictionary::create() const
{
	return new BlobMemory();
}

Ref< IBlob > Dictionary::get(const Key& key, bool raw) const
{
	Ref< IBlob > blob;
	{
		T_ANONYMOUS_VAR(ReaderWriterLock::AcquireReader)(m_lockBlobs);
		auto it = m_blobs.find(key);
		if (it == m_blobs.end())
			return nullptr;
		blob = it->second;
	}
	if (!raw)
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lockListeners);
		for (auto listener : m_listeners)
			listener->dictionaryGet(key);
	}
	return blob;
}

bool Dictionary::put(const Key& key, IBlob* blob, bool raw)
{
	Ref< IBlob > dictionaryBlob;

	// Create dictionary blob.
	if (!m_blobsPath.empty())
	{
		const Path blobPath = m_blobsPath.getPathName() + L"/" + key.format() + L".blob";
		Ref< BlobFile > bf = new BlobFile(blobPath, blob->size(), DateTime::now());
		if (!bf->create(blob->read()))
			return false;
		dictionaryBlob = bf;
	}
	else
		dictionaryBlob = blob;

	// Store blob into dictionary.
	{
		T_ANONYMOUS_VAR(ReaderWriterLock::AcquireWriter)(m_lockBlobs);
		auto it = m_blobs.find(key);
		if (it != m_blobs.end())
		{
			m_stats.memoryUsage -= it->second->size();
			m_blobSizes.erase(m_blobSizes.find(it->second->size()));
			m_stats.replacedCount++;
		}
		else
		{
			m_stats.blobCount++;
			if (!m_blobsPath.empty())
				m_stats.diskBlobCount++;
		}
		m_blobs[key] = dictionaryBlob;
		m_stats.memoryUsage += dictionaryBlob->size();
		m_blobSizes.insert(dictionaryBlob->size());
	}

	// Invoke listeners.
	if (!raw)
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lockListeners);
		for (auto listener : m_listeners)
			listener->dictionaryPut(key, dictionaryBlob);
	}
	return true;
}

bool Dictionary::remove(const Key& key)
{
	{
		T_ANONYMOUS_VAR(ReaderWriterLock::AcquireWriter)(m_lockBlobs);

		auto it = m_blobs.find(key);
		if (it == m_blobs.end())
			return false;

		const uint64_t size = it->second->size();

		if (!it->second->remove())
			return false;

		m_stats.blobCount--;
		if (!m_blobsPath.empty())
			m_stats.diskBlobCount--;
		m_stats.memoryUsage -= size;
		m_blobSizes.erase(m_blobSizes.find(size));
		m_stats.evictedCount++;

		m_blobs.erase(it);
	}
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lockListeners);
		for (auto listener : m_listeners)
			listener->dictionaryRemove(key);
	}
	return true;
}

void Dictionary::snapshotKeys(AlignedVector< Key >& outKeys) const
{
	T_ANONYMOUS_VAR(ReaderWriterLock::AcquireReader)(m_lockBlobs);
	outKeys.reserve(m_blobs.size());
	for (auto it : m_blobs)
		outKeys.push_back(it.first);
}

void Dictionary::addListener(IListener* listener)
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lockListeners);
	m_listeners.push_back(listener);
}

void Dictionary::removeListener(IListener* listener)
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lockListeners);
	auto it = std::find(m_listeners.begin(), m_listeners.end(), listener);
	m_listeners.erase(it);
}

bool Dictionary::getStats(Stats& outStats) const
{
	T_ANONYMOUS_VAR(ReaderWriterLock::AcquireReader)(m_lockBlobs);
	outStats = m_stats;
	if (!m_blobSizes.empty())
	{
		outStats.minBlobSize = *m_blobSizes.begin();
		outStats.maxBlobSize = *m_blobSizes.rbegin();
	}
	return true;
}

}

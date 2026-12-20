/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <set>
#include "Core/Object.h"
#include "Core/Ref.h"
#include "Core/Containers/SmallMap.h"
#include "Core/Io/Path.h"
#include "Core/Misc/Key.h"
#include "Core/Thread/ReaderWriterLock.h"
#include "Core/Thread/Semaphore.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_AVALANCHE_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::avalanche
{

class IBlob;

class T_DLLCLASS Dictionary : public Object
{
	T_RTTI_CLASS;

public:
	struct Stats
	{
		uint32_t blobCount = 0;
		uint32_t diskBlobCount = 0;
		uint64_t memoryUsage = 0;
		uint64_t minBlobSize = 0;
		uint64_t maxBlobSize = 0;
		uint64_t evictedCount = 0;
		uint64_t replacedCount = 0;
	};

	struct IListener
	{
		virtual void dictionaryGet(const Key& key) = 0;

		virtual void dictionaryPut(const Key& key, const IBlob* blob) = 0;

		virtual void dictionaryRemove(const Key& key) = 0;
	};

	bool create(const Path& blobsPath);

	Ref< IBlob > create() const;

	Ref< IBlob > get(const Key& key, bool raw) const;

	bool put(const Key& key, IBlob* blob, bool raw);

	bool remove(const Key& key);

	void snapshotKeys(AlignedVector< Key >& outKeys) const;

	void addListener(IListener* listener);

	void removeListener(IListener* listener);

	bool getStats(Stats& outStats) const;

private:
	mutable ReaderWriterLock m_lockBlobs;
	mutable Semaphore m_lockListeners;
	Path m_blobsPath;
	SmallMap< Key, Ref< IBlob > > m_blobs;
	std::multiset< uint64_t > m_blobSizes;
	AlignedVector< IListener* > m_listeners;
	Stats m_stats;
};

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Config.h"

namespace traktor::avalanche
{

/*! Runtime status of a server; transferred as raw memory so it must not contain padding. */
struct ServerStatus
{
	uint64_t memoryUsage = 0;		//!< Size of all blobs, in bytes.
	uint64_t memoryBudget = 0;		//!< Size at which blobs are evicted, in bytes; enforced by masters only.
	uint64_t minBlobSize = 0;		//!< Size of smallest blob, in bytes; zero when there are no blobs.
	uint64_t maxBlobSize = 0;		//!< Size of largest blob, in bytes; zero when there are no blobs.
	uint64_t evictedCount = 0;		//!< Number of blobs evicted since server started.
	uint64_t getCount = 0;			//!< Number of get requests since server started, including misses.
	uint64_t getMissCount = 0;		//!< Number of get requests since server started which didn't return a blob.
	uint64_t putCount = 0;			//!< Number of blobs received since server started, including copies from peers.
	uint64_t putReplaceCount = 0;	//!< Number of put requests since server started whose blob already existed, including refused.
	uint64_t uptime = 0;			//!< Seconds since server started.
	uint32_t blobCount = 0;			//!< Number of blobs, both on disk and in memory.
	uint32_t diskBlobCount = 0;		//!< Number of blobs on disk.
	uint32_t connectionCount = 0;	//!< Number of accepted connections, including peers.
	uint32_t peerCount = 0;			//!< Number of peers this server replicates with.

	/*! Average size of blobs, in bytes; zero when there are no blobs. */
	uint64_t getAverageBlobSize() const
	{
		return blobCount > 0 ? memoryUsage / blobCount : 0;
	}

	/*! Used part of memory budget, 0 to 100. */
	int32_t getUsagePercent() const
	{
		return (memoryBudget > 0 && memoryUsage < memoryBudget) ? (int32_t)(memoryUsage * 100 / memoryBudget) : 100;
	}
};

static_assert(sizeof(ServerStatus) == 96);

}

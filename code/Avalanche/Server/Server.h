/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <atomic>
#include "Core/Object.h"
#include "Core/Guid.h"
#include "Core/Ref.h"
#include "Core/RefArray.h"
#include "Core/Timer/Timer.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_AVALANCHE_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class PropertyGroup;

}

namespace traktor::net
{

class DiscoveryManager;
class TcpSocket;

}

namespace traktor::avalanche
{

class Connection;
class Dictionary;
class Peer;
struct ServerStatus;

class T_DLLCLASS Server : public Object
{
	T_RTTI_CLASS;

public:
	constexpr static int32_t c_majorVersion = 7;
	constexpr static int32_t c_minorVersion = 4;

	bool create(const PropertyGroup* settings);

	void destroy();

	bool update();

	size_t getConnectionCount() const { return m_connections.size(); }

	/*! Count a get request; safe to call from any thread. */
	void countGet() { ++m_getCount; }

	/*! Count a get request which didn't return a blob; safe to call from any thread. */
	void countGetMiss() { ++m_getMissCount; }

	/*! Count a received blob; safe to call from any thread. */
	void countPut() { ++m_putCount; }

	/*! Count a put request refused since blob already exists; safe to call from any thread. */
	void countPutRefused() { ++m_putRefusedCount; }

	/*! Get runtime status; safe to call from any thread. */
	void getStatus(ServerStatus& outStatus) const;

private:
	Ref< net::TcpSocket > m_serverSocket;
	RefArray< Connection > m_connections;
	Ref< net::DiscoveryManager > m_discoveryManager;
	RefArray< Peer > m_peers;
	Ref< Dictionary > m_dictionary;
	Guid m_instanceId;
	bool m_master = false;
	int32_t m_memoryBudget = 8;
	Timer m_timer;
	std::atomic< uint32_t > m_connectionCount = 0;
	std::atomic< uint32_t > m_peerCount = 0;
	std::atomic< uint64_t > m_getCount = 0;
	std::atomic< uint64_t > m_getMissCount = 0;
	std::atomic< uint64_t > m_putCount = 0;
	std::atomic< uint64_t > m_putRefusedCount = 0;
};

}

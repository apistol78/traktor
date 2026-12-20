/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <algorithm>
#include <deque>
#include "Avalanche/Client/Client.h"
#include "Avalanche/Monitor/App/Node.h"
#include "Avalanche/Server/Server.h"
#include "Core/Misc/String.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyInteger.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Core/Thread/ThreadPool.h"
#include "Core/Timer/Timer.h"
#include "Net/SocketAddressIPv4.h"

namespace traktor::avalanche
{
	namespace
	{

const int32_t c_statusInterval = 1000;	//!< Milliseconds between status requests.
const double c_evictionPeriod = 60.0;	//!< Seconds over which eviction rate is measured.
const double c_requestPeriod = 5.0;		//!< Seconds over which get and put rates are measured.

	}

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.Node", Node, Object)

Node::Node(const Guid& instanceId, const net::SocketAddressIPv4& address, const PropertyGroup* properties)
:	m_instanceId(instanceId)
,	m_address(address.getHostName() + L":" + toString((int32_t)address.getPort()))
,	m_properties(properties)
,	m_client(new Client(address))
{
	const int32_t majorVersion = properties->getProperty< int32_t >(L"Avalanche.Version.Major", 0);
	const int32_t minorVersion = properties->getProperty< int32_t >(L"Avalanche.Version.Minor", 0);
	if (majorVersion == Server::c_majorVersion && minorVersion >= Server::c_minorVersion)
		ThreadPool::getInstance().spawn([this]() { threadStatus(); }, m_thread);
	else
		m_status.state = State::Unsupported;
}

Node::~Node()
{
	ThreadPool::getInstance().stop(m_thread);
}

std::wstring Node::getName() const
{
	const std::wstring name = m_properties->getProperty< std::wstring >(L"Avalanche.OS.ComputerName", L"");
	return !name.empty() ? name : m_address;
}

bool Node::isMaster() const
{
	return m_properties->getProperty< bool >(L"Avalanche.Master", false);
}

Node::Status Node::getStatus() const
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_statusLock);
	return m_status;
}

void Node::threadStatus()
{
	std::deque< std::pair< double, ServerStatus > > history;
	Timer timer;

	while (!m_thread->stopped())
	{
		ServerStatus server;
		const bool responding = m_client->getStatus(server);
		const double now = timer.getElapsedTime();

		Status status;
		if (responding)
		{
			// Counts start over when server is restarted.
			if (!history.empty() && server.uptime < history.back().second.uptime)
				history.clear();

			history.push_back({ now, server });
			while (history.front().first < now - c_evictionPeriod)
				history.pop_front();

			status.state = State::Online;
			status.server = server;
			status.evictionRate = server.evictedCount - history.front().second.evictedCount;

			const auto it = std::find_if(history.begin(), history.end(), [&](const std::pair< double, ServerStatus >& sample) {
				return sample.first >= now - c_requestPeriod;
			});
			const double elapsed = now - it->first;
			if (elapsed > 0.0)
			{
				status.getRate = (server.getCount - it->second.getCount) / elapsed;
				status.getMissRate = (server.getMissCount - it->second.getMissCount) / elapsed;
				status.putRate = (server.putCount - it->second.putCount) / elapsed;
				status.putReplaceRate = (server.putReplaceCount - it->second.putReplaceCount) / elapsed;
			}
		}

		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_statusLock);
			if (responding)
				m_status = status;
			else
				m_status.state = State::NotResponding;
		}

		m_thread->sleep(c_statusInterval);
	}
}

}

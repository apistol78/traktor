/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <algorithm>
#include "Avalanche/Monitor/App/Monitor.h"
#include "Core/Log/Log.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Settings/PropertyInteger.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Core/Thread/Thread.h"
#include "Core/Thread/ThreadManager.h"
#include "Net/SocketAddressIPv4.h"
#include "Net/Discovery/DiscoveryManager.h"
#include "Net/Discovery/NetworkService.h"

namespace traktor::avalanche
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.Monitor", Monitor, Object)

bool Monitor::create()
{
	m_discoveryManager = new net::DiscoveryManager();
	if (!m_discoveryManager->create(net::MdFindServices))
		return false;

	m_thread = ThreadManager::getInstance().create([this]() { threadDiscover(); }, L"Avalanche monitor");
	if (!m_thread)
		return false;

	return m_thread->start();
}

void Monitor::destroy()
{
	if (m_thread)
	{
		m_thread->stop();
		ThreadManager::getInstance().destroy(m_thread);
		m_thread = nullptr;
	}
	m_nodes.clear();
	safeDestroy(m_discoveryManager);
}

RefArray< Node > Monitor::getNodes() const
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_nodesLock);
	return m_nodes;
}

Ref< Node > Monitor::getNode(const std::wstring& address) const
{
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_nodesLock);
	for (auto node : m_nodes)
	{
		if (node->getAddress() == address)
			return node;
	}
	return nullptr;
}

void Monitor::threadDiscover()
{
	while (!m_thread->stopped())
	{
		RefArray< Node > nodes;
		RefArray< net::NetworkService > services;
		m_discoveryManager->findServices< net::NetworkService >(services);
		for (auto service : services)
		{
			const PropertyGroup* properties = service->getProperties();
			if (service->getType() != L"Traktor.Avalanche" || !properties)
				continue;

			const Guid instanceId(properties->getProperty< std::wstring >(L"Avalanche.InstanceID", L""));
			const net::SocketAddressIPv4 address(
				properties->getProperty< std::wstring >(L"Avalanche.Host", L""),
				(uint16_t)properties->getProperty< int32_t >(L"Avalanche.Port", 0)
			);
			if (!instanceId.isValid() || !address.valid())
				continue;

			auto it = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const Node* node) {
				return node->getInstanceId() == instanceId;
			});
			Ref< Node > node = (it != m_nodes.end()) ? *it : new Node(instanceId, address, properties);

			// A restarted server is found twice until its previous instance has expired.
			if (std::any_of(nodes.begin(), nodes.end(), [&](const Node* other) { return other->getAddress() == node->getAddress(); }))
				continue;

			if (it == m_nodes.end())
				log::info << L"Found " << node->getName() << L" at " << node->getAddress() << L"." << Endl;

			nodes.push_back(node);
		}

		nodes.sort([](const Node* lh, const Node* rh) {
			if (lh->isMaster() != rh->isMaster())
				return lh->isMaster();
			if (lh->getName() != rh->getName())
				return lh->getName() < rh->getName();
			return lh->getAddress() < rh->getAddress();
		});

		for (auto node : m_nodes)
		{
			if (std::find(nodes.begin(), nodes.end(), node) == nodes.end())
				log::info << L"Lost " << node->getName() << L" at " << node->getAddress() << L"." << Endl;
		}

		{
			T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_nodesLock);
			m_nodes.swap(nodes);
		}

		// Lost nodes are released without holding the lock, since they wait for pending requests.
		nodes.clear();

		m_thread->sleep(500);
	}
}

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Avalanche/Monitor/App/Format.h"
#include "Avalanche/Monitor/App/Monitor.h"
#include "Avalanche/Monitor/App/Node.h"
#include "Avalanche/Monitor/App/NodePage.h"
#include "Avalanche/Monitor/App/StatTile.h"
#include "Avalanche/Monitor/App/StateBadge.h"
#include "Core/Misc/String.h"
#include "Core/Settings/PropertyInteger.h"
#include "Core/Settings/PropertyString.h"
#include "Webber/Link.h"
#include "Webber/Progress.h"
#include "Webber/Static.h"
#include "Webber/Table.h"

namespace traktor::avalanche
{
	namespace
	{

wbr::Container* addCard(wbr::Container* parent, const std::wstring& title)
{
	auto card = parent->addChild(new wbr::Container());
	card->setStyleClass(L"monitor_card");
	card->addChild(new wbr::Static(title))->setStyleClass(L"monitor_card_title");

	auto properties = card->addChild(new wbr::Container());
	properties->setStyleClass(L"monitor_properties");
	properties->setLayout(new wbr::Table({ L"Property", L"Value" }));
	return properties;
}

wbr::Static* addProperty(wbr::Container* properties, const std::wstring& name)
{
	properties->addChild(new wbr::Static(name));
	return properties->addChild(new wbr::Static(L"\x2013"));
}

	}

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.NodePage", NodePage, wbr::Container)

NodePage::NodePage(const Monitor* monitor, const std::wstring& address, const std::function< void() >& showOverview)
:	m_monitor(monitor)
,	m_address(address)
{
	auto back = addChild(new wbr::Link(L"\x2190 All nodes"));
	back->setStyleClass(L"monitor_back");
	back->clicked() += showOverview;

	auto heading = addChild(new wbr::Container());
	heading->setStyleClass(L"monitor_heading");
	m_name = heading->addChild(new wbr::Static(address));
	m_name->setStyleClass(L"monitor_title");
	m_state = heading->addChild(new StateBadge());

	auto tiles = addChild(new wbr::Container());
	tiles->setStyleClass(L"monitor_tiles");
	m_blobs = tiles->addChild(new StatTile(L"Blobs"));
	m_storage = tiles->addChild(new StatTile(L"Stored data"));
	m_storageBar = m_storage->addChild(new wbr::Progress());
	m_connections = tiles->addChild(new StatTile(L"Connections"));

	auto activity = addChild(new wbr::Container());
	activity->setStyleClass(L"monitor_tiles");
	m_gets = activity->addChild(new StatTile(L"Gets"));
	m_getMisses = activity->addChild(new StatTile(L"Missed gets"));
	m_puts = activity->addChild(new StatTile(L"Puts"));
	m_putReplaces = activity->addChild(new StatTile(L"Replacing puts"));
	m_evictions = activity->addChild(new StatTile(L"Evictions"));

	auto totals = addChild(new wbr::Container());
	totals->setStyleClass(L"monitor_tiles");
	m_totalGets = totals->addChild(new StatTile(L"Total gets"));
	m_totalPuts = totals->addChild(new StatTile(L"Total puts"));
	m_averageBlob = totals->addChild(new StatTile(L"Average blob"));
	m_smallestBlob = totals->addChild(new StatTile(L"Smallest blob"));
	m_largestBlob = totals->addChild(new StatTile(L"Largest blob"));

	auto cards = addChild(new wbr::Container());
	cards->setStyleClass(L"monitor_cards");

	auto storage = addCard(cards, L"Storage");
	m_diskBlobs = addProperty(storage, L"Blobs on disk");
	m_memoryBlobs = addProperty(storage, L"Blobs in memory");
	m_memoryUsage = addProperty(storage, L"Stored data");
	m_memoryBudget = addProperty(storage, L"Memory budget");
	m_evicted = addProperty(storage, L"Evicted since start");
	m_path = addProperty(storage, L"Dictionary path");

	auto server = addCard(cards, L"Server");
	m_role = addProperty(server, L"Role");
	addProperty(server, L"Address")->setText(address);
	m_peers = addProperty(server, L"Peers");
	m_uptime = addProperty(server, L"Uptime");
	m_system = addProperty(server, L"Operating system");
	m_version = addProperty(server, L"Protocol version");
	m_instanceId = addProperty(server, L"Instance ID");

	refresh();
}

void NodePage::refresh()
{
	Ref< const Node > node = m_monitor->getNode(m_address);

	// Values of a lost node remain as they were last seen.
	m_state->set(node);
	if (!node)
		return;

	const PropertyGroup* properties = node->getProperties();
	const std::wstring path = properties->getProperty< std::wstring >(L"Avalanche.Path", L"");
	m_name->setText(node->getName());
	m_path->setText(!path.empty() ? path : L"None, blobs are kept in memory");
	m_role->setText(node->isMaster() ? L"Master" : L"Slave");
	m_system->setText(properties->getProperty< std::wstring >(L"Avalanche.OS.Name", L""));
	m_version->setText(
		toString(properties->getProperty< int32_t >(L"Avalanche.Version.Major", 0)) + L"." +
		toString(properties->getProperty< int32_t >(L"Avalanche.Version.Minor", 0))
	);
	m_instanceId->setText(node->getInstanceId().format());

	const Node::Status status = node->getStatus();
	if (status.state != Node::State::Online)
		return;

	const ServerStatus& server = status.server;
	const std::wstring diskBlobs = formatCount(server.diskBlobCount);
	const std::wstring memoryBlobs = formatCount(server.blobCount - server.diskBlobCount);

	m_blobs->set(formatCount(server.blobCount), diskBlobs + L" on disk, " + memoryBlobs + L" in memory");
	m_storage->set(formatSize(server.memoryUsage), toString(server.getUsagePercent()) + L"% of " + formatSize(server.memoryBudget));
	m_storageBar->setPercent(server.getUsagePercent());
	m_connections->set(formatCount(server.connectionCount), L"Clients, peers and monitors");
	m_gets->set(formatRate(status.getRate), L"Last 5 seconds, incl. misses");
	m_getMisses->set(formatRate(status.getMissRate), L"Last 5 seconds");
	m_puts->set(formatRate(status.putRate), L"Last 5 seconds, incl. copies");
	m_putReplaces->set(formatRate(status.putReplaceRate), L"Last 5 seconds, incl. refused");
	m_evictions->set(formatCount(status.evictionRate) + L" / min", L"Blobs during last minute");
	m_totalGets->set(formatCount(server.getCount), L"Since start, incl. misses");
	m_totalPuts->set(formatCount(server.putCount), L"Since start, incl. copies");
	m_averageBlob->set(formatSize(server.getAverageBlobSize()), L"Size of stored blobs");
	m_smallestBlob->set(formatSize(server.minBlobSize), L"Size of stored blobs");
	m_largestBlob->set(formatSize(server.maxBlobSize), L"Size of stored blobs");

	m_diskBlobs->setText(diskBlobs);
	m_memoryBlobs->setText(memoryBlobs);
	m_memoryUsage->setText(formatSize(server.memoryUsage));
	m_memoryBudget->setText(formatSize(server.memoryBudget) + (node->isMaster() ? L"" : L", not enforced by slaves"));
	m_evicted->setText(formatCount(server.evictedCount));
	m_peers->setText(formatCount(server.peerCount));
	m_uptime->setText(formatDuration(server.uptime));
}

}

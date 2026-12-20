/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <algorithm>
#include <limits>
#include "Avalanche/Monitor/App/Format.h"
#include "Avalanche/Monitor/App/Monitor.h"
#include "Avalanche/Monitor/App/Node.h"
#include "Avalanche/Monitor/App/OverviewPage.h"
#include "Avalanche/Monitor/App/StatTile.h"
#include "Avalanche/Monitor/App/StateBadge.h"
#include "Core/Misc/String.h"
#include "Webber/Link.h"
#include "Webber/Progress.h"
#include "Webber/Static.h"
#include "Webber/Table.h"

namespace traktor::avalanche
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.OverviewPage", OverviewPage, wbr::Container)

OverviewPage::OverviewPage(const Monitor* monitor, const std::function< void(const std::wstring&) >& showNode)
:	m_monitor(monitor)
,	m_showNode(showNode)
{
	addChild(new wbr::Static(L"Network"))->setStyleClass(L"monitor_title");

	auto tiles = addChild(new wbr::Container());
	tiles->setStyleClass(L"monitor_tiles");
	m_nodes = tiles->addChild(new StatTile(L"Nodes"));
	m_blobs = tiles->addChild(new StatTile(L"Blobs"));
	m_storage = tiles->addChild(new StatTile(L"Stored data"));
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

	m_list = addChild(new wbr::Container());

	createRows({});
	refresh();
}

void OverviewPage::refresh()
{
	const RefArray< Node > nodes = m_monitor->getNodes();

	if (!std::equal(m_rows.begin(), m_rows.end(), nodes.begin(), nodes.end(), [](const Row& row, const Node* node) {
		return row.address == node->getAddress() && row.name == node->getName();
	}))
		createRows(nodes);

	uint32_t masterCount = 0;
	uint32_t onlineCount = 0;
	uint64_t blobCount = 0;
	uint64_t memoryUsage = 0;
	uint64_t connectionCount = 0;
	uint64_t evictionRate = 0;
	uint64_t getCount = 0;
	uint64_t putCount = 0;
	uint64_t minBlobSize = std::numeric_limits< uint64_t >::max();
	uint64_t maxBlobSize = 0;
	double getRate = 0.0;
	double getMissRate = 0.0;
	double putRate = 0.0;
	double putReplaceRate = 0.0;

	for (size_t i = 0; i < nodes.size(); ++i)
	{
		const Row& row = m_rows[i];
		const Node::Status status = nodes[i]->getStatus();

		row.role->setText(nodes[i]->isMaster() ? L"Master" : L"Slave");
		row.state->set(nodes[i]);

		if (nodes[i]->isMaster())
			++masterCount;

		if (status.state != Node::State::Online)
			continue;

		row.blobs->setText(formatCount(status.server.blobCount));
		row.storageBar->setPercent(status.server.getUsagePercent());
		row.storage->setText(formatSize(status.server.memoryUsage) + L" of " + formatSize(status.server.memoryBudget));
		row.connections->setText(formatCount(status.server.connectionCount));
		row.gets->setText(formatRate(status.getRate));
		row.getMisses->setText(formatRate(status.getMissRate));
		row.puts->setText(formatRate(status.putRate));
		row.putReplaces->setText(formatRate(status.putReplaceRate));
		row.evictions->setText(formatCount(status.evictionRate) + L" / min");

		++onlineCount;
		blobCount += status.server.blobCount;
		memoryUsage += status.server.memoryUsage;
		connectionCount += status.server.connectionCount;
		evictionRate += status.evictionRate;
		getCount += status.server.getCount;
		putCount += status.server.putCount;
		getRate += status.getRate;
		getMissRate += status.getMissRate;
		putRate += status.putRate;
		putReplaceRate += status.putReplaceRate;

		if (status.server.blobCount > 0)
		{
			minBlobSize = std::min(minBlobSize, status.server.minBlobSize);
			maxBlobSize = std::max(maxBlobSize, status.server.maxBlobSize);
		}
	}

	const size_t slaveCount = nodes.size() - masterCount;
	std::wstring roles = toString(masterCount) + (masterCount == 1 ? L" master, " : L" masters, ") + toString(slaveCount) + (slaveCount == 1 ? L" slave" : L" slaves");
	if (onlineCount < nodes.size())
		roles += L", " + toString(nodes.size() - onlineCount) + L" not online";

	m_nodes->set(formatCount(nodes.size()), roles);
	m_blobs->set(formatCount(blobCount), L"Sum of nodes, incl. copies");
	m_storage->set(formatSize(memoryUsage), L"Sum of nodes, incl. copies");
	m_connections->set(formatCount(connectionCount), L"Clients, peers and monitors");
	m_gets->set(formatRate(getRate), L"Last 5 seconds, incl. misses");
	m_getMisses->set(formatRate(getMissRate), L"Last 5 seconds");
	m_puts->set(formatRate(putRate), L"Last 5 seconds, incl. copies");
	m_putReplaces->set(formatRate(putReplaceRate), L"Last 5 seconds, incl. refused");
	m_evictions->set(formatCount(evictionRate) + L" / min", L"Blobs during last minute");
	m_totalGets->set(formatCount(getCount), L"Since start, incl. misses");
	m_totalPuts->set(formatCount(putCount), L"Since start, incl. copies");
	m_averageBlob->set(formatSize(blobCount > 0 ? memoryUsage / blobCount : 0), L"Size in all nodes");
	m_smallestBlob->set(formatSize(blobCount > 0 ? minBlobSize : 0), L"Size in all nodes");
	m_largestBlob->set(formatSize(maxBlobSize), L"Size in all nodes");
}

void OverviewPage::createRows(const RefArray< Node >& nodes)
{
	m_list->removeAllChildren();
	m_rows.clear();

	if (nodes.empty())
	{
		auto empty = m_list->addChild(new wbr::Container());
		empty->setStyleClass(L"monitor_card monitor_empty");
		empty->addChild(new wbr::Static(L"No Avalanche servers found"))->setStyleClass(L"monitor_card_title");
		empty->addChild(new wbr::Static(L"Servers on the local network appear here as soon as they are found."));
		return;
	}

	auto table = m_list->addChild(new wbr::Container());
	table->setStyleClass(L"monitor_card monitor_nodes");
	table->setLayout(new wbr::Table({ L"Node", L"Address", L"Role", L"Status", L"Storage", L"Blobs", L"Connections", L"Gets", L"Missed", L"Puts", L"Replacing", L"Evictions" }));

	for (auto node : nodes)
	{
		Row& row = m_rows.emplace_back();
		row.address = node->getAddress();
		row.name = node->getName();

		table->addChild(new wbr::Link(row.name))->clicked() += [this, address = row.address]() { m_showNode(address); };
		table->addChild(new wbr::Static(row.address));
		row.role = table->addChild(new wbr::Static(L""));
		row.state = table->addChild(new StateBadge());

		auto storage = table->addChild(new wbr::Container());
		storage->setStyleClass(L"monitor_storage");
		row.storageBar = storage->addChild(new wbr::Progress());
		row.storage = storage->addChild(new wbr::Static(L"\x2013"));

		row.blobs = table->addChild(new wbr::Static(L"\x2013"));
		row.connections = table->addChild(new wbr::Static(L"\x2013"));
		row.gets = table->addChild(new wbr::Static(L"\x2013"));
		row.getMisses = table->addChild(new wbr::Static(L"\x2013"));
		row.puts = table->addChild(new wbr::Static(L"\x2013"));
		row.putReplaces = table->addChild(new wbr::Static(L"\x2013"));
		row.evictions = table->addChild(new wbr::Static(L"\x2013"));
	}
}

}

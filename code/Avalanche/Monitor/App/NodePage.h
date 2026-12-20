/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <functional>
#include <string>
#include "Webber/Container.h"

namespace traktor::wbr
{

class Progress;
class Static;

}

namespace traktor::avalanche
{

class Monitor;
class StatTile;
class StateBadge;

/*! Detailed status of a single node.
 * \ingroup Avalanche
 */
class NodePage : public wbr::Container
{
	T_RTTI_CLASS;

public:
	/*! \param address Address of node, node may be missing on the network.
	 * \param showOverview Called when user leaves the page.
	 */
	explicit NodePage(const Monitor* monitor, const std::wstring& address, const std::function< void() >& showOverview);

	const std::wstring& getAddress() const { return m_address; }

	void refresh();

private:
	Ref< const Monitor > m_monitor;
	std::wstring m_address;
	Ref< wbr::Static > m_name;
	Ref< StateBadge > m_state;
	Ref< StatTile > m_blobs;
	Ref< StatTile > m_storage;
	Ref< wbr::Progress > m_storageBar;
	Ref< StatTile > m_connections;
	Ref< StatTile > m_gets;
	Ref< StatTile > m_getMisses;
	Ref< StatTile > m_puts;
	Ref< StatTile > m_putReplaces;
	Ref< StatTile > m_evictions;
	Ref< StatTile > m_totalGets;
	Ref< StatTile > m_totalPuts;
	Ref< StatTile > m_averageBlob;
	Ref< StatTile > m_smallestBlob;
	Ref< StatTile > m_largestBlob;
	Ref< wbr::Static > m_diskBlobs;
	Ref< wbr::Static > m_memoryBlobs;
	Ref< wbr::Static > m_memoryUsage;
	Ref< wbr::Static > m_memoryBudget;
	Ref< wbr::Static > m_evicted;
	Ref< wbr::Static > m_path;
	Ref< wbr::Static > m_role;
	Ref< wbr::Static > m_peers;
	Ref< wbr::Static > m_uptime;
	Ref< wbr::Static > m_system;
	Ref< wbr::Static > m_version;
	Ref< wbr::Static > m_instanceId;
};

}

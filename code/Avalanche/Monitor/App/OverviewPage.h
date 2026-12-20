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
#include <vector>
#include "Webber/Container.h"

namespace traktor::wbr
{

class Progress;
class Static;

}

namespace traktor::avalanche
{

class Monitor;
class Node;
class StatTile;
class StateBadge;

/*! Status of entire network and a list of all nodes.
 * \ingroup Avalanche
 */
class OverviewPage : public wbr::Container
{
	T_RTTI_CLASS;

public:
	/*! \param showNode Called with address of node selected by user. */
	explicit OverviewPage(const Monitor* monitor, const std::function< void(const std::wstring&) >& showNode);

	void refresh();

private:
	struct Row
	{
		std::wstring address;
		std::wstring name;
		Ref< wbr::Static > role;
		Ref< StateBadge > state;
		Ref< wbr::Static > blobs;
		Ref< wbr::Progress > storageBar;
		Ref< wbr::Static > storage;
		Ref< wbr::Static > connections;
		Ref< wbr::Static > gets;
		Ref< wbr::Static > getMisses;
		Ref< wbr::Static > puts;
		Ref< wbr::Static > putReplaces;
		Ref< wbr::Static > evictions;
	};

	Ref< const Monitor > m_monitor;
	std::function< void(const std::wstring&) > m_showNode;
	Ref< StatTile > m_nodes;
	Ref< StatTile > m_blobs;
	Ref< StatTile > m_storage;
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
	Ref< wbr::Container > m_list;
	std::vector< Row > m_rows;

	/*! Create one row for each node. */
	void createRows(const RefArray< Node >& nodes);
};

}

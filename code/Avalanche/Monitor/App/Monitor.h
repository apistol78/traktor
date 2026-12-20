/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Avalanche/Monitor/App/Node.h"
#include "Core/Object.h"
#include "Core/Ref.h"
#include "Core/RefArray.h"
#include "Core/Thread/Semaphore.h"

namespace traktor
{

class Thread;

}

namespace traktor::net
{

class DiscoveryManager;

}

namespace traktor::avalanche
{

/*! Keeps track of all servers on the network.
 * \ingroup Avalanche
 */
class Monitor : public Object
{
	T_RTTI_CLASS;

public:
	bool create();

	void destroy();

	/*! Get all nodes, masters first. */
	RefArray< Node > getNodes() const;

	/*! Get node from its address; null if there is no such node. */
	Ref< Node > getNode(const std::wstring& address) const;

private:
	Ref< net::DiscoveryManager > m_discoveryManager;
	Thread* m_thread = nullptr;
	RefArray< Node > m_nodes;
	mutable Semaphore m_nodesLock;

	void threadDiscover();
};

}

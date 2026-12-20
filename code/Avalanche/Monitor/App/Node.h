/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Avalanche/ServerStatus.h"
#include "Core/Guid.h"
#include "Core/Object.h"
#include "Core/Ref.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Thread/Semaphore.h"

namespace traktor
{

class Thread;

}

namespace traktor::net
{

class SocketAddressIPv4;

}

namespace traktor::avalanche
{

class Client;

/*! Server found on the network; its status is continuously requested from a separate thread.
 * \ingroup Avalanche
 */
class Node : public Object
{
	T_RTTI_CLASS;

public:
	enum class State
	{
		Online,
		NotResponding,
		Unsupported
	};

	struct Status
	{
		State state = State::NotResponding;
		ServerStatus server;			//!< Last received status.
		uint64_t evictionRate = 0;		//!< Number of blobs evicted during last minute.
		double getRate = 0.0;			//!< Get requests per second.
		double getMissRate = 0.0;		//!< Get requests per second which didn't return a blob.
		double putRate = 0.0;			//!< Received blobs per second.
		double putReplaceRate = 0.0;	//!< Put requests per second whose blob already existed.
	};

	/*! \param properties Properties published by the server. */
	explicit Node(const Guid& instanceId, const net::SocketAddressIPv4& address, const PropertyGroup* properties);

	virtual ~Node();

	const Guid& getInstanceId() const { return m_instanceId; }

	/*! Host and port of server. */
	const std::wstring& getAddress() const { return m_address; }

	const PropertyGroup* getProperties() const { return m_properties; }

	std::wstring getName() const;

	bool isMaster() const;

	Status getStatus() const;

private:
	Guid m_instanceId;
	std::wstring m_address;
	Ref< const PropertyGroup > m_properties;
	Ref< Client > m_client;
	Thread* m_thread = nullptr;
	Status m_status;
	mutable Semaphore m_statusLock;

	void threadStatus();
};

}

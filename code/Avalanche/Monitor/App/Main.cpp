/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#if defined(__LINUX__) || defined(__RPI__) || defined(__APPLE__)
#	include <signal.h>
#endif
#include <atomic>
#include "Avalanche/Monitor/App/Monitor.h"
#include "Avalanche/Monitor/App/MonitorApplication.h"
#include "Core/Log/Log.h"
#include "Core/Misc/CommandLine.h"
#include "Net/Network.h"
#include "Net/SocketAddressIPv4.h"
#include "Net/Http/HttpServer.h"
#include "Webber/HttpRequestListener.h"

using namespace traktor;

#if defined(T_STATIC)
extern "C" void __module__Traktor_Core();
#endif

std::atomic< bool > g_running = true;

#if defined(__LINUX__) || defined(__RPI__) || defined(__APPLE__)
void abortHandler(int s)
{
	g_running = false;
}
#endif

int main(int argc, const char** argv)
{
#if defined(T_STATIC)
	__module__Traktor_Core();
#endif

#if defined(__LINUX__) || defined(__RPI__) || defined(__APPLE__)
	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, abortHandler);
#endif

	const CommandLine cmdLine(argc, argv);

	int32_t port = 40080;
	if (cmdLine.hasOption('p', L"port"))
		port = cmdLine.getOption('p', L"port").getInteger();

	if (cmdLine.hasOption('h', L"help") || port <= 0)
	{
		log::info << L"Usage: Traktor.Avalanche.Monitor.App (options)" << Endl;
		log::info << L"    -p, --port             Port number of web server (default 40080)." << Endl;
		log::info << L"    -h, --help             Help" << Endl;
		return 0;
	}

	if (!net::Network::initialize())
	{
		log::error << L"Unable to initialize networking." << Endl;
		return 1;
	}

	Ref< avalanche::Monitor > monitor = new avalanche::Monitor();
	if (!monitor->create())
	{
		log::error << L"Unable to create monitor." << Endl;
		return 1;
	}

	Ref< net::HttpServer > server = new net::HttpServer();
	if (!server->create(net::SocketAddressIPv4((uint16_t)port)))
	{
		log::error << L"Unable to create web server on port " << port << L"." << Endl;
		return 1;
	}

	server->setRequestListener(new wbr::HttpRequestListener(
		[&]() -> Ref< wbr::IApplication > {
			return new avalanche::MonitorApplication(monitor);
		},
		false
	));

	log::info << L"Avalanche monitor running at http://localhost:" << port << L"/" << Endl;

	while (g_running)
		server->update(500);

	server->destroy();
	monitor->destroy();

	net::Network::finalize();

	log::info << L"Bye." << Endl;
	return 0;
}

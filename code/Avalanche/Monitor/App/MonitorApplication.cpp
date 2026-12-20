/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Avalanche/Monitor/App/Monitor.h"
#include "Avalanche/Monitor/App/MonitorApplication.h"
#include "Avalanche/Monitor/App/NodePage.h"
#include "Avalanche/Monitor/App/OverviewPage.h"
#include "Core/Io/MemoryStream.h"
#include "Core/Misc/String.h"
#include "Webber/Container.h"
#include "Webber/Image.h"
#include "Webber/Link.h"
#include "Webber/Ticker.h"

// Resources
#include "Resources/Logo.h"
#include "Resources/Monitor.h"

namespace traktor::avalanche
{
	namespace
	{

const int32_t c_refreshInterval = 2000;
const std::wstring c_nodeLocation = L"node/";

	}

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.MonitorApplication", MonitorApplication, wbr::IApplication)

MonitorApplication::MonitorApplication(const Monitor* monitor)
:	m_monitor(monitor)
{
}

bool MonitorApplication::create()
{
	m_root = new wbr::Container();
	m_root->setStyleClass(L"monitor");

	m_root->addChild(new wbr::Ticker(c_refreshInterval))->tick() += [this]() {
		if (m_nodePage)
			m_nodePage->refresh();
		else
			m_overviewPage->refresh();
	};

	auto topBar = m_root->addChild(new wbr::Container());
	topBar->setStyleClass(L"monitor_topbar");
	topBar->addChild(new wbr::Image(L"Logo.png", L"Traktor"))->setStyleClass(L"monitor_logo");
	topBar->addChild(new wbr::Link(L"Avalanche Monitor"))->clicked() += [this]() { showOverview(); };

	m_content = m_root->addChild(new wbr::Container());
	m_content->setStyleClass(L"monitor_content");

	showOverview();
	return true;
}

void MonitorApplication::destroy()
{
	m_nodePage = nullptr;
	m_overviewPage = nullptr;
	m_content = nullptr;
	m_root = nullptr;
}

wbr::Widget* MonitorApplication::getRootWidget() const
{
	return m_root;
}

std::wstring MonitorApplication::getStyleSheet() const
{
	return L"Monitor.css";
}

Ref< IStream > MonitorApplication::resolve(const std::wstring& uri) const
{
	if (uri == L"/Monitor.css")
		return new MemoryStream(c_ResourceMonitor, sizeof(c_ResourceMonitor));
	else if (uri == L"/Logo.png")
		return new MemoryStream(c_ResourceLogo, sizeof(c_ResourceLogo));
	else
		return nullptr;
}

std::wstring MonitorApplication::getLocation() const
{
	return m_nodePage ? c_nodeLocation + m_nodePage->getAddress() : L"";
}

void MonitorApplication::navigate(const std::wstring& location)
{
	if (startsWith(location, c_nodeLocation))
		showNode(location.substr(c_nodeLocation.length()));
	else
		showOverview();
}

void MonitorApplication::showOverview()
{
	m_nodePage = nullptr;
	m_overviewPage = new OverviewPage(m_monitor, [this](const std::wstring& address) { showNode(address); });
	m_content->removeAllChildren();
	m_content->addChild(m_overviewPage.ptr());
}

void MonitorApplication::showNode(const std::wstring& address)
{
	m_overviewPage = nullptr;
	m_nodePage = new NodePage(m_monitor, address, [this]() { showOverview(); });
	m_content->removeAllChildren();
	m_content->addChild(m_nodePage.ptr());
}

}

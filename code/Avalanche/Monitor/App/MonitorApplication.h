/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <string>
#include "Webber/IApplication.h"

namespace traktor::wbr
{

class Container;

}

namespace traktor::avalanche
{

class Monitor;
class NodePage;
class OverviewPage;

/*! Web application which shows status of the network.
 * \ingroup Avalanche
 */
class MonitorApplication : public wbr::IApplication
{
	T_RTTI_CLASS;

public:
	explicit MonitorApplication(const Monitor* monitor);

	virtual bool create() override final;

	virtual void destroy() override final;

	virtual wbr::Widget* getRootWidget() const override final;

	virtual std::wstring getStyleSheet() const override final;

	virtual Ref< IStream > resolve(const std::wstring& uri) const override final;

	virtual std::wstring getLocation() const override final;

	virtual void navigate(const std::wstring& location) override final;

private:
	Ref< const Monitor > m_monitor;
	Ref< wbr::Container > m_root;
	Ref< wbr::Container > m_content;
	Ref< OverviewPage > m_overviewPage;
	Ref< NodePage > m_nodePage;	//!< Null when overview is shown.

	void showOverview();

	void showNode(const std::wstring& address);
};

}

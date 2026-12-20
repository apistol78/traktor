/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Webber/Event.h"
#include "Webber/Widget.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_WEBBER_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::wbr
{

/*! Invisible widget which raises an event when the page is loaded and then at an interval.
 * \ingroup Webber
 */
class T_DLLCLASS Ticker : public Widget
{
	T_RTTI_CLASS;

public:
	/*! \param interval Time between events, in milliseconds. */
	explicit Ticker(int32_t interval);

	virtual void build(html::Element* parent) const override final;

	virtual void consume(int32_t senderId, int32_t action) override final;

	Event& tick();

private:
	int32_t m_interval;
	Event m_tick;
};

}

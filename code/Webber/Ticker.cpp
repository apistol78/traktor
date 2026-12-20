/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Misc/String.h"
#include "Html/Element.h"
#include "Webber/Ticker.h"

namespace traktor::wbr
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.wbr.Ticker", Ticker, Widget)

Ticker::Ticker(int32_t interval)
:	m_interval(interval)
{
}

void Ticker::build(html::Element* parent) const
{
	auto ediv = createElement(L"div", L"wtk_ticker", parent);
	ediv->setAttribute(L"data-interval", toString(m_interval));
}

void Ticker::consume(int32_t senderId, int32_t action)
{
	if (senderId == getId())
		m_tick.raise();
}

Event& Ticker::tick()
{
	return m_tick;
}

}

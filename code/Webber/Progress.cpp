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
#include "Webber/Progress.h"

namespace traktor::wbr
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.wbr.Progress", Progress, Widget)

void Progress::setPercent(int32_t percent)
{
	m_percent = percent;
}

void Progress::build(html::Element* parent) const
{
	auto eprogress = createElement(L"progress", L"wtk_progress", parent);
	eprogress->setAttribute(L"max", L"100");
	eprogress->setAttribute(L"value", toString(m_percent));
}

}

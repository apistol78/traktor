/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Avalanche/Monitor/App/StatTile.h"
#include "Webber/Static.h"

namespace traktor::avalanche
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.StatTile", StatTile, wbr::Container)

StatTile::StatTile(const std::wstring& caption)
{
	setStyleClass(L"monitor_tile");
	addChild(new wbr::Static(caption))->setStyleClass(L"monitor_tile_caption");
	m_value = addChild(new wbr::Static(L"\x2013"));
	m_value->setStyleClass(L"monitor_tile_value");
	m_hint = addChild(new wbr::Static(L""));
	m_hint->setStyleClass(L"monitor_tile_hint");
}

void StatTile::set(const std::wstring& value, const std::wstring& hint)
{
	m_value->setText(value);
	m_hint->setText(hint);
}

}

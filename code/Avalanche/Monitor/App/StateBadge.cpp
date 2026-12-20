/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Avalanche/Monitor/App/Node.h"
#include "Avalanche/Monitor/App/StateBadge.h"
#include "Webber/Static.h"

namespace traktor::avalanche
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.avalanche.StateBadge", StateBadge, wbr::Container)

StateBadge::StateBadge()
{
	m_state = addChild(new wbr::Static(L""));
}

void StateBadge::set(const Node* node)
{
	if (!node)
	{
		m_state->setText(L"Offline");
		m_state->setStyleClass(L"monitor_badge monitor_offline");
		return;
	}

	switch (node->getStatus().state)
	{
	case Node::State::Online:
		m_state->setText(L"Online");
		m_state->setStyleClass(L"monitor_badge monitor_online");
		break;

	case Node::State::NotResponding:
		m_state->setText(L"Not responding");
		m_state->setStyleClass(L"monitor_badge monitor_not_responding");
		break;

	case Node::State::Unsupported:
		m_state->setText(L"Unsupported version");
		m_state->setStyleClass(L"monitor_badge monitor_unsupported");
		break;
	}
}

}

/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Webber/Container.h"

namespace traktor::wbr
{

class Static;

}

namespace traktor::avalanche
{

class Node;

/*! State of a node, as text and color.
 * \ingroup Avalanche
 */
class StateBadge : public wbr::Container
{
	T_RTTI_CLASS;

public:
	StateBadge();

	/*! \param node Node to show state of, null if node isn't on the network. */
	void set(const Node* node);

private:
	Ref< wbr::Static > m_state;
};

}

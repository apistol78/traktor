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

/*! Caption, large value and a hint which explains the value.
 * \ingroup Avalanche
 */
class StatTile : public wbr::Container
{
	T_RTTI_CLASS;

public:
	explicit StatTile(const std::wstring& caption);

	void set(const std::wstring& value, const std::wstring& hint);

private:
	Ref< wbr::Static > m_value;
	Ref< wbr::Static > m_hint;
};

}

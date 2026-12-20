/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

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

/*! Progress bar.
 * \ingroup Webber
 */
class T_DLLCLASS Progress : public Widget
{
	T_RTTI_CLASS;

public:
	/*! \param percent Filled part of the bar, 0 to 100. */
	void setPercent(int32_t percent);

	virtual void build(html::Element* parent) const override final;

private:
	int32_t m_percent = 0;
};

}

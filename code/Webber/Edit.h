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

/*! Single-line text input.
 * \ingroup Webber
 */
class T_DLLCLASS Edit : public Widget
{
	T_RTTI_CLASS;

public:
	void setText(const std::wstring& text);

	const std::wstring& getText() const;

	/*! Hide typed text; text is never written back to the client. */
	void setPassword(bool password);

	virtual void build(html::Element* parent) const override final;

	virtual void consumeValues(const std::map< int32_t, std::wstring >& values) override final;

private:
	std::wstring m_text;
	bool m_password = false;
};

}

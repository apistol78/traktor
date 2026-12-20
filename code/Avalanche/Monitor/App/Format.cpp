/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Avalanche/Monitor/App/Format.h"
#include "Core/Misc/String.h"

namespace traktor::avalanche
{

std::wstring formatCount(uint64_t count)
{
	std::wstring text = toString(count);
	for (int32_t i = (int32_t)text.length() - 3; i > 0; i -= 3)
		text.insert(i, L",");
	return text;
}

std::wstring formatRate(double rate)
{
	return (rate < 10.0 ? toString(rate, 1) : formatCount((uint64_t)(rate + 0.5))) + L" / s";
}

std::wstring formatSize(uint64_t size)
{
	const wchar_t* c_units[] = { L" B", L" KiB", L" MiB", L" GiB", L" TiB" };
	double value = (double)size;
	int32_t unit = 0;
	while (value >= 1024.0 && unit < 4)
	{
		value /= 1024.0;
		++unit;
	}
	return toString(value, unit > 0 ? 1 : 0) + c_units[unit];
}

std::wstring formatDuration(uint64_t seconds)
{
	const uint64_t minutes = seconds / 60;
	const uint64_t hours = minutes / 60;
	const uint64_t days = hours / 24;
	if (days > 0)
		return toString(days) + L" d " + toString(hours % 24) + L" h";
	else if (hours > 0)
		return toString(hours) + L" h " + toString(minutes % 60) + L" min";
	else if (minutes > 0)
		return toString(minutes) + L" min " + toString(seconds % 60) + L" s";
	else
		return toString(seconds) + L" s";
}

}

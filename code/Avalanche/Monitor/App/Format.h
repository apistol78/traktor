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
#include "Core/Config.h"

namespace traktor::avalanche
{

/*! Number with thousands separated, such as "12,345". */
std::wstring formatCount(uint64_t count);

/*! Number of requests per second, such as "0.4 / s". */
std::wstring formatRate(double rate);

/*! Size with largest suitable unit, such as "3.4 GiB". */
std::wstring formatSize(uint64_t size);

/*! Duration with its two largest units, such as "3 d 4 h". */
std::wstring formatDuration(uint64_t seconds);

}

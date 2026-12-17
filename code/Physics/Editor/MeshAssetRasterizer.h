/*
 * TRAKTOR
 * Copyright (c) 2023-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Object.h"

namespace traktor::drawing
{

class Image;

}

namespace traktor::model
{

class Model;

}

namespace traktor::physics
{

class MeshAssetRasterizer : public Object
{
	T_RTTI_CLASS;

public:
	bool generate(const model::Model* model, drawing::Image* outImage) const;
};

}

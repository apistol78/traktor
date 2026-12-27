/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/RearrangeHeightfield.h"

#include "Core/Containers/AlignedVector.h"
#include "Core/Log/Log.h"
#include "Core/Math/MathUtils.h"
#include "Core/RefArray.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/EditLayer.h"
#include "Heightfield/Editor/EditLayerData.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"

#include <algorithm>

namespace traktor::hf
{
namespace
{

//! Two samples which are filtered into a new sample along one axis; samples are cell centered.
struct Filter
{
	int32_t s0;
	int32_t s1;
	float f;

	explicit Filter(int32_t sample, int32_t offset, double scale, int32_t size)
	{
		const double u = clamp((sample + 0.5) * scale - 0.5 + offset, 0.0, (double)(size - 1));
		s0 = (int32_t)u;
		s1 = std::min(s0 + 1, size - 1);
		f = (float)(u - s0);
	}

	int32_t nearest() const { return (f < 0.5f) ? s0 : s1; }
};

float filter(const float* v, const Filter& fx, const Filter& fz)
{
	return lerp(lerp(v[0], v[1], fx.f), lerp(v[2], v[3], fx.f), fz.f);
}

void copyEditLayer(const EditLayerData* source, int32_t sourceSize, EditLayerData* target, int32_t size, int32_t offsetX, int32_t offsetZ, double scale)
{
	const VirtualHeightfield* from = source->getSamples();
	for (int32_t z = 0; z < size; ++z)
	{
		const Filter fz(z, offsetZ, scale, sourceSize);
		for (int32_t x = 0; x < size; ++x)
		{
			const Filter fx(x, offsetX, scale, sourceSize);
			const int32_t nx = fx.nearest();
			const int32_t nz = fz.nearest();
			if (!from->haveSamples(nx, nz))
				continue;

			const int32_t sx[] = { fx.s0, fx.s1, fx.s0, fx.s1 };
			const int32_t sz[] = { fz.s0, fz.s0, fz.s1, fz.s1 };
			float v[4];

			for (int32_t i = 0; i < 4; ++i)
				v[i] = source->getMask(sx[i], sz[i]);
			target->setMask(x, z, (uint16_t)(filter(v, fx, fz) + 0.5f));

			VirtualHeightfield* to = target->paint(x, z);
			for (int32_t i = 0; i < 4; ++i)
				v[i] = from->getGridHeightNearest(sx[i], sz[i]);
			to->setGridHeight(x, z, filter(v, fx, fz));
			to->setGridCut(x, z, from->getGridCut(nx, nz));

			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
			{
				if (!from->haveGridAttribute(nx, nz, a))
					continue;
				for (int32_t i = 0; i < 4; ++i)
					v[i] = from->getGridAttributeDensity(sx[i], sz[i], a);
				to->setGridAttribute(x, z, a, (uint8_t)(filter(v, fx, fz) + 0.5f));
			}

			if (from->haveGridMaterials(nx, nz))
			{
				float w[4][Heightfield::MaxMaterials];
				float weights[Heightfield::MaxMaterials];
				for (int32_t i = 0; i < 4; ++i)
					from->getGridMaterials(sx[i], sz[i], w[i]);
				for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
					weights[i] = lerp(lerp(w[0][i], w[1][i], fx.f), lerp(w[2][i], w[3][i], fx.f), fz.f);
				to->setGridMaterials(x, z, weights);
			}

			if (from->haveGridColor(nx, nz))
			{
				const Color4f c0 = lerp(from->getGridColor(sx[0], sz[0]), from->getGridColor(sx[1], sz[1]), Scalar(fx.f));
				const Color4f c1 = lerp(from->getGridColor(sx[2], sz[2]), from->getGridColor(sx[3], sz[3]), Scalar(fx.f));
				to->setGridColor(x, z, lerp(c0, c1, Scalar(fz.f)));
			}
		}
	}
}

void copyMask(const LayerMask* source, int32_t sourceSize, LayerMask* target, int32_t size, int32_t offsetX, int32_t offsetZ, double scale)
{
	for (int32_t z = 0; z < size; ++z)
	{
		const Filter fz(z, offsetZ, scale, sourceSize);
		for (int32_t x = 0; x < size; ++x)
		{
			const Filter fx(x, offsetX, scale, sourceSize);
			if (!source->haveMask(fx.nearest(), fz.nearest()))
				continue;

			const float v[] = {
				(float)source->get(fx.s0, fz.s0),
				(float)source->get(fx.s1, fz.s0),
				(float)source->get(fx.s0, fz.s1),
				(float)source->get(fx.s1, fz.s1)
			};
			target->set(x, z, (uint16_t)(filter(v, fx, fz) + 0.5f));
		}
	}
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.RearrangeHeightfield", RearrangeHeightfield, Object)

bool RearrangeHeightfield::rearrange(db::Instance* instance, const HeightfieldAsset* asset, int32_t tileCount, int32_t tileSize, int32_t offsetX, int32_t offsetZ, double scale) const
{
	const VirtualHeightfield source(instance, asset);
	VirtualHeightfield target(instance, asset, tileCount, tileSize);
	if (source.getSize() <= 0)
	{
		log::error << L"Unable to rearrange heightfield; layers has never been evaluated." << Endl;
		return false;
	}

	// All data is copied before any is written, since both are stored under same names.
	RefArray< EditLayerData > data;
	RefArray< LayerMask > masks;
	for (const HeightfieldAssetLayer* layer : asset->getLayers())
	{
		if (is_a< EditLayer >(layer))
		{
			const EditLayerData sourceData(&source, layer->getId());
			data.push_back(new EditLayerData(&target, layer->getId(), true));
			copyEditLayer(&sourceData, source.getSize(), data.back(), target.getSize(), offsetX, offsetZ, scale);
		}
		else
		{
			const LayerMask sourceMask(&source, layer->getId());
			masks.push_back(new LayerMask(&target, layer->getId(), true));
			copyMask(&sourceMask, source.getSize(), masks.back(), target.getSize(), offsetX, offsetZ, scale);
		}
	}

	if (!instance->removeAllData())
		return false;
	for (auto it : data)
		if (!it->save())
			return false;
	for (auto it : masks)
		if (!it->save())
			return false;

	asset->evaluate(&target);
	return target.save();
}

}

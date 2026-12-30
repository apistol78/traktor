/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Core/Math/Vector4.h"
#include "Core/Ref.h"
#include "Core/Serialization/ISerializable.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_HEIGHTFIELD_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::db
{

class Instance;

}

namespace traktor::hf
{

class HeightfieldAsset;
class VirtualHeightfield;

/*! Layer of heightfield asset.
 * \ingroup Heightfield
 *
 * Layers are evaluated bottom first, each layer modify output of layer below it.
 * A layer is its settings only; what else it need, such as a mask, it keep as data channels
 * of its own, named by its identifier, in instance of heightfield.
 */
class T_DLLCLASS HeightfieldAssetLayer : public ISerializable
{
	T_RTTI_CLASS;

public:
	HeightfieldAssetLayer() = default;

	explicit HeightfieldAssetLayer(const std::wstring& name);

	/*! Apply layer.
	 *
	 * \param inoutHeightfield Output of layers below this layer; replaced, in its region, by output of this layer.
	 */
	virtual void apply(const db::Instance* assetInstance, const HeightfieldAsset* asset, VirtualHeightfield* inoutHeightfield) const = 0;

	virtual void serialize(ISerializer& s) override;

	//! Unique identifier, names data channels of layer; never reused.
	int32_t getId() const { return m_id; }

	void setName(const std::wstring& name) { m_name = name; }

	const std::wstring& getName() const { return m_name; }

private:
	friend class HeightfieldAsset;

	int32_t m_id = 0;
	std::wstring m_name;
};

}

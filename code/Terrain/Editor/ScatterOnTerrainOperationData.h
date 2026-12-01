/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Resource/Id.h"
#include "Scene/Editor/ISceneOperationData.h"

#include <string>

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_TERRAIN_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::world
{

class EntityData;

}

namespace traktor::terrain
{

/*! Operation data for scattering instances of an entity over terrain, by density of a heightfield attribute.
 * \ingroup Terrain
 *
 * Must be placed before operations which should include scattered entities, such as align to terrain.
 */
class T_DLLCLASS ScatterOnTerrainOperationData : public scene::ISceneOperationData
{
	T_RTTI_CLASS;

public:
	//! Entity which is scattered.
	const resource::Id< world::EntityData >& getEntity() const { return m_entity; }

	//! Number of entities scattered over entire terrain.
	int32_t getCount() const { return m_count; }

	//! Heightfield attribute which density control where entities are scattered.
	int32_t getAttribute() const { return m_attribute; }

	//! Name of layer which entities are added to; created if not in scene.
	const std::wstring& getLayer() const { return m_layer; }

	//! Minimum distance between scattered entities, and to entities already in layer.
	float getSpacing() const { return m_spacing; }

	virtual void serialize(ISerializer& s) override final;

private:
	resource::Id< world::EntityData > m_entity;
	int32_t m_count = 1000;
	int32_t m_attribute = 0;
	std::wstring m_layer = L"Trees";
	float m_spacing = 4.0f;
};

}

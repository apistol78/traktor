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
#include "Core/RefArray.h"
#include "Resource/Id.h"
#include "Scene/Editor/ISceneOperationData.h"
#include "World/Entity/PropertyEntityReference.h"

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

/*! Operation data for scattering instances of entities over terrain, by density of heightfield attributes.
 * \ingroup Terrain
 *
 * Layers of same target layer are scattered together so their entities mix; target layers are scattered in order of
 * their first layer and entities keep their space from entities scattered into earlier target layers.
 * Must be placed before operations which should include scattered entities, such as align to terrain.
 */
class T_DLLCLASS ScatterOnTerrainOperationData : public scene::ISceneOperationData
{
	T_RTTI_CLASS;

public:
	/*! Entity scattered into a scene layer. */
	struct Layer
	{
		resource::Id< world::EntityData > entity;			//!< Entity which is scattered.
		int32_t count = 1000;								//!< Maximum number of entities scattered over entire terrain.
		int32_t attribute = 0;								//!< Heightfield attribute; density of one scatter entities as dense as spacing allow, lower density proportionally fewer.
		Ref< world::PropertyEntityReference > targetLayer;	//!< Scene layer which entities are added to.
		float spacing = 4.0f;								//!< Minimum distance between entities, and to entities already in target layer; entities of different layers keep average of their spacings.

		void serialize(ISerializer& s);
	};

	const AlignedVector< Layer >& getLayers() const { return m_layers; }

	/*! Scene layers whose entities' bounding boxes are kept free from scattered entities. */
	const RefArray< world::PropertyEntityReference >& getAvoidLayers() const { return m_avoidLayers; }

	virtual void serialize(ISerializer& s) override final;

private:
	AlignedVector< Layer > m_layers;
	RefArray< world::PropertyEntityReference > m_avoidLayers;
};

}

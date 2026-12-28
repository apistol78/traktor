/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/SceneAsset.h"

#include "Core/Serialization/AttributePrivate.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/MemberComposite.h"
#include "Core/Serialization/MemberRef.h"
#include "Core/Serialization/MemberRefArray.h"
#include "Core/Serialization/MemberSmallMap.h"
#include "Render/ITexture.h"
#include "Resource/Member.h"
#include "Scene/Editor/ISceneOperationData.h"
#include "Scene/Scene.h"
#include "World/EntityData.h"
#include "World/IWorldComponentData.h"
#include "World/WorldRenderSettings.h"

namespace traktor::scene
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.scene.SceneAsset", 10, SceneAsset, ISerializable)

SceneAsset::SceneAsset()
:	m_worldRenderSettings(new world::WorldRenderSettings())
{
}

void SceneAsset::setWorldRenderSettings(world::WorldRenderSettings* worldRenderSettings)
{
	m_worldRenderSettings = worldRenderSettings;
}

Ref< world::WorldRenderSettings > SceneAsset::getWorldRenderSettings() const
{
	return m_worldRenderSettings;
}

void SceneAsset::setWorldComponent(world::IWorldComponentData* worldComponent)
{
	for (auto component : m_worldComponents)
	{
		if (is_type_a(type_of(worldComponent), type_of(component)))
		{
			component = worldComponent;
			return;
		}
	}
	m_worldComponents.push_back(worldComponent);
}

void SceneAsset::setWorldComponents(const RefArray< world::IWorldComponentData >& worldComponents)
{
	m_worldComponents = worldComponents;
}

const RefArray< world::IWorldComponentData >& SceneAsset::getWorldComponents() const
{
	return m_worldComponents;
}

world::IWorldComponentData* SceneAsset::getWorldComponent(const TypeInfo& componentType) const
{
	for (auto component : m_worldComponents)
	{
		if (is_type_a(componentType, type_of(component)))
			return component;
	}
	return nullptr;
}

void SceneAsset::setLayers(const RefArray< world::EntityData >& layers)
{
	m_layers = layers;
}

const RefArray< world::EntityData >& SceneAsset::getLayers() const
{
	return m_layers;
}

void SceneAsset::setOperationData(const RefArray< ISceneOperationData >& operationData)
{
	m_operationData = operationData;
}

const RefArray< ISceneOperationData >& SceneAsset::getOperationData() const
{
	return m_operationData;
}

ISceneOperationData* SceneAsset::getOperationData(const TypeInfo& operationDataType) const
{
	for (auto operationData : m_operationData)
	{
		if (is_type_a(operationDataType, type_of(operationData)))
			return operationData;
	}
	return nullptr;	
}

void SceneAsset::serialize(ISerializer& s)
{
	T_FATAL_ASSERT (s.getVersion< SceneAsset >() >= 10);

	s >> MemberRef< world::WorldRenderSettings >(L"worldRenderSettings", m_worldRenderSettings);
	s >> MemberRefArray< world::IWorldComponentData >(L"worldComponents", m_worldComponents);
	s >> MemberRefArray< world::EntityData >(L"layers", m_layers, AttributePrivate());
	s >> MemberRefArray< ISceneOperationData >(L"operationData", m_operationData);
}

}

/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Entity/WorldEntityFactory.h"

#include "Core/Misc/ObjectStore.h"
#include "Core/Serialization/DeepClone.h"
#include "Render/Image2/ImageGraph.h"
#include "Render/IRenderSystem.h"
#include "Render/ITexture.h"
#include "Render/Shader.h"
#include "Resource/IResourceManager.h"
#include "World/Entity.h"
#include "World/Entity/BillboardComponent.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/Entity/CameraComponent.h"
#include "World/Entity/CameraComponentData.h"
#include "World/Entity/ColorCorrectionComponent.h"
#include "World/Entity/ColorCorrectionComponentData.h"
#include "World/Entity/ComputeTexture.h"
#include "World/Entity/ComputeTextureComponent.h"
#include "World/Entity/ComputeTextureComponentData.h"
#include "World/Entity/DecalComponent.h"
#include "World/Entity/DecalComponentData.h"
#include "World/Entity/DecalEvent.h"
#include "World/Entity/DecalEventData.h"
#include "World/Entity/DisplacementEntityComponent.h"
#include "World/Entity/DisplacementEntityComponentData.h"
#include "World/Entity/DisplacementWorldComponent.h"
#include "World/Entity/DisplacementWorldComponentData.h"
#include "World/Entity/EntityStreamingComponent.h"
#include "World/Entity/EntityStreamingComponentData.h"
#include "World/Entity/EventSetComponent.h"
#include "World/Entity/EventSetComponentData.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/FacadeComponent.h"
#include "World/Entity/FacadeComponentData.h"
#include "World/Entity/FogComponent.h"
#include "World/Entity/FogComponentData.h"
#include "World/Entity/GroupComponent.h"
#include "World/Entity/GroupComponentData.h"
#include "World/Entity/IrradianceGridComponent.h"
#include "World/Entity/IrradianceGridComponentData.h"
#include "World/Entity/LightComponent.h"
#include "World/Entity/LightComponentData.h"
#include "World/Entity/PathComponent.h"
#include "World/Entity/PathComponentData.h"
#include "World/Entity/PersistentIdComponent.h"
#include "World/Entity/PersistentIdComponentData.h"
#include "World/Entity/PostProcessComponent.h"
#include "World/Entity/PostProcessComponentData.h"
#include "World/Entity/ProbeComponent.h"
#include "World/Entity/ProbeComponentData.h"
#include "World/Entity/ScriptComponent.h"
#include "World/Entity/ScriptComponentData.h"
#include "World/Entity/ScriptEvent.h"
#include "World/Entity/ScriptEventData.h"
#include "World/Entity/VolumeComponent.h"
#include "World/Entity/VolumeComponentData.h"
#include "World/EntityData.h"
#include "World/IEntityBuilder.h"
#include "World/IrradianceGrid.h"

namespace traktor::world
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.world.WorldEntityFactory", 0, WorldEntityFactory, AbstractEntityFactory)

WorldEntityFactory::WorldEntityFactory(bool editor)
	: m_editor(editor)
{
}

bool WorldEntityFactory::initialize(const ObjectStore& objectStore)
{
	m_resourceManager = objectStore.get< resource::IResourceManager >();
	m_renderSystem = objectStore.get< render::IRenderSystem >();
	return true;
}

const TypeInfoSet WorldEntityFactory::getEntityTypes() const
{
	return makeTypeInfoSet<
		EntityData,
		ExternalEntityData >();
}

const TypeInfoSet WorldEntityFactory::getEntityEventTypes() const
{
	return makeTypeInfoSet< DecalEventData, ScriptEventData >();
}

const TypeInfoSet WorldEntityFactory::getEntityComponentTypes() const
{
	TypeInfoSet typeSet;
	typeSet.insert< BillboardComponentData >();
	typeSet.insert< CameraComponentData >();
	typeSet.insert< DecalComponentData >();
	typeSet.insert< DisplacementEntityComponentData >();
	typeSet.insert< EventSetComponentData >();
	typeSet.insert< FacadeComponentData >();
	typeSet.insert< GroupComponentData >();
	typeSet.insert< LightComponentData >();
	typeSet.insert< PathComponentData >();
	typeSet.insert< PersistentIdComponentData >();
	typeSet.insert< ProbeComponentData >();
	typeSet.insert< ScriptComponentData >();
	typeSet.insert< VolumeComponentData >();
	return typeSet;
}

const TypeInfoSet WorldEntityFactory::getWorldComponentTypes() const
{
	TypeInfoSet typeSet;
	typeSet.insert< ColorCorrectionComponentData >();
	typeSet.insert< ComputeTextureComponentData >();
	typeSet.insert< DisplacementWorldComponentData >();
	typeSet.insert< EntityStreamingComponentData >();
	typeSet.insert< FogComponentData >();
	typeSet.insert< IrradianceGridComponentData >();
	typeSet.insert< PostProcessComponentData >();
	return typeSet;
}

Ref< Entity > WorldEntityFactory::createEntity(const IEntityBuilder* builder, const EntityData& entityData) const
{
	if (auto externalEntityData = dynamic_type_cast< const ExternalEntityData* >(&entityData))
	{
		resource::Proxy< EntityData > resolvedEntityData;
		if (!m_resourceManager->bind(externalEntityData->getEntityData(), resolvedEntityData))
			return nullptr;

		Ref< EntityData > mutableEntityData = DeepClone(resolvedEntityData.getResource()).create< EntityData >();
		if (!mutableEntityData)
			return nullptr;

		mutableEntityData->setId(externalEntityData->getId());
		mutableEntityData->setName(externalEntityData->getName());
		mutableEntityData->setTransform(externalEntityData->getTransform());
		mutableEntityData->setState(externalEntityData->getState(), EntityState::All);

		// Override component data.
		for (auto componentData : entityData.getComponents())
		{
			// Groups are merged and not replaced if group also exist in resolved entity.
			if (const world::GroupComponentData* externalGroupComponentData = dynamic_type_cast< const world::GroupComponentData* >(componentData))
			{
				world::GroupComponentData* resolvedGroupComponentData = mutableEntityData->getComponent< world::GroupComponentData >();
				if (resolvedGroupComponentData)
				{
					for (auto externalEntityData : externalGroupComponentData->getEntityData())
						resolvedGroupComponentData->addEntityData(externalEntityData);
					continue;
				}
			}

			// Not group or other kind of component; replace in resolved if already existing.
			mutableEntityData->setComponent(componentData);
		}

		return builder->create(mutableEntityData);
	}
	else
	{
		// Sort component data so they get added in expected order.
		RefArray< IEntityComponentData > componentDatas = entityData.getComponents();
		componentDatas.sort([](IEntityComponentData* lh, IEntityComponentData* rh) {
			return lh->getOrdinal() < rh->getOrdinal();
		});

		// Instantiate all components.
		RefArray< IEntityComponent > components;
		for (auto componentData : componentDatas)
		{
			if (!componentData)
				continue;

			Ref< IEntityComponent > component = builder->create(componentData);
			if (!component)
			{
				if (!m_editor)
					return nullptr;
				else
					continue;
			}

			components.push_back(component);
		}

		// Create entity and attach all components to it.
		return new Entity(
			entityData.getId(),
			entityData.getName(),
			entityData.getTransform(),
			entityData.getState(),
			components);
	}
	return nullptr;
}

Ref< IEntityEvent > WorldEntityFactory::createEntityEvent(const IEntityBuilder* builder, const IEntityEventData& entityEventData) const
{
	if (auto decalData = dynamic_type_cast< const DecalEventData* >(&entityEventData))
	{
		Ref< DecalEvent > decal = new DecalEvent();

		decal->m_size = decalData->getSize();
		decal->m_thickness = decalData->getThickness();
		decal->m_alpha = decalData->getAlpha();
		decal->m_cullDistance = decalData->getCullDistance();

		if (m_resourceManager->bind(decalData->getShader(), decal->m_shader))
			return decal;
	}

	if (auto scriptEventData = dynamic_type_cast< const ScriptEventData* >(&entityEventData))
		return new ScriptEvent(scriptEventData->getMethod());

	return nullptr;
}

Ref< IEntityComponent > WorldEntityFactory::createEntityComponent(const IEntityBuilder* builder, const IEntityComponentData& entityComponentData) const
{
	if (auto billboardComponentData = dynamic_type_cast< const BillboardComponentData* >(&entityComponentData))
	{
		resource::Proxy< render::Shader > shader;
		if (!m_resourceManager->bind(billboardComponentData->getShader(), shader))
			return nullptr;

		resource::Proxy< render::ITexture > albedoTexture;
		if (!m_resourceManager->bind(billboardComponentData->getAlbedoTexture(), albedoTexture))
			return nullptr;

		resource::Proxy< render::ITexture > normalTexture;
		if (!m_resourceManager->bind(billboardComponentData->getNormalTexture(), normalTexture))
			return nullptr;

		resource::Proxy< render::ITexture > depthTexture;
		if (!billboardComponentData->getDepthTexture().isNull() && !m_resourceManager->bind(billboardComponentData->getDepthTexture(), depthTexture))
			return nullptr;

		return new BillboardComponent(
			shader,
			albedoTexture,
			normalTexture,
			depthTexture,
			billboardComponentData->getAngles(),
			billboardComponentData->getElevations(),
			billboardComponentData->getElevationFrom(),
			billboardComponentData->getElevationTo(),
			billboardComponentData->getSize(),
			billboardComponentData->getOffset(),
			billboardComponentData->getInstances());
	}

	if (auto cameraComponentData = dynamic_type_cast< const CameraComponentData* >(&entityComponentData))
		return new CameraComponent(cameraComponentData);

	if (auto decalComponentData = dynamic_type_cast< const DecalComponentData* >(&entityComponentData))
	{
		resource::Proxy< render::Shader > shader;
		if (!m_resourceManager->bind(decalComponentData->getShader(), shader))
			return nullptr;

		Ref< DecalComponent > decalComponent = new DecalComponent(
			decalComponentData->getSize(),
			decalComponentData->getThickness(),
			decalComponentData->getAlpha(),
			decalComponentData->getCullDistance(),
			shader);

		return decalComponent;
	}

	if (auto displacementComponentData = dynamic_type_cast< const DisplacementEntityComponentData* >(&entityComponentData))
		return displacementComponentData->createComponent();

	if (auto eventSetComponentData = dynamic_type_cast< const EventSetComponentData* >(&entityComponentData))
		return eventSetComponentData->createComponent(builder);

	if (auto facadeComponentData = dynamic_type_cast< const FacadeComponentData* >(&entityComponentData))
		return new FacadeComponent(facadeComponentData->getShow());

	if (auto groupComponentData = dynamic_type_cast< const GroupComponentData* >(&entityComponentData))
	{
		Ref< GroupComponent > groupComponent = new GroupComponent();
		for (auto entityData : groupComponentData->getEntityData())
		{
			Ref< Entity > childEntity = builder->create(entityData);
			if (childEntity)
				groupComponent->addEntity(childEntity);
		}
		return groupComponent;
	}

	if (auto lightComponentData = dynamic_type_cast< const LightComponentData* >(&entityComponentData))
		return new LightComponent(
			lightComponentData->getLightType(),
			lightComponentData->getColor() * Scalar(lightComponentData->getIntensity()),
			lightComponentData->getCastShadow(),
			lightComponentData->getNearRange(),
			lightComponentData->getFarRange(),
			lightComponentData->getRadius(),
			lightComponentData->getFlickerAmount(),
			lightComponentData->getFlickerFilter());

	if (auto pathComponentData = dynamic_type_cast< const PathComponentData* >(&entityComponentData))
		return new PathComponent(
			pathComponentData->getPath());

	if (auto persistentIdComponentData = dynamic_type_cast< const PersistentIdComponentData* >(&entityComponentData))
		return new PersistentIdComponent(
			persistentIdComponentData->getId());

	if (auto probeComponentData = dynamic_type_cast< const ProbeComponentData* >(&entityComponentData))
	{
		resource::Proxy< render::ITexture > texture;
		bool dirty = false;

		if (probeComponentData->getTexture())
		{
			if (!m_resourceManager->bind(probeComponentData->getTexture(), texture))
				return nullptr;
		}
		else
		{
			render::CubeTextureCreateDesc ctcd;
#if !defined(__ANDROID__) && !defined(__IOS__)
			ctcd.side = 1024;
#else
			ctcd.side = 256;
#endif
			ctcd.mipCount = (int32_t)(log2(ctcd.side) + 1.0f);
#if !defined(__ANDROID__)
			ctcd.format = render::TfR16G16B16A16F;
#else
			ctcd.format = render::TfR8G8B8A8;
#endif
			ctcd.sRGB = false;
			ctcd.immutable = false;

			texture = resource::Proxy< render::ITexture >(m_renderSystem->createCubeTexture(ctcd, T_FILE_LINE_W));
			if (!texture)
				return nullptr;

			dirty = true;
		}

		return new ProbeComponent(
			texture,
			probeComponentData->getIntensity(),
			probeComponentData->getTexture().isNull(), // Probes with no specified texture should capture it's surrounding dynamically.
			dirty);
	}

	if (auto scriptComponentData = dynamic_type_cast< const ScriptComponentData* >(&entityComponentData))
	{
		if (!m_editor || scriptComponentData->getEditorSupport())
			return scriptComponentData->createComponent(m_resourceManager);
		else
			return nullptr;
	}

	if (auto volumeComponentData = dynamic_type_cast< const VolumeComponentData* >(&entityComponentData))
		return new VolumeComponent(volumeComponentData);

	return nullptr;
}

Ref< IWorldComponent > WorldEntityFactory::createWorldComponent(const IEntityBuilder* builder, const IWorldComponentData& worldComponentData) const
{
	if (auto computeTextureComponentData = dynamic_type_cast< const ComputeTextureComponentData* >(&worldComponentData))
	{
		Ref< ComputeTextureComponent > component = new ComputeTextureComponent();

		for (const auto& textureId : computeTextureComponentData->getTextures())
		{
			resource::Proxy< render::ITexture > texture;
			if (!m_resourceManager->bind(textureId, texture))
				return nullptr;

			auto* computeTexture = dynamic_type_cast< ComputeTexture* >(texture.getResource());
			if (computeTexture)
				component->add(computeTexture);
		}

		return component;
	}

	if (auto irradianceGridComponentData = dynamic_type_cast< const IrradianceGridComponentData* >(&worldComponentData))
	{
		resource::Proxy< IrradianceGrid > irradianceGrid;
		if (!m_resourceManager->bind(irradianceGridComponentData->getIrradianceGrid(), irradianceGrid))
			return nullptr;

		return new IrradianceGridComponent(irradianceGrid);
	}

	if (auto displacementWorldComponentData = dynamic_type_cast< const DisplacementWorldComponentData* >(&worldComponentData))
		return displacementWorldComponentData->createComponent(m_resourceManager, m_renderSystem);

	if (auto entityStreamingComponentData = dynamic_type_cast< const EntityStreamingComponentData* >(&worldComponentData))
		return new EntityStreamingComponent(builder, m_resourceManager, entityStreamingComponentData);

	if (auto fogComponentData = dynamic_type_cast< const FogComponentData* >(&worldComponentData))
		return fogComponentData->createComponent(m_resourceManager);

	if (auto colorCorrectionComponentData = dynamic_type_cast< const ColorCorrectionComponentData* >(&worldComponentData))
	{
		resource::Proxy< render::ITexture > colorGrading;
		if (!m_resourceManager->bind(colorCorrectionComponentData->getColorGrading(), colorGrading))
			return nullptr;

		return new ColorCorrectionComponent(colorGrading);
	}

	if (auto postProcessComponentData = dynamic_type_cast< const PostProcessComponentData* >(&worldComponentData))
	{
		resource::Proxy< render::ImageGraph > imageGraph;
		if (!m_resourceManager->bind(postProcessComponentData->getImageGraph(), imageGraph))
			return nullptr;

		return new PostProcessComponent(imageGraph);
	}

	return nullptr;
}

}

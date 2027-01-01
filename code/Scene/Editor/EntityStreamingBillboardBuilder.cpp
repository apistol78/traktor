/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/EntityStreamingBillboardBuilder.h"

#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Serialization/DeepHash.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineDepends.h"
#include "Model/Model.h"
#include "Render/ITexture.h"
#include "Render/Shader.h"
#include "Scene/Editor/EntityStreamingHLODComponentData.h"
#include "World/Editor/BillboardTextureAsset.h"
#include "World/Editor/EntityReplicatorCache.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"

#include <cmath>

namespace traktor::scene
{
namespace
{

const Guid c_billboardShader(L"{501CF7C5-084D-4294-9F5C-9F94F5017953}");
const Guid c_billboardAlbedoSeed(L"{3A148E23-378A-4561-BFBD-805D3B571CCA}");
const Guid c_billboardNormalSeed(L"{05132967-0D7C-4D29-B2AF-93AB0B9A9EFF}");
const Guid c_billboardDepthSeed(L"{7C0D5A3E-92B4-4F1B-8E66-1B3D0A94C7F2}");
const Guid c_billboardPreviewSeed(L"{B4E1F0C2-5D37-4A86-9C1B-E27A60D85F13}");

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.scene.EntityStreamingBillboardBuilder", EntityStreamingBillboardBuilder, Object)

bool EntityStreamingBillboardBuilder::create(const editor::IPipelineSettings* settings)
{
	m_entityReplicatorCache = new world::EntityReplicatorCache();
	return m_entityReplicatorCache->create(settings);
}

void EntityStreamingBillboardBuilder::addDependencies(editor::IPipelineDepends* pipelineDepends) const
{
	pipelineDepends->addDependency(c_billboardShader, editor::PdfBuild | editor::PdfResource);
	pipelineDepends->addDependency< world::BillboardTextureAsset >();
}

Aabb3 EntityStreamingBillboardBuilder::calculateBoundingBox(
	editor::IPipelineCommon* pipelineCommon,
	const world::EntityData* entityData,
	bool visualOnly,
	SmallMap< uint32_t, Aabb3 >& inoutModelBoundingBoxes) const
{
	Ref< const world::EntityData > resolvedEntityData = resolveEntity(pipelineCommon, entityData);
	if (!resolvedEntityData)
		return Aabb3();

	Aabb3 boundingBox;
	for (auto componentData : resolvedEntityData->getComponents())
	{
		// Model only depends on these components; their hash identifies the model.
		uint32_t hash = DeepHash(componentData).get() + (visualOnly ? 1 : 0);
		for (auto dependentComponentData : m_entityReplicatorCache->getDependentComponents(resolvedEntityData, componentData))
			hash = hash * 31 + DeepHash(dependentComponentData).get();

		Aabb3 modelBoundingBox;
		const auto it2 = inoutModelBoundingBoxes.find(hash);
		if (it2 != inoutModelBoundingBoxes.end())
			modelBoundingBox = it2->second;
		else
		{
			Ref< const model::Model > model = m_entityReplicatorCache->createModel(pipelineCommon, resolvedEntityData, componentData, world::IEntityReplicator::Usage::Visual, world::IEntityReplicator::Flags::SkipMaterials);
			if (!model && !visualOnly)
				model = m_entityReplicatorCache->createModel(pipelineCommon, resolvedEntityData, componentData, world::IEntityReplicator::Usage::Collision, world::IEntityReplicator::Flags::SkipMaterials);
			if (model)
				modelBoundingBox = model->getBoundingBox();
			inoutModelBoundingBoxes.insert(hash, modelBoundingBox);
		}

		if (!modelBoundingBox.empty())
			boundingBox.contain(modelBoundingBox.transform(resolvedEntityData->getTransform()));
	}

	if (auto groupComponentData = resolvedEntityData->getComponent< world::GroupComponentData >())
	{
		for (auto child : groupComponentData->getEntityData())
			if (child)
				boundingBox.contain(calculateBoundingBox(pipelineCommon, child, visualOnly, inoutModelBoundingBoxes));
	}

	return boundingBox;
}

Ref< const world::EntityData > EntityStreamingBillboardBuilder::createSource(editor::IPipelineCommon* pipelineCommon, const world::EntityData* entityData) const
{
	Ref< const world::EntityData > resolvedEntityData = resolveEntity(pipelineCommon, entityData);
	if (!resolvedEntityData || !resolvedEntityData->getComponent< EntityStreamingHLODComponentData >())
		return nullptr;

	Ref< world::EntityData > sourceEntityData = DeepClone(resolvedEntityData).create< world::EntityData >();
	sourceEntityData->setId(Guid());
	sourceEntityData->setName(L"");
	sourceEntityData->setTransform(Transform::identity());
	return sourceEntityData;
}

Ref< world::BillboardComponentData > EntityStreamingBillboardBuilder::build(
	editor::IPipelineBuilder* pipelineBuilder,
	const world::EntityData* sourceEntityData,
	const std::wstring& name,
	SmallMap< uint32_t, Aabb3 >& inoutModelBoundingBoxes) const
{
	const EntityStreamingHLODComponentData* hlodData = sourceEntityData->getComponent< EntityStreamingHLODComponentData >();
	const uint32_t hash = DeepHash(sourceEntityData).get();

	const Aabb3 boundingBox = calculateBoundingBox(pipelineBuilder, sourceEntityData, true, inoutModelBoundingBoxes);
	if (boundingBox.empty())
	{
		log::warning << L"Entity streaming; unable to create billboard of \"" << name << L"\", no visual geometry." << Endl;
		return nullptr;
	}

	// Square framing which contain entity from every angle; yaw keep the horizontal radius, elevation trade height for depth.
	const Vector4 extent = boundingBox.getExtent();
	const float radiusXZ = (float)(extent * Vector4(1.0f, 0.0f, 1.0f, 0.0f)).length();
	float halfExtent = radiusXZ;
	for (int32_t i = 0; i < hlodData->getElevations(); ++i)
	{
		const float elevation = (hlodData->getElevations() > 1) ? hlodData->getElevationFrom() + (hlodData->getElevationTo() - hlodData->getElevationFrom()) * i / (hlodData->getElevations() - 1) : hlodData->getElevationFrom();
		halfExtent = std::max(halfExtent, (float)extent.y() * std::abs(std::cos(elevation)) + radiusXZ * std::abs(std::sin(elevation)));
	}

	const float size = halfExtent * 2.0f;
	const Vector4 offset = boundingBox.getCenter().xyz1();
	const Guid albedoTexture = billboardId(c_billboardAlbedoSeed, hash);
	const Guid normalTexture = billboardId(c_billboardNormalSeed, hash);

	Ref< world::BillboardTextureAsset > albedoAsset = new world::BillboardTextureAsset(
		const_cast< world::EntityData* >(sourceEntityData),
		world::BillboardTextureAsset::Content::Albedo,
		hlodData->getAngles(),
		hlodData->getElevations(),
		hlodData->getElevationFrom(),
		hlodData->getElevationTo(),
		hlodData->getTileSize(),
		size,
		offset);

	Ref< world::BillboardTextureAsset > normalAsset = new world::BillboardTextureAsset(
		const_cast< world::EntityData* >(sourceEntityData),
		world::BillboardTextureAsset::Content::Normals,
		hlodData->getAngles(),
		hlodData->getElevations(),
		hlodData->getElevationFrom(),
		hlodData->getElevationTo(),
		hlodData->getTileSize(),
		size,
		offset);

	if (
		!pipelineBuilder->buildAdHocOutput(albedoAsset, albedoTexture) ||
		!pipelineBuilder->buildAdHocOutput(normalAsset, normalTexture))
	{
		log::error << L"Entity streaming; unable to build billboard textures of \"" << name << L"\"." << Endl;
		return nullptr;
	}

	Guid depthTexture;
	if (hlodData->getParallax())
	{
		depthTexture = billboardId(c_billboardDepthSeed, hash);

		Ref< world::BillboardTextureAsset > depthAsset = new world::BillboardTextureAsset(
			const_cast< world::EntityData* >(sourceEntityData),
			world::BillboardTextureAsset::Content::Depth,
			hlodData->getAngles(),
			hlodData->getElevations(),
			hlodData->getElevationFrom(),
			hlodData->getElevationTo(),
			hlodData->getTileSize(),
			size,
			offset);

		if (!pipelineBuilder->buildAdHocOutput(depthAsset, depthTexture))
		{
			log::error << L"Entity streaming; unable to build billboard depth texture of \"" << name << L"\"." << Endl;
			return nullptr;
		}
	}

	log::info << L"Entity streaming; billboard of \"" << name << L"\", size " << str(L"%.1f", size) << L" metres." << Endl;

	return new world::BillboardComponentData(
		resource::Id< render::Shader >(c_billboardShader),
		resource::Id< render::ITexture >(albedoTexture),
		resource::Id< render::ITexture >(normalTexture),
		resource::Id< render::ITexture >(depthTexture),
		hlodData->getAngles(),
		hlodData->getElevations(),
		hlodData->getElevationFrom(),
		hlodData->getElevationTo(),
		size,
		offset,
		AlignedVector< Transform >());
}

Ref< const world::EntityData > EntityStreamingBillboardBuilder::resolveEntity(editor::IPipelineCommon* pipelineCommon, const world::EntityData* entityData)
{
	auto externalEntityData = dynamic_type_cast< const world::ExternalEntityData* >(entityData);
	if (!externalEntityData)
		return entityData;

	Ref< const world::EntityData > referencedEntityData = resolveEntity(pipelineCommon, pipelineCommon->getObjectReadOnly< world::EntityData >(externalEntityData->getEntityData()));
	if (!referencedEntityData)
		return nullptr;

	Ref< world::EntityData > resolvedEntityData = DeepClone(referencedEntityData).create< world::EntityData >();
	resolvedEntityData->setTransform(externalEntityData->getTransform());
	for (auto componentData : externalEntityData->getComponents())
	{
		// Groups are merged and not replaced if group also exist in resolved entity.
		if (const world::GroupComponentData* externalGroupComponentData = dynamic_type_cast< const world::GroupComponentData* >(componentData))
		{
			world::GroupComponentData* resolvedGroupComponentData = resolvedEntityData->getComponent< world::GroupComponentData >();
			if (resolvedGroupComponentData)
			{
				for (auto externalEntityData : externalGroupComponentData->getEntityData())
					resolvedGroupComponentData->addEntityData(externalEntityData);
				continue;
			}
		}

		// Not group or other kind of component; replace in resolved if already existing.
		resolvedEntityData->setComponent(componentData);
	}

	return resolvedEntityData;
}

Guid EntityStreamingBillboardBuilder::billboardId(const Guid& seed, uint32_t hash)
{
	uint8_t d[16];
	for (int32_t i = 0; i < 16; ++i)
		d[i] = seed[i];
	for (int32_t i = 0; i < 4; ++i)
		d[i] ^= (uint8_t)(hash >> (i * 8));
	return Guid(d);
}

Guid EntityStreamingBillboardBuilder::previewId(const Guid& entityDataId)
{
	return entityDataId.permutation(c_billboardPreviewSeed);
}

}

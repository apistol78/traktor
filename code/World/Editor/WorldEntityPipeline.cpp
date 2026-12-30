/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Editor/WorldEntityPipeline.h"

#include "Core/Log/Log.h"
#include "Editor/IPipelineDepends.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/Entity/ColorCorrectionComponentData.h"
#include "World/Entity/DecalComponentData.h"
#include "World/Entity/DecalEventData.h"
#include "World/Entity/EventSetComponentData.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/Entity/IrradianceGridComponentData.h"
#include "World/Entity/PostProcessComponentData.h"
#include "World/Entity/ProbeComponentData.h"
#include "World/Entity/ScriptComponentData.h"

namespace traktor::world
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.world.WorldEntityPipeline", 0, WorldEntityPipeline, EntityPipeline)

TypeInfoSet WorldEntityPipeline::getAssetTypes() const
{
	TypeInfoSet typeSet;
	typeSet.insert< BillboardComponentData >();
	typeSet.insert< ColorCorrectionComponentData >();
	typeSet.insert< DecalComponentData >();
	typeSet.insert< DecalEventData >();
	typeSet.insert< EventSetComponentData >();
	typeSet.insert< ExternalEntityData >();
	typeSet.insert< GroupComponentData >();
	typeSet.insert< IrradianceGridComponentData >();
	typeSet.insert< PostProcessComponentData >();
	typeSet.insert< ProbeComponentData >();
	typeSet.insert< ScriptComponentData >();
	return typeSet;
}

bool WorldEntityPipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid) const
{
	if (auto scriptComponentData = dynamic_type_cast< const ScriptComponentData* >(sourceAsset))
		pipelineDepends->addDependency(scriptComponentData->getRuntimeClass(), editor::PdfBuild);
	else if (auto billboardComponentData = dynamic_type_cast< const BillboardComponentData* >(sourceAsset))
	{
		pipelineDepends->addDependency(billboardComponentData->getShader(), editor::PdfBuild | editor::PdfResource);
		pipelineDepends->addDependency(billboardComponentData->getAlbedoTexture(), editor::PdfBuild | editor::PdfResource);
		pipelineDepends->addDependency(billboardComponentData->getNormalTexture(), editor::PdfBuild | editor::PdfResource);
		pipelineDepends->addDependency(billboardComponentData->getDepthTexture(), editor::PdfBuild | editor::PdfResource);
	}
	else if (auto colorCorrectionComponentData = dynamic_type_cast< const ColorCorrectionComponentData* >(sourceAsset))
		pipelineDepends->addDependency(colorCorrectionComponentData->getColorGrading(), editor::PdfBuild | editor::PdfResource);
	else if (auto decalComponentData = dynamic_type_cast< const DecalComponentData* >(sourceAsset))
		pipelineDepends->addDependency(decalComponentData->getShader(), editor::PdfBuild | editor::PdfResource);
	else if (auto decalEventData = dynamic_type_cast< const DecalEventData* >(sourceAsset))
		pipelineDepends->addDependency(decalEventData->getShader(), editor::PdfBuild | editor::PdfResource);
	else if (auto eventSetComponentData = dynamic_type_cast< const EventSetComponentData* >(sourceAsset))
	{
		for (auto eventData : eventSetComponentData->m_eventData)
			pipelineDepends->addDependency(eventData.second);
	}
	else if (auto externalEntityData = dynamic_type_cast< const ExternalEntityData* >(sourceAsset))
	{
		pipelineDepends->addDependency(externalEntityData->getEntityData(), editor::PdfBuild);
		for (auto componentData : externalEntityData->getComponents())
			pipelineDepends->addDependency(componentData);
	}
	else if (auto groupComponentData = dynamic_type_cast< const GroupComponentData* >(sourceAsset))
	{
		for (auto entityData : groupComponentData->getEntityData())
			pipelineDepends->addDependency(entityData);
	}
	else if (auto irradianceGridComponentData = dynamic_type_cast< const IrradianceGridComponentData* >(sourceAsset))
		pipelineDepends->addDependency(irradianceGridComponentData->getIrradianceGrid(), editor::PdfBuild | editor::PdfResource);
	else if (auto postProcessComponentData = dynamic_type_cast< const PostProcessComponentData* >(sourceAsset))
		pipelineDepends->addDependency(postProcessComponentData->getImageGraph(), editor::PdfBuild | editor::PdfResource);
	else if (auto probeComponentData = dynamic_type_cast< const ProbeComponentData* >(sourceAsset))
		pipelineDepends->addDependency(probeComponentData->getTexture(), editor::PdfBuild | editor::PdfResource);
	else
	{
		log::error << L"Unsupported component data type in world pipeline, \"" << type_name(sourceAsset) << L"\"." << Endl;
		return false;
	}

	return true;
}

}

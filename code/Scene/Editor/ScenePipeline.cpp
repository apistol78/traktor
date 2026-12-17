/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/ScenePipeline.h"

#include "Core/Containers/SmallSet.h"
#include "Core/Log/Log.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/RfmObject.h"
#include "Core/Reflection/RfpMemberType.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyInteger.h"
#include "Database/Instance.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineCommon.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Editor/Pipeline/PipelineProfiler.h"
#include "Scene/Editor/ExternalOperationData.h"
#include "Scene/Editor/ISceneOperationData.h"
#include "Scene/Editor/SceneAsset.h"
#include "Scene/SceneResource.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/Entity/PropertyEntityReference.h"
#include "World/IWorldComponentData.h"
#include "World/WorldRenderSettings.h"

namespace traktor::scene
{
namespace
{

/*! Scene transform context backed by a pipeline common interface.
 *
 * Provides read only object/database access to operators running at pipeline
 * time. No instantiated world is supplied; operators must read everything
 * from the source data (getSourceDatabase/getObjectReadOnly).
 */
class PipelineTransformContext : public ISceneOperator::TransformContext
{
public:
	explicit PipelineTransformContext(editor::IPipelineCommon* pipelineCommon)
		: m_pipelineCommon(pipelineCommon)
	{
	}

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) const override final
	{
		return m_pipelineCommon->getObjectReadOnly(instanceGuid);
	}

	virtual db::Database* getSourceDatabase() const override final
	{
		return m_pipelineCommon->getSourceDatabase();
	}

	virtual IPersistentCache* getPersistentCache() const override final
	{
		return m_pipelineCommon->getPersistentCache();
	}

	virtual world::World* getWorld() const override final
	{
		return nullptr;
	}

private:
	editor::IPipelineCommon* m_pipelineCommon;
};

/*! Resolve operation data; external operation data is replaced by the referenced data. */
Ref< const ISceneOperationData > resolveOperationData(const ISceneOperator::TransformContext& context, const ISceneOperationData* operationData)
{
	const ExternalOperationData* externalOperationData = dynamic_type_cast< const ExternalOperationData* >(operationData);
	if (!externalOperationData)
		return operationData;

	Ref< const ISceneOperationData > resolvedOperationData = context.getObjectReadOnly< ISceneOperationData >(externalOperationData->getExternalDataId());
	if (!resolvedOperationData)
		log::error << L"Unable to read operation data " << externalOperationData->getExternalDataId().format() << L"." << Endl;

	return resolvedOperationData;
}

/*! Every entity's guid in object, and every entity reference with the name of the entity holding it. */
void collectEntities(
	const ISerializable* object,
	const std::wstring& holder,
	SmallSet< Guid >& outIds,
	AlignedVector< std::pair< std::wstring, Guid > >& outReferences,
	SmallSet< const ISerializable* >& visited)
{
	if (object == nullptr || !visited.insert(object))
		return;

	std::wstring name = holder;
	if (auto entityData = dynamic_type_cast< const world::EntityData* >(object))
	{
		outIds.insert(entityData->getId());
		name = entityData->getName();
	}
	else if (auto reference = dynamic_type_cast< const world::PropertyEntityReference* >(object))
	{
		if (reference->getEntityId().isNotNull())
			outReferences.push_back({ name, reference->getEntityId() });
	}

	Ref< Reflection > reflection = Reflection::create(object);
	if (!reflection)
		return;

	RefArray< ReflectionMember > objectMembers;
	reflection->findMembers(RfpMemberType(type_of< RfmObject >()), objectMembers);
	for (const ReflectionMember* member : objectMembers)
		collectEntities(static_cast< const RfmObject* >(member)->get(), name, outIds, outReferences, visited);
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.scene.ScenePipeline", 23, ScenePipeline, editor::IPipeline)

bool ScenePipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	m_targetEditor = settings->getPropertyIncludeHash< bool >(L"Pipeline.TargetEditor", false);
	m_suppressShadows = settings->getPropertyIncludeHash< bool >(L"ScenePipeline.SuppressShadows", false);
	m_suppressDepthPass = settings->getPropertyIncludeHash< bool >(L"ScenePipeline.SuppressDepthPass", false);
	m_shadowMapSizeDenom = settings->getPropertyIncludeHash< int32_t >(L"ScenePipeline.ShadowMapSizeDenom", 1);
	m_shadowMapMaxSlices = settings->getPropertyIncludeHash< int32_t >(L"ScenePipeline.ShadowMapMaxSlices", 0);

	// Instantiate scene pipeline operators.
	for (auto operatorType : type_of< ISceneOperator >().findAllOf(false))
	{
		Ref< ISceneOperator > spo = dynamic_type_cast< ISceneOperator* >(operatorType->createInstance());
		if (!spo)
		{
			log::error << L"Failed to create scene pipeline; unable to instantiate operator \"" << operatorType->getName() << L"\"." << Endl;
			return false;
		}
		if (!spo->create(settings))
		{
			log::error << L"Failed to create scene pipeline; unable to create operator \"" << operatorType->getName() << L"\"." << Endl;
			return false;
		}
		m_operators.push_back(spo);
	}

	return true;
}

void ScenePipeline::destroy()
{
	for (auto op : m_operators)
		op->destroy();
	m_operators.clear();
}

TypeInfoSet ScenePipeline::getAssetTypes() const
{
	return makeTypeInfoSet< SceneAsset >();
}

bool ScenePipeline::shouldCache() const
{
	return true;
}

uint32_t ScenePipeline::hashAsset(const ISerializable* sourceAsset) const
{
	return DeepHash(sourceAsset).get();
}

bool ScenePipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid) const
{
	const SceneAsset* sceneAsset = mandatory_non_null_type_cast< const SceneAsset* >(sourceAsset);

	// Transform, or filter, scene asset through operators.
	PipelineTransformContext context(pipelineDepends);
	Ref< SceneAsset > mutableSceneAsset = DeepClone(sceneAsset).create< SceneAsset >();
	for (const auto op : sceneAsset->getOperationData())
	{
		// Add dependency to external data, if referenced, and resolve into actual operation data.
		if (const ExternalOperationData* externalOperationData = dynamic_type_cast< const ExternalOperationData* >(op))
			pipelineDepends->addDependency(externalOperationData->getExternalDataId(), editor::PdfUse);

		Ref< const ISceneOperationData > operationData = resolveOperationData(context, op);
		if (!operationData)
			return false;

		const ISceneOperator* spo = findOperator(type_of(operationData));
		if (!spo)
		{
			log::error << L"Scene pipeline failed; no operator found supporting data type " << type_name(operationData) << L"." << Endl;
			return false;
		}

		spo->addDependencies(pipelineDepends, operationData);

		// Geometric operators add dependencies of what their transform add, thus not transformed.
		if (spo->isGeometricTransform())
			continue;

		if (!spo->transform(context, operationData, mutableSceneAsset))
		{
			log::error << L"Scene pipeline failed; operator transform failed." << Endl;
			return false;
		}
	}

	// Add dependencies from scene asset.
	for (const auto& worldComponent : mutableSceneAsset->getWorldComponents())
		pipelineDepends->addDependency(worldComponent);
	for (const auto& layer : mutableSceneAsset->getLayers())
		pipelineDepends->addDependency(layer);

	// In case we're building for the editor we also need to add dependencies to the unmodified scene.
	if (m_targetEditor)
		for (const auto& layer : sceneAsset->getLayers())
			pipelineDepends->addDependency(layer);

	return true;
}

bool ScenePipeline::buildOutput(
	editor::IPipelineBuilder* pipelineBuilder,
	const editor::PipelineDependencySet* dependencySet,
	const editor::PipelineDependency* dependency,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid,
	const Object* buildParams,
	uint32_t reason) const
{
	// Every entity reference must be to an entity of the scene.
	if (!validateEntityReferences(sourceAsset, sourceInstance ? sourceInstance->getName() : outputPath))
		return false;

	// Create clone of asset which operators can modify.
	Ref< SceneAsset > sceneAsset = DeepClone(sourceAsset).create< SceneAsset >();
	T_FATAL_ASSERT(sceneAsset != nullptr);

	const bool rebuild = (bool)((reason & editor::PbrForced) != 0);

	// Apply geometric scene transforms first.
	PipelineTransformContext context(pipelineBuilder);
	if (!m_targetEditor)
	{
		if (!applyTransforms(sceneAsset, context))
			return false;
	}

	// Execute build operations on scene.
	log::info << L"Executing scene operations..." << Endl;
	log::info << IncreaseIndent;
	for (const auto op : sceneAsset->getOperationData())
	{
		Ref< const ISceneOperationData > operationData = resolveOperationData(context, op);
		if (!operationData)
			return false;

		const ISceneOperator* sceneOperator = findOperator(type_of(operationData));
		if (!sceneOperator)
			return false;

		pipelineBuilder->getProfiler()->begin(type_of(sceneOperator));
		const bool result = sceneOperator->build(pipelineBuilder, operationData, sourceInstance, sceneAsset, rebuild);
		pipelineBuilder->getProfiler()->end();

		if (!result)
			return false;
	}
	log::info << DecreaseIndent;

	// Build each layer of entity data; merge into a single output group.
	Ref< world::GroupComponentData > groupComponentData = new world::GroupComponentData();
	for (const auto& layer : sceneAsset->getLayers())
	{
		if (!layer)
			continue;
		if (!layer->getState().visible)
			continue;

		log::info << L"Building layer \"" << layer->getName() << L"\"..." << Endl;
		log::info << IncreaseIndent;

		auto layerGroupData = layer->getComponent< world::GroupComponentData >();
		if (layerGroupData != nullptr)
		{
			for (const auto& assetEntityData : layerGroupData->getEntityData())
			{
				Ref< world::EntityData > outputEntityData = checked_type_cast< world::EntityData*, true >(
					pipelineBuilder->buildProduct(sourceInstance, assetEntityData));
				if (outputEntityData)
					groupComponentData->addEntityData(outputEntityData);
			}
		}

		log::info << DecreaseIndent;
	}

	Ref< world::EntityData > groupEntityData = new world::EntityData();
	groupEntityData->setComponent(groupComponentData);

	// Build world components through pipeline; products replace source components.
	RefArray< world::IWorldComponentData > worldComponents;
	for (const auto& worldComponent : sceneAsset->getWorldComponents())
	{
		Ref< world::IWorldComponentData > outputWorldComponent = checked_type_cast< world::IWorldComponentData*, true >(
			pipelineBuilder->buildProduct(sourceInstance, worldComponent));
		if (!outputWorldComponent)
		{
			log::error << L"Scene pipeline failed; unable to build world component " << type_name(worldComponent) << L"." << Endl;
			return false;
		}
		worldComponents.push_back(outputWorldComponent);
	}

	// Create output scene resource.
	Ref< SceneResource > sceneResource = new SceneResource();
	sceneResource->setWorldRenderSettings(sceneAsset->getWorldRenderSettings());
	sceneResource->setWorldComponents(worldComponents);
	sceneResource->setEntityData(groupEntityData);

	for (uint32_t i = 0; i < (int32_t)world::Quality::Last; ++i)
	{
		world::WorldRenderSettings::ShadowSettings& shadowSetting = sceneResource->getWorldRenderSettings()->shadowSettings[i];
		if (!m_suppressShadows)
		{
			shadowSetting.resolution /= m_shadowMapSizeDenom;
			if (m_shadowMapMaxSlices > 0)
				shadowSetting.cascadingSlices = std::min(shadowSetting.cascadingSlices, m_shadowMapMaxSlices);
		}
	}

	Ref< db::Instance > outputInstance = pipelineBuilder->createOutputInstance(outputPath, outputGuid);
	if (!outputInstance)
	{
		log::error << L"Unable to create output instance \"" << outputPath << L"\"." << Endl;
		return false;
	}

	outputInstance->setObject(sceneResource);

	if (!outputInstance->commit())
	{
		log::error << L"Unable to commit output instance \"" << outputPath << L"\"." << Endl;
		return false;
	}

	return true;
}

Ref< ISerializable > ScenePipeline::buildProduct(
	editor::IPipelineBuilder* pipelineBuilder,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const Object* buildParams) const
{
	Ref< SceneAsset > sceneAsset = DeepClone(sourceAsset).create< SceneAsset >();
	if (!sceneAsset)
		return nullptr;

	PipelineTransformContext context(pipelineBuilder);
	if (!applyTransforms(sceneAsset, context))
		return nullptr;

	return sceneAsset;
}

bool ScenePipeline::validateEntityReferences(const ISerializable* sceneAsset, const std::wstring& name) const
{
	SmallSet< Guid > ids;
	AlignedVector< std::pair< std::wstring, Guid > > references;
	SmallSet< const ISerializable* > visited;
	collectEntities(sceneAsset, L"", ids, references, visited);

	bool ok = true;
	for (const auto& reference : references)
	{
		if (ids.find(reference.second) == ids.end())
		{
			log::error << L"Scene \"" << name << L"\"; entity \"" << reference.first << L"\" refers to entity " << reference.second.format() << L", which the scene does not have." << Endl;
			ok = false;
		}
	}
	return ok;
}

const ISceneOperator* ScenePipeline::findOperator(const TypeInfo& operationType) const
{
	for (const auto sop : m_operators)
	{
		for (const auto ts : sop->getOperatorTypes())
			if (is_type_a(*ts, operationType))
				return sop;
	}
	return nullptr;
}

bool ScenePipeline::applyTransforms(SceneAsset* inoutSceneAsset, const ISceneOperator::TransformContext& context) const
{
	for (const auto op : inoutSceneAsset->getOperationData())
	{
		Ref< const ISceneOperationData > operationData = resolveOperationData(context, op);
		if (!operationData)
			return false;

		const ISceneOperator* spo = findOperator(type_of(operationData));
		if (!spo)
		{
			log::error << L"Scene pipeline failed; no operator found supporting data type " << type_name(operationData) << L"." << Endl;
			return false;
		}

		if (!spo->isGeometricTransform())
			continue;

		if (!spo->transform(context, operationData, inoutSceneAsset))
		{
			log::error << L"Scene pipeline failed; operator transform failed." << Endl;
			return false;
		}
	}
	return true;
}

}

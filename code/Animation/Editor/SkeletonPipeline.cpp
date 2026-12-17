/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Animation/Joint.h"
#include "Animation/Skeleton.h"
#include "Animation/Editor/AnimationAssetImporter.h"
#include "Animation/Editor/SkeletonAsset.h"
#include "Animation/Editor/SkeletonPipeline.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/DeepHash.h"
#include "Database/Instance.h"
#include "Editor/IPipelineBuilder.h"
#include "Model/Model.h"

namespace traktor::animation
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.animation.SkeletonPipeline", 6, SkeletonPipeline, editor::IPipeline)

bool SkeletonPipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	return true;
}

void SkeletonPipeline::destroy()
{
}

TypeInfoSet SkeletonPipeline::getAssetTypes() const
{
	return makeTypeInfoSet< SkeletonAsset >();
}

bool SkeletonPipeline::shouldCache() const
{
	return false;
}

uint32_t SkeletonPipeline::hashAsset(const ISerializable* sourceAsset) const
{
	return DeepHash(sourceAsset).get();
}

bool SkeletonPipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid
) const
{
	return true;
}

bool SkeletonPipeline::buildOutput(
	editor::IPipelineBuilder* pipelineBuilder,
	const editor::PipelineDependencySet* dependencySet,
	const editor::PipelineDependency* dependency,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid,
	const Object* buildParams,
	uint32_t reason
) const
{
	Ref< const SkeletonAsset > skeletonAsset = checked_type_cast< const SkeletonAsset* >(sourceAsset);

	Ref< model::Model > model = sourceInstance ? AnimationAssetImporter::readModel(sourceInstance) : nullptr;
	if (!model)
	{
		log::error << L"Unable to build skeleton; source model hasn't been imported (" << skeletonAsset->getFileName().getOriginal() << L")." << Endl;
		return false;
	}

	// Convert model's skeleton to an animation skeleton.
	Ref< Skeleton > skeleton = new Skeleton();
	for (const auto& modelJoint : model->getJoints())
	{
		Ref< Joint > joint = new Joint();

		if (modelJoint.getParent() != model::c_InvalidIndex)
			joint->setParent(modelJoint.getParent());

		joint->setName(modelJoint.getName());
		joint->setTransform(modelJoint.getTransform());

		skeleton->addJoint(joint);
	}

	// Write information about skeleton.
	for (uint32_t i = 0; i < skeleton->getJointCount(); ++i)
	{
		const Joint* joint = skeleton->getJoint(i);
		log::info << i << L". \"" << joint->getName() << L"\" (" <<
			(joint->getParent() >= 0 ? skeleton->getJoint(joint->getParent())->getName() : std::wstring(L"root")) <<
			L")" <<
			Endl;
	}

	Ref< db::Instance > instance = pipelineBuilder->createOutputInstance(outputPath, outputGuid);
	if (!instance)
	{
		log::error << L"Unable to build skeleton; unable to create output instance." << Endl;
		return false;
	}

	instance->setObject(skeleton);

	if (!instance->commit())
	{
		log::error << L"Unable to build skeleton; unable to commit output instance." << Endl;
		return false;
	}

	return true;
}

Ref< ISerializable > SkeletonPipeline::buildProduct(
	editor::IPipelineBuilder* pipelineBuilder,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const Object* buildParams
) const
{
	T_FATAL_ERROR;
	return nullptr;
}

}

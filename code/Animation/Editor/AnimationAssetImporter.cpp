/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Animation/Editor/AnimationAssetImporter.h"

#include "Animation/Editor/AnimationAsset.h"
#include "Animation/Editor/Cloth/ClothAsset.h"
#include "Animation/Editor/SkeletonAsset.h"
#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Database/Instance.h"
#include "Model/Animation.h"
#include "Model/Formats/Tmd/ModelFormatTmd.h"
#include "Model/Model.h"
#include "Model/Operations/Transform.h"

namespace traktor::animation
{
namespace
{

const wchar_t* const c_modelDataName = L"Model";

/*! Extract joints and take of animation. */
Ref< model::Model > extractAnimation(const AnimationAsset* asset, const model::Model* sourceModel)
{
	const std::wstring& take = asset->getTake();

	// First animation is used if no take is specified.
	Ref< model::Animation > sourceAnimation;
	for (auto animation : sourceModel->getAnimations())
	{
		if (take.empty() || animation->getName() == take)
		{
			sourceAnimation = animation;
			break;
		}
	}
	if (!sourceAnimation)
	{
		log::error << L"No such animation \"" << take << L"\" in source model, available animations are:" << Endl;
		for (auto animation : sourceModel->getAnimations())
			log::error << L"\t\"" << animation->getName() << L"\", " << animation->getKeyFrameCount() << L" frame(s)" << Endl;
		return nullptr;
	}

	Ref< model::Model > model = new model::Model();
	model->setJoints(sourceModel->getJoints());
	model->addAnimation(sourceAnimation);
	model->setProperty< PropertyBoolean >(L"JointsFromBindPose", sourceModel->getProperty< bool >(L"JointsFromBindPose", true));
	model->apply(model::Transform(
		translate(asset->getTranslate()) *
		scale(asset->getScale())));
	return model;
}

/*! Extract joints of skeleton. */
Ref< model::Model > extractSkeleton(const SkeletonAsset* asset, const model::Model* sourceModel)
{
	Ref< model::Model > model = new model::Model();
	model->setJoints(sourceModel->getJoints());
	model->apply(model::Transform(scale(asset->getScale())));
	return model;
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.animation.AnimationAssetImporter", 1, AnimationAssetImporter, editor::IAssetImporter)

TypeInfoSet AnimationAssetImporter::getAssetTypes() const
{
	return makeTypeInfoSet< AnimationAsset, ClothAsset, SkeletonAsset >();
}

bool AnimationAssetImporter::import(const Path& fileName, db::Instance* instance, const editor::Asset* asset) const
{
	Ref< model::Model > model = model::ModelFormat::readAny(fileName);
	if (!model)
	{
		log::error << L"Unable to import; failed to read source model \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}

	if (auto animationAsset = dynamic_type_cast< const AnimationAsset* >(asset))
		model = extractAnimation(animationAsset, model);
	else if (auto skeletonAsset = dynamic_type_cast< const SkeletonAsset* >(asset))
		model = extractSkeleton(skeletonAsset, model);
	else
		model->clear(model::Model::CfMaterials); // Cloth only need geometry, materials might contain embedded images.

	if (!model)
		return false;

	Ref< IStream > stream = instance->writeData(c_modelDataName);
	if (!stream)
		return false;

	const bool result = model::ModelFormatTmd().write(stream, model);
	stream->close();
	return result;
}

Ref< model::Model > AnimationAssetImporter::readModel(const db::Instance* instance)
{
	Ref< IStream > stream = instance->readData(c_modelDataName);
	if (!stream)
		return nullptr;

	Ref< model::Model > model = model::ModelFormatTmd().read(stream);
	stream->close();
	return model;
}

}

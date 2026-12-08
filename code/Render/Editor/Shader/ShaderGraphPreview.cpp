/*
 * TRAKTOR
 * Copyright (c) 2023-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Render/Editor/Shader/ShaderGraphPreview.h"

#include "Core/Io/FileSystem.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Acquire.h"
#include "Database/Database.h"
#include "Drawing/Filters/BrightnessContrastFilter.h"
#include "Drawing/Filters/SaturationFilter.h"
#include "Drawing/Filters/ScaleFilter.h"
#include "Drawing/Image.h"
#include "Editor/IEditor.h"
#include "Render/Editor/Shader/Algorithms/ShaderGraphEvaluator.h"
#include "Render/Editor/Shader/FragmentLinker.h"
#include "Render/Editor/Shader/Nodes.h"
#include "Render/Editor/Shader/ShaderGraph.h"
#include "Render/Editor/Texture/TextureAsset.h"
#include "Render/Editor/Texture/TrimSheetBrowsePreview.h"

namespace traktor::render
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.render.ShaderGraphPreview", ShaderGraphPreview, Object)

ShaderGraphPreview::ShaderGraphPreview(const editor::IEditor* editor)
{
	m_assetPath = editor->getSettings()->getProperty< std::wstring >(L"Pipeline.AssetPath", L"");
	m_database = editor->getSourceDatabase();
}

ShaderGraphPreview::ShaderGraphPreview(const std::wstring& assetPath, db::Database* database)
	: m_assetPath(assetPath)
	, m_database(database)
{
}

Ref< const drawing::Image > ShaderGraphPreview::generate(const ShaderGraph* shaderGraph, int32_t width, int32_t height) const
{
	const auto key = std::make_tuple(DeepHash(shaderGraph).get(), width, height);

	Preview* preview;
	{
		T_ANONYMOUS_VAR(Acquire< Semaphore >)(m_lock);
		preview = &m_previews[key];
	}

	// Concurrent requests of same preview wait for first to generate it.
	T_ANONYMOUS_VAR(Acquire< Semaphore >)(preview->lock);
	if (!preview->generated)
	{
		preview->image = generateUncached(shaderGraph, width, height);
		preview->generated = true;
	}
	return preview->image;
}

Ref< const drawing::Image > ShaderGraphPreview::generateUncached(const ShaderGraph* shaderGraph, int32_t width, int32_t height) const
{
	Ref< drawing::Image > image;

	Ref< ShaderGraph > resolvedShaderGraph = FragmentLinker([&](const Guid& fragmentId) -> Ref< const ShaderGraph > {
		return m_database->getObjectReadOnly< ShaderGraph >(fragmentId);
	}).resolve(shaderGraph, true);
	if (!resolvedShaderGraph)
		return nullptr;

	const RefArray< PreviewOutput > previewOutputs = resolvedShaderGraph->findNodesOf< PreviewOutput >();
	if (previewOutputs.empty())
		return nullptr;

	const InputPin* inputPin = previewOutputs.front()->getInputPin(0);
	const OutputPin* outputPin = resolvedShaderGraph->findSourcePin(inputPin);
	if (outputPin == nullptr)
		return nullptr;

	const RefArray< PreviewInput > previewInputs = resolvedShaderGraph->findNodesOf< PreviewInput >();
	if (!previewInputs.empty())
	{
		const OutputPin* positionPin = previewInputs.front()->getOutputPin(0);
		ShaderGraphEvaluator evaluator(resolvedShaderGraph);

		image = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), width, height);
		for (int32_t y = 0; y < height; ++y)
		{
			for (int32_t x = 0; x < width; ++x)
			{
				evaluator.setValue(positionPin, Constant(float(x) / (width - 1), float(y) / (height - 1), 0.0f, 0.0f));
				const Constant c = evaluator.evaluate(outputPin).cast(PinType::Scalar4);
				image->setPixelUnsafe(x, y, Color4f(c.x(), c.y(), c.z(), c.w()));
			}
		}
	}
	else if (auto colorNode = dynamic_type_cast< const Color* >(outputPin->getNode()))
	{
		image = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), width, height);
		image->clear(colorNode->getColor());
	}
	else if (auto textureNode = dynamic_type_cast< const Texture* >(outputPin->getNode()))
	{
		Ref< const render::TextureAsset > textureAsset = m_database->getObjectReadOnly< render::TextureAsset >(textureNode->getExternal());
		if (textureAsset)
		{
			const Path filePath = FileSystem::getInstance().getAbsolutePath(m_assetPath, textureAsset->getFileName());
			Ref< IStream > file = FileSystem::getInstance().open(filePath, File::FmRead);
			if (file)
			{
				image = drawing::Image::load(file, textureAsset->getFileName().getExtension());
				if (image)
				{
					const drawing::ScaleFilter scaleFilter(width, height, drawing::ScaleFilter::MnAverage, drawing::ScaleFilter::MgLinear);
					image->apply(&scaleFilter);

					if (abs(textureAsset->m_output.m_saturation - 1.0f) > FUZZY_EPSILON)
					{
						const drawing::SaturationFilter saturationFilter(textureAsset->m_output.m_saturation);
						image->apply(&saturationFilter);
					}

					if (abs(textureAsset->m_output.m_brightness) > FUZZY_EPSILON || abs(textureAsset->m_output.m_contrast - 1.0f) > FUZZY_EPSILON)
					{
						const drawing::BrightnessContrastFilter brightnessContrastFiler(textureAsset->m_output.m_brightness, textureAsset->m_output.m_contrast);
						image->apply(&brightnessContrastFiler);
					}
				}
			}
		}
		else
			image = TrimSheetBrowsePreview::generateImage(m_assetPath, m_database, textureNode->getExternal(), width, height);
	}

	return image;
}

}

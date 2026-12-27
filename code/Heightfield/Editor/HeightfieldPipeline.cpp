/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include <limits>
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyString.h"
#include "Database/Database.h"
#include "Database/Instance.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Heightfield/Heightfield.h"
#include "Heightfield/HeightfieldFormat.h"
#include "Heightfield/HeightfieldResource.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldPipeline.h"
#include "Heightfield/Editor/HeightfieldTileAsset.h"
#include "Heightfield/Editor/VirtualHeightfield.h"

namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.HeightfieldPipeline", 6, HeightfieldPipeline, editor::IPipeline)

bool HeightfieldPipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	m_assetPath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.AssetPath", L"");
	return true;
}

void HeightfieldPipeline::destroy()
{
}

TypeInfoSet HeightfieldPipeline::getAssetTypes() const
{
	return makeTypeInfoSet< HeightfieldAsset, HeightfieldTileAsset >();
}

bool HeightfieldPipeline::shouldCache() const
{
	return true;
}

uint32_t HeightfieldPipeline::hashAsset(const ISerializable* sourceAsset) const
{
	return DeepHash(sourceAsset).get();
}

bool HeightfieldPipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid
) const
{
	if (auto tileAsset = dynamic_type_cast< const HeightfieldTileAsset* >(sourceAsset))
		pipelineDepends->addDependency(tileAsset->m_heightfield, editor::PdfUse);
	return true;
}

bool HeightfieldPipeline::buildOutput(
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
	Ref< const db::Instance > heightfieldInstance = sourceInstance;
	Ref< const HeightfieldAsset > heightfieldAsset = dynamic_type_cast< const HeightfieldAsset* >(sourceAsset);
	const HeightfieldTileAsset* tileAsset = dynamic_type_cast< const HeightfieldTileAsset* >(sourceAsset);

	if (tileAsset)
	{
		heightfieldInstance = pipelineBuilder->getSourceDatabase()->getInstance(tileAsset->m_heightfield);
		heightfieldAsset = heightfieldInstance ? heightfieldInstance->getObject< HeightfieldAsset >() : nullptr;
	}
	if (!heightfieldAsset)
	{
		log::error << L"Heightfield pipeline failed; unable to get heightfield asset." << Endl;
		return false;
	}

	// A tile share its last row and column with tiles next to it; product of asset itself is overview.
	const VirtualHeightfield virtualHeightfield(heightfieldInstance, heightfieldAsset);
	const bool tile = (tileAsset && tileAsset->m_tileX >= 0);
	const VirtualHeightfield* source = tile ? &virtualHeightfield : virtualHeightfield.getOverview();
	const int32_t tileSize = virtualHeightfield.getSize() / heightfieldAsset->getTileCount();
	const int32_t x0 = tile ? tileAsset->m_tileX * tileSize : 0;
	const int32_t z0 = tile ? tileAsset->m_tileZ * tileSize : 0;
	const int32_t size = tile ? tileSize + 1 : source->getSize();
	if (size <= 0)
	{
		log::error << L"Heightfield pipeline failed; layers of heightfield must first be evaluated in heightfield editor." << Endl;
		return false;
	}

	// Runtime heightfield of samples, positioned in world.
	const float spacingX = source->getWorldExtent().x() / source->getSize();
	const float spacingZ = source->getWorldExtent().z() / source->getSize();
	Ref< Heightfield > heightfield = new Heightfield(
		size,
		Vector4(spacingX * size, source->getWorldExtent().y(), spacingZ * size, 0.0f),
		Vector4(spacingX * (x0 + (size - source->getSize()) * 0.5f), 0.0f, spacingZ * (z0 + (size - source->getSize()) * 0.5f), 0.0f)
	);
	for (int32_t z = 0; z < size; ++z)
	{
		for (int32_t x = 0; x < size; ++x)
		{
			heightfield->setGridHeight(x, z, source->getGridHeightNearest(x0 + x, z0 + z));
			heightfield->setGridCut(x, z, source->getGridCut(x0 + x, z0 + z));
			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
				heightfield->setGridAttribute(x, z, a, source->getGridAttributeDensity(x0 + x, z0 + z, a));
		}
	}
	heightfield->updateCellBounds();

	// Create height field resource.
	Ref< HeightfieldResource > resource = new HeightfieldResource();

	// Create instance's name.
	Ref< db::Instance > instance = pipelineBuilder->createOutputInstance(
		outputPath,
		outputGuid
	);
	if (!instance)
	{
		log::error << L"Heightfield pipeline failed; unable to create instance." << Endl;
		return false;
	}

	Ref< IStream > outputData = instance->writeData(L"Data");
	if (!outputData)
	{
		log::error << L"Heightfield pipeline failed; unable to create data stream." << Endl;
		instance->revert();
		return false;
	}

	HeightfieldFormat().write(outputData, heightfield);

	outputData->close();
	outputData = nullptr;

	resource->m_worldExtent = heightfield->getWorldExtent();
	resource->m_worldCenter = heightfield->getWorldCenter();

	instance->setObject(resource);

	return instance->commit();
}

Ref< ISerializable > HeightfieldPipeline::buildProduct(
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

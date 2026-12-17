/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Timer/Timer.h"
#include "Editor/IPipelineDepends.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor
{

class IPersistentCache;

}

namespace traktor::editor
{

class IPipelineDb;
class PipelineDependencySet;
class PipelineFactory;
class PipelineInstanceCache;

/*! Incremental pipeline dependency walker.
 * \ingroup Editor
 */
class T_DLLCLASS PipelineDependsIncremental : public IPipelineDepends
{
	T_RTTI_CLASS;

public:
	explicit PipelineDependsIncremental(
		PipelineFactory* pipelineFactory,
		db::Database* sourceDatabase,
		db::Database* outputDatabase,
		PipelineDependencySet* dependencySet,
		IPipelineDb* pipelineDb,
		PipelineInstanceCache* instanceCache,
		IPersistentCache* persistentCache,
		const std::function< bool(const Guid&) >& excludeDependencyFilter = nullptr,
		uint32_t recursionDepth = ~0U
	);

	virtual void addDependency(
		const ISerializable* sourceAsset
	) override final;

	virtual void addDependency(
		const ISerializable* sourceAsset,
		const std::wstring& outputPath,
		const Guid& outputGuid,
		uint32_t flags
	) override final;

	virtual void addDependency(
		db::Instance* sourceAssetInstance,
		uint32_t flags
	) override final;

	virtual void addDependency(
		const Guid& sourceAssetGuid,
		uint32_t flags
	) override final;

	virtual void addDependency(
		const Path& basePath,
		const std::wstring& fileName
	) override final;

	virtual void addDependency(
		const TypeInfo& sourceAssetType
	) override final;

	virtual bool waitUntilFinished() override final;

	virtual db::Database* getSourceDatabase() const override final;

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) override final;

	virtual IPersistentCache* getPersistentCache() const override final;

private:
	Ref< PipelineFactory > m_pipelineFactory;
	Ref< db::Database > m_sourceDatabase;
	Ref< db::Database > m_outputDatabase;
	Ref< PipelineDependencySet > m_dependencySet;
	Ref< IPipelineDb > m_pipelineDb;
	Ref< PipelineInstanceCache > m_instanceCache;
	Ref< IPersistentCache > m_persistentCache;
	std::function< bool(const Guid&) > m_excludeDependencyFilter;
	uint32_t m_maxRecursionDepth;
	uint32_t m_currentRecursionDepth;
	Ref< PipelineDependency > m_currentDependency;
	bool m_result;

	void addUniqueDependency(
		const db::Instance* sourceInstance,
		const ISerializable* sourceAsset,
		const std::wstring& outputPath,
		const Guid& outputGuid,
		uint32_t flags
	);

	void updateDependencyHashes(
		PipelineDependency* dependency,
		const IPipeline* pipeline,
		const db::Instance* sourceInstance
	);
};

}

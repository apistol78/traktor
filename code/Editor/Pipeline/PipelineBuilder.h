/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <atomic>
#include <list>
#include <map>
#include "Core/Containers/SmallMap.h"
#include "Core/Io/Path.h"
#include "Core/Thread/Semaphore.h"
#include "Core/Thread/ThreadLocal.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/PipelineTypes.h"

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
class Thread;

}

namespace traktor::db
{

class Group;

}

namespace traktor::editor
{

class IPipelineDb;
class PipelineCache;
class PipelineFactory;
class PipelineInstanceCache;
class PipelineProfiler;

/*! Pipeline manager.
 * \ingroup Editor
 */
class T_DLLCLASS PipelineBuilder : public IPipelineBuilder
{
	T_RTTI_CLASS;

public:
	explicit PipelineBuilder(
		PipelineFactory* pipelineFactory,
		db::Database* sourceDatabase,
		db::Database* outputDatabase,
		IPersistentCache* cache,
		IPipelineDb* db,
		PipelineInstanceCache* instanceCache,
		IListener* listener,
		bool buildThreads,
		bool verbose
	);

	virtual bool build(const PipelineDependencySet* dependencySet, bool rebuild) override final;

	virtual Ref< ISerializable > buildProduct(const db::Instance* sourceInstance, const ISerializable* sourceAsset, const Object* buildParams) override final;

	virtual bool buildAdHocOutput(const Guid& outputGuid) override final;

	virtual bool buildAdHocOutput(const ISerializable* sourceAsset, const Guid& outputGuid, const Object* buildParams) override final;

	virtual bool buildAdHocOutput(const ISerializable* sourceAsset, const std::wstring& outputPath, const Guid& outputGuid, const Object* buildParams) override final;

	virtual bool buildAdHocOutputs(const AlignedVector< AdHocOutput >& outputs) override final;

	virtual uint32_t calculateInclusiveHash(const ISerializable* sourceAsset) const override final;

	virtual Ref< ISerializable > getBuildProduct(const ISerializable* sourceAsset) override final;

	virtual Ref< db::Instance > createOutputInstance(const std::wstring& instancePath, const Guid& instanceGuid) override final;

	virtual db::Database* getOutputDatabase() const override final;

	virtual db::Database* getSourceDatabase() const override final;

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) override final;

	virtual IPersistentCache* getPersistentCache() const override final;

	virtual DataAccessCache* getDataAccessCache() const override final;

	virtual PipelineProfiler* getProfiler() const override final;

private:
	struct CacheKey
	{
		Guid guid;
		PipelineDependencyHash hash;
	};

	struct BuiltCacheEntry
	{
		const ISerializable* sourceAsset;
		Ref< ISerializable > product;
	};

	typedef std::list< BuiltCacheEntry > built_cache_list_t;

	//! State of build performed by a thread, including nested ad-hoc builds.
	struct BuildContext
	{
		RefArray< db::Instance > builtInstances;
		AlignedVector< CacheKey > builtAdHocKeys;
		int32_t adHocDepth = 0;
	};

	struct AdHocBuild
	{
		Semaphore lock;
		bool synthesized = false;
		bool built = false;
	};

	Ref< PipelineFactory > m_pipelineFactory;
	Ref< db::Database > m_sourceDatabase;
	Ref< db::Database > m_outputDatabase;
	Ref< IPersistentCache > m_persistentCache;
	Ref< PipelineCache > m_cache;
	Ref< IPipelineDb > m_pipelineDb;
	Ref< PipelineInstanceCache > m_instanceCache;
	Ref< DataAccessCache > m_dataAccessCache;
	IListener* m_listener;
	Semaphore m_listenerLock;
	bool m_buildThreads;
	bool m_verbose;
	bool m_rebuild;
	Ref< PipelineProfiler > m_profiler;
	const PipelineDependencySet* m_dependencySet;
	Semaphore m_builtCacheLock;
	std::map< uint32_t, built_cache_list_t > m_builtCache;
	mutable Semaphore m_inclusiveHashCacheLock;
	mutable SmallMap< uint32_t, uint32_t > m_inclusiveHashCache;
	Semaphore m_adHocBuildsLock;
	std::map< Guid, AdHocBuild > m_adHocBuilds;
	Semaphore m_createOutputLock;
	ThreadLocal m_context;
	BuildContext m_defaultContext;
	int32_t m_progressEnd;
	std::atomic< int32_t > m_progress;
	std::atomic< int32_t > m_succeeded;
	std::atomic< int32_t > m_succeededBuilt;
	std::atomic< int32_t > m_failed;
	std::atomic< int32_t > m_cacheHit;
	std::atomic< int32_t > m_cacheMiss;
	std::atomic< int32_t > m_cacheVoid;

	/*! Perform build. */
	BuildResult performBuild(const PipelineDependencySet* dependencySet, const PipelineDependency* dependency, const Object* buildParams, uint32_t reason);

	/*! Isolate instance in cache. */
	int32_t putInstancesInCache(
		PipelineCache* cache,
		const CacheKey& key,
		const RefArray< db::Instance >& instances,
		const AlignedVector< CacheKey >& children
	) const;

	/*! Get isolated instance from cache. */
	int32_t getInstancesFromCache(
		PipelineCache* cache,
		const CacheKey& key,
		RefArray< db::Instance >* outInstances,
		AlignedVector< CacheKey >* outChildren
	) const;

	/*! Get build context of calling thread. */
	BuildContext& getContext();
};

}

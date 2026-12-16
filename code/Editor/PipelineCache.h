/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Guid.h"
#include "Core/Misc/Key.h"
#include "Core/Object.h"
#include "Core/Ref.h"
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

class IStream;
class OutputStream;

}

namespace traktor::editor
{

class IPersistentCache;

/*! Pipeline cache.
 * \ingroup Editor
 *
 * Addresses built outputs by guid and dependency hash
 * in a persistent cache.
 */
class T_DLLCLASS PipelineCache : public Object
{
	T_RTTI_CLASS;

public:
	explicit PipelineCache(IPersistentCache* persistentCache);

	/*!
	 */
	void destroy();

	/*!
	 */
	Ref< IStream > get(const Guid& guid, const PipelineDependencyHash& hash);

	/*!
	 */
	Ref< IStream > put(const Guid& guid, const PipelineDependencyHash& hash);

	/*!
	 */
	Ref< IStream > get(const Key& key);

	/*!
	 */
	Ref< IStream > put(const Key& key);

	/*!
	 */
	void getInformation(OutputStream& os);

private:
	Ref< IPersistentCache > m_persistentCache;
};

}

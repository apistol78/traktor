/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Misc/Key.h"
#include "Core/Object.h"
#include "Core/Ref.h"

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
class PropertyGroup;

}

namespace traktor::editor
{

/*! Persistent key/blob storage.
 * \ingroup Editor
 *
 * A blob written through put becomes visible to get
 * once the returned stream has been closed.
 */
class T_DLLCLASS IPersistentCache : public Object
{
	T_RTTI_CLASS;

public:
	/*!
	 */
	virtual bool create(const PropertyGroup* settings) = 0;

	/*!
	 */
	virtual void destroy() = 0;

	/*!
	 */
	virtual Ref< IStream > get(const Key& key) = 0;

	/*!
	 */
	virtual Ref< IStream > put(const Key& key) = 0;

	/*!
	 */
	virtual void getInformation(OutputStream& os) = 0;
};

}

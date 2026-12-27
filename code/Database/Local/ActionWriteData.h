/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Core/Io/Path.h"
#include "Database/Local/Action.h"

namespace traktor
{

class ChunkMemory;
class IStream;

}

namespace traktor::db
{

/*! Transaction write data action.
 *
 * Writes any number of data blobs, instance meta is only updated once.
 *
 * \ingroup Database
 */
class ActionWriteData : public Action
{
	T_RTTI_CLASS;

public:
	explicit ActionWriteData(const Path& instancePath);

	virtual bool execute(Context& context) override final;

	virtual bool undo(Context& context) override final;

	virtual void clean(Context& context) override final;

	virtual bool redundant(const Action* action) const override final;

	/*! Add data; earlier data with same name must have been removed. */
	Ref< IStream > getWriteStream(const std::wstring& dataName);

	/*! Get data, null if no data added with name. */
	Ref< IStream > getReadStream(const std::wstring& dataName) const;

	void removeData(const std::wstring& dataName);

private:
	struct Data
	{
		std::wstring name;
		Ref< ChunkMemory > memory;
		bool existing = false;
		bool edit = false;
	};

	Path m_instancePath;
	AlignedVector< Data > m_data;
	bool m_editMeta = false;
};

}

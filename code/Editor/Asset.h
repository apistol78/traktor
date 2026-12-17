/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Io/Path.h"
#include "Core/Serialization/ISerializable.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::editor
{

/*! Base class for assets.
 * \ingroup Editor
 *
 * Derive from this class for assets which reference
 * source assets such as image files etc.
 */
class T_DLLCLASS Asset : public ISerializable
{
	T_RTTI_CLASS;

public:
	Asset() = default;

	explicit Asset(const Path& fileName);

	void setFileName(const Path& fileName);

	const Path& getFileName() const;

	/*! Set hash of source file when it was last imported, zero if not imported. */
	void setSourceHash(uint32_t sourceHash);

	/*! Get hash of source file when it was last imported. \sa IAssetImporter */
	uint32_t getSourceHash() const;

	virtual void serialize(ISerializer& s) override;

private:
	Path m_fileName;
	uint32_t m_sourceHash = 0;
};

}

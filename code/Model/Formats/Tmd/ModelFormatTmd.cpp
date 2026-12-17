/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Compress/Lzf/DeflateStreamLzf.h"
#include "Compress/Lzf/InflateStreamLzf.h"
#include "Core/Io/BufferedStream.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/Reader.h"
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/BinarySerializer.h"
#include "Model/Model.h"
#include "Model/Formats/Tmd/ModelFormatTmd.h"

namespace traktor::model
{
	namespace
	{

const uint32_t c_magic = 0x4c444d54; // "TMDL"
const uint32_t c_version = 1;

	}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.model.ModelFormatTmd", 0, ModelFormatTmd, ModelFormat)

void ModelFormatTmd::getExtensions(std::wstring& outDescription, std::vector< std::wstring >& outExtensions) const
{
	outDescription = L"Traktor Model";
	outExtensions.push_back(L"tmd");
}

bool ModelFormatTmd::supportFormat(const std::wstring& extension) const
{
	return compareIgnoreCase(extension, L"tmd") == 0;
}

Ref< Model > ModelFormatTmd::read(const Path& filePath, const std::wstring& filter) const
{
	Ref< IStream > stream = FileSystem::getInstance().open(filePath, File::FmRead | File::FmMapped);
	if (!stream)
		return nullptr;

	Ref< Model > model = read(stream);
	if (!model)
		log::error << L"Unable to read model \"" << filePath.getPathName() << L"\"." << Endl;

	return model;
}

bool ModelFormatTmd::write(const Path& filePath, const Model* model) const
{
	Ref< IStream > stream = FileSystem::getInstance().open(filePath, File::FmWrite);
	return stream != nullptr ? write(stream, model) : false;
}

Ref< Model > ModelFormatTmd::read(IStream* stream) const
{
	uint32_t magic = 0;
	uint32_t version = 0;
	Reader(stream) >> magic >> version;

	// Legacy files are uncompressed and have no header.
	if (magic != c_magic)
	{
		stream->seek(IStream::SeekSet, 0);
		return BinarySerializer(stream).readObject< Model >();
	}

	if (version != c_version)
	{
		log::error << L"Unable to read model; unsupported version " << version << L"." << Endl;
		return nullptr;
	}

	compress::InflateStreamLzf is(stream);
	BufferedStream bs(&is);
	return BinarySerializer(&bs).readObject< Model >();
}

bool ModelFormatTmd::write(IStream* stream, const Model* model) const
{
	BufferedStream bs(stream);
	Writer(&bs) << c_magic << c_version;

	compress::DeflateStreamLzf ds(&bs);
	if (!BinarySerializer(&ds).writeObject(model))
		return false;
	ds.flush();
	bs.flush();

	return true;
}

}

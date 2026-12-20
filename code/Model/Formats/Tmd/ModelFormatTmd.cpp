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
#include "Core/Io/DynamicMemoryStream.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/Reader.h"
#include "Core/Io/Writer.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/BinarySerializer.h"
#include "Drawing/Image.h"
#include "Drawing/PixelFormat.h"
#include "Model/Model.h"
#include "Model/Formats/Tmd/ModelFormatTmd.h"

#include <algorithm>
#include <cstring>

namespace traktor::model
{
	namespace
	{

const uint32_t c_magic = 0x4c444d54; // "TMDL"
const uint32_t c_version = 2; // Version 2 store embedded images, encoded, after the model.

/*! Get all maps of model's materials. */
AlignedVector< Material::Map* > getMaterialMaps(Model* model)
{
	AlignedVector< Material::Map* > maps;
	for (auto& material : model->getMaterials())
	{
		maps.push_back(&material.getDiffuseMap());
		maps.push_back(&material.getSpecularMap());
		maps.push_back(&material.getRoughnessMap());
		maps.push_back(&material.getMetalnessMap());
		maps.push_back(&material.getTransparencyMap());
		maps.push_back(&material.getEmissiveMap());
		maps.push_back(&material.getReflectiveMap());
		maps.push_back(&material.getNormalMap());
	}
	return maps;
}

/*! Decode image; header is an image without any pixels. */
Ref< drawing::Image > decodeImage(const drawing::Image* header, const AlignedVector< uint8_t >& data, const std::wstring& extension)
{
	Ref< drawing::Image > image = drawing::Image::load(data.c_ptr(), (uint32_t)data.size(), extension);
	if (image)
	{
		image->convert(header->getPixelFormat(), header->getPalette());
		image->setImageInfo(header->getImageInfo());
	}
	return image;
}

Ref< const drawing::Image > readImage(IStream* stream)
{
	Ref< const drawing::Image > header = BinarySerializer(stream).readObject< drawing::Image >();
	if (!header)
		return nullptr;

	std::wstring extension;
	uint32_t size = 0;
	Reader(stream) >> extension >> size;
	if (extension.empty())
		return header;

	AlignedVector< uint8_t > data(size);
	if (stream->read(data.ptr(), size) != size)
		return nullptr;

	return decodeImage(header, data, extension);
}

bool writeImage(IStream* stream, const drawing::Image* image)
{
	Ref< drawing::Image > header = new drawing::Image(image->getPixelFormat(), 0, 0, image->getPalette());
	header->setImageInfo(image->getImageInfo());

	std::wstring extension = image->getPixelFormat().isFloatPoint() ? L"exr" : L"png";
	AlignedVector< uint8_t > data;
	DynamicMemoryStream ms(data, false, true);

	// Store image as is if pixels cannot be restored exactly from encoded data.
	Ref< const drawing::Image > decoded = image->save(&ms, extension) ? decodeImage(header, data, extension) : nullptr;
	if (
		!decoded ||
		decoded->getDataSize() != image->getDataSize() ||
		std::memcmp(decoded->getData(), image->getData(), image->getDataSize()) != 0)
	{
		extension.clear();
		data.clear();
	}

	if (!BinarySerializer(stream).writeObject(extension.empty() ? image : header.c_ptr()))
		return false;

	Writer(stream) << extension << (uint32_t)data.size();
	return stream->write(data.c_ptr(), data.size()) == (int64_t)data.size();
}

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

Ref< Model > ModelFormatTmd::read(IStream* stream, bool includeImages) const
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

	if (version > c_version)
	{
		log::error << L"Unable to read model; unsupported version " << version << L"." << Endl;
		return nullptr;
	}

	compress::InflateStreamLzf is(stream);
	BufferedStream bs(&is);

	Ref< Model > model = BinarySerializer(&bs).readObject< Model >();
	if (!model || version < 2 || !includeImages)
		return model;

	uint32_t count = 0;
	Reader(&bs) >> count;

	RefArray< const drawing::Image > images;
	for (uint32_t i = 0; i < count; ++i)
	{
		Ref< const drawing::Image > image = readImage(&bs);
		if (!image)
			return nullptr;
		images.push_back(image);
	}

	for (auto map : getMaterialMaps(model))
	{
		int32_t index = -1;
		Reader(&bs) >> index;
		if (index >= 0 && index < (int32_t)images.size())
			map->image = images[index];
	}

	return model;
}

bool ModelFormatTmd::write(IStream* stream, const Model* model) const
{
	Ref< Model > detached = new Model(*model);

	// Detach images from model, same image might be shared by several maps.
	RefArray< const drawing::Image > images;
	AlignedVector< int32_t > indices;
	for (auto map : getMaterialMaps(detached))
	{
		int32_t index = -1;
		if (map->image)
		{
			const auto it = std::find(images.begin(), images.end(), map->image);
			index = (int32_t)std::distance(images.begin(), it);
			if (it == images.end())
				images.push_back(map->image);
			map->image = nullptr;
		}
		indices.push_back(index);
	}

	// Layout only differ from first version if there are any images.
	BufferedStream bs(stream);
	Writer(&bs) << c_magic << (images.empty() ? 1U : c_version);

	compress::DeflateStreamLzf ds(&bs);
	if (!BinarySerializer(&ds).writeObject(detached))
		return false;

	if (!images.empty())
	{
		Writer(&ds) << (uint32_t)images.size();
		for (auto image : images)
		{
			if (!writeImage(&ds, image))
				return false;
		}
		for (auto index : indices)
			Writer(&ds) << index;
	}

	ds.flush();
	bs.flush();

	return true;
}

}

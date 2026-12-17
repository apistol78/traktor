/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Drawing/Config.h"
#if defined(DRAWING_INCLUDE_EXR)

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exr.h>

#include "Core/Io/DynamicMemoryStream.h"
#include "Core/Io/MemoryStream.h"
#include "Core/Io/StreamCopy.h"
#include "Core/Math/Half.h"
#include "Drawing/Formats/ImageFormatExr.h"
#include "Drawing/Image.h"
#include "Drawing/PixelFormat.h"

namespace traktor::drawing
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.drawing.ImageFormatExr", ImageFormatExr, IImageFormat)

Ref< Image > ImageFormatExr::read(IStream* stream)
{
	AlignedVector< uint8_t > memory;

	// Load entire file into memory.
	DynamicMemoryStream ms(memory, false, true);
	if (!StreamCopy(&ms, stream).execute())
		return nullptr;

	// Parse image data.
	exr_image exr = {};
	if (exr_load_from_memory(memory.c_ptr(), memory.size(), nullptr, &exr) != EXR_SUCCESS)
		return nullptr;

	memory.clear();

	// Interleave first part as floats, channels are in header order.
	float* data = nullptr;
	int width = 0;
	int height = 0;
	int channels = 0;
	if (exr.num_parts <= 0 || exr_part_to_rgba_float(nullptr, &exr.parts[0], &data, &width, &height, &channels) != EXR_SUCCESS)
	{
		exr_image_free(&exr);
		return nullptr;
	}

	// Map channels by name; a single channel is replicated into all.
	int32_t source[4] = { 0, 0, 0, 0 };
	if (channels > 1)
	{
		const char* names[] = { "R", "G", "B", "A" };
		for (int32_t i = 0; i < 4; ++i)
		{
			source[i] = -1;
			for (int32_t c = 0; c < channels; ++c)
			{
				if (std::strcmp(exr.parts[0].header.channels[c].name, names[i]) == 0)
					source[i] = c;
			}
		}
	}

	exr_image_free(&exr);

	if (source[0] < 0 || source[1] < 0 || source[2] < 0)
	{
		std::free(data);
		return nullptr;
	}

	// Create image.
	Ref< drawing::Image > image = new drawing::Image(
		PixelFormat::getRGBAF32(),
		width,
		height
	);

	Ref< ImageInfo > imageInfo = new ImageInfo();
	imageInfo->setGamma(1.0f);
	image->setImageInfo(imageInfo);

	float* out = (float*)image->getData();
	const size_t count = (size_t)width * height;
	for (size_t i = 0; i < count; ++i)
	{
		for (int32_t j = 0; j < 4; ++j)
			out[i * 4 + j] = (source[j] >= 0) ? data[i * channels + source[j]] : 1.0f;
	}

	std::free(data);
	return image;
}

bool ImageFormatExr::write(IStream* stream, const Image* image)
{
	Ref< Image > img = image->clone();
	img->convert(PixelFormat::getRGBAF32());

	if (image->getPixelFormat().getAlphaBits() == 0)
		img->clearAlpha(1.0f);

	// Use half precision if no information is lost.
	const float* data = (const float*)img->getData();
	const bool half = std::all_of(data, data + (size_t)img->getWidth() * img->getHeight() * 4, [](float value) {
		return halfToFloat(floatToHalf(value)) == value;
	});

	exr_part part = {};
	if (exr_rgba_float_to_part(nullptr, data, img->getWidth(), img->getHeight(), 4, half ? EXR_PIXEL_HALF : EXR_PIXEL_FLOAT, &part) != EXR_SUCCESS)
		return false;

	exr_image exr = {};
	exr.num_parts = 1;
	exr.parts = &part;

	void* buffer = nullptr;
	size_t size = 0;
	const exr_result result = exr_save_to_memory(&buffer, &size, nullptr, &exr, EXR_COMPRESSION_ZIP);
	exr_part_free(nullptr, &part);
	if (result != EXR_SUCCESS)
		return false;

	MemoryStream ms(buffer, (int64_t)size, true, false);
	const bool written = StreamCopy(stream, &ms).execute();

	std::free(buffer);
	return written;
}

}

#endif	// DRAWING_INCLUDE_EXR

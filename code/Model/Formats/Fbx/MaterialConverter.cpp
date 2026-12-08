/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Model/Formats/Fbx/MaterialConverter.h"

#include <cstring>

#include "Core/Io/Path.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/Misc/TString.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Drawing/Image.h"
#include "Model/Model.h"

namespace traktor::model
{
namespace
{

std::wstring getTextureName(const ufbx_texture* texture)
{
	if (texture->type == UFBX_TEXTURE_FILE)
	{
		const Path texturePath(mbstows(texture->filename.data));
		return texturePath.getFileNameNoExtension();
	}
	else
		return std::wstring(mbstows(texture->name.data));
}

std::wstring sniffImageExtension(const void* data, size_t size)
{
	const uint8_t* d = (const uint8_t*)data;
	if (size >= 8 && std::memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0)
		return L"png";
	else if (size >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff)
		return L"jpg";
	else if (size >= 4 && d[0] == 0x76 && d[1] == 0x2f && d[2] == 0x31 && d[3] == 0x01)
		return L"exr";
	else if (size >= 4 && std::memcmp(d, "DDS ", 4) == 0)
		return L"dds";
	else if (size >= 4 && std::memcmp(d, "GIF8", 4) == 0)
		return L"gif";
	else if (size >= 2 && d[0] == 'B' && d[1] == 'M')
		return L"bmp";
	else
		return L"";
}

Ref< drawing::Image > getEmbeddedTexture(const ufbx_texture* texture)
{
	if (texture->type == UFBX_TEXTURE_FILE)
	{
		if (texture->content.data != nullptr)
		{
			const Path textureFileName(mbstows(texture->filename.data));
			std::wstring extension = textureFileName.getExtension();
			if (extension.empty())
				extension = Path(mbstows(texture->relative_filename.data)).getExtension();

			const std::wstring sniffed = sniffImageExtension(texture->content.data, texture->content.size);
			if (!sniffed.empty())
				extension = sniffed;

			if (extension.empty())
				extension = L"png";

			Ref< drawing::Image > image = drawing::Image::load(texture->content.data, (uint32_t)texture->content.size, extension);
			if (!image)
				log::warning << L"Unable to decode embedded texture \"" << textureFileName.getFileName() << L"\"." << Endl;
			return image;
		}
		else
		{
			const Path fileName(mbstows(texture->absolute_filename.data));
			return drawing::Image::load(fileName);
		}
	}
	else
		return nullptr;
}

}

bool convertMaterials(Model& outModel, SmallMap< int32_t, int32_t >& outMaterialMap, ufbx_node* meshNode)
{
	for (size_t i = 0; i < meshNode->materials.count; ++i)
	{
		ufbx_material* material = meshNode->materials.data[i];
		if (!material)
			continue;

		const std::wstring name = mbstows(material->name.data);

		// Check if material has already been added.
		const auto& materials = outModel.getMaterials();
		auto it = std::find_if(materials.begin(), materials.end(), [&](const Material& m) {
			return m.getName() == name;
		});
		if (it != materials.end())
		{
			outMaterialMap[i] = std::distance(materials.begin(), it);
			continue;
		}

		Material mm;
		mm.setName(name);

		if (material->pbr.base_color.has_value)
			mm.setColor(Color4f(
				material->pbr.base_color.value_vec3.x,
				material->pbr.base_color.value_vec3.y,
				material->pbr.base_color.value_vec3.z,
				1.0f));

		if (material->pbr.base_factor.has_value)
			mm.setDiffuseTerm(material->pbr.base_factor.value_real);

		float specularTerm = 1.0f;
		if (material->pbr.glossiness.has_value)
		{
			const float sf = material->pbr.glossiness.value_real;
			specularTerm *= clamp(sf, 0.0f, 1.0f);
		}
		if (material->pbr.specular_factor.has_value)
		{
			const float sf = material->pbr.specular_factor.value_real;
			specularTerm *= clamp(sf, 0.0f, 1.0f);
		}
		if (material->pbr.specular_ior.has_value)
		{
			const float ior = material->pbr.specular_ior.value_real;
			const float sf = std::pow((ior - 1.0f) / (ior + 1.0f), 2.0f) / 0.08f;
			specularTerm *= clamp(sf, 0.0f, 1.0f);
		}
		mm.setSpecularTerm(specularTerm);

		if (material->pbr.roughness.has_value)
			mm.setRoughness(material->pbr.roughness.value_real);

		if (material->pbr.metalness.has_value)
			mm.setMetalness(material->pbr.metalness.value_real);
		else if (material->fbx.reflection_factor.has_value)
			mm.setMetalness(material->fbx.reflection_factor.value_real);

		if (material->pbr.emission_factor.has_value)
		{
			float emissive = material->pbr.emission_factor.value_real;
			if (material->pbr.emission_color.has_value)
			{
				emissive *= std::max({
					material->pbr.emission_color.value_vec3.x,
					material->pbr.emission_color.value_vec3.y,
					material->pbr.emission_color.value_vec3.z});
			}
			mm.setEmissive(emissive);
		}

		if (material->pbr.opacity.has_value)
		{
			if (material->pbr.opacity.value_real < 1.0f - FUZZY_EPSILON)
			{
				mm.setTransparency(material->pbr.opacity.value_real);
				mm.setBlendOperator(Material::BoAlpha);
			}
		}
		if (material->pbr.transmission_factor.has_value)
		{
			const float alpha = 1.0f - material->pbr.transmission_factor.value_real;
			if (alpha < 1.0f - FUZZY_EPSILON)
			{
				mm.setTransparency(alpha);

				// #fixme Mixamo meshes do have a transmission_factor of zero but
				// not considered a transparent material. What is the best way of interpret
				// FBX materials?
				//mm.setBlendOperator(Material::BoAlpha);
			}
		}

		if (material->pbr.base_color.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.base_color.texture->uv_set.data));
			Ref< drawing::Image > diffuseImage = getEmbeddedTexture(material->pbr.base_color.texture);
			mm.setDiffuseMap(Material::Map(
				getTextureName(material->pbr.base_color.texture),
				channel,
				true,
				Guid(),
				diffuseImage));
			mm.setColor(Color4f(1.0f, 1.0f, 1.0f, 1.0f));
		}

		if (material->pbr.specular_color.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.specular_color.texture->uv_set.data));
			Ref< drawing::Image > specularImage = getEmbeddedTexture(material->pbr.specular_color.texture);
			mm.setSpecularMap(Material::Map(
				getTextureName(material->pbr.specular_color.texture),
				channel,
				false,
				Guid(),
				specularImage));
		}

		if (material->pbr.roughness.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.roughness.texture->uv_set.data));
			Ref< drawing::Image > roughnessImage = getEmbeddedTexture(material->pbr.roughness.texture);
			mm.setRoughnessMap(Material::Map(
				getTextureName(material->pbr.roughness.texture),
				channel,
				false,
				Guid(),
				roughnessImage));
			mm.setRoughness(1.0f);
		}

		if (material->pbr.metalness.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.metalness.texture->uv_set.data));
			Ref< drawing::Image > metalnessImage = getEmbeddedTexture(material->pbr.metalness.texture);
			mm.setMetalnessMap(Material::Map(
				getTextureName(material->pbr.metalness.texture),
				channel,
				false,
				Guid(),
				metalnessImage));
			mm.setMetalness(1.0f);
		}

		if (material->pbr.normal_map.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.normal_map.texture->uv_set.data));
			Ref< drawing::Image > normalImage = getEmbeddedTexture(material->pbr.normal_map.texture);
			mm.setNormalMap(Material::Map(
				getTextureName(material->pbr.normal_map.texture),
				channel,
				false,
				Guid(),
				normalImage));
		}

		if (material->pbr.opacity.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.opacity.texture->uv_set.data));
			Ref< drawing::Image > transparencyImage = getEmbeddedTexture(material->pbr.opacity.texture);
			mm.setTransparencyMap(Material::Map(
				getTextureName(material->pbr.opacity.texture),
				channel,
				false,
				Guid(),
				transparencyImage));
			mm.setBlendOperator(Material::BoAlpha);
		}
		else if (material->pbr.transmission_factor.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.transmission_factor.texture->uv_set.data));
			Ref< drawing::Image > transparencyImage = getEmbeddedTexture(material->pbr.transmission_factor.texture);
			mm.setTransparencyMap(Material::Map(
				getTextureName(material->pbr.transmission_factor.texture),
				channel,
				false,
				Guid(),
				transparencyImage));
			mm.setBlendOperator(Material::BoAlpha);
		}

		if (material->pbr.emission_color.texture)
		{
			const uint32_t channel = outModel.getTexCoordChannel(mbstows(material->pbr.emission_color.texture->uv_set.data));
			Ref< drawing::Image > emissiveImage = getEmbeddedTexture(material->pbr.emission_color.texture);
			mm.setEmissiveMap(Material::Map(
				getTextureName(material->pbr.emission_color.texture),
				channel,
				false,
				Guid(),
				emissiveImage));
		}

		// Get custom properties on material.
		// scanCustomProperties(meshNode, mm);
		// scanCustomProperties(material, mm);

		for (uint32_t j = 0; j < material->props.props.count; ++j)
		{
			const ufbx_prop& prop = material->props.props.data[j];
			const std::wstring name = mbstows(prop.name.data);
			if (compareIgnoreCase(name, L"Traktor_DoubleSided") == 0)
			{
				if (prop.value_real > 0.5f)
					mm.setDoubleSided(true);
			}
			else if (compareIgnoreCase(name, L"Traktor_AlphaTest") == 0)
			{
				if (prop.value_real > 0.5f)
					mm.setBlendOperator(Material::BoAlphaTest);
			}
		}

		outMaterialMap[i] = outModel.addUniqueMaterial(mm);
	}

	return true;
}

}

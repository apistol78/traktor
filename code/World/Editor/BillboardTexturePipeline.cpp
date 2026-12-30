/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Editor/BillboardTexturePipeline.h"

#include "Core/Containers/SmallMap.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Math/Const.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/RfmPrimitive.h"
#include "Core/Reflection/RfpMemberType.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Settings/PropertyString.h"
#include "Drawing/Filters/BrightnessContrastFilter.h"
#include "Drawing/Filters/GammaFilter.h"
#include "Drawing/Filters/SaturationFilter.h"
#include "Drawing/Image.h"
#include "Drawing/PixelFormat.h"
#include "Editor/IPipelineBuilder.h"
#include "Editor/IPipelineDepends.h"
#include "Editor/IPipelineSettings.h"
#include "Model/Model.h"
#include "Model/ModelRasterizer.h"
#include "Model/Operations/MergeModel.h"
#include "Model/Operations/Triangulate.h"
#include "Render/Editor/Texture/TextureAsset.h"
#include "Render/Editor/Texture/TextureOutput.h"
#include "World/Editor/BillboardTextureAsset.h"
#include "World/Editor/EntityReplicatorCache.h"
#include "World/Editor/ResolveExternal.h"
#include "World/Editor/Traverser.h"
#include "World/EntityData.h"
#include "World/IEntityComponentData.h"

#include <algorithm>
#include <cmath>

namespace traktor::world
{
namespace
{

/*! Encoding of a normal pointing straight back at the view, i.e. (0, 0, -1). */
const Color4f c_clearNormal(0.5f, 0.5f, 0.0f, 0.0f);

/*! Encoding of depth at the framed square; keep empty texels from being displaced. */
const Color4f c_clearDepth(0.5f, 0.5f, 0.5f, 0.0f);

/*! Smallest distance from camera to framed centre, in normalized model extents. */
const float c_minCameraDistance = 2.0f;

/*! Discard fragments below this alpha, cut out alpha mapped foliage; same cut-off as MaterialOutput use at runtime. */
const float c_alphaThreshold = 0.5f;

/*! Each atlas texel is rasterized as this many samples along each axis. */
const int32_t c_supersample = 4;

/*! Sky directions occlusion is sampled from. */
const int32_t c_occlusionDirections = 64;

/*! Resolution of each occlusion depth map. */
const int32_t c_occlusionSize = 256;

/*! Occlusion depth bias, in occlusion map texels. */
const float c_occlusionBias = 2.0f;

struct SourceModel
{
	Ref< const model::Model > model;
	Transform transform;
};

struct OcclusionMap
{
	Vector4 direction;
	Matrix44 modelViewProjection;
	Ref< drawing::Image > depth;
};

/*! Load images of materials which only reference their texture by guid; the rasterizer need the pixels. */
void resolveMaterialImages(editor::IPipelineCommon* pipelineCommon, const std::wstring& assetPath, model::Model* model)
{
	SmallMap< Guid, Ref< drawing::Image > > images;
	for (auto& material : model->getMaterials())
	{
		model::Material::Map diffuseMap = material.getDiffuseMap();
		if (diffuseMap.image != nullptr || diffuseMap.texture.isNull())
			continue;

		const auto it = images.find(diffuseMap.texture);
		if (it != images.end())
		{
			diffuseMap.image = it->second;
			material.setDiffuseMap(diffuseMap);
			continue;
		}

		Ref< drawing::Image > image;
		Ref< const render::TextureAsset > textureAsset = pipelineCommon->getObjectReadOnly< render::TextureAsset >(diffuseMap.texture);
		if (textureAsset)
		{
			const Path filePath = FileSystem::getInstance().getAbsolutePath(Path(assetPath) + textureAsset->getFileName());
			Ref< IStream > file = FileSystem::getInstance().open(filePath, File::FmRead);
			if (file)
			{
				image = drawing::Image::load(file, textureAsset->getFileName().getExtension());
				file->close();

				if (image != nullptr && std::abs(textureAsset->m_output.m_saturation - 1.0f) > FUZZY_EPSILON)
				{
					const drawing::SaturationFilter saturationFilter(textureAsset->m_output.m_saturation);
					image->apply(&saturationFilter);
				}

				if (image != nullptr && (std::abs(textureAsset->m_output.m_brightness) > FUZZY_EPSILON || std::abs(textureAsset->m_output.m_contrast - 1.0f) > FUZZY_EPSILON))
				{
					const drawing::BrightnessContrastFilter brightnessContrastFilter(textureAsset->m_output.m_brightness, textureAsset->m_output.m_contrast);
					image->apply(&brightnessContrastFilter);
				}

				// Rasterizer expect gamma color space.
				if (image != nullptr && textureAsset->m_output.m_assumeLinearGamma)
				{
					const drawing::GammaFilter gammaFilter(1.0f, 2.2f);
					image->apply(&gammaFilter);
				}
			}
			else
				log::warning << L"Unable to open billboard source texture \"" << filePath.getPathName() << L"\"." << Endl;
		}

		// Cache result, null included, so a missing texture is only reported once.
		images[diffuseMap.texture] = image;

		diffuseMap.image = image;
		material.setDiffuseMap(diffuseMap);
	}
}

/*! Create a model replica of a single entity, or null if no component describe geometry. */
Ref< model::Model > createEntityModel(editor::IPipelineCommon* pipelineCommon, EntityReplicatorCache* entityReplicatorCache, const EntityData* entityData)
{
	for (auto componentData : entityData->getComponents())
	{
		Ref< const model::Model > model = entityReplicatorCache->createModel(pipelineCommon, entityData, componentData, IEntityReplicator::Usage::Visual, IEntityReplicator::Flags::Default);
		if (model)
			return DeepClone(model).create< model::Model >();
	}
	return nullptr;
}

/*! Depth maps of the model as seen from the sky, or from every side if not upright; alpha tested so light pass through gaps in foliage. */
bool createOcclusionMaps(const model::Model* model, const Vector4& center, float radius, bool upright, const model::ModelRasterizer::Options& options, AlignedVector< OcclusionMap >& outOcclusionMaps)
{
	Ref< drawing::Image > color = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), c_occlusionSize, c_occlusionSize);
	const Matrix44 projection = orthoLh(2.0f * radius, 2.0f * radius, 0.0f, 4.0f * radius);

	for (int32_t i = 0; i < c_occlusionDirections; ++i)
	{
		// Golden angle spiral; cosine distributed over the hemisphere if upright, else uniform over the sphere.
		const float t = (i + 0.5f) / c_occlusionDirections;
		const float y = upright ? std::sqrt(1.0f - t) : 1.0f - 2.0f * t;
		const float r = std::sqrt(1.0f - y * y);
		const float phi = i * 2.39996323f;
		const Vector4 direction(r * std::cos(phi), y, r * std::sin(phi), 0.0f);
		const Vector4 up = (std::abs(y) < 0.9f) ? Vector4(0.0f, 1.0f, 0.0f, 0.0f) : Vector4(1.0f, 0.0f, 0.0f, 0.0f);
		const Matrix44 modelView = lookAt(center + direction * Scalar(2.0f * radius), center, up);

		Ref< drawing::Image > depth = new drawing::Image(drawing::PixelFormat::getR32F(), c_occlusionSize, c_occlusionSize);
		depth->clear(Color4f(1.0f, 1.0f, 1.0f, 1.0f));

		if (!model::ModelRasterizer().generate(model, modelView, projection, options, color, nullptr, depth))
			return false;

		outOcclusionMaps.push_back({ direction, projection * modelView, depth });
	}

	return true;
}

/*! Scale albedo by the part of the sky, as seen along the texel normal, which isn't hidden behind the model itself. */
void applyOcclusion(const AlignedVector< OcclusionMap >& occlusionMaps, const Matrix44& modelView, const Matrix44& projection, const drawing::Image* normalTile, const drawing::Image* depthTile, drawing::Image* albedoTile)
{
	const int32_t tileSize = albedoTile->getWidth();
	const float halfSize = tileSize / 2.0f;
	const float bias = c_occlusionBias / (2.0f * c_occlusionSize);
	const Matrix44 invModelViewProjection = (projection * modelView).inverse();
	const float* depth = static_cast< const float* >(depthTile->getData());

	AlignedVector< Vector4 > viewDirections;
	for (const auto& occlusionMap : occlusionMaps)
		viewDirections.push_back((modelView * occlusionMap.direction).normalized());

	for (int32_t y = 0; y < tileSize; ++y)
	{
		for (int32_t x = 0; x < tileSize; ++x)
		{
			const float z = depth[x + y * tileSize];
			if (z >= 1.0f)
				continue;

			const Vector4 position = invModelViewProjection * Vector4((x + 0.5f) / halfSize - 1.0f, 1.0f - (y + 0.5f) / halfSize, z, 1.0f);

			Color4f encodedNormal;
			normalTile->getPixelUnsafe(x, y, encodedNormal);
			const Vector4 normal = (static_cast< const Vector4& >(encodedNormal) * 2.0_simd - 1.0_simd).xyz0().normalized();

			// Weighted by facing, as lighting already account for surfaces turned away from the light.
			Scalar lit = 0.0_simd;
			Scalar total = 0.0_simd;
			for (size_t i = 0; i < occlusionMaps.size(); ++i)
			{
				const Scalar weight = dot3(normal, viewDirections[i]);
				if (weight <= 0.0_simd)
					continue;

				const OcclusionMap& occlusionMap = occlusionMaps[i];
				const Vector4 p = occlusionMap.modelViewProjection * position;
				const int32_t ox = std::clamp((int32_t)((p.x() * 0.5f + 0.5f) * c_occlusionSize), 0, c_occlusionSize - 1);
				const int32_t oy = std::clamp((int32_t)((0.5f - p.y() * 0.5f) * c_occlusionSize), 0, c_occlusionSize - 1);
				const float occluderDepth = static_cast< const float* >(occlusionMap.depth->getData())[ox + oy * c_occlusionSize];

				if ((float)p.z() - bias <= occluderDepth)
					lit += weight;
				total += weight;
			}
			if (total <= FUZZY_EPSILON)
				continue;

			// Albedo is gamma encoded; scaled so visibility apply in linear space.
			const Scalar visibility(std::pow((float)(lit / total), 1.0f / 2.2f));

			Color4f albedo;
			albedoTile->getPixelUnsafe(x, y, albedo);

			Color4f occluded = albedo * visibility;
			occluded.setAlpha(albedo.getAlpha());
			albedoTile->setPixelUnsafe(x, y, occluded);
		}
	}
}

/*! Resolve samples into tile texels; alpha is the covered fraction, albedo, normal and depth the average of covered samples. */
void resolveSamples(const drawing::Image* albedoSamples, const drawing::Image* normalSamples, const drawing::Image* depthSamples, drawing::Image* albedoTile, drawing::Image* normalTile, drawing::Image* depthTile)
{
	const int32_t tileSize = albedoTile->getWidth();
	const int32_t sampleSize = albedoSamples->getWidth();
	const int32_t factor = sampleSize / tileSize;
	const float invSampleCount = 1.0f / (float)(factor * factor);
	const float* sampleDepth = static_cast< const float* >(depthSamples->getData());
	float* tileDepth = static_cast< float* >(depthTile->getData());

	// Albedo is gamma encoded; averaged in linear space so mixed texels don't darken.
	float toLinear[256];
	for (int32_t i = 0; i < 256; ++i)
		toLinear[i] = std::pow(i / 255.0f, 2.2f);

	const auto linear = [&](float v) {
		return toLinear[std::clamp((int32_t)(v * 255.0f + 0.5f), 0, 255)];
	};

	for (int32_t y = 0; y < tileSize; ++y)
	{
		for (int32_t x = 0; x < tileSize; ++x)
		{
			Vector4 albedo = Vector4::zero();
			Vector4 normal = Vector4::zero();
			float depth = 0.0f;
			int32_t covered = 0;

			for (int32_t sy = y * factor; sy < (y + 1) * factor; ++sy)
			{
				for (int32_t sx = x * factor; sx < (x + 1) * factor; ++sx)
				{
					const float z = sampleDepth[sx + sy * sampleSize];
					if (z >= 1.0f)
						continue;

					Color4f c;
					albedoSamples->getPixelUnsafe(sx, sy, c);
					albedo += Vector4(linear(c.getRed()), linear(c.getGreen()), linear(c.getBlue()), 0.0f);

					normalSamples->getPixelUnsafe(sx, sy, c);
					normal += (static_cast< const Vector4& >(c) * 2.0_simd - 1.0_simd).xyz0();

					depth += z;
					++covered;
				}
			}

			if (covered == 0)
			{
				albedoTile->setPixelUnsafe(x, y, Color4f(0.0f, 0.0f, 0.0f, 0.0f));
				normalTile->setPixelUnsafe(x, y, c_clearNormal);
				tileDepth[x + y * tileSize] = 1.0f;
				continue;
			}

			const float coverage = covered * invSampleCount;
			albedo /= Scalar((float)covered);

			// Opposing normals can cancel out; such texel face the view, as empty texels do.
			const Scalar normalLength = normal.length();
			normal = (normalLength > FUZZY_EPSILON) ? normal / normalLength : Vector4(0.0f, 0.0f, -1.0f, 0.0f);

			albedoTile->setPixelUnsafe(x, y, Color4f(
				std::pow((float)albedo.x(), 1.0f / 2.2f),
				std::pow((float)albedo.y(), 1.0f / 2.2f),
				std::pow((float)albedo.z(), 1.0f / 2.2f),
				coverage));

			Color4f encodedNormal(normal * 0.5_simd + Vector4(0.5f, 0.5f, 0.5f, 0.0f));
			encodedNormal.setAlpha(Scalar(coverage));
			normalTile->setPixelUnsafe(x, y, encodedNormal);

			tileDepth[x + y * tileSize] = depth / covered;
		}
	}
}

/*! Encode depth as signed distance from framed square, over size of the square; coverage in alpha. */
void encodeDepth(const drawing::Image* albedoTile, const drawing::Image* depthTile, float cameraDistance, drawing::Image* outTile)
{
	const int32_t tileSize = outTile->getWidth();
	const float* depth = static_cast< const float* >(depthTile->getData());

	for (int32_t y = 0; y < tileSize; ++y)
	{
		for (int32_t x = 0; x < tileSize; ++x)
		{
			const float z = depth[x + y * tileSize];
			if (z >= 1.0f)
			{
				outTile->setPixelUnsafe(x, y, c_clearDepth);
				continue;
			}

			Color4f albedo;
			albedoTile->getPixelUnsafe(x, y, albedo);

			// Framed square is two units wide when rasterized.
			const float d = std::clamp((z * 2.0f - 1.0f) * cameraDistance * 0.5f + 0.5f, 0.0f, 1.0f);
			outTile->setPixelUnsafe(x, y, Color4f(d, d, d, albedo.getAlpha()));
		}
	}
}

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.world.BillboardTexturePipeline", 9, BillboardTexturePipeline, editor::DefaultPipeline)

bool BillboardTexturePipeline::create(const editor::IPipelineSettings* settings, db::Database* database)
{
	if (!editor::DefaultPipeline::create(settings, database))
		return false;

	m_assetPath = settings->getPropertyExcludeHash< std::wstring >(L"Pipeline.AssetPath", L"");

	m_entityReplicatorCache = new EntityReplicatorCache();
	return m_entityReplicatorCache->create(settings);
}

TypeInfoSet BillboardTexturePipeline::getAssetTypes() const
{
	return makeTypeInfoSet< BillboardTextureAsset >();
}

bool BillboardTexturePipeline::shouldCache() const
{
	return true;
}

bool BillboardTexturePipeline::buildDependencies(
	editor::IPipelineDepends* pipelineDepends,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid) const
{
	const BillboardTextureAsset* asset = mandatory_non_null_type_cast< const BillboardTextureAsset* >(sourceAsset);

	pipelineDepends->addDependency< render::TextureOutput >();

	// Resolved the same way buildOutput does, so the two agree on what was consumed.
	AlignedVector< Guid > externalEntities;
	Ref< ISerializable > resolvedData = resolveExternal(
		[&](const Guid& objectId) -> Ref< const ISerializable > {
		return pipelineDepends->getObjectReadOnly(objectId);
	},
		asset->m_entityData,
		Guid::null,
		&externalEntities);

	for (const auto& externalEntity : externalEntities)
		pipelineDepends->addDependency(externalEntity, editor::PdfUse);

	const EntityData* rootEntityData = dynamic_type_cast< const EntityData* >(resolvedData);
	if (!rootEntityData)
		return true;

	// Assets the geometry is replicated from are used, not built, by the atlas; hash must include them.
	const auto addComponentDependencies = [&](const EntityData* entityData) {
		for (auto componentData : entityData->getComponents())
		{
			for (auto dependentComponent : m_entityReplicatorCache->getDependentComponents(entityData, componentData))
			{
				Ref< Reflection > reflection = Reflection::create(dependentComponent);
				if (!reflection)
					continue;

				RefArray< ReflectionMember > guidMembers;
				reflection->findMembers(RfpMemberType(type_of< RfmPrimitiveGuid >()), guidMembers);
				for (auto guidMember : guidMembers)
				{
					const Guid& guid = mandatory_non_null_type_cast< const RfmPrimitiveGuid* >(guidMember.ptr())->get();
					if (guid.isNotNull())
						pipelineDepends->addDependency(guid, editor::PdfUse);
				}
			}
		}
	};

	addComponentDependencies(rootEntityData);
	Traverser::visit(rootEntityData, [&](const EntityData* entityData) -> Traverser::Result {
		addComponentDependencies(entityData);
		return Traverser::Result::Continue;
	});

	return true;
}

bool BillboardTexturePipeline::buildOutput(
	editor::IPipelineBuilder* pipelineBuilder,
	const editor::PipelineDependencySet* dependencySet,
	const editor::PipelineDependency* dependency,
	const db::Instance* sourceInstance,
	const ISerializable* sourceAsset,
	const std::wstring& outputPath,
	const Guid& outputGuid,
	const Object* buildParams,
	uint32_t reason) const
{
	const BillboardTextureAsset* asset = mandatory_non_null_type_cast< const BillboardTextureAsset* >(sourceAsset);

	const int32_t angles = asset->m_angles;
	const int32_t elevations = asset->m_elevations;
	const int32_t tileSize = asset->m_tileSize;

	if (angles < 1 || elevations < 1 || tileSize < 1 || asset->m_size <= 0.0f)
	{
		log::error << L"Billboard texture pipeline failed; angles, elevations, tile size and size must all be positive." << Endl;
		return false;
	}

	// Flatten external references so replicators are handed the components themselves.
	Ref< ISerializable > resolvedData = resolveExternal(
		[&](const Guid& objectId) -> Ref< const ISerializable > {
		return pipelineBuilder->getObjectReadOnly(objectId);
	},
		asset->m_entityData,
		Guid::null,
		nullptr);

	const EntityData* rootEntityData = dynamic_type_cast< const EntityData* >(resolvedData);
	if (!rootEntityData)
	{
		log::error << L"Billboard texture pipeline failed; no entity." << Endl;
		return false;
	}

	// Child entities carry absolute transforms; bring every entity into the root's own space.
	const Transform invRootTransform = rootEntityData->getTransform().inverse();

	AlignedVector< SourceModel > sourceModels;
	const auto collectEntityModel = [&](const EntityData* entityData) {
		Ref< model::Model > model = createEntityModel(pipelineBuilder, m_entityReplicatorCache, entityData);
		if (!model)
			return;

		model->apply(model::Triangulate());
		sourceModels.push_back(SourceModel{ model, invRootTransform * entityData->getTransform() });
	};

	collectEntityModel(rootEntityData);
	Traverser::visit(rootEntityData, [&](const EntityData* entityData) -> Traverser::Result {
		if (!entityData->getState().visible)
			return Traverser::Result::Skip;

		collectEntityModel(entityData);
		return Traverser::Result::Continue;
	});

	// Single model so the rasterizer resolve visibility between entities with one depth buffer.
	Ref< model::Model > mergedModel = new model::Model();
	for (const auto& sourceModel : sourceModels)
	{
		const model::MergeModel mrg(*sourceModel.model, sourceModel.transform, 0.0001f);
		mergedModel->apply(mrg);
	}

	if (mergedModel->getPolygonCount() == 0)
	{
		log::error << L"Billboard texture pipeline failed; entity \"" << rootEntityData->getName() << L"\" contain no geometry." << Endl;
		return false;
	}

	resolveMaterialImages(pipelineBuilder, m_assetPath, mergedModel);

	const Vector4 center = asset->m_offset.xyz1();
	const Scalar invExtent(2.0f / asset->m_size);

	// Camera is pushed back far enough for the model's bounding sphere to stay within depth range.
	const Aabb3 boundingBox = mergedModel->getBoundingBox();
	const Scalar radius = max((boundingBox.mx - center).absolute(), (boundingBox.mn - center).absolute()).xyz0().length();
	const float cameraDistance = std::max((float)(radius * invExtent) + 1.0f, c_minCameraDistance);

	const Matrix44 projection = orthoLh(2.0f, 2.0f, 0.0f, 2.0f * cameraDistance);

	// Empty normal texels decode to a normal facing the view; least surprising for filtering along silhouettes.
	const bool normals = (asset->m_content == BillboardTextureAsset::Content::Normals);
	const bool depth = (asset->m_content == BillboardTextureAsset::Content::Depth);
	const bool albedo = !normals && !depth;
	const Color4f clearColor = normals ? c_clearNormal : (depth ? c_clearDepth : Color4f(0.0f, 0.0f, 0.0f, 0.0f));

	Ref< drawing::Image > atlas = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), tileSize * angles, tileSize * elevations);
	atlas->clear(clearColor);

	Ref< drawing::Image > albedoTile = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), tileSize, tileSize);
	Ref< drawing::Image > normalTile = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), tileSize, tileSize);
	Ref< drawing::Image > depthTile = new drawing::Image(drawing::PixelFormat::getR32F(), tileSize, tileSize);
	Ref< drawing::Image > encodedDepthTile = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), tileSize, tileSize);

	// Rasterized at a multiple of tile resolution and resolved down; anti alias silhouettes and average foliage texels.
	const int32_t sampleSize = tileSize * c_supersample;
	Ref< drawing::Image > albedoSamples = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), sampleSize, sampleSize);
	Ref< drawing::Image > normalSamples = new drawing::Image(drawing::PixelFormat::getR8G8B8A8(), sampleSize, sampleSize);
	Ref< drawing::Image > depthSamples = new drawing::Image(drawing::PixelFormat::getR32F(), sampleSize, sampleSize);

	// Bake what the entity is, not how it happen to be lit; billboard shader light from baked normals.
	// Covered samples are written opaque; texel alpha is resolved from the number of covered samples.
	model::ModelRasterizer::Options options;
	options.alphaThreshold = c_alphaThreshold;
	options.writeAlpha = false;
	options.twoSided = true;
	options.unlit = true;

	// Self occlusion is baked into albedo; a flat billboard cannot shadow itself.
	// Views from below imply entity is placed in any orientation, thus sky can be in any direction.
	const bool upright = (asset->m_elevationFrom >= 0.0f && asset->m_elevationTo >= 0.0f);
	AlignedVector< OcclusionMap > occlusionMaps;
	if (albedo && !createOcclusionMaps(mergedModel, center, (float)radius, upright, options, occlusionMaps))
	{
		log::error << L"Billboard texture pipeline failed; unable to rasterize occlusion of entity \"" << rootEntityData->getName() << L"\"." << Endl;
		return false;
	}

	for (int32_t ey = 0; ey < elevations; ++ey)
	{
		const float elevation = (elevations > 1) ? asset->m_elevationFrom + (asset->m_elevationTo - asset->m_elevationFrom) * ey / (elevations - 1) : asset->m_elevationFrom;
		for (int32_t ex = 0; ex < angles; ++ex)
		{
			const float yaw = TWO_PI * ex / angles;

			// Negated elevation; a positive angle lift the camera and look down onto the entity.
			const Matrix44 modelView =
				translate(0.0f, 0.0f, cameraDistance) *
				scale(invExtent, invExtent, invExtent) *
				rotateX(-elevation) *
				rotateY(yaw) *
				translate(-center);

			albedoSamples->clear(Color4f(0.0f, 0.0f, 0.0f, 0.0f));
			normalSamples->clear(c_clearNormal);
			depthSamples->clear(Color4f(1.0f, 1.0f, 1.0f, 1.0f));

			if (!model::ModelRasterizer().generate(mergedModel, modelView, projection, options, albedoSamples, normalSamples, depthSamples))
			{
				log::error << L"Billboard texture pipeline failed; unable to rasterize entity \"" << rootEntityData->getName() << L"\"." << Endl;
				return false;
			}

			resolveSamples(albedoSamples, normalSamples, depthSamples, albedoTile, normalTile, depthTile);

			if (albedo)
				applyOcclusion(occlusionMaps, modelView, projection, normalTile, depthTile, albedoTile);

			if (depth)
				encodeDepth(albedoTile, depthTile, cameraDistance, encodedDepthTile);

			atlas->copy(depth ? encodedDepthTile : (normals ? normalTile : albedoTile), ex * tileSize, ey * tileSize, 0, 0, tileSize, tileSize);
		}
	}

	Ref< render::TextureOutput > output = new render::TextureOutput();
	output->m_textureFormat = depth ? render::TfR8 : render::TfInvalid;
	output->m_generateMips = true;
	output->m_keepZeroAlpha = false;
	output->m_textureType = render::Tt2D;
	output->m_hasAlpha = true;
	output->m_enableCompression = true;
	output->m_assumeLinearGamma = !albedo;
	output->m_dilateImage = true;
	output->m_preserveAlphaCoverage = albedo;
	output->m_alphaCoverageReference = c_alphaThreshold;

	return pipelineBuilder->buildAdHocOutput(
		output,
		outputPath,
		outputGuid,
		atlas);
}

}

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
#include "Core/Math/Frustum.h"
#include "Core/Math/Transform.h"
#include "Resource/Proxy.h"
#include "World/IWorldRenderer.h"
#include "World/WorldRenderSettings.h"

namespace traktor::render
{

class Buffer;
class IRenderTargetSet;
class ITexture;
class ScreenRenderer;
class Shader;

}

namespace traktor::world
{

class AmbientOcclusionPass;
class ContactShadowsPass;
class DBufferPass;
class DownScalePass;
class EntityIdPass;
class GBufferPass;
class HiZPass;
class IEntityRenderer;
class IrradiancePass;
class LightClusterPass;
class LightComponent;
class Packer;
class PostDepthPass;
class PostProcessPass;
class ProbeComponent;
class ReflectionsPass;
class VelocityPass;
class VolumetricFogPass;
class WorldEntityRenderers;
class ZPrePass;

/*! World renderer shared implementation.
 * \ingroup World
 */
class T_DLLCLASS WorldRendererShared : public IWorldRenderer
{
	T_RTTI_CLASS;

public:
	virtual bool create(
		resource::IResourceManager* resourceManager,
		render::IRenderSystem* renderSystem,
		const WorldCreateDesc& desc) override;

	virtual void destroy() override;

protected:
	friend class SliceOverlay;
	friend class TilesOverlay;

#pragma pack(1)

	struct LightShaderData
	{
		float type;
		float shadowIndex;	//!< Index of first cube face entry of a shadow casting point light.
		float shadowDepthScale;	//!< Converts metric bias to shadow map depth, scaled by inverse squared depth.
		float shadowTexelScale;	//!< World size of a shadow map texel per unit of depth.
		float rangeRadius[4];
		float position[4];
		float direction[4];
		float color[4];
		float viewToLight0[4];
		float viewToLight1[4];
		float viewToLight2[4];
		float viewToLight3[4];
		float atlasTransform[4];
		float maskTransform0[4];	//!< First row of view to mask texture transform.
		float maskTransform1[4];	//!< Second row of view to mask texture transform.
		int32_t maskMap;	//!< Bindless index of mask texture, -1 if light isn't masked.
		int32_t unused[3];
	};

#pragma pack()

	struct PointShadow
	{
		Transform transform;
		float farRange;
		int32_t x;			//!< Atlas position, including cascade offset.
		int32_t y;
		int32_t faceSize;

		bool operator==(const PointShadow& other) const = default;
	};

	struct State
	{
		Ref< render::Buffer > lightSBuffer;
		Frustum shadowSlices[4];
		Matrix44 sliceViews[4];			//!< View transform of the frame each slice was last rendered; used to test whether the cached slice still covers the current view.
		Matrix44 shadowLightViews[4];
		float slicePositions[MaxSliceCount + 1];	//!< Cascade splits, always as configured.
		float sliceCullFarZ = 0.0f;		//!< Furthest measured depth (with margin); slice updates entirely beyond it are culled and the last visible slice's far is clamped to it.
		AlignedVector< PointShadow > pointShadows;	//!< Point light shadows in atlas from last frame; reused while unchanged.
		uint32_t count = 0;
	};

	WorldRenderSettings m_settings;
	Quality m_shadowsQuality = Quality::Disabled;
	bool m_rayTracingEnabled = true;

	/*! \name Render passes. */
	//@{
	Ref< LightClusterPass > m_lightClusterPass;
	Ref< ZPrePass > m_zPrePass;
	Ref< GBufferPass > m_gbufferPass;
	Ref< DBufferPass > m_dbufferPass;
	Ref< DownScalePass > m_downScalePass;
	Ref< HiZPass > m_hiZPass;
	Ref< VelocityPass > m_velocityPass;
	Ref< IrradiancePass > m_irradiancePass;
	Ref< AmbientOcclusionPass > m_ambientOcclusionPass;
	Ref< VolumetricFogPass > m_volumetricFogPass;
	Ref< ContactShadowsPass > m_contactShadowsPass;
	Ref< ReflectionsPass > m_reflectionsPass;
	Ref< PostDepthPass > m_postDepthPass;
	Ref< PostProcessPass > m_postProcessPass;
	Ref< EntityIdPass > m_entityIdPass;
	//@}

	Ref< WorldEntityRenderers > m_entityRenderers;
	Ref< render::ScreenRenderer > m_screenRenderer;
	Ref< render::ITexture > m_blackTexture;
	Ref< render::ITexture > m_whiteTexture;
	Ref< render::ITexture > m_blackCubeTexture;

	GatherView m_gatheredView;
	Ref< Packer > m_shadowAtlasPacker;
	AlignedVector< int32_t > m_lightSpotIndices;
	AlignedVector< int32_t > m_lightPointIndices;
	AlignedVector< render::RGDependency > m_visualAttachments;
	State m_state[4];

	void gather(const World* world, const WorldRenderView& worldRenderView, const std::function< bool(const EntityState& state) >& filter);

	void setupSliceCullDistance(
		const WorldRenderView& worldRenderView,
		State& state);

	render::RGTargetSet setupLightPass(
		const WorldRenderView& worldRenderView,
		render::RenderGraph& renderGraph);

	render::RGTexture setupVolumetricFog(
		const WorldRenderView& worldRenderView,
		render::RenderGraph& renderGraph,
		render::RGTargetSet shadowMapAtlasTargetSetId);
};

}

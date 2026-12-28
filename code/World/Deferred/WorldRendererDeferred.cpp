/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Deferred/WorldRendererDeferred.h"

#include "Core/Log/Log.h"
#include "Core/Math/Float.h"
#include "Core/Math/Log2.h"
#include "Core/Math/Random.h"
#include "Core/Math/Rational.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Misc/String.h"
#include "Core/Timer/Profiler.h"
#include "Render/Buffer.h"
#include "Render/Context/RenderContext.h"
#include "Render/Frame/RenderGraph.h"
#include "Render/Image2/ImageGraph.h"
#include "Render/Image2/ImageGraphContext.h"
#include "Render/Image2/ImageGraphData.h"
#include "Render/IRenderSystem.h"
#include "Render/IRenderTargetSet.h"
#include "Render/IRenderView.h"
#include "Render/ScreenRenderer.h"
#include "Render/Shader.h"
#include "Resource/IResourceManager.h"
#include "World/Entity.h"
#include "World/Entity/FogComponent.h"
#include "World/Entity/IntervalTransformComponent.h"
#include "World/Entity/LightComponent.h"
#include "World/Entity/ProbeComponent.h"
#include "World/Entity/RTWorldComponent.h"
#include "World/IEntityRenderer.h"
#include "World/IrradianceGrid.h"
#include "World/Shared/Passes/AmbientOcclusionPass.h"
#include "World/Shared/Passes/ContactShadowsPass.h"
#include "World/Shared/Passes/DBufferPass.h"
#include "World/Shared/Passes/DownScalePass.h"
#include "World/Shared/Passes/EntityIdPass.h"
#include "World/Shared/Passes/GBufferPass.h"
#include "World/Shared/Passes/HiZPass.h"
#include "World/Shared/Passes/IrradiancePass.h"
#include "World/Shared/Passes/LightClusterPass.h"
#include "World/Shared/Passes/PostDepthPass.h"
#include "World/Shared/Passes/PostProcessPass.h"
#include "World/Shared/Passes/ReflectionsPass.h"
#include "World/Shared/Passes/VelocityPass.h"
#include "World/Shared/Passes/VolumetricFogPass.h"
#include "World/Shared/Passes/ZPrePass.h"
#include "World/Shared/WorldRenderPassShared.h"
#include "World/World.h"
#include "World/WorldBuildContext.h"
#include "World/WorldEntityRenderers.h"
#include "World/WorldHandles.h"
#include "World/WorldRenderView.h"
#include "World/WorldSetupContext.h"

#include <limits>

namespace traktor::world
{
namespace
{

const render::Handle s_persistentVisualTargetSet[] = {
	render::Handle(L"World_VisualTargetSet_Even"),
	render::Handle(L"World_VisualTargetSet_Odd")
};

const resource::Id< render::Shader > c_lightShader(L"{707DE0B0-0E2B-A44A-9441-9B1FCFD428AA}");
const resource::Id< render::Shader > c_copyShader(L"{06BE4DF8-8D5D-8246-805E-B2A70B6DDB66}");

Random s_random;

}

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.world.WorldRendererDeferred", 0, WorldRendererDeferred, WorldRendererShared)

bool WorldRendererDeferred::create(
	resource::IResourceManager* resourceManager,
	render::IRenderSystem* renderSystem,
	const WorldCreateDesc& desc)
{
	if (!WorldRendererShared::create(
			resourceManager,
			renderSystem,
			desc))
		return false;

	// Create light, reflection and fog shaders.
	if (!resourceManager->bind(c_lightShader, m_lightShader))
		return false;

	// Create copy shader.
	if (!resourceManager->bind(c_copyShader, m_copyShader))
		return false;

	return true;
}

void WorldRendererDeferred::destroy()
{
	WorldRendererShared::destroy();
	m_lightShader.clear();
}

void WorldRendererDeferred::setup(
	const World* world,
	const WorldRenderView& immutableWorldRenderView,
	render::RenderGraph& renderGraph,
	render::RGTargetSet outputTargetSetId,
	const std::function< bool(const EntityState& state) >& filter)
{
	WorldRenderView worldRenderView = immutableWorldRenderView;
	const uint32_t count = m_state[worldRenderView.getIndex()].count;
	const bool needJitter = (m_postProcessPass != nullptr) ? m_postProcessPass->needCameraJitter() : false;

	// Adjust view size to properly reflect our internal resolution.
	const float resolutionScale = (m_postProcessPass != nullptr) ? m_postProcessPass->getResolutionScale() : 1.0f;
	worldRenderView.setViewSize(worldRenderView.getViewSize() * resolutionScale);

	// Jitter projection for TAA, calculate jitter in clip space.
	if (needJitter)
	{
		const Matrix44 originalProjection = worldRenderView.getProjection();

		const Vector2 ndcc = (jitter(count) * 2.0f) / worldRenderView.getViewSize();
		const Matrix44 currentProjection = translate(ndcc.x, ndcc.y, 0.0f) * originalProjection;

		worldRenderView.setProjection(currentProjection);
	}

	// Evaluate interpolated transforms once for this frame; all views, including
	// snapshot views such as probe captures, render from the same values.
	if (!worldRenderView.getSnapshot())
	{
		if (auto intervalTransformComponent = world->getComponent< IntervalTransformComponent >())
			intervalTransformComponent->interpolate(worldRenderView.getInterval());
	}

	// Gather active renderables for this frame.
	gather(world, worldRenderView, filter);

	// Add additional passes by entity renderers.
	{
		T_PROFILER_SCOPE(L"WorldRendererDeferred setup extra passes");
		WorldSetupContext context(world, m_entityRenderers, renderGraph, m_visualAttachments, m_gatheredView.setupAttachments);
		m_gatheredView.rtWorldDependency = context.getRTWorldDependency();

		for (const auto& it : m_gatheredView.renderables)
		{
			IEntityRenderer* entityRenderer = it.first;
			const GatherView::Renderable& r = it.second;
			entityRenderer->setup(context, worldRenderView, r.objects);
		}
	}

	// Resolved after entity setup since adding RT instances might replace the top level structure.
	const RTWorldComponent* rtWorldComponent = m_rayTracingEnabled ? world->getComponent< RTWorldComponent >() : nullptr;
	m_gatheredView.rtWorldTopLevel = (rtWorldComponent != nullptr) ? rtWorldComponent->getTopLevel() : nullptr;

	// Add visual target sets.
	const Rational r = floatToRational(resolutionScale);
	const render::RGTargetSet sharedDepthTargetSetId = (resolutionScale == 1.0f) ? outputTargetSetId : render::RGTargetSet::Invalid;

	const render::RenderGraphTargetSetDesc rgtsd = {
		.count = 1,
		.referenceWidthMul = (int32_t)r.numerator,
		.referenceWidthDenom = (int32_t)r.denominator,
		.referenceHeightMul = (int32_t)r.numerator,
		.referenceHeightDenom = (int32_t)r.denominator,
		.createDepthStencil = (bool)(sharedDepthTargetSetId == render::RGTargetSet::Invalid),
		.targets = { { .colorFormat = render::TfR16G16B16A16F } }
	};
	const DoubleBufferedTarget visualTargetSetId = {
		renderGraph.addPersistentTargetSet(L"Previous", s_persistentVisualTargetSet[count % 2], false, rgtsd, sharedDepthTargetSetId, outputTargetSetId),
		renderGraph.addPersistentTargetSet(L"Current", s_persistentVisualTargetSet[(count + 1) % 2], false, rgtsd, sharedDepthTargetSetId, outputTargetSetId)
	};

	const render::RenderGraphTargetSetDesc rgtsd2 = {
		.count = 1,
		.referenceWidthMul = (int32_t)r.numerator,
		.referenceWidthDenom = (int32_t)r.denominator,
		.referenceHeightMul = (int32_t)r.numerator,
		.referenceHeightDenom = (int32_t)r.denominator,
		.createDepthStencil = false,
		.targets = { { .colorFormat = render::TfR16G16B16A16F } }
	};
	const render::RGTargetSet visualCopyTargetSetId = renderGraph.addTransientTargetSet(L"Visual Copy", rgtsd2, render::RGTargetSet::Invalid, outputTargetSetId);

	// Add Hi-Z texture.
	const render::RGTexture hizTextureId = m_hiZPass->addTexture(worldRenderView, renderGraph);

	const render::Buffer* lightSBuffer = m_state[worldRenderView.getIndex()].lightSBuffer;
	const render::Buffer* tileSBuffer = m_lightClusterPass->getTileSBuffer();
	const render::Buffer* lightIndexSBuffer = m_lightClusterPass->getLightIndexSBuffer();
	const render::Buffer* lightGridSBuffer = m_lightClusterPass->getLightGridSBuffer();
	const render::Buffer* lightGridIndexSBuffer = m_lightClusterPass->getLightGridIndexSBuffer();

	// Add passes to render graph.
	m_lightClusterPass->setup(worldRenderView, m_gatheredView);

	// ... using gathered renderables.
	const auto zprepassTargetSetId = m_zPrePass->setup(worldRenderView, m_gatheredView, renderGraph, hizTextureId, visualTargetSetId.current);
	const auto gbufferTargetSetId = m_gbufferPass->setup(worldRenderView, m_gatheredView, ShaderTechnique::DeferredGBufferWrite, renderGraph, hizTextureId, zprepassTargetSetId, visualTargetSetId.current);
	const auto dbufferTargetSetId = m_dbufferPass->setup(worldRenderView, m_gatheredView, renderGraph, gbufferTargetSetId, visualTargetSetId.current);
	const auto velocityTargetSetId = m_velocityPass->setup(worldRenderView, m_gatheredView, count, renderGraph, gbufferTargetSetId, visualTargetSetId.current);
	const auto halfResDepthTextureId = m_downScalePass->setup(worldRenderView, renderGraph, gbufferTargetSetId);
	const auto shadowMapAtlasTargetSetId = setupLightPass(worldRenderView, renderGraph);

	// ... using gbuffer only.
	m_hiZPass->setup(worldRenderView, renderGraph, gbufferTargetSetId, hizTextureId);

	// ... using RT TLAS.
	render::RGTexture irradianceFieldTextureId;
	const auto irradianceTargetSetId = m_irradiancePass->setup(worldRenderView, m_gatheredView, lightSBuffer, lightGridSBuffer, lightGridIndexSBuffer, needJitter, count, renderGraph, gbufferTargetSetId, velocityTargetSetId, halfResDepthTextureId, visualTargetSetId.current, irradianceFieldTextureId);
	const auto ambientOcclusionTargetSetId = m_ambientOcclusionPass->setup(worldRenderView, m_gatheredView, needJitter, count, renderGraph, gbufferTargetSetId, halfResDepthTextureId, visualTargetSetId.current);
	const auto fogVolumeTextureId = m_volumetricFogPass->setup(worldRenderView, m_gatheredView, lightSBuffer, tileSBuffer, lightIndexSBuffer, m_whiteTexture, count, m_state[worldRenderView.getIndex()].slicePositions, renderGraph, shadowMapAtlasTargetSetId);
	const auto contactShadowsTargetSetId = m_contactShadowsPass->setup(worldRenderView, m_gatheredView, needJitter, count, renderGraph, gbufferTargetSetId, visualTargetSetId.current);
	const auto reflectionsTargetSetId = m_reflectionsPass->setup(worldRenderView, m_gatheredView, lightSBuffer, lightGridSBuffer, lightGridIndexSBuffer, m_blackCubeTexture, needJitter, count, renderGraph, gbufferTargetSetId, dbufferTargetSetId, visualTargetSetId.previous, velocityTargetSetId, halfResDepthTextureId, visualTargetSetId.current);

	setupVisualPass(
		worldRenderView,
		renderGraph,
		visualTargetSetId.current,
		visualCopyTargetSetId,
		gbufferTargetSetId,
		dbufferTargetSetId,
		irradianceTargetSetId,
		irradianceFieldTextureId,
		ambientOcclusionTargetSetId,
		contactShadowsTargetSetId,
		reflectionsTargetSetId,
		shadowMapAtlasTargetSetId,
		fogVolumeTextureId,
		hizTextureId);

	const auto postDepthTargetSetId = m_postDepthPass->setup(worldRenderView, m_gatheredView, renderGraph, gbufferTargetSetId, visualTargetSetId.current, outputTargetSetId);

	if (m_entityIdPass)
		m_entityIdPass->setup(world, worldRenderView, m_gatheredView.setupAttachments, renderGraph, gbufferTargetSetId, gbufferTargetSetId, visualTargetSetId.current, filter);

	m_postProcessPass->setup(worldRenderView, m_gatheredView, count, m_whiteTexture, renderGraph, gbufferTargetSetId, postDepthTargetSetId, velocityTargetSetId, visualTargetSetId, outputTargetSetId);

	m_state[worldRenderView.getIndex()].count++;
}

void WorldRendererDeferred::setupVisualPass(
	const WorldRenderView& worldRenderView,
	render::RenderGraph& renderGraph,
	render::RGTargetSet visualWriteTargetSetId,
	render::RGTargetSet visualCopyTargetSetId,
	render::RGTargetSet gbufferTargetSetId,
	render::RGTargetSet dbufferTargetSetId,
	render::RGTargetSet irradianceTargetSetId,
	render::RGTexture irradianceFieldTextureId,
	render::RGTargetSet ambientOcclusionTargetSetId,
	render::RGTargetSet contactShadowsTargetSetId,
	render::RGTargetSet reflectionsTargetSetId,
	render::RGTargetSet shadowMapAtlasTargetSetId,
	render::RGTexture fogVolumeTextureId,
	render::RGTexture outputHiZTextureId) const
{
	T_PROFILER_SCOPE(L"World setup visual");

	const auto& shadowSettings = m_settings.shadowSettings[(int32_t)m_shadowsQuality];
	const bool shadowsEnable = (bool)(m_shadowsQuality != Quality::Disabled);

	// Find first, non-local, probe for reflections on transparent surfaces.
	const ProbeComponent* probe = nullptr;
	for (auto p : m_gatheredView.probes)
	{
		if (!p->getLocal() && p->getTexture() != nullptr)
		{
			probe = p;
			break;
		}
	}

	// Get volumetric fog volume.
	// const FogComponent* fog = m_gatheredView.fog;

	// Calculate jitter vectors.
	const uint32_t count = m_state[worldRenderView.getIndex()].count;
	const bool needJitter = m_postProcessPass->needCameraJitter();
	const Vector2 jrc = needJitter ? jitter(count) / worldRenderView.getViewSize() : Vector2::zero();
	const Vector2 jrp = needJitter ? jitter(count - 1) / worldRenderView.getViewSize() : Vector2::zero();

	// Resolve GBuffer to visual target.
	{
		// Add visual render pass.
		Ref< render::RenderPass > rp = new render::RenderPass(L"Visual; opaque");
		rp->addInput(gbufferTargetSetId);
		rp->addInput(dbufferTargetSetId);
		rp->addInput(irradianceTargetSetId);
		rp->addInput(ambientOcclusionTargetSetId);
		rp->addInput(contactShadowsTargetSetId);
		rp->addInput(reflectionsTargetSetId);
		rp->addInput(shadowMapAtlasTargetSetId);
		rp->addInput(fogVolumeTextureId);
		rp->addInput(outputHiZTextureId);
		rp->addInput(m_gatheredView.rtWorldDependency);
		for (auto attachment : m_visualAttachments)
			rp->addInput(attachment);
		for (auto attachment : m_gatheredView.setupAttachments)
			rp->addInput(attachment);

		render::Clear clear;
		clear.mask = render::CfColor;
		clear.colors[0] = Color4f(0.0f, 0.0f, 0.0f, 1.0f);
		rp->setOutput(visualWriteTargetSetId, clear, render::TfDepth, render::TfColor | render::TfDepth);

		Ref< render::Buffer > lightSBuffer = m_state[worldRenderView.getIndex()].lightSBuffer;

		rp->addBuild(
			[=, this](const render::RenderGraph& renderGraph, render::RenderContext* renderContext) {
			const WorldBuildContext wc(
				m_entityRenderers,
				renderContext);

			const auto gbufferTargetSet = renderGraph.getTargetSet(gbufferTargetSetId);
			const auto dbufferTargetSet = renderGraph.getTargetSet(dbufferTargetSetId);
			const auto irradianceTargetSet = renderGraph.getTargetSet(irradianceTargetSetId);
			const auto ambientOcclusionTargetSet = renderGraph.getTargetSet(ambientOcclusionTargetSetId);
			const auto contactShadowsTargetSet = renderGraph.getTargetSet(contactShadowsTargetSetId);
			const auto reflectionsTargetSet = renderGraph.getTargetSet(reflectionsTargetSetId);
			const auto shadowAtlasTargetSet = renderGraph.getTargetSet(shadowMapAtlasTargetSetId);
			const auto fogVolumeTexture = renderGraph.getTexture(fogVolumeTextureId);

			const auto& view = worldRenderView.getView();
			const auto& projection = worldRenderView.getProjection();

			const float viewNearZ = worldRenderView.getViewFrustum().getNearZ();
			const float viewFarZ = worldRenderView.getViewFrustum().getFarZ();
			const float viewSliceScale = ClusterDimZ / std::log(viewFarZ / viewNearZ);
			const float viewSliceBias = ClusterDimZ * std::log(viewNearZ) / std::log(viewFarZ / viewNearZ) - 0.001f;

			const Scalar p11 = projection.get(0, 0);
			const Scalar p22 = projection.get(1, 1);

			auto sharedParams = renderContext->alloc< render::ProgramParameters >();
			sharedParams->beginParameters(renderContext);
			sharedParams->setFloatParameter(ShaderParameter::Time, (float)worldRenderView.getTime());
			sharedParams->setFloatParameter(ShaderParameter::Random, s_random.nextFloat());
			sharedParams->setVectorParameter(ShaderParameter::Jitter, Vector4(jrp.x, -jrp.y, jrc.x, -jrc.y)); // Texture space.
			sharedParams->setVectorParameter(ShaderParameter::ViewDistance, Vector4(viewNearZ, viewFarZ, viewSliceScale, viewSliceBias));
			sharedParams->setVectorParameter(ShaderParameter::SlicePositions, Vector4::loadUnaligned(&m_state[worldRenderView.getIndex()].slicePositions[1]));
			sharedParams->setMatrixParameter(ShaderParameter::Projection, projection);
			sharedParams->setMatrixParameter(ShaderParameter::View, view);
			sharedParams->setMatrixParameter(ShaderParameter::ViewInverse, view.inverse());
			sharedParams->setVectorParameter(ShaderParameter::MagicCoeffs, Vector4(1.0f / p11, 1.0f / p22, 0.0f, 0.0f));

			sharedParams->setBufferViewParameter(ShaderParameter::TileSBuffer, m_lightClusterPass->getTileSBuffer()->getBufferView());
			sharedParams->setBufferViewParameter(ShaderParameter::LightIndexSBuffer, m_lightClusterPass->getLightIndexSBuffer()->getBufferView());
			sharedParams->setBufferViewParameter(ShaderParameter::LightSBuffer, lightSBuffer->getBufferView());

			LightComponent::setupSharedParameters(m_gatheredView.maskedDirectionalLight, view, m_whiteTexture, sharedParams);
			ProbeComponent::setupSharedParameters(probe, m_blackCubeTexture, sharedParams);
			VolumetricFogPass::setupSharedParameters(m_gatheredView, viewNearZ, viewFarZ, sharedParams);

			if (fogVolumeTexture != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::FogVolumeTexture, fogVolumeTexture);

			if (shadowAtlasTargetSet != nullptr)
			{
				sharedParams->setFloatParameter(ShaderParameter::ShadowBias, shadowSettings.bias);
				sharedParams->setTextureParameter(ShaderParameter::ShadowMapAtlas, shadowAtlasTargetSet->getDepthTexture());
			}
			else
			{
				sharedParams->setFloatParameter(ShaderParameter::ShadowBias, 0.0f);
				sharedParams->setTextureParameter(ShaderParameter::ShadowMapAtlas, m_whiteTexture);
			}

			sharedParams->setTextureParameter(ShaderParameter::GBufferA, gbufferTargetSet->getColorTexture(0));
			sharedParams->setTextureParameter(ShaderParameter::GBufferB, gbufferTargetSet->getColorTexture(1));
			sharedParams->setTextureParameter(ShaderParameter::GBufferC, gbufferTargetSet->getColorTexture(2));

			if (dbufferTargetSet)
			{
				sharedParams->setTextureParameter(ShaderParameter::DBufferColorMap, dbufferTargetSet->getColorTexture(0));
				sharedParams->setTextureParameter(ShaderParameter::DBufferMiscMap, dbufferTargetSet->getColorTexture(1));
				sharedParams->setTextureParameter(ShaderParameter::DBufferNormalMap, dbufferTargetSet->getColorTexture(2));
			}

			if (irradianceTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::IrradianceMap, irradianceTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::IrradianceMap, m_blackTexture);

			if (ambientOcclusionTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::OcclusionMap, ambientOcclusionTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::OcclusionMap, m_whiteTexture);

			 if (contactShadowsTargetSet != nullptr)
			 	sharedParams->setTextureParameter(ShaderParameter::ContactShadowsMap, contactShadowsTargetSet->getColorTexture(0));
			 else
			 	sharedParams->setTextureParameter(ShaderParameter::ContactShadowsMap, m_blackTexture);

			if (reflectionsTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::ReflectionMap, reflectionsTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::ReflectionMap, m_blackTexture);

			if (m_gatheredView.rtWorldTopLevel != nullptr)
				sharedParams->setAccelerationStructureParameter(ShaderParameter::TLAS, m_gatheredView.rtWorldTopLevel);

			sharedParams->endParameters(renderContext);

			const bool irradianceEnable = (bool)(m_gatheredView.irradianceGrid != nullptr);
			const bool irradianceSingle = irradianceEnable && m_gatheredView.irradianceGrid->isSingle();

			// Analytical lights; resolve with gbuffer.
			{
				render::Shader::Permutation perm;
				m_lightShader->setCombination(ShaderPermutation::IrradianceEnable, irradianceEnable, perm);
				m_lightShader->setCombination(ShaderPermutation::IrradianceSingle, irradianceSingle, perm);
				m_lightShader->setCombination(ShaderPermutation::VolumetricFogEnable, (bool)(fogVolumeTexture != nullptr), perm);
				m_lightShader->setCombination(ShaderPermutation::RayTracingEnable, (bool)(m_gatheredView.rtWorldTopLevel != nullptr), perm);
				m_screenRenderer->draw(renderContext, m_lightShader, perm, sharedParams, L"GBuffer resolve");
			}
		});

		renderGraph.addPass(rp);
	}

	// Copy visual target to be used for refraction etc.
	{
		Ref< render::RenderPass > rp = new render::RenderPass(L"Visual; copy");
		rp->addInput(visualWriteTargetSetId);
		rp->setOutput(visualCopyTargetSetId, render::TfNone, render::TfColor);
		rp->addBuild(
			[=, this](const render::RenderGraph& renderGraph, render::RenderContext* renderContext) {
			const auto visualWriteTargetSet = renderGraph.getTargetSet(visualWriteTargetSetId);

			auto params = renderContext->alloc< render::ProgramParameters >();
			params->beginParameters(renderContext);
			params->setTextureParameter(render::getParameterHandle(L"Source"), visualWriteTargetSet->getColorTexture(0));
			params->endParameters(renderContext);

			m_screenRenderer->draw(renderContext, m_copyShader, params, L"Copy");
		});

		renderGraph.addPass(rp);
	}

	// Forward visuals; transparent etc.
	{
		// Add visual render pass.
		Ref< render::RenderPass > rp = new render::RenderPass(L"Visual; non deferred");
		rp->addInput(gbufferTargetSetId);
		rp->addInput(dbufferTargetSetId);
		rp->addInput(ambientOcclusionTargetSetId);
		// rp->addInput(contactShadowsTargetSetId);
		rp->addInput(reflectionsTargetSetId);
		rp->addInput(shadowMapAtlasTargetSetId);
		rp->addInput(fogVolumeTextureId);
		rp->addInput(irradianceFieldTextureId);
		rp->addInput(outputHiZTextureId);
		rp->addInput(visualCopyTargetSetId);
		rp->addInput(m_gatheredView.rtWorldDependency);
		for (auto attachment : m_visualAttachments)
			rp->addInput(attachment);
		for (auto attachment : m_gatheredView.setupAttachments)
			rp->addInput(attachment);

		rp->setOutput(visualWriteTargetSetId, render::TfColor | render::TfDepth, render::TfColor | render::TfDepth);

		Ref< render::Buffer > lightSBuffer = m_state[worldRenderView.getIndex()].lightSBuffer;

		rp->addBuild(
			[=, this](const render::RenderGraph& renderGraph, render::RenderContext* renderContext) {
			const WorldBuildContext wc(
				m_entityRenderers,
				renderContext);

			const auto gbufferTargetSet = renderGraph.getTargetSet(gbufferTargetSetId);
			const auto dbufferTargetSet = renderGraph.getTargetSet(dbufferTargetSetId);
			const auto ambientOcclusionTargetSet = renderGraph.getTargetSet(ambientOcclusionTargetSetId);
			// const auto contactShadowsTargetSet = renderGraph.getTargetSet(contactShadowsTargetSetId);
			const auto reflectionsTargetSet = renderGraph.getTargetSet(reflectionsTargetSetId);
			const auto shadowAtlasTargetSet = renderGraph.getTargetSet(shadowMapAtlasTargetSetId);
			const auto visualCopyTargetSet = renderGraph.getTargetSet(visualCopyTargetSetId);
			const auto fogVolumeTexture = renderGraph.getTexture(fogVolumeTextureId);
			const auto irradianceFieldTexture = renderGraph.getTexture(irradianceFieldTextureId);

			const auto& view = worldRenderView.getView();
			const auto& projection = worldRenderView.getProjection();

			const float viewNearZ = worldRenderView.getViewFrustum().getNearZ();
			const float viewFarZ = worldRenderView.getViewFrustum().getFarZ();
			const float viewSliceScale = ClusterDimZ / std::log(viewFarZ / viewNearZ);
			const float viewSliceBias = ClusterDimZ * std::log(viewNearZ) / std::log(viewFarZ / viewNearZ) - 0.001f;

			const Scalar p11 = projection.get(0, 0);
			const Scalar p22 = projection.get(1, 1);

			auto sharedParams = renderContext->alloc< render::ProgramParameters >();
			sharedParams->beginParameters(renderContext);
			sharedParams->setFloatParameter(ShaderParameter::Time, (float)worldRenderView.getTime());
			sharedParams->setFloatParameter(ShaderParameter::Random, s_random.nextFloat());
			sharedParams->setVectorParameter(ShaderParameter::ViewDistance, Vector4(viewNearZ, viewFarZ, viewSliceScale, viewSliceBias));
			sharedParams->setVectorParameter(ShaderParameter::SlicePositions, Vector4::loadUnaligned(&m_state[worldRenderView.getIndex()].slicePositions[1]));
			sharedParams->setMatrixParameter(ShaderParameter::Projection, projection);
			sharedParams->setMatrixParameter(ShaderParameter::View, view);
			sharedParams->setMatrixParameter(ShaderParameter::ViewInverse, view.inverse());
			sharedParams->setVectorParameter(ShaderParameter::MagicCoeffs, Vector4(1.0f / p11, 1.0f / p22, 0.0f, 0.0f));

			if (m_gatheredView.irradianceGrid)
			{
				const auto size = m_gatheredView.irradianceGrid->getSize();
				sharedParams->setVectorParameter(ShaderParameter::IrradianceGridSize, Vector4((float)size[0] + 0.5f, (float)size[1] + 0.5f, (float)size[2] + 0.5f, 0.0f));
				sharedParams->setVectorParameter(ShaderParameter::IrradianceGridBoundsMin, m_gatheredView.irradianceGrid->getBoundingBox().mn);
				sharedParams->setVectorParameter(ShaderParameter::IrradianceGridBoundsMax, m_gatheredView.irradianceGrid->getBoundingBox().mx);
				sharedParams->setBufferViewParameter(ShaderParameter::IrradianceGridSBuffer, m_gatheredView.irradianceGrid->getBuffer()->getBufferView());
			}

			sharedParams->setBufferViewParameter(ShaderParameter::TileSBuffer, m_lightClusterPass->getTileSBuffer()->getBufferView());
			sharedParams->setBufferViewParameter(ShaderParameter::LightIndexSBuffer, m_lightClusterPass->getLightIndexSBuffer()->getBufferView());
			sharedParams->setBufferViewParameter(ShaderParameter::LightSBuffer, lightSBuffer->getBufferView());
			sharedParams->setFloatParameter(ShaderParameter::LightCount, (float)m_gatheredView.lights.size());

			LightComponent::setupSharedParameters(m_gatheredView.maskedDirectionalLight, view, m_whiteTexture, sharedParams);
			ProbeComponent::setupSharedParameters(probe, m_blackCubeTexture, sharedParams);
			VolumetricFogPass::setupSharedParameters(m_gatheredView, viewNearZ, viewFarZ, sharedParams);

			if (fogVolumeTexture != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::FogVolumeTexture, fogVolumeTexture);

			if (irradianceFieldTexture != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::IrradianceFieldTexture, irradianceFieldTexture);

			if (shadowAtlasTargetSet != nullptr)
			{
				sharedParams->setFloatParameter(ShaderParameter::ShadowBias, shadowSettings.bias);
				sharedParams->setTextureParameter(ShaderParameter::ShadowMapAtlas, shadowAtlasTargetSet->getDepthTexture());
			}
			else
			{
				sharedParams->setFloatParameter(ShaderParameter::ShadowBias, 0.0f);
				sharedParams->setTextureParameter(ShaderParameter::ShadowMapAtlas, m_whiteTexture);
			}

			sharedParams->setTextureParameter(ShaderParameter::GBufferA, gbufferTargetSet->getColorTexture(0));
			sharedParams->setTextureParameter(ShaderParameter::GBufferB, gbufferTargetSet->getColorTexture(1));
			sharedParams->setTextureParameter(ShaderParameter::GBufferC, gbufferTargetSet->getColorTexture(2));

			if (dbufferTargetSet)
			{
				sharedParams->setTextureParameter(ShaderParameter::DBufferColorMap, dbufferTargetSet->getColorTexture(0));
				sharedParams->setTextureParameter(ShaderParameter::DBufferMiscMap, dbufferTargetSet->getColorTexture(1));
				sharedParams->setTextureParameter(ShaderParameter::DBufferNormalMap, dbufferTargetSet->getColorTexture(2));
			}

			if (ambientOcclusionTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::OcclusionMap, ambientOcclusionTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::OcclusionMap, m_whiteTexture);

			// if (contactShadowsTargetSet != nullptr)
			// 	sharedParams->setTextureParameter(ShaderParameter::ContactShadowsMap, contactShadowsTargetSet->getColorTexture(0));
			// else
			// 	sharedParams->setTextureParameter(ShaderParameter::ContactShadowsMap, m_blackTexture);

			if (reflectionsTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::ReflectionMap, reflectionsTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::ReflectionMap, m_blackTexture);

			if (visualCopyTargetSet != nullptr)
				sharedParams->setTextureParameter(ShaderParameter::VisualCopyMap, visualCopyTargetSet->getColorTexture(0));
			else
				sharedParams->setTextureParameter(ShaderParameter::VisualCopyMap, m_blackTexture);

			if (m_gatheredView.rtWorldTopLevel != nullptr)
				sharedParams->setAccelerationStructureParameter(ShaderParameter::TLAS, m_gatheredView.rtWorldTopLevel);

			sharedParams->endParameters(renderContext);

			const bool irradianceEnable = (bool)(m_gatheredView.irradianceGrid != nullptr);
			const bool irradianceSingle = irradianceEnable && m_gatheredView.irradianceGrid->isSingle();

			const WorldRenderPassShared deferredColorPass(
				ShaderTechnique::DeferredColor,
				sharedParams,
				worldRenderView,
				{ { ShaderPermutation::IrradianceEnable, irradianceEnable },
					{ ShaderPermutation::IrradianceSingle, irradianceSingle },
					{ ShaderPermutation::IrradianceFieldEnable, (bool)(irradianceFieldTexture != nullptr) },
					{ ShaderPermutation::VolumetricFogEnable, (bool)(fogVolumeTexture != nullptr) },
					{ ShaderPermutation::RayTracingEnable, (bool)(m_gatheredView.rtWorldTopLevel != nullptr) } });

			for (const auto& it : m_gatheredView.renderables)
			{
				IEntityRenderer* entityRenderer = it.first;
				const GatherView::Renderable& r = it.second;
				entityRenderer->build(wc, worldRenderView, deferredColorPass, r.objects);
			}
		});

		renderGraph.addPass(rp);
	}
}

}

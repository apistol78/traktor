/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Entity/LightComponent.h"

#include "Core/Math/Random.h"
#include "Render/Context/ProgramParameters.h"
#include "World/Entity.h"
#include "World/WorldHandles.h"

#include <algorithm>

namespace traktor::world
{
namespace
{

Random s_random;

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.world.LightComponent", LightComponent, IEntityComponent)

LightComponent::LightComponent(
	LightType lightType,
	const Vector4& color,
	bool castShadow,
	float nearRange,
	float farRange,
	float radius,
	float flickerAmount,
	float flickerFilter)
	: m_owner(nullptr)
	, m_lightType(lightType)
	, m_color(color)
	, m_castShadow(castShadow)
	, m_nearRange(nearRange)
	, m_farRange(farRange)
	, m_radius(radius)
	, m_flickerAmount(flickerAmount)
	, m_flickerFilter(flickerFilter)
	, m_flickerValue(0.0f)
	, m_flickerCoeff(0.0f)
{
}

void LightComponent::destroy()
{
	m_mask = nullptr;
}

void LightComponent::setOwner(Entity* owner)
{
	m_owner = owner;
}

void LightComponent::update(const UpdateParams& update)
{
	const float flickerFilter = (update.deltaTime > FUZZY_EPSILON) ? std::min< float >(m_flickerFilter * (1.0f / 60.0f) / update.deltaTime, 1.0f) : 1.0f;
	m_flickerValue = s_random.nextFloat() * (1.0f - flickerFilter) + m_flickerValue * flickerFilter;
	m_flickerCoeff = 1.0f - m_flickerValue * m_flickerAmount;
}

void LightComponent::setTransform(const Transform& transform)
{
}

Aabb3 LightComponent::getBoundingBox() const
{
	return Aabb3();
}

Transform LightComponent::getTransform() const
{
	return m_owner->getTransform();
}

void LightComponent::setupSharedParameters(const LightComponent* maskedLight, const Matrix44& view, render::ITexture* whiteTexture, render::ProgramParameters* parameters)
{
	if (maskedLight != nullptr && maskedLight->getMask() != nullptr)
	{
		parameters->setMatrixParameter(ShaderParameter::LightMaskTransform, maskedLight->getMaskTransform() * view.inverse());
		parameters->setTextureParameter(ShaderParameter::LightMaskMap, maskedLight->getMask());
	}
	else
	{
		parameters->setMatrixParameter(ShaderParameter::LightMaskTransform, Matrix44::identity());
		parameters->setTextureParameter(ShaderParameter::LightMaskMap, whiteTexture);
	}
}

}

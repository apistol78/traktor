/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "World/Entity/BillboardComponent.h"

#include "Core/Math/Const.h"
#include "Core/Math/MathUtils.h"
#include "Core/Math/Matrix44.h"
#include "Render/ITexture.h"
#include "Render/Shader.h"

#include <cmath>

namespace traktor::world
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.world.BillboardComponent", BillboardComponent, IEntityComponent)

BillboardComponent::BillboardComponent(
	const resource::Proxy< render::Shader >& shader,
	const resource::Proxy< render::ITexture >& albedoTexture,
	const resource::Proxy< render::ITexture >& normalTexture,
	const resource::Proxy< render::ITexture >& depthTexture,
	int32_t angles,
	int32_t elevations,
	float elevationFrom,
	float elevationTo,
	float size,
	const Vector4& offset,
	const AlignedVector< Transform >& instances)
	: m_shader(shader)
	, m_albedoTexture(albedoTexture)
	, m_normalTexture(normalTexture)
	, m_depthTexture(depthTexture)
	, m_instances(instances)
	, m_size(size)
	, m_offset(offset)
{
	if (m_instances.empty())
		m_instances.push_back(Transform::identity());
	m_transforms = m_instances;

	// Quad swing around its centre as the camera move; bound the sphere it sweep.
	const float radius = m_size * 0.5f * std::sqrt(2.0f);
	const Vector4 extent(radius, radius, radius, 0.0f);
	for (const auto& instance : m_instances)
	{
		const Vector4 center = instance * m_offset.xyz1();
		m_boundingBox.contain(Aabb3(center - extent, center + extent));
	}
	m_worldBoundingBox = m_boundingBox;

	angles = max< int32_t >(angles, 1);
	elevations = max< int32_t >(elevations, 1);

	m_atlas = Vector4((float)angles, (float)elevations, m_size, 0.0f);

	m_views.reserve(angles * elevations);

	for (int32_t ey = 0; ey < elevations; ++ey)
	{
		const float elevation = (elevations > 1) ? elevationFrom + (elevationTo - elevationFrom) * ey / (elevations - 1) : elevationFrom;
		for (int32_t ex = 0; ex < angles; ++ex)
		{
			const float yaw = TWO_PI * ex / angles;

			// Inverse of the rotation the tile was rasterized with; take view axes into entity space.
			const Matrix44 orientation = (rotateX(-elevation) * rotateY(yaw)).inverse();

			m_views.push_back(View{
				orientation * Vector4(1.0f, 0.0f, 0.0f, 0.0f),
				orientation * Vector4(0.0f, 1.0f, 0.0f, 0.0f),
				orientation * Vector4(0.0f, 0.0f, 1.0f, 0.0f),
				Vector4(
					(float)ex / angles,
					(float)ey / elevations,
					(float)(ex + 1) / angles,
					(float)(ey + 1) / elevations) });
		}
	}
}

void BillboardComponent::destroy()
{
	m_shader.clear();
	m_albedoTexture.clear();
	m_normalTexture.clear();
	m_depthTexture.clear();
	m_views.clear();
}

void BillboardComponent::setOwner(Entity* owner)
{
}

void BillboardComponent::setTransform(const Transform& transform)
{
	for (size_t i = 0; i < m_instances.size(); ++i)
		m_transforms[i] = transform * m_instances[i];
	m_worldBoundingBox = m_boundingBox.transform(transform);
}

Aabb3 BillboardComponent::getBoundingBox() const
{
	return m_boundingBox;
}

void BillboardComponent::update(const UpdateParams& update)
{
}

const BillboardComponent::View& BillboardComponent::findView(const Vector4& direction) const
{
	T_ASSERT(!m_views.empty());

	const Vector4 d = direction.xyz0().normalized();

	const View* best = &m_views.front();
	Scalar bestDot = dot3(best->forward, d);

	for (uint32_t i = 1; i < m_views.size(); ++i)
	{
		const Scalar k = dot3(m_views[i].forward, d);
		if (k > bestDot)
		{
			bestDot = k;
			best = &m_views[i];
		}
	}

	return *best;
}

}

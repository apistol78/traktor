/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Animation/RagDoll/RagDollPoseController.h"

#include "Animation/Joint.h"
#include "Animation/Skeleton.h"
#include "Core/Misc/SafeDestroy.h"
#include "Physics/Body.h"
#include "Physics/Joint.h"
#include "World/Entity.h"

#include <functional>

namespace traktor::animation
{
namespace
{

// Limbs are created disabled, so a character whose animation graph merely has a rag
// doll state doesn't simulate a hidden rag doll all its life; they're put into the
// physics world when the rag doll is first used, i.e. its state is entered (reset)
// or it's evaluated directly as the skeleton's pose controller.
void enableLimbs(const RefArray< physics::Body >& limbs)
{
	for (auto limb : limbs)
	{
		if (limb && !limb->isEnable())
			limb->setEnable(true);
	}
}

// Before first use the limbs aren't in the physics world; an impulse then must be
// dropped since the backend would activate a body outside of the world. Not a loss,
// reset() starts the rag doll from rest anyway.
bool limbsEnabled(const RefArray< physics::Body >& limbs)
{
	for (auto limb : limbs)
	{
		if (limb && !limb->isEnable())
			return false;
	}
	return true;
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.animation.RagDollPoseController", RagDollPoseController, IPoseController)

RagDollPoseController::~RagDollPoseController()
{
	destroy();
}

bool RagDollPoseController::create(
	const RefArray< physics::Body >& limbs,
	const RefArray< const physics::ShapeDesc >& limbShapes,
	const RefArray< physics::Joint >& joints,
	const AlignedVector< AlignedVector< Binding > >& jointBindings,
	const Binding& driveBinding,
	const Transform& worldTransform
)
{
	m_limbs = limbs;
	m_limbShapes = limbShapes;
	m_joints = joints;
	m_jointBindings = jointBindings;
	m_driveBinding = driveBinding;
	m_worldTransform = worldTransform;
	return true;
}

void RagDollPoseController::destroy()
{
	safeDestroy(m_joints);
	safeDestroy(m_limbs);
	m_limbShapes.resize(0);
	m_jointBindings.clear();
}

void RagDollPoseController::setOwner(world::Entity* owner)
{
	for (auto limb : m_limbs)
	{
		if (limb)
			limb->setOwner(owner);
	}
}

void RagDollPoseController::setTransform(const Transform& transform)
{
	// Calculate delta transform since last update and move all limbs accordingly.
	const Transform deltaTransform = transform * m_worldTransform.inverse();
	for (auto limb : m_limbs)
	{
		if (limb)
			limb->setTransform(deltaTransform * limb->getTransform());
	}
	m_worldTransform = transform;
}

bool RagDollPoseController::getEntityTransform(Transform& outEntityTransform) const
{
	outEntityTransform = m_worldTransform;
	return true;
}

void RagDollPoseController::reset(
	const Transform& worldTransform,
	const Skeleton* skeleton,
	const AlignedVector< Transform >& poseTransforms)
{
	m_worldTransform = worldTransform;

	enableLimbs(m_limbs);

	// Place each limb so that, when evaluated, it reproduces the given pose; i.e. invert
	// evaluate()'s "jointObject = worldInv * limbWorld * limbToJoint". Also clear motion so
	// the rag doll starts from rest in the target pose.
	for (uint32_t i = 0; i < m_jointBindings.size() && i < poseTransforms.size(); ++i)
	{
		for (const auto& binding : m_jointBindings[i])
		{
			physics::Body* limb = m_limbs[binding.limb];
			if (!limb)
				continue;

			limb->setTransform(worldTransform * poseTransforms[i] * binding.limbToJoint.inverse());
			limb->setLinearVelocity(Vector4::zero());
			limb->setAngularVelocity(Vector4::zero());
			limb->setActive(true);
		}
	}

	// Keep the entity where it is when the rag doll takes over; it then follows the drive joint
	// from here, else the owner would leap up to the joint and drag any blended pose along.
	if (m_driveBinding.limb >= 0)
	{
		const Transform trackedJointTransform = m_limbs[m_driveBinding.limb]->getTransform() * m_driveBinding.limbToJoint;
		m_driveOffset = (trackedJointTransform.translation() - worldTransform.translation()).xyz0();
	}
}

bool RagDollPoseController::evaluate(
	float time,
	float deltaTime,
	const Transform& worldTransform,
	const Skeleton* skeleton,
	const AlignedVector< Transform >& boneTransforms,
	AlignedVector< Transform >& outPoseTransforms
)
{
	enableLimbs(m_limbs);

	Transform entityTransform = worldTransform;
	if (m_driveBinding.limb >= 0)
	{
		const Transform trackedJointTransform = m_limbs[m_driveBinding.limb]->getTransform() * m_driveBinding.limbToJoint;
		entityTransform = Transform((trackedJointTransform.translation() - m_driveOffset).xyz1(), worldTransform.rotation());
	}

	const Transform worldTransformInv = worldTransform.inverse();
	const uint32_t jointCount = skeleton->getJointCount();

	outPoseTransforms.resize(jointCount);

	// Guards against resolving a joint more than once; also breaks any accidental
	// parent cycle in the skeleton.
	AlignedVector< uint8_t > resolved(jointCount, 0);

	// Reconstruct the object space transform of a joint. Joints influenced by one or
	// more limbs are driven directly by their physics bodies; joints without any
	// influence follow their parent, keeping their relative animation pose, so that
	// they are not left behind in object space when the parent is driven by physics.
	std::function< const Transform& (int32_t) > resolve = [&](int32_t index) -> const Transform&
	{
		if (resolved[index])
			return outPoseTransforms[index];
		resolved[index] = 1;

		// Driven directly by any influencing limb bodies.
		if ((size_t)index < m_jointBindings.size())
		{
			Transform pose;
			Scalar totalWeight = 0.0_simd;
			bool first = true;
			for (const auto& binding : m_jointBindings[index])
			{
				const physics::Body* limb = m_limbs[binding.limb];
				if (!limb)
					continue;

				const Transform limbTransform = worldTransformInv * limb->getTransform();
				const Transform jointTransform = limbTransform * binding.limbToJoint;

				if (first)
				{
					pose = jointTransform;
					totalWeight = binding.weight;
					first = false;
				}
				else
				{
					totalWeight += binding.weight;
					pose = lerp(pose, jointTransform, binding.weight / totalWeight);
				}
			}
			if (!first)
			{
				outPoseTransforms[index] = pose;
				return outPoseTransforms[index];
			}
		}

		// Not influenced; follow parent keeping the relative animation pose.
		const int32_t parent = skeleton->getJoint(index)->getParent();
		if (parent >= 0)
		{
			const Transform localTransform = boneTransforms[parent].inverse() * boneTransforms[index];
			outPoseTransforms[index] = resolve(parent) * localTransform;
		}
		else
			outPoseTransforms[index] = boneTransforms[index];

		return outPoseTransforms[index];
	};

	for (uint32_t i = 0; i < jointCount; ++i)
		resolve(i);

	m_worldTransform = entityTransform;
	return true;
}

void RagDollPoseController::getPoseControllersOf(const TypeInfo& type, bool activeOnly, RefArray< IPoseController >& outControllers)
{
	if (is_type_of(type, type_of< RagDollPoseController >()))
		outControllers.push_back(this);
}

void RagDollPoseController::addImpulse(const Vector4& impulse)
{
	if (!limbsEnabled(m_limbs))
		return;

	// Total mass of the dynamic limbs (inverse mass of 0 => static/kinematic; skipped).
	Scalar totalMass = 0.0_simd;
	for (auto limb : m_limbs)
	{
		if (!limb)
			continue;
		const float invMass = limb->getInverseMass();
		if (invMass > 0.0f)
			totalMass += Scalar(1.0f / invMass);
	}
	if (totalMass <= 0.0_simd)
		return;

	// Distribute the impulse across the limbs in proportion to their mass: each limb gets
	// impulse * (m / totalMass), so the momentum change sums to exactly 'impulse' and every
	// limb receives the same velocity change (impulse / totalMass). That is equivalent to
	// applying the impulse at the rag doll's centre of mass - a coherent whole-body push.
	for (auto limb : m_limbs)
	{
		if (!limb)
			continue;
		const float invMass = limb->getInverseMass();
		if (invMass <= 0.0f)
			continue;
		const Scalar mass(1.0f / invMass);
		limb->addLinearImpulse(impulse * (mass / totalMass), false);
		limb->setActive(true);
	}
}

void RagDollPoseController::addImpulseAt(const Vector4& at, const Vector4& impulse)
{
	if (!limbsEnabled(m_limbs))
		return;

	// Apply the impulse at a world-space point to the nearest limb, so it gains both
	// linear and angular velocity (a localized hit); the joints then drag the rest of
	// the rag doll along. Contrast with addImpulse, which shoves the whole body
	// uniformly with no point of application.
	physics::Body* nearest = nullptr;
	Scalar nearestDistanceSq = 0.0_simd;
	for (auto limb : m_limbs)
	{
		if (!limb)
			continue;
		const Scalar distanceSq = (limb->getTransform().translation() - at).xyz0().length2();
		if (nearest == nullptr || distanceSq < nearestDistanceSq)
		{
			nearest = limb;
			nearestDistanceSq = distanceSq;
		}
	}
	if (nearest != nullptr)
	{
		nearest->addImpulse(at.xyz1(), impulse.xyz0(), false);
		nearest->setActive(true);
	}
}

}

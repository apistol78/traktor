/*
 * TRAKTOR
 * Copyright (c) 2023-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Math/Const.h"
#include "Core/Serialization/DeepClone.h"
#include "Drawing/Image.h"
#include "Model/Model.h"
#include "Model/ModelRasterizer.h"
#include "Model/Operations/CalculateNormals.h"
#include "Model/Operations/Triangulate.h"
#include "Physics/Editor/MeshAssetRasterizer.h"

namespace traktor::physics
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.physics.MeshAssetRasterizer", MeshAssetRasterizer, Object)

bool MeshAssetRasterizer::generate(const model::Model* model, drawing::Image* outImage) const
{
	Ref< model::Model > preparedModel = DeepClone(model).create< model::Model >();
	if (!preparedModel)
		return false;

	// Imported models are neither triangulated nor have any normals.
	preparedModel->apply(model::CalculateNormals(false));
	preparedModel->apply(model::Triangulate());

	// Rasterize model.
	const Aabb3 boundingBox = preparedModel->getBoundingBox();
	const Scalar maxExtent = (boundingBox.getExtent() * Vector4(1.0f, 1.0f, 0.0f, 0.0f)).max();
	const Scalar invMaxExtent = 1.0_simd / maxExtent;
	const Matrix44 modelView = translate(0.0f, 0.0f, 2.5f) * scale(invMaxExtent, invMaxExtent, invMaxExtent) * rotateY(/*asset->getPreviewAngle()*/3.0f) * translate(-boundingBox.getCenter());
	return model::ModelRasterizer().generate(preparedModel, modelView, outImage);
}

}

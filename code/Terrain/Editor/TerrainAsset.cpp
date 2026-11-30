/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/TerrainAsset.h"

#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberStaticArray.h"
#include "Heightfield/Heightfield.h"
#include "Render/Shader.h"
#include "Resource/Member.h"

namespace traktor::terrain
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.terrain.TerrainAsset", 8, TerrainAsset, ISerializable)

void TerrainAsset::serialize(ISerializer& s)
{
	T_ASSERT(s.getVersion() >= 6);

	s >> Member< uint32_t >(L"detailSkip", m_detailSkip);
	s >> Member< uint32_t >(L"patchDim", m_patchDim);
	s >> resource::Member< hf::Heightfield >(L"heightfield", m_heightfield);

	if (s.getVersion< TerrainAsset >() >= 8)
		s >> MemberAlignedVector< resource::Id< render::Shader >, resource::Member< render::Shader > >(L"surfaceShaders", m_surfaceShaders);
	else if (s.getVersion< TerrainAsset >() >= 7)
	{
		resource::Id< render::Shader > surfaceShaders[4];
		s >> MemberStaticArray< resource::Id< render::Shader >, sizeof_array(surfaceShaders), resource::Member< render::Shader > >(L"surfaceShaders", surfaceShaders);
		for (const auto& surfaceShader : surfaceShaders)
			m_surfaceShaders.push_back(surfaceShader);
	}
	else
	{
		m_surfaceShaders.resize(1);
		s >> resource::Member< render::Shader >(L"surfaceShader", m_surfaceShaders[0]);
	}
}

}

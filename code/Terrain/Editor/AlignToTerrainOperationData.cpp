/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Terrain/Editor/AlignToTerrainOperationData.h"

#include "Core/Log/Log.h"
#include "Core/Serialization/AttributeRange.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/Member.h"
#include "Core/Serialization/MemberAlignedVector.h"
#include "Core/Serialization/MemberEnum.h"
#include "Core/Serialization/MemberRefArray.h"

namespace traktor::terrain
{

T_IMPLEMENT_RTTI_EDIT_CLASS(L"traktor.terrain.AlignToTerrainOperationData", 4, AlignToTerrainOperationData, scene::ISceneOperationData)

void AlignToTerrainOperationData::serialize(ISerializer& s)
{
	const MemberEnum< Orientation >::Key c_Orientation_Keys[] = {
		{ L"None", Orientation::None },
		{ L"Align", Orientation::Align },
		{ L"AlignRandomHeading", Orientation::AlignRandomHeading },
		{ L"RandomHeading", Orientation::RandomHeading },
		{ L"Random", Orientation::Random },
		{ 0 }
	};

	const MemberEnum< GroundFit >::Key c_GroundFit_Keys[] = {
		{ L"Center", GroundFit::Center },
		{ L"Lowest", GroundFit::Lowest },
		{ L"Average", GroundFit::Average },
		{ L"Highest", GroundFit::Highest },
		{ 0 }
	};

	if (s.getVersion< AlignToTerrainOperationData >() >= 4)
		s >> MemberRefArray< world::PropertyEntityReference >(L"layers", m_layers);
	else
	{
		AlignedVector< std::wstring > layerNames;
		s >> MemberAlignedVector< std::wstring >(L"layers", layerNames);
		for (const auto& layerName : layerNames)
			log::warning << L"AlignToTerrain; layer \"" << layerName << L"\" is referred by name, must be set again." << Endl;
	}

	if (s.getVersion< AlignToTerrainOperationData >() >= 3)
		s >> MemberEnum< Orientation >(L"orientation", m_orientation, c_Orientation_Keys);
	else
	{
		bool alignOrientation = false;
		bool randomHeadingAngle = false;

		s >> Member< bool >(L"alignOrientation", alignOrientation);
		if (s.getVersion< AlignToTerrainOperationData >() >= 1)
			s >> Member< bool >(L"randomHeadingAngle", randomHeadingAngle);

		if (alignOrientation)
			m_orientation = randomHeadingAngle ? Orientation::AlignRandomHeading : Orientation::Align;
		else
			m_orientation = randomHeadingAngle ? Orientation::RandomHeading : Orientation::None;
	}

	s >> Member< float >(L"upness", m_upness, AttributeRange(0.0f, 1.0f));
	s >> Member< float >(L"offset", m_offset);

	if (s.getVersion< AlignToTerrainOperationData >() >= 2)
	{
		s >> MemberEnum< GroundFit >(L"groundFit", m_groundFit, c_GroundFit_Keys);
		s >> Member< float >(L"contactRatio", m_contactRatio, AttributeRange(0.0f, 1.0f));
	}
}

}

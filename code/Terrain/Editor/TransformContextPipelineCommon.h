/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Database/Database.h"
#include "Editor/IPipelineCommon.h"
#include "Scene/Editor/ISceneOperator.h"

namespace traktor::terrain
{

/*! Pipeline common interface backed by a scene operator transform context.
 * \ingroup Terrain
 *
 * Lets entity replicators generate models both at pipeline time and from editor preview.
 */
class TransformContextPipelineCommon : public editor::IPipelineCommon
{
public:
	explicit TransformContextPipelineCommon(const scene::ISceneOperator::TransformContext& context)
		: m_context(context)
	{
	}

	virtual db::Database* getSourceDatabase() const override final
	{
		return m_context.getSourceDatabase();
	}

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) override final
	{
		return m_context.getObjectReadOnly(instanceGuid);
	}

	virtual IPersistentCache* getPersistentCache() const override final
	{
		return m_context.getPersistentCache();
	}

private:
	const scene::ISceneOperator::TransformContext& m_context;
};

}

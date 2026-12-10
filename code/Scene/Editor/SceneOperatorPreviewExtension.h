/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Guid.h"
#include "Core/Ref.h"
#include "Core/RefArray.h"
#include "Core/Containers/AlignedVector.h"
#include "Core/Containers/SmallMap.h"
#include "Core/Math/Transform.h"
#include "Scene/Editor/ISceneEditorUIExtension.h"

namespace traktor::ui
{

class ToolBarButton;

}

namespace traktor::world
{

class EntityData;
class EntityStreamingComponent;
class EntityStreamingComponentData;

}

namespace traktor::scene
{

class PostBuildEvent;
class PostFrameEvent;
class PostModifyEvent;
class SceneAsset;
class SceneEditorContext;
class SceneOperatorChain;

/*! Preview of scene as transformed by geometric operators; entities which only operators create are streamed around camera. */
class SceneOperatorPreviewExtension : public ISceneEditorUIExtension
{
	T_RTTI_CLASS;

public:
	explicit SceneOperatorPreviewExtension(SceneEditorContext* context);

	virtual bool create(ui::Widget* parent, ui::ToolBar* toolBar) override final;

	virtual bool handleCommand(const ui::Command& command) override final;

	virtual void handleDatabaseEvent(db::Database* database, const Guid& eventId) override final;

private:
	/*! Transform operators derived for an authored entity, and the authored transform it was derived from. */
	struct DerivedTransform
	{
		Transform authored;
		Transform derived;
	};

	/*! Transforms, and entities, the operators derived for one state of the scene. */
	struct CachedState
	{
		uint32_t hash;
		SmallMap< Guid, DerivedTransform > transforms;
		Ref< world::EntityStreamingComponentData > derived;
	};

	SceneEditorContext* m_context;
	Ref< ui::ToolBar > m_toolBar;
	Ref< ui::ToolBarButton > m_toolRunOperators;
	Ref< scene::SceneOperatorChain > m_chain;
	SmallMap< Guid, DerivedTransform > m_transforms;
	Ref< world::EntityStreamingComponentData > m_derived;	//!< Cells of entities which only operators create; null if none.
	Ref< world::EntityStreamingComponentData > m_streamed;	//!< Cells which streaming were created from.
	Ref< world::EntityStreamingComponent > m_streaming;
	AlignedVector< CachedState > m_cache;
	bool m_pending = false;
	bool m_restream = false;	//!< Streamed entities are created again even if same are derived, since what they're created from might have changed.
	bool m_autoUpdate = true;	//!< Operators run as scene is edited, else only when requested.

	/*! Apply what operators derive for current state of scene; unless run, only a state derived earlier is used. */
	void apply(bool run);

	/*! Take the state derived for a state of the scene into use; false if there is none. */
	bool useCachedState(uint32_t hash);

	/*! Keep the state derived for a state of the scene. */
	void cacheState(uint32_t hash);

	/*! Collect transforms of authored entities, and entities which only operators create, from children of parent; derived entities of hidden parents are hidden. */
	void collectEntities(const world::EntityData* parent, bool hidden, const SmallMap< Guid, Transform >& authoredTransforms, RefArray< world::EntityData >& outDerived);

	/*! Group entities into cells, streamed as entity streaming operation of scene would. */
	Ref< world::EntityStreamingComponentData > createDerived(const SceneAsset* sceneAsset, const RefArray< world::EntityData >& entityData) const;

	void updateEntities();

	/*! Take derived entities into use without streaming them again, entities which differ are updated in place. */
	void updateStreamed();

	/*! Replace streaming if derived entities changed, add streamed entities back after world is rebuilt and stream around camera. */
	void updateStreaming();

	void eventPostBuild(PostBuildEvent* event);

	void eventPostFrame(PostFrameEvent* event);

	void eventPostModify(PostModifyEvent* event);
};

}

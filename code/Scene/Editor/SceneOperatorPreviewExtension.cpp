/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/SceneOperatorPreviewExtension.h"

#include "Core/Containers/SmallMap.h"
#include "Core/Log/Log.h"
#include "Core/Math/Transform.h"
#include "Core/Misc/ObjectStore.h"
#include "Core/Serialization/DeepClone.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyGroup.h"
#include "Database/Database.h"
#include "Editor/IEditor.h"
#include "Editor/Pipeline/PipelineSettings.h"
#include "I18N/Text.h"
#include "Physics/PhysicsManager.h"
#include "Render/IRenderSystem.h"
#include "Resource/IResourceManager.h"
#include "Scene/Editor/Camera.h"
#include "Scene/Editor/EntityAdapter.h"
#include "Scene/Editor/EntityStreamingBillboardBuilder.h"
#include "Scene/Editor/EntityStreamingOperationData.h"
#include "Scene/Editor/Events/PostBuildEvent.h"
#include "Scene/Editor/Events/PostFrameEvent.h"
#include "Scene/Editor/Events/PostModifyEvent.h"
#include "Scene/Editor/ISceneEditorPlugin.h"
#include "Scene/Editor/SceneAsset.h"
#include "Scene/Editor/SceneEditorContext.h"
#include "Scene/Editor/SceneOperatorChain.h"
#include "Scene/Scene.h"
#include "Ui/StyleBitmap.h"
#include "Ui/ToolBar/ToolBar.h"
#include "Ui/ToolBar/ToolBarButton.h"
#include "World/Editor/Traverser.h"
#include "World/Entity.h"
#include "World/Entity/BillboardComponentData.h"
#include "World/Entity/EntityStreamingComponent.h"
#include "World/Entity/EntityStreamingComponentData.h"
#include "World/Entity/ExternalEntityData.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityBuilder.h"
#include "World/EntityData.h"
#include "World/EntityFactory.h"
#include "World/IEntityFactory.h"
#include "World/World.h"

#include <algorithm>
#include <cmath>

namespace traktor::scene
{
namespace
{

const Scalar c_positionEpsilon(1e-4f);

/*! Editor-side transform context; reads source objects from the source database and exposes the editor's world. */
class EditorTransformContext : public ISceneOperator::TransformContext
{
public:
	explicit EditorTransformContext(db::Database* database, IPersistentCache* persistentCache, world::World* world)
		: m_database(database)
		, m_persistentCache(persistentCache)
		, m_world(world)
	{
	}

	virtual Ref< const ISerializable > getObjectReadOnly(const Guid& instanceGuid) const override final
	{
		return m_database ? m_database->getObjectReadOnly(instanceGuid) : nullptr;
	}

	virtual db::Database* getSourceDatabase() const override final
	{
		return m_database;
	}

	virtual IPersistentCache* getPersistentCache() const override final
	{
		return m_persistentCache;
	}

	virtual world::World* getWorld() const override final
	{
		return m_world;
	}

private:
	db::Database* m_database;
	IPersistentCache* m_persistentCache;
	world::World* m_world;
};

/*! Whether same entities, by id, are streamed in same cells and at same distances. */
bool sameDerived(const world::EntityStreamingComponentData* lh, const world::EntityStreamingComponentData* rh)
{
	if (lh == rh)
		return true;
	if (!lh || !rh)
		return false;

	if (lh->getLoadDistance() != rh->getLoadDistance() || lh->getUnloadDistance() != rh->getUnloadDistance())
		return false;
	if (lh->getHlodLoadDistance() != rh->getHlodLoadDistance() || lh->getHlodUnloadDistance() != rh->getHlodUnloadDistance())
		return false;

	const auto& lhCells = lh->getCells();
	const auto& rhCells = rh->getCells();
	if (lhCells.size() != rhCells.size())
		return false;

	for (size_t i = 0; i < lhCells.size(); ++i)
	{
		const RefArray< world::EntityData >& lhEntities = lhCells[i].entityData;
		const RefArray< world::EntityData >& rhEntities = rhCells[i].entityData;
		if (lhEntities.size() != rhEntities.size())
			return false;

		for (size_t j = 0; j < lhEntities.size(); ++j)
			if (lhEntities[j]->getId() != rhEntities[j]->getId())
				return false;
	}

	return true;
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.scene.SceneOperatorPreviewExtension", SceneOperatorPreviewExtension, ISceneEditorUIExtension)

SceneOperatorPreviewExtension::SceneOperatorPreviewExtension(SceneEditorContext* context)
	: m_context(context)
{
}

bool SceneOperatorPreviewExtension::create(ui::Widget* parent, ui::ToolBar* toolBar)
{
	// Instantiate the geometric operator chain used for live preview.
	editor::PipelineSettings settings(m_context->getEditor()->getSettings());
	m_chain = new SceneOperatorChain();
	if (!m_chain->create(&settings))
	{
		log::warning << L"Scene preview transform disabled; unable to create operator chain." << Endl;
		m_chain = nullptr;
	}

	m_autoUpdate = m_context->getEditor()->getSettings()->getProperty< bool >(L"SceneEditor.AutoUpdateOperators", true);

	m_toolBar = toolBar;
	m_toolRunOperators = new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_RUN_OPERATORS"), toolBar->addImage(new ui::StyleBitmap(L"Scene.RunOperators")), ui::Command(L"Scene.Editor.RunOperators"));
	m_toolRunOperators->setEnable(!m_autoUpdate);
	toolBar->addItem(m_toolRunOperators);

	m_context->addEventHandler< PostBuildEvent >(this, &SceneOperatorPreviewExtension::eventPostBuild);
	m_context->addEventHandler< PostFrameEvent >(this, &SceneOperatorPreviewExtension::eventPostFrame);
	m_context->addEventHandler< PostModifyEvent >(this, &SceneOperatorPreviewExtension::eventPostModify);
	return true;
}

bool SceneOperatorPreviewExtension::handleCommand(const ui::Command& command)
{
	if (command == L"Scene.Editor.RunOperators")
	{
		apply(true);
		return true;
	}
	else if (command == L"Editor.SettingsChanged")
	{
		// Catch up with edits made while operators weren't updated automatically.
		const bool autoUpdate = m_context->getEditor()->getSettings()->getProperty< bool >(L"SceneEditor.AutoUpdateOperators", true);
		if (autoUpdate && !m_autoUpdate)
		{
			m_pending = true;
			m_context->enqueueRedraw(nullptr);
		}
		m_autoUpdate = autoUpdate;
		m_toolRunOperators->setEnable(!m_autoUpdate);
		m_toolBar->update();
	}
	return false;
}

void SceneOperatorPreviewExtension::handleDatabaseEvent(db::Database* database, const Guid& eventId)
{
	// Operators might read what changed, thus state is derived again.
	m_derivedHash = 0;
	m_restream = true;
	m_pending = true;
	m_context->enqueueRedraw(nullptr);
}

void SceneOperatorPreviewExtension::apply(bool run)
{
	SceneAsset* authored = m_context->getSceneAsset();
	if (!m_chain || m_chain->empty() || !authored || authored->getOperationData().empty())
	{
		m_pending = false;
		m_derived = nullptr;
		m_derivedHash = 0;
		updateStreaming();
		return;
	}

	// Defer while the user is modifying entities so movement remains responsive.
	if (m_context->isModifyInProgress())
	{
		m_pending = true;
		return;
	}

	m_pending = false;

	// Running the chain is expensive while hashing the scene is not; only run if scene has changed.
	const uint32_t hash = DeepHash(authored).get();
	if (hash != m_derivedHash)
	{
		// Until operators run again, what they derived last is kept for entities not moved since.
		if (!run)
		{
			updateEntities();
			updateStreaming();
			return;
		}

		Scene* scene = m_context->getScene();
		EditorTransformContext context(m_context->getSourceDatabase(), m_context->getEditor()->getPersistentCache(), scene ? scene->getWorld() : nullptr);

		// Run geometric operators on a throwaway clone so they start from canonical transforms.
		Ref< SceneAsset > working = DeepClone(authored).create< SceneAsset >();
		if (!working)
			return;
		if (!m_chain->apply(working, context))
			return;

		SmallMap< Guid, Transform > authoredTransforms;
		for (auto layer : authored->getLayers())
			world::Traverser::visit(layer, [&](const world::EntityData* entityData) -> world::Traverser::Result {
				authoredTransforms[entityData->getId()] = entityData->getTransform();
				return world::Traverser::Result::Continue;
			});

		RefArray< world::EntityData > derived;
		m_transforms.clear();
		for (auto layer : working->getLayers())
			collectEntities(layer, !layer->getState().visible, authoredTransforms, derived);

		m_derived = createDerived(authored, derived);
		m_derivedHash = hash;
	}

	// Streamed entities are kept as long as operators derive same entities.
	if (!m_restream && m_derived != m_streamed && sameDerived(m_derived, m_streamed))
		updateStreamed();
	m_restream = false;

	updateEntities();
	updateStreaming();
}

void SceneOperatorPreviewExtension::collectEntities(const world::EntityData* parent, bool hidden, const SmallMap< Guid, Transform >& authoredTransforms, RefArray< world::EntityData >& outDerived)
{
	world::Traverser::visit(parent, [&](const world::EntityData* entityData) -> world::Traverser::Result {
		const bool entityHidden = hidden || !entityData->getState().visible;

		const Guid& id = entityData->getId();
		if (!id.isNull())
		{
			// Entities which aren't authored are derived, except groups which operators create, such as layers.
			const auto it = authoredTransforms.find(id);
			if (it != authoredTransforms.end())
				m_transforms[id] = { it->second, entityData->getTransform() };
			else if (entityData->getComponent< world::GroupComponentData >() == nullptr)
			{
				// Hidden entities are derived as well, thus showing them doesn't stream them again.
				world::EntityData* derived = const_cast< world::EntityData* >(entityData);
				if (entityHidden)
					derived->setState(world::EntityState::None, world::EntityState::Visible);
				outDerived.push_back(derived);
				return world::Traverser::Result::Skip;
			}
		}

		// Children of a hidden entity are hidden.
		if (entityHidden == hidden)
			return world::Traverser::Result::Continue;

		collectEntities(entityData, true, authoredTransforms, outDerived);
		return world::Traverser::Result::Skip;
	});
}

Ref< world::EntityStreamingComponentData > SceneOperatorPreviewExtension::createDerived(const SceneAsset* sceneAsset, const RefArray< world::EntityData >& entityData) const
{
	if (entityData.empty())
		return nullptr;

	const EntityStreamingOperationData* operationData = sceneAsset->getOperationData< EntityStreamingOperationData >();

	// Entities sorted by cell; each run of entities in same cell become a cell.
	const float cellSize = std::max(operationData->getCellSize(), 1.0f);
	AlignedVector< std::pair< int64_t, uint32_t > > cellEntities;
	cellEntities.reserve(entityData.size());
	for (uint32_t i = 0; i < (uint32_t)entityData.size(); ++i)
	{
		const Vector4 p = entityData[i]->getTransform().translation();
		const int32_t cx = (int32_t)std::floor((float)p.x() / cellSize);
		const int32_t cz = (int32_t)std::floor((float)p.z() / cellSize);
		cellEntities.push_back({ ((int64_t)cz << 32) | (uint32_t)cx, i });
	}
	std::sort(cellEntities.begin(), cellEntities.end());

	AlignedVector< world::EntityStreamingComponentData::Cell > cells;
	for (size_t i = 0; i < cellEntities.size(); ++i)
	{
		if (i == 0 || cellEntities[i].first != cellEntities[i - 1].first)
			cells.push_back(world::EntityStreamingComponentData::Cell());

		world::EntityData* cellEntityData = entityData[cellEntities[i].second];
		cells.back().boundingBox.contain(cellEntityData->getTransform().translation());
		cells.back().entityData.push_back(cellEntityData);
	}

	// Each billboard stand in for one entity, with same id, thus both are updated alike when operators run.
	db::Database* outputDatabase = m_context->getEditor()->getOutputDatabase();
	SmallMap< Guid, Ref< world::BillboardComponentData > > billboards;
	for (auto& cell : cells)
	{
		AlignedVector< std::pair< Guid, const world::EntityData* > > cellBillboards;
		for (auto cellEntityData : cell.entityData)
		{
			const world::ExternalEntityData* externalEntityData = dynamic_type_cast< const world::ExternalEntityData* >(cellEntityData);
			if (!externalEntityData)
				continue;

			const Guid& externalId = externalEntityData->getEntityData();
			auto it = billboards.find(externalId);
			if (it == billboards.end())
			{
				billboards[externalId] = outputDatabase->getObjectReadOnly< world::BillboardComponentData >(EntityStreamingBillboardBuilder::previewId(externalId));
				it = billboards.find(externalId);
			}
			if (it->second)
				cellBillboards.push_back({ externalId, cellEntityData });
		}

		// Billboards sharing atlas are kept together so they are drawn in same batch.
		std::stable_sort(cellBillboards.begin(), cellBillboards.end(), [](const auto& lh, const auto& rh) {
			return lh.first < rh.first;
		});
		for (const auto& cellBillboard : cellBillboards)
		{
			Ref< world::EntityData > billboardEntityData = new world::EntityData();
			billboardEntityData->setId(cellBillboard.second->getId());
			billboardEntityData->setName(cellBillboard.second->getName());
			billboardEntityData->setState(cellBillboard.second->getState(), world::EntityState::All);
			billboardEntityData->setComponent(billboards[cellBillboard.first]);
			billboardEntityData->setTransform(cellBillboard.second->getTransform());
			cell.hlodEntityData.push_back(billboardEntityData);
		}
	}

	Ref< world::EntityStreamingComponentData > data = new world::EntityStreamingComponentData();
	data->setLoadDistance(operationData->getLoadDistance());
	data->setUnloadDistance(std::max(operationData->getUnloadDistance(), operationData->getLoadDistance()));
	data->setHlodLoadDistance(operationData->getHlodLoadDistance());
	data->setHlodUnloadDistance(std::max(operationData->getHlodUnloadDistance(), operationData->getHlodLoadDistance()));
	data->setCells(cells);
	return data;
}

void SceneOperatorPreviewExtension::updateEntities()
{
	// Copy transforms onto the live rendered entities only.
	bool anyChanged = false;
	for (auto adapter : m_context->getEntities(SceneEditorContext::GfDescendants))
	{
		world::Entity* entity = adapter->getEntity();
		if (!entity)
			continue;

		const auto it = m_transforms.find(adapter->getId());
		if (it == m_transforms.end())
			continue;

		// Entities moved since operators ran are kept where authored.
		if (adapter->getTransform0() != it->second.authored)
			continue;

		const Transform& target = it->second.derived;
		const Transform current = entity->getTransform();
		if (
			(current.translation() - target.translation()).length() > c_positionEpsilon ||
			current.rotation() != target.rotation()
		)
		{
			// Entity re-enter world at target, thus components anchored in world, such as joints, follow.
			world::World* world = entity->getWorld();
			if (world)
				world->removeEntity(entity);
			entity->setTransform(target);
			if (world)
				world->addEntity(entity);
			anyChanged = true;
		}
	}

	if (anyChanged)
		m_context->enqueueRedraw(nullptr);
}

void SceneOperatorPreviewExtension::updateStreamed()
{
	AlignedVector< std::pair< Guid, const world::EntityData* > > changed;
	const auto& streamedCells = m_streamed->getCells();
	const auto& derivedCells = m_derived->getCells();
	for (size_t i = 0; i < streamedCells.size(); ++i)
	{
		for (size_t j = 0; j < streamedCells[i].entityData.size(); ++j)
		{
			world::EntityData* streamed = streamedCells[i].entityData[j];
			const world::EntityData* derived = derivedCells[i].entityData[j];

			if (streamed->getTransform() == derived->getTransform() && streamed->getState().visible == derived->getState().visible)
				continue;

			streamed->setTransform(derived->getTransform());
			streamed->setState(derived->getState(), world::EntityState::All);
			changed.push_back({ streamed->getId(), streamed });
		}
	}

	std::sort(changed.begin(), changed.end(), [](const auto& lh, const auto& rh) {
		return lh.first < rh.first;
	});
	const auto findChanged = [&](const Guid& id) -> const world::EntityData* {
		const auto it = std::lower_bound(changed.begin(), changed.end(), id, [](const auto& lh, const Guid& rh) {
			return lh.first < rh;
		});
		return (it != changed.end() && it->first == id) ? it->second : nullptr;
	};

	// Billboards stand in for entities with same id.
	for (const auto& cell : streamedCells)
	{
		for (auto billboard : cell.hlodEntityData)
		{
			if (const world::EntityData* entityData = findChanged(billboard->getId()))
			{
				billboard->setTransform(entityData->getTransform());
				billboard->setState(entityData->getState(), world::EntityState::All);
			}
		}
	}

	m_derived = m_streamed;

	Scene* scene = m_context->getScene();
	world::World* world = scene ? scene->getWorld() : nullptr;
	if (changed.empty() || !world)
		return;

	// Entities already streamed are updated in place, also those removed from a rebuilt world; entities streamed later are created from their data.
	m_streaming->setWorld(world);
	m_streaming->restore();
	for (auto entity : world->getEntities())
	{
		if (const world::EntityData* entityData = findChanged(entity->getId()))
		{
			entity->setTransform(entityData->getTransform());
			entity->setState(entityData->getState(), world::EntityState::Visible, true);
		}
	}
	m_context->enqueueRedraw(nullptr);
}

void SceneOperatorPreviewExtension::updateStreaming()
{
	Scene* scene = m_context->getScene();
	world::World* world = scene ? scene->getWorld() : nullptr;

	if (m_streaming && (m_streamed != m_derived || !world))
	{
		m_streaming->unload();
		m_streaming->destroy();
		m_streaming = nullptr;
		m_streamed = nullptr;
		m_context->enqueueRedraw(nullptr);
	}

	if (!m_derived || !world)
		return;

	if (!m_streaming)
	{
		ObjectStore objectStore;
		objectStore.set(m_context->getSourceDatabase());
		objectStore.set(m_context->getPhysicsManager());
		objectStore.set(m_context->getRenderSystem());
		objectStore.set(m_context->getResourceManager());

		Ref< world::EntityFactory > entityFactory = new world::EntityFactory(false);
		for (auto plugin : m_context->getPlugins())
		{
			RefArray< world::IEntityFactory > entityFactories;
			plugin->createEntityFactories(m_context, entityFactories);
			for (auto factory : entityFactories)
				if (factory->initialize(objectStore))
					entityFactory->addFactory(factory);
		}

		m_streaming = new world::EntityStreamingComponent(new world::EntityBuilder(entityFactory), m_context->getResourceManager(), m_derived);
		m_streamed = m_derived;
	}

	// Streamed entities which have been removed from world are added back before streaming around camera.
	const size_t entityCount = world->getEntities().size();
	m_streaming->setWorld(world);
	m_streaming->restore();
	m_streaming->load(m_context->getCamera(0)->getPosition());
	if (world->getEntities().size() != entityCount)
		m_context->enqueueRedraw(nullptr);
}

void SceneOperatorPreviewExtension::eventPostBuild(PostBuildEvent* event)
{
	apply(m_autoUpdate);

	// Entities have been recreated and lost the transforms the operators calculated, and streamed entities.
	if (m_pending)
	{
		updateEntities();
		updateStreaming();
	}
}

void SceneOperatorPreviewExtension::eventPostFrame(PostFrameEvent* event)
{
	// Catch up with an apply which was deferred during a modification, else keep streaming around camera.
	if (m_pending)
		apply(m_autoUpdate);
	else
		updateStreaming();
}

void SceneOperatorPreviewExtension::eventPostModify(PostModifyEvent* event)
{
	// Nothing the operators derive change unless something has moved.
	if (event->transformsChanged())
		apply(m_autoUpdate);
}

}

/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Scene/Editor/SceneEditorPage.h"

#include "Core/Io/StringOutputStream.h"
#include "Core/Log/Log.h"
#include "Core/Misc/ObjectStore.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Misc/Split.h"
#include "Core/Misc/String.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/RfmObject.h"
#include "Core/Reflection/RfmPrimitive.h"
#include "Core/Reflection/RfpMemberType.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Serialization/ISerializer.h"
#include "Core/Serialization/MemberRef.h"
#include "Core/Settings/PropertyArray.h"
#include "Core/Settings/PropertyBoolean.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Job.h"
#include "Core/Thread/JobManager.h"
#include "Core/Thread/ThreadManager.h"
#include "Database/Database.h"
#include "Database/Group.h"
#include "Database/Instance.h"
#include "Editor/IDocument.h"
#include "Editor/IEditor.h"
#include "Editor/IEditorPageSite.h"
#include "Editor/PropertiesView.h"
#include "I18N/Text.h"
#include "Physics/PhysicsManager.h"
#include "Render/IRenderSystem.h"
#include "Resource/ResourceManager.h"
#include "Scene/Editor/Camera.h"
#include "Scene/Editor/EntityAdapter.h"
#include "Scene/Editor/EntityClipboardData.h"
#include "Scene/Editor/EntityDependencyInvestigator.h"
#include "Scene/Editor/EntityReferenceResolver.h"
#include "Scene/Editor/Events/CameraMovedEvent.h"
#include "Scene/Editor/Events/MeasurementEvent.h"
#include "Scene/Editor/Events/PostBuildEvent.h"
#include "Scene/Editor/Events/PostFrameEvent.h"
#include "Scene/Editor/Events/PostModifyEvent.h"
#include "Scene/Editor/Events/PreModifyEvent.h"
#include "Scene/Editor/Events/SceneSelectionChangeEvent.h"
#include "Scene/Editor/IComponentPanelEditor.h"
#include "Scene/Editor/IComponentPanelEditorFactory.h"
#include "Scene/Editor/ISceneEditorPlugin.h"
#include "Scene/Editor/ISceneOperationData.h"
#include "Scene/Editor/ISceneRenderControl.h"
#include "Scene/Editor/SceneAsset.h"
#include "Scene/Editor/SceneEditorContext.h"
#include "Scene/Editor/SceneOperatorPreviewExtension.h"
#include "Scene/Editor/ScenePreviewControl.h"
#include "Scene/Editor/Utilities.h"
#include "Scene/Scene.h"
#include "Scene/SceneFactory.h"
#include "Script/IScriptManager.h"
#include "Script/ScriptFactory.h"
#include "Ui/Application.h"
#include "Ui/BackgroundWorkerDialog.h"
#include "Ui/Clipboard.h"
#include "Ui/Container.h"
#include "Ui/Edit.h"
#include "Ui/FloodLayout.h"
#include "Ui/GridView/GridColumn.h"
#include "Ui/GridView/GridColumnClickEvent.h"
#include "Ui/GridView/GridItem.h"
#include "Ui/GridView/GridItemContentChangeEvent.h"
#include "Ui/GridView/GridRow.h"
#include "Ui/GridView/GridRowMouseButtonDownEvent.h"
#include "Ui/GridView/GridRowStateChangeEvent.h"
#include "Ui/GridView/GridView.h"
#include "Ui/InputDialog.h"
#include "Ui/Menu.h"
#include "Ui/MenuItem.h"
#include "Ui/MessageBox.h"
#include "Ui/PropertyList/NumericPropertyItem.h"
#include "Ui/PropertyList/PropertyContentChangeEvent.h"
#include "Ui/StyleBitmap.h"
#include "Ui/StyleSheet.h"
#include "Ui/Tab.h"
#include "Ui/TableLayout.h"
#include "Ui/TabPage.h"
#include "Ui/ToolBar/ToolBar.h"
#include "Ui/ToolBar/ToolBarButton.h"
#include "Ui/ToolBar/ToolBarButtonClickEvent.h"
#include "Ui/ToolBar/ToolBarSeparator.h"
#include "World/Entity.h"
#include "World/Entity/GroupComponentData.h"
#include "World/EntityData.h"
#include "World/EntityFactory.h"
#include "World/IEntityComponent.h"
#include "World/IEntityComponentData.h"
#include "World/IWorldComponentData.h"
#include "World/WorldRenderSettings.h"

namespace traktor::scene
{
namespace
{

const Guid c_guidWhiteRoomScene(L"{473467B0-835D-EF45-B308-E3C3C5B0F226}");

constexpr int32_t c_instanceGridName = 0;
constexpr int32_t c_instanceGridDynamic = 1;
constexpr int32_t c_instanceGridVisible = 2;
constexpr int32_t c_instanceGridLocked = 3;
constexpr int32_t c_instanceGridResident = 4;

/*! Distance, in front of camera, where new entities are placed. */
constexpr float c_placementDistance = 4.0f;

/*! Number of frames to wait for surface in view before placing new entities. */
constexpr uint32_t c_placementFrames = 60;

/*! Number of frames a pass isn't measured before its history is discarded. */
constexpr uint32_t c_measurementHistoryFrames = 256;

/*! Number of frames a viewport isn't measured before its measurements are discarded. */
constexpr uint32_t c_measurementViewportFrames = 30;

/*! Get world position in front of camera. */
Vector4 getPlacementPosition(const Camera* camera)
{
	const Matrix44 Mworld = camera->getWorld().toMatrix44() * translate(0.0f, 0.0f, c_placementDistance);
	return Mworld.translation().xyz1();
}

bool isChildEntitySelected(const EntityAdapter* entityAdapter)
{
	for (auto child : entityAdapter->getChildren())
	{
		if (child->isSelected())
			return true;
		if (isChildEntitySelected(child))
			return true;
	}
	return false;
}

bool filterIncludeEntity(const TypeInfo& entityOrComponentType, EntityAdapter* entityAdapter)
{
	if (!entityAdapter->getEntity())
		return true;

	if (is_type_of(entityOrComponentType, type_of(entityAdapter->getEntity())))
		return true;

	if (entityAdapter->getComponent(entityOrComponentType) != nullptr)
		return true;

	for (auto child : entityAdapter->getChildren())
		if (filterIncludeEntity(entityOrComponentType, child))
			return true;

	return false;
}

bool filterIncludeEntityByName(const std::wstring& filterLowerCase, EntityAdapter* entityAdapter)
{
	if (toLower(entityAdapter->getName()).find(filterLowerCase) != std::wstring::npos)
		return true;

	for (auto child : entityAdapter->getChildren())
		if (filterIncludeEntityByName(filterLowerCase, child))
			return true;

	return false;
}

}

T_IMPLEMENT_RTTI_CLASS(L"traktor.scene.SceneEditorPage", SceneEditorPage, editor::IEditorPage)

SceneEditorPage::SceneEditorPage(editor::IEditor* editor, editor::IEditorPageSite* site, editor::IDocument* document)
	: m_editor(editor)
	, m_site(site)
	, m_document(document)
{
}

bool SceneEditorPage::create(ui::Container* parent)
{
	m_parent = parent;

	std::set< std::wstring > guideIds;

	// Get render system from store.
	render::IRenderSystem* renderSystem = m_editor->getObjectStore()->get< render::IRenderSystem >();
	if (!renderSystem)
		return false;

	// Get physics manager type.
	const std::wstring physicsManagerTypeName = m_editor->getSettings()->getProperty< std::wstring >(L"SceneEditor.PhysicsManager");
	const TypeInfo* physicsManagerType = TypeInfo::find(physicsManagerTypeName.c_str());
	if (!physicsManagerType)
	{
		log::error << L"Unable to create scene editor; no such physics manager type \"" << physicsManagerTypeName << L"\"." << Endl;
		return false;
	}

	// Create physics manager.
	physics::PhysicsCreateDesc pcd;
	pcd.timeScale = 1.0f;
	pcd.solverIterations = 10;

	Ref< physics::PhysicsManager > physicsManager = checked_type_cast< physics::PhysicsManager* >(physicsManagerType->createInstance());
	if (!physicsManager->create(pcd))
	{
		log::error << L"Unable to create scene editor; failed to create physics manager." << Endl;
		return false;
	}

	// Configure physics manager.
	physicsManager->setGravity(Vector4(0.0f, -9.81f, 0.0f, 0.0f));

	// Create script context.
	Ref< script::IScriptManager > scriptManager = m_editor->getObjectStore()->get< script::IScriptManager >();
	if (!scriptManager)
	{
		log::error << L"Unable to create scene editor; failed to get script manager." << Endl;
		return false;
	}

	Ref< script::IScriptContext > scriptContext = scriptManager->createContext(false);
	if (!scriptContext)
	{
		log::error << L"Unable to create scene editor; failed to create script context." << Endl;
		return false;
	}

	// Create resource manager.
	Ref< resource::IResourceManager > resourceManager = new resource::ResourceManager(
		m_editor->getOutputDatabase(),
		m_editor->getSettings()->getProperty< bool >(L"Resource.Verbose", false));

	// Create editor context.
	m_context = new SceneEditorContext(
		m_editor,
		m_document,
		m_editor->getOutputDatabase(),
		m_editor->getSourceDatabase(),
		resourceManager,
		renderSystem,
		physicsManager,
		scriptContext);

	// Create our "own" extensions first, thus their tools are placed before those of plugins.
	m_context->addUIExtension(new SceneOperatorPreviewExtension(m_context));

	// Create plugins, UI extensions, resource factories, entity editors and guide ids.
	for (auto pluginType : type_of< ISceneEditorPlugin >().findAllOf())
	{
		Ref< ISceneEditorPlugin > plugin = dynamic_type_cast< ISceneEditorPlugin* >(pluginType->createInstance());
		if (!plugin)
			continue;

		m_context->addPlugin(plugin);

		RefArray< ISceneEditorUIExtension > uiExtensions;
		plugin->createUIExtensions(m_context, uiExtensions);

		for (auto uiExtension : uiExtensions)
			m_context->addUIExtension(uiExtension);

		RefArray< const resource::IResourceFactory > resourceFactories;
		plugin->createResourceFactories(m_context, resourceFactories);

		for (auto resourceFactory : resourceFactories)
			resourceManager->addFactory(resourceFactory);

		plugin->getGuideDrawIds(guideIds);
	}

	// Create entity and component editor factories.
	m_context->createEditorFactories();

	// Setup object store with relevant systems.
	ObjectStore objectStore;
	objectStore.set(m_context->getSourceDatabase());
	objectStore.set(m_context->getPhysicsManager());
	objectStore.set(m_context->getRenderSystem());
	objectStore.set(m_context->getResourceManager());

	// Create scene instance resource factory, used by final render control etc.
	Ref< world::EntityFactory > entityFactory = new world::EntityFactory();
	for (auto plugin : m_context->getPlugins())
	{
		RefArray< world::IEntityFactory > entityFactories;
		plugin->createEntityFactories(m_context, entityFactories);
		for (auto factory : entityFactories)
			if (factory->initialize(objectStore))
				entityFactory->addFactory(factory);
			else
				log::error << L"Failed to initialize entity factory \"" << type_name(factory) << L"\"." << Endl;
	}
	m_context->getResourceManager()->addFactory(new SceneFactory(m_context->getRenderSystem(), entityFactory));

	// Create editor panel.
	m_editPanel = new ui::Container();
	m_editPanel->create(parent, ui::WsNone, new ui::TableLayout(L"100%", L"100%", 0_ut, 0_ut));

	m_editControl = new ScenePreviewControl();
	if (!m_editControl->create(m_editPanel, m_context))
	{
		log::error << L"Unable to create scene editor; failed to scene preview." << Endl;
		safeDestroy(physicsManager);
		return false;
	}

	// Create entity panel.
	m_entityPanel = new ui::Container();
	m_entityPanel->create(parent, ui::WsNone, new ui::TableLayout(L"100%", L"*,*,100%", 0_ut, 4_ut));
	m_entityPanel->setText(i18n::Text(L"SCENE_EDITOR_ENTITIES"));

	m_entityMenuDefault = new ui::Menu();
	m_entityMenuDefault->add(new ui::MenuItem(ui::Command(L"Scene.Editor.AddComponent"), i18n::Text(L"SCENE_EDITOR_ADD_COMPONENT")));
	m_entityMenuDefault->add(new ui::MenuItem(ui::Command(L"Editor.Delete"), i18n::Text(L"SCENE_EDITOR_REMOVE_ENTITY")));
	m_entityMenuDefault->add(new ui::MenuItem(L"-"));
	m_entityMenuDefault->add(new ui::MenuItem(ui::Command(L"Scene.Editor.CreateExternal"), i18n::Text(L"SCENE_EDITOR_CREATE_EXTERNAL")));
	m_entityMenuDefault->add(new ui::MenuItem(L"-"));
	m_entityMenuDefault->add(new ui::MenuItem(ui::Command(L"Scene.Editor.MoveToEntity"), i18n::Text(L"SCENE_EDITOR_MOVE_TO_ENTITY")));

	m_entityMenuGroup = new ui::Menu();
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Scene.Editor.AddComponent"), i18n::Text(L"SCENE_EDITOR_ADD_COMPONENT")));
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Scene.Editor.AddEntity"), i18n::Text(L"SCENE_EDITOR_ADD_ENTITY")));
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Editor.Delete"), i18n::Text(L"SCENE_EDITOR_REMOVE_ENTITY")));
	m_entityMenuGroup->add(new ui::MenuItem(L"-"));
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Scene.Editor.CreateExternal"), i18n::Text(L"SCENE_EDITOR_CREATE_EXTERNAL")));
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Scene.Editor.CopyEntityID"), i18n::Text(L"SCENE_EDITOR_COPY_ENTITY_ID")));
	m_entityMenuGroup->add(new ui::MenuItem(L"-"));
	m_entityMenuGroup->add(new ui::MenuItem(ui::Command(L"Scene.Editor.MoveToEntity"), i18n::Text(L"SCENE_EDITOR_MOVE_TO_ENTITY")));

	m_entityMenuExternal = new ui::Menu();
	m_entityMenuExternal->add(new ui::MenuItem(ui::Command(L"Scene.Editor.FindInDatabase"), i18n::Text(L"SCENE_EDITOR_FIND_IN_DATABASE")));
	m_entityMenuExternal->add(new ui::MenuItem(ui::Command(L"Editor.Delete"), i18n::Text(L"SCENE_EDITOR_REMOVE_ENTITY")));
	m_entityMenuExternal->add(new ui::MenuItem(L"-"));
	m_entityMenuExternal->add(new ui::MenuItem(ui::Command(L"Scene.Editor.ResolveExternal"), i18n::Text(L"SCENE_EDITOR_RESOLVE_EXTERNAL")));
	m_entityMenuExternal->add(new ui::MenuItem(ui::Command(L"Scene.Editor.CopyEntityID"), i18n::Text(L"SCENE_EDITOR_COPY_ENTITY_ID")));
	m_entityMenuExternal->add(new ui::MenuItem(L"-"));
	m_entityMenuExternal->add(new ui::MenuItem(ui::Command(L"Scene.Editor.MoveToEntity"), i18n::Text(L"SCENE_EDITOR_MOVE_TO_ENTITY")));

	m_entityToolBar = new ui::ToolBar();
	m_entityToolBar->create(m_entityPanel);
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.RemoveEntity"));
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.MoveToEntity"));
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.FilterEntity"));
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.MoveUpEntity"));
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.MoveDownEntity"));
	m_entityToolBar->addImage(new ui::StyleBitmap(L"Scene.LayerAdd"));
	m_entityToolBar->addItem(new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_REMOVE_ENTITY"), 0, ui::Command(L"Editor.Delete")));
	m_entityToolBar->addItem(new ui::ToolBarSeparator());
	m_entityToolBar->addItem(new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_MOVE_TO_ENTITY"), 1, ui::Command(L"Scene.Editor.MoveToEntity")));
	m_buttonFilterEntity = new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_FILTER_ENTITY"), 2, ui::Command(L"Scene.Editor.FilterEntity"), ui::ToolBarButton::BsDefaultToggle);
	m_entityToolBar->addItem(m_buttonFilterEntity);
	m_entityToolBar->addItem(new ui::ToolBarSeparator());
	m_entityToolBar->addItem(new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_MOVE_UP"), 3, ui::Command(L"Scene.Editor.MoveUp")));
	m_entityToolBar->addItem(new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_MOVE_DOWN"), 4, ui::Command(L"Scene.Editor.MoveDown")));
	m_entityToolBar->addItem(new ui::ToolBarSeparator());
	m_entityToolBar->addItem(new ui::ToolBarButton(i18n::Text(L"SCENE_EDITOR_NEW_LAYER"), 5, ui::Command(L"Scene.Editor.NewLayer")));
	m_entityToolBar->addEventHandler< ui::ToolBarButtonClickEvent >(this, &SceneEditorPage::eventEntityToolClick);

	// Filter text field; placed between the toolbar and the entity grid.
	m_entityFilterEdit = new ui::Edit();
	m_entityFilterEdit->create(m_entityPanel, L"", ui::WsNone);
	m_entityFilterEdit->addEventHandler< ui::ContentChangeEvent >(this, &SceneEditorPage::eventEntityFilterChange);

	m_imageStatic = new ui::StyleBitmap(L"Scene.LayerStatic");
	m_imageDynamic = new ui::StyleBitmap(L"Scene.LayerDynamic");
	m_imageHidden = new ui::StyleBitmap(L"Scene.LayerHidden");
	m_imageVisible = new ui::StyleBitmap(L"Scene.LayerVisible");
	m_imageLocked = new ui::StyleBitmap(L"Scene.LayerLocked");
	m_imageUnlocked = new ui::StyleBitmap(L"Scene.LayerUnlocked");
	m_imageResident = new ui::StyleBitmap(L"Scene.LayerResident");
	m_imageStreamed = new ui::StyleBitmap(L"Scene.LayerStreamed");

	m_instanceGrid = new ui::GridView();
	m_instanceGrid->create(m_entityPanel, ui::GridView::WsMultiSelect | ui::GridView::WsAutoEdit | ui::WsDoubleBuffer);
	m_instanceGrid->addColumn(new ui::GridColumn(L"", 200_ut, true));
	m_instanceGrid->addColumn(new ui::GridColumn(L"", 30_ut));
	m_instanceGrid->addColumn(new ui::GridColumn(L"", 30_ut));
	m_instanceGrid->addColumn(new ui::GridColumn(L"", 30_ut));
	m_instanceGrid->addColumn(new ui::GridColumn(L"", 30_ut));
	m_instanceGrid->addEventHandler< ui::SelectionChangeEvent >(this, &SceneEditorPage::eventInstanceSelect);
	m_instanceGrid->addEventHandler< ui::GridRowStateChangeEvent >(this, &SceneEditorPage::eventInstanceExpand);
	m_instanceGrid->addEventHandler< ui::GridRowMouseButtonDownEvent >(this, &SceneEditorPage::eventInstanceButtonDown);
	m_instanceGrid->addEventHandler< ui::GridColumnClickEvent >(this, &SceneEditorPage::eventInstanceClick);
	m_instanceGrid->addEventHandler< ui::GridItemContentChangeEvent >(this, &SceneEditorPage::eventInstanceRename);

	m_instanceGridFontBold = new ui::Font(m_instanceGrid->getFont());
	m_instanceGridFontBold->setBold(true);

	m_instanceGridFontHuge = new ui::Font(m_instanceGrid->getFont());
	m_instanceGridFontHuge->setBold(true);
	m_instanceGridFontHuge->setSize(14_ut);

	m_site->createAdditionalPanel(m_entityPanel, 400_ut, false);

	m_tabMisc = new ui::Tab();
	m_tabMisc->create(parent, ui::Tab::WsLine);
	m_tabMisc->setText(i18n::Text(L"SCENE_EDITOR_MISC"));

	// Create properties page.
	Ref< ui::TabPage > tabPageProperties = new ui::TabPage();
	tabPageProperties->create(m_tabMisc, i18n::Text(L"TITLE_PROPERTIES"), new ui::FloodLayout());

	m_propertiesView = m_site->createPropertiesView(tabPageProperties, { new EntityReferenceResolver(m_context) });
	m_propertiesView->addEventHandler< ui::ContentChangingEvent >(this, &SceneEditorPage::eventPropertiesChanging);
	m_propertiesView->addEventHandler< ui::ContentChangeEvent >(this, &SceneEditorPage::eventPropertiesChanged);

	// Create dependency panel.
	Ref< ui::TabPage > tabPageDependencies = new ui::TabPage();
	tabPageDependencies->create(m_tabMisc, i18n::Text(L"SCENE_EDITOR_DEPENDENCY_INVESTIGATOR"), new ui::FloodLayout());

	m_entityDependencyPanel = new EntityDependencyInvestigator(m_context);
	m_entityDependencyPanel->create(tabPageDependencies);

	// Create guide visibility panel.
	Ref< ui::TabPage > tabPageGuides = new ui::TabPage();
	tabPageGuides->create(m_tabMisc, i18n::Text(L"SCENE_EDITOR_GUIDES"), new ui::FloodLayout());

	m_gridGuides = new ui::GridView();
	m_gridGuides->create(tabPageGuides, ui::WsDoubleBuffer | ui::WsTabStop);
	m_gridGuides->addColumn(new ui::GridColumn(i18n::Text(L"SCENE_EDITOR_GUIDES_NAME"), 150_ut));
	m_gridGuides->addColumn(new ui::GridColumn(i18n::Text(L"SCENE_EDITOR_GUIDES_VISIBLE"), 50_ut));

	for (const auto& guideId : guideIds)
	{
		bool shouldDraw = m_editor->getSettings()->getProperty< bool >(L"SceneEditor.Guides/" + guideId, true);
		m_context->setDrawGuide(guideId, shouldDraw);

		Ref< ui::GridRow > row = new ui::GridRow();
		row->add(guideId);
		row->add(shouldDraw ? m_imageVisible : m_imageHidden);
		m_gridGuides->addRow(row);
	}

	m_gridGuides->addEventHandler< ui::GridColumnClickEvent >(this, &SceneEditorPage::eventGuideClick);

	// Create measurements panel.
	Ref< ui::TabPage > tabPageMeasurements = new ui::TabPage();
	tabPageMeasurements->create(m_tabMisc, i18n::Text(L"SCENE_EDITOR_MEASUREMENTS"), new ui::FloodLayout());

	m_gridMeasurements = new ui::GridView();
	m_gridMeasurements->create(tabPageMeasurements, ui::WsDoubleBuffer | ui::WsTabStop);
	m_gridMeasurements->addColumn(new ui::GridColumn(L"", 50_ut));
	m_gridMeasurements->addColumn(new ui::GridColumn(i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_NAME"), 150_ut));
	m_gridMeasurements->addColumn(new ui::GridColumn(i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_QUEUE"), 90_ut));
	m_gridMeasurements->addColumn(new ui::GridColumn(i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_DURATION"), 90_ut));

	// Create resources panel.
	Ref< ui::TabPage > tabPageResources = new ui::TabPage();
	tabPageResources->create(m_tabMisc, i18n::Text(L"SCENE_EDITOR_RESOURCES"), new ui::FloodLayout());

	m_gridResources = new ui::GridView();
	m_gridResources->create(tabPageResources, ui::WsDoubleBuffer | ui::WsTabStop);
	m_gridResources->addColumn(new ui::GridColumn(L"", 180_ut));
	m_gridResources->addColumn(new ui::GridColumn(L"", 150_ut));

	// Add pages.
	m_tabMisc->addPage(tabPageProperties);
	m_tabMisc->addPage(tabPageDependencies);
	m_tabMisc->addPage(tabPageGuides);
	m_tabMisc->addPage(tabPageMeasurements);
	m_tabMisc->addPage(tabPageResources);
	m_tabMisc->setActivePage(tabPageProperties);

	m_site->createAdditionalPanel(m_tabMisc, 400_ut, false);

	// Create the scene, loads textures etc, using a background job since it might take significant amount of time.
	Ref< Job > job = JobManager::getInstance().add([&]() {
		createSceneAsset();
		updateScene();
	});

	// Show a dialog if processing seems to take more than N second(s).
	ui::BackgroundWorkerDialog dialog;
	dialog.create(parent->getAncestor(), i18n::Text(L"SCENE_EDITOR_LOAD_TITLE"), i18n::Text(L"SCENE_EDITOR_LOAD_MESSAGE"), false);
	dialog.execute(job, nullptr);
	dialog.destroy();

	// Context event handlers.
	m_context->addEventHandler< PostBuildEvent >(this, &SceneEditorPage::eventContextPostBuild);
	m_context->addEventHandler< SceneSelectionChangeEvent >(this, &SceneEditorPage::eventContextSelect);
	m_context->addEventHandler< PreModifyEvent >(this, &SceneEditorPage::eventContextPreModify);
	m_context->addEventHandler< PostModifyEvent >(this, &SceneEditorPage::eventContextPostModify);
	m_context->addEventHandler< CameraMovedEvent >(this, &SceneEditorPage::eventContextCameraMoved);
	m_context->addEventHandler< PostFrameEvent >(this, &SceneEditorPage::eventContextPostFrame);
	m_context->addEventHandler< MeasurementEvent >(this, &SceneEditorPage::eventContextMeasurement);

	// Load last used camera transforms.
	for (int32_t i = 0; i < 4; ++i)
	{
		std::wstring str = m_editor->getSettings()->getProperty< std::wstring >(L"SceneEditor.LastCameras/" + m_context->getDocument()->getInstance(0)->getGuid().format() + L"/" + toString(i));
		std::vector< float > values;
		Split< std::wstring, float >::any(str, L",", values);
		if (values.size() >= 7)
		{
			m_context->getCamera(i)->setPosition(Vector4(values[0], values[1], values[2], 1.0f));
			m_context->getCamera(i)->setOrientation(Quaternion(values[3], values[4], values[5], values[6]));
		}
	}

	// Finally realize the scene.
	createInstanceGrid();
	createComponentPanelEditors();
	updatePropertyObject();

	// Frame entity in view.
	if (auto entityData = dynamic_type_cast< world::EntityData* >(m_context->getDocument()->getObject(0)))
	{
		for (auto entityAdapter : m_context->getEntities())
			if (entityAdapter->getEntityData() == entityData)
				m_context->moveToEntityAdapter(entityAdapter);
	}
	return true;
}

void SceneEditorPage::destroy()
{
	// Save cameras.
	auto settings = m_editor->checkoutGlobalSettings();
	if (settings)
	{
		for (int32_t i = 0; i < 4; ++i)
		{
			auto p = m_context->getCamera(i)->getPosition();
			auto o = m_context->getCamera(i)->getOrientation();
			settings->setProperty< PropertyString >(
				L"SceneEditor.LastCameras/" + m_context->getDocument()->getInstance(0)->getGuid().format() + L"/" + toString(i),
				str(L"%f, %f, %f, %f, %f, %f, %f", (float)p.x(), (float)p.y(), (float)p.z(), (float)o.e.x(), (float)o.e.y(), (float)o.e.z(), (float)o.e.w()));
		}
		m_editor->commitGlobalSettings();
	}

	// Destroy component panel editors.
	for (auto componentPanelEditor : m_context->getComponentPanelEditors())
		componentPanelEditor->destroy();

	// Destroy panels.
	if (m_entityPanel)
		m_site->destroyAdditionalPanel(m_entityPanel);
	if (m_tabMisc)
		m_site->destroyAdditionalPanel(m_tabMisc);
	for (auto componentPanel : m_componentPanels)
		m_site->destroyAdditionalPanel(componentPanel);

	// Destroy widgets.
	safeDestroy(m_editPanel);
	safeDestroy(m_editControl);
	safeDestroy(m_entityPanel);
	safeDestroy(m_tabMisc);
	for (auto componentPanel : m_componentPanels)
		componentPanel->destroy();
	m_componentPanels.resize(0);
	safeDestroy(m_entityToolBar);
	safeDestroy(m_instanceGrid);

	// Destroy physics manager.
	if (m_context->getPhysicsManager())
		m_context->getPhysicsManager()->destroy();

	safeDestroy(m_context);
	m_site = nullptr;
}

bool SceneEditorPage::dropInstance(db::Instance* instance, const ui::Point& position)
{
	// Get index of view where user dropped instance.
	uint32_t viewIndex;
	if (!m_editControl->getViewIndex(position, viewIndex))
		return false;

	Ref< world::EntityData > entityData;

	// Check plugins if any can convert instance into an entity data.
	for (auto plugin : m_context->getPlugins())
		if ((entityData = plugin->createEntityData(m_context, instance)) != nullptr)
			break;

	if (entityData)
	{
		Ref< EntityAdapter > parentGroupAdapter;

		// Get selected items, must be a single item.
		RefArray< ui::GridRow > selectedRows = m_instanceGrid->getRows(ui::GridView::GfDescendants | ui::GridView::GfSelectedOnly);
		if (selectedRows.size() == 1)
		{
			Ref< EntityAdapter > selectedEntity = selectedRows[0]->getData< EntityAdapter >(L"ENTITY");
			T_ASSERT(selectedEntity);

			parentGroupAdapter = selectedEntity->getParentGroup();
		}

		// Ensure drop is valid.
		if (!parentGroupAdapter)
		{
			log::error << L"Unable to drop entity; no layer or group selected." << Endl;
			return false;
		}
		if (parentGroupAdapter->isLocked(true))
		{
			log::error << L"Unable to drop entity; layer or group is locked." << Endl;
			return false;
		}

		// Ensure group is selected when editing a prefab.
		Object* documentObject = m_context->getDocument()->getObject(0);
		T_ASSERT(documentObject);

		// Issue automatic build of dropped entity just in case the
		// entity hasn't been built.
		if (m_editor->getSettings()->getProperty< bool >(L"SceneEditor.BuildWhenDrop", true))
			m_editor->buildAsset(instance->getGuid(), false);

		entityData->setTransform(Transform::identity());
		requestPlaceEntities(viewIndex, { entityData }, parentGroupAdapter, true);
	}
	else
		return false;

	return true;
}

bool SceneEditorPage::handleCommand(const ui::Command& command)
{
	if (m_propertiesView->handleCommand(command))
		return true;

	bool result = true;

	if (command == L"Editor.Undo")
	{
		if (!m_context->getDocument()->undo())
			return false;

		createSceneAsset();
		updateScene();
		createInstanceGrid();

		m_context->raiseSelect(false);
	}
	else if (command == L"Editor.Redo")
	{
		if (!m_context->getDocument()->redo())
			return false;

		createSceneAsset();
		updateScene();
		createInstanceGrid();

		m_context->raiseSelect(false);
	}
	else if (command == L"Editor.Cut" || command == L"Editor.Copy")
	{
		RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.empty())
			return false;

		m_context->getDocument()->push();

		// Create clipboard data with all selected entities; remove entities from scene if we're cutting.
		Ref< EntityClipboardData > entityClipboardData = new EntityClipboardData();
		for (auto selectedEntity : selectedEntities)
		{
			entityClipboardData->addEntityData(selectedEntity->getEntityData());
			if (command == L"Editor.Cut")
			{
				Ref< EntityAdapter > parentGroup = selectedEntity->getParent();
				if (parentGroup->isGroup())
				{
					parentGroup->removeChild(selectedEntity);

					for (auto componentPanelEditor : m_context->getComponentPanelEditors())
						componentPanelEditor->entityRemoved(selectedEntity);

					selectedEntity->destroyEntity();
				}
			}
		}

		ui::Application::getInstance()->getClipboard()->setObject(entityClipboardData);

		if (command == L"Editor.Cut")
		{
			updateScene();
			createInstanceGrid();

			m_context->raiseSelect(false);
		}
	}
	else if (command == L"Editor.Paste" || command == L"Scene.Editor.PasteInPlace")
	{
		// Get parent group under which we will place the new entity.
		RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.size() != 1)
			return false;

		Ref< EntityAdapter > parentEntity = selectedEntities[0]->getParentGroup();
		T_ASSERT(parentEntity);

		// Get clipboard data; ensure correct type.
		Ref< EntityClipboardData > entityClipboardData = dynamic_type_cast< EntityClipboardData* >(
			ui::Application::getInstance()->getClipboard()->getObject());
		if (!entityClipboardData)
			return false;

		const RefArray< world::EntityData >& entityDatas = entityClipboardData->getEntityData();
		if (entityDatas.empty())
			return false;

		for (auto entityData : entityDatas)
			generateEntityIds(m_context, entityData);

		if (command == L"Editor.Paste")
			requestPlaceEntities(0, entityDatas, parentEntity, false);
		else
		{
			m_context->getDocument()->push();

			RefArray< EntityAdapter > entityAdapters;
			for (auto entityData : entityDatas)
			{
				Ref< EntityAdapter > entityAdapter = new EntityAdapter(m_context);
				entityAdapter->prepare(entityData, nullptr);
				parentEntity->addChild(nullptr, entityAdapter);
				entityAdapters.push_back(entityAdapter);
			}

			updateScene();
			createInstanceGrid();
		}
	}
	else if (command == L"Editor.Delete")
	{
		RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.empty())
			return false;

		m_context->getDocument()->push();

		uint32_t removedCount = 0;
		for (auto selectedEntity : selectedEntities)
		{
			Ref< EntityAdapter > parentGroup = selectedEntity->getParent();
			if (parentGroup && parentGroup->isGroup())
			{
				parentGroup->removeChild(selectedEntity);

				for (auto componentPanelEditor : m_context->getComponentPanelEditors())
					componentPanelEditor->entityRemoved(selectedEntity);

				selectedEntity->destroyEntity();
				removedCount++;
			}
			else
			{
				RefArray< world::EntityData > layers = m_context->getSceneAsset()->getLayers();
				if (layers.remove(selectedEntity->getEntityData()))
				{
					m_context->getSceneAsset()->setLayers(layers);
					selectedEntity->destroyEntity();
					removedCount++;
				}
			}
		}

		if (removedCount)
		{
			updateScene();
			createInstanceGrid();

			m_context->raiseSelect(false);
		}
	}
	else if (command == L"Editor.SelectAll")
	{
		m_context->selectAllEntities(true);
		m_context->raiseSelect(false);
		m_context->enqueueRedraw(nullptr);
	}
	else if (command == L"Editor.Unselect")
	{
		m_context->selectAllEntities(false);
		m_context->raiseSelect(false);
		m_context->enqueueRedraw(nullptr);
	}
	else if (command == L"Editor.Rename")
	{
		RefArray< ui::GridRow > selectedRows = m_instanceGrid->getRows(ui::GridView::GfDescendants | ui::GridView::GfSelectedOnly);
		if (selectedRows.size() == 1)
			m_instanceGrid->beginEdit(selectedRows.front()->get(c_instanceGridName));
	}
	else if (command == L"Scene.Editor.AddComponent")
		result = addComponent();
	else if (command == L"Scene.Editor.CreateExternal")
		result = createExternal();
	else if (command == L"Scene.Editor.ResolveExternal")
		result = resolveExternal();
	else if (command == L"Scene.Editor.AddEntity")
		result = addEntity(nullptr);
	else if (command == L"Scene.Editor.MoveToEntity")
		result = moveToEntity();
	else if (command == L"Scene.Editor.CopyEntityID")
	{
		RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.size() != 1)
			return false;

		const Guid entityId = selectedEntities[0]->getEntityData()->getId();
		ui::Application::getInstance()->getClipboard()->setText(entityId.format());
	}
	else if (command == L"Scene.Editor.MoveUp")
	{
		if ((result = moveUp()) == true)
		{
			updateScene();
			createInstanceGrid();
		}
	}
	else if (command == L"Scene.Editor.MoveDown")
	{
		if ((result = moveDown()) == true)
		{
			updateScene();
			createInstanceGrid();
		}
	}
	else if (command == L"Scene.Editor.NewLayer")
	{
		m_context->getDocument()->push();

		Ref< world::EntityData > layer = new world::EntityData();
		layer->setComponent(new world::GroupComponentData());

		auto layers = m_context->getSceneAsset()->getLayers();
		layers.push_back(layer);
		m_context->getSceneAsset()->setLayers(layers);

		updateScene();
		createInstanceGrid();
	}
	else if (command == L"Scene.Editor.FilterEntity")
	{
		if (m_buttonFilterEntity->isToggled())
			m_entityFilterType = m_editor->browseType(
				makeTypeInfoSet< world::Entity, world::IEntityComponent >(),
				false,
				false);
		else
			m_entityFilterType = nullptr;

		createInstanceGrid();
	}
	else if (command == L"Scene.Editor.EnlargeGuide")
	{
		const float guideSize = m_context->getGuideSize();
		m_context->setGuideSize(guideSize + 0.5f);
		m_context->enqueueRedraw(nullptr);
	}
	else if (command == L"Scene.Editor.ShrinkGuide")
	{
		const float guideSize = m_context->getGuideSize();
		m_context->setGuideSize(std::max(guideSize - 0.5f, 0.5f));
		m_context->enqueueRedraw(nullptr);
	}
	else if (command == L"Scene.Editor.ResetGuide")
	{
		m_context->setGuideSize(1.0f);
		m_context->enqueueRedraw(nullptr);
	}
	else if (command == L"Scene.Editor.FindInDatabase")
	{
		const RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.size() != 1)
			return false;

		Guid externalGuid;
		if (selectedEntities[0]->getExternalGuid(externalGuid))
		{
			Ref< db::Instance > externalInstance = m_context->getEditor()->getSourceDatabase()->getInstance(externalGuid);
			if (externalInstance)
				m_context->getEditor()->highlightInstance(externalInstance);
		}
	}
	else if (command == L"Scene.Editor.LockEntities")
	{
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
			selectedEntity->setLocked(true);

		createInstanceGrid();
	}
	else if (command == L"Scene.Editor.UnlockEntities")
	{
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
			selectedEntity->setLocked(false);

		createInstanceGrid();
	}
	else if (command == L"Scene.Editor.UnlockAllEntities")
	{
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfDescendants))
			selectedEntity->setLocked(false);

		createInstanceGrid();
	}
	else if (command == L"Scene.Editor.ShowEntities")
	{
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
			selectedEntity->setVisible(true);

		createInstanceGrid();
		m_context->enqueueRedraw(nullptr);
		m_context->raisePostModify(true);
	}
	else if (command == L"Scene.Editor.ShowAllEntities")
	{
		for (auto entity : m_context->getEntities(SceneEditorContext::GfDescendants))
			entity->setVisible(true);

		createInstanceGrid();
		m_context->enqueueRedraw(nullptr);
		m_context->raisePostModify(true);
	}
	else if (command == L"Scene.Editor.ShowOnlyEntities")
	{
		// Hide all entities, which are not lights etc.
		for (auto entity : m_context->getEntities(SceneEditorContext::GfDescendants))
			if (entity->isGeometry())
				entity->setVisible(false);

		// Show only selected entities.
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
			for (auto entity = selectedEntity; entity != nullptr; entity = entity->getParent())
				entity->setVisible(true);

		createInstanceGrid();
		m_context->enqueueRedraw(nullptr);
		m_context->raisePostModify(true);
	}
	else if (command == L"Scene.Editor.HideEntities")
	{
		for (auto selectedEntity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
			selectedEntity->setVisible(false);

		createInstanceGrid();
		m_context->enqueueRedraw(nullptr);
		m_context->raisePostModify(true);
	}
	else if (command == L"Scene.Editor.RenameAllEntityIds")
	{
		if (ui::MessageBox::show(m_editControl, i18n::Text(L"SCENE_EDITOR_RENAME_ALL_ENTITY_IDS_MESSAGE"), i18n::Text(L"SCENE_EDITOR_RENAME_ALL_ENTITY_IDS_TITLE"), ui::MbIconExclamation | ui::MbYesNo) == ui::DialogResult::Yes)
		{
			for (auto entity : m_context->getEntities(SceneEditorContext::GfDescendants))
			{
				const Guid newEntityId = Guid::create();
				entity->getEntityData()->setId(newEntityId);
			}
		}
	}
	else if (command == L"Scene.Editor.PlaceOnGround")
	{
		placeOnGround();
		m_context->enqueueRedraw(nullptr);
	}
	else
	{
		result = false;

		// Propagate command to component panel editors; iterate a copy as handling a
		// command might cause the editors to be recreated.
		const RefArray< IComponentPanelEditor > componentPanelEditors = m_context->getComponentPanelEditors();
		for (auto componentPanelEditor : componentPanelEditors)
			if ((result = componentPanelEditor->handleCommand(command)) == true)
				break;

		// Propagate command to editor control.
		if (!result)
			result = m_editControl->handleCommand(command);
	}

	return result;
}

void SceneEditorPage::handleDatabaseEvents(AlignedVector< std::pair< db::Database*, Guid > >& events)
{
	if (!m_context)
		return;

	bool externalResourceModified = false;
	bool externalEntityModified = false;

	for (const auto& event : events)
	{
		if (event.first == m_editor->getSourceDatabase())
			continue;

		// Notify scene UI extensions.
		for (auto extension : m_context->getUIExtensions())
			extension->handleDatabaseEvent(event.first, event.second);

		// Flush resource from manager.
		if (m_context->getResourceManager()->reload(event.second, false))
			externalResourceModified = true;

		// Check if guid is used as an external reference.
		if (!externalEntityModified)
		{
			for (auto entityAdapter : m_context->getEntities())
			{
				Guid externalGuid;
				if (entityAdapter->getExternalGuid(externalGuid))
				{
					if (externalGuid == event.second)
					{
						// Modified external entity detected; need to recreate the scene.
						externalEntityModified = true;
						break;
					}
				}
			}
		}
	}

	if (externalResourceModified || externalEntityModified)
	{
		if (externalEntityModified)
		{
			for (auto entityAdapter : m_context->getEntities())
				if (entityAdapter->isExternal())
					entityAdapter->invalidateEntityProduct();
		}

		updateScene();
		createInstanceGrid();
	}
}

void SceneEditorPage::handleDatabaseEvent(db::Database* database, const Guid& eventId)
{
	// All events handled in handleDatabaseEvents.
}

bool SceneEditorPage::createSceneAsset()
{
	Object* documentObject = m_context->getDocument()->getObject(0);
	if (!documentObject)
		return false;

	if (auto sceneAsset = dynamic_type_cast< SceneAsset* >(documentObject))
		m_context->setSceneAsset(sceneAsset);
	else if (auto entityData = dynamic_type_cast< world::EntityData* >(documentObject))
	{
		Ref< SceneAsset > sceneAsset = m_context->getSourceDatabase()->getObjectReadOnly< SceneAsset >(c_guidWhiteRoomScene);
		if (!sceneAsset)
			return false;

		const auto& layers = sceneAsset->getLayers();
		T_ASSERT(layers.size() >= 2);

		layers[1]->getComponent< world::GroupComponentData >()->addEntityData(entityData);

		m_context->setSceneAsset(sceneAsset);
	}
	else
		return false;

	return true;
}

void SceneEditorPage::getComponentDataTypes(SmallSet< const TypeInfo* >& outComponentDataTypes) const
{
	const SceneAsset* sceneAsset = m_context->getSceneAsset();
	if (!sceneAsset)
		return;

	for (auto worldComponentData : sceneAsset->getWorldComponents())
		outComponentDataTypes.insert(&type_of(worldComponentData));

	for (auto entityAdapter : m_context->getEntities())
	{
		const world::EntityData* entityData = entityAdapter->getEntityData();
		if (entityData == nullptr)
			continue;
		for (auto componentData : entityData->getComponents())
			outComponentDataTypes.insert(&type_of(componentData));
	}
}

void SceneEditorPage::createComponentPanelEditors()
{
	// Collect all component data types, both world and entity components, of the scene.
	SmallSet< const TypeInfo* > componentDataTypes;
	getComponentDataTypes(componentDataTypes);

	// Create component editor factories.
	RefArray< const IComponentPanelEditorFactory > componentEditorFactories;
	for (auto plugin : m_context->getPlugins())
		plugin->createComponentPanelEditorFactories(m_context, componentEditorFactories);

	// Determine which factories are applicable to the scene as it is now.
	AlignedVector< const IComponentPanelEditorFactory* > applicableFactories;
	AlignedVector< const TypeInfo* > applicableTypes;
	for (auto componentEditorFactory : componentEditorFactories)
	{
		for (auto componentDataType : componentEditorFactory->getComponentDataTypes())
		{
			if (componentDataTypes.find(componentDataType) != componentDataTypes.end())
			{
				applicableFactories.push_back(componentEditorFactory);
				applicableTypes.push_back(componentDataType);
				break;
			}
		}
	}

	// Keep editors as-is if the set of applicable factories hasn't changed; this
	// is called after each build of the scene in order to catch components being
	// added to, or removed from, entities.
	if (m_componentPanelEditorsCreated && applicableTypes == m_componentPanelEditorTypes)
		return;

	for (auto componentPanelEditor : m_context->getComponentPanelEditors())
		componentPanelEditor->destroy();
	m_context->setComponentPanelEditors(RefArray< IComponentPanelEditor >());

	for (auto componentPanel : m_componentPanels)
	{
		m_site->destroyAdditionalPanel(componentPanel);
		componentPanel->destroy();
	}
	m_componentPanels.resize(0);

	RefArray< IComponentPanelEditor > componentPanelEditors;
	for (size_t i = 0; i < applicableFactories.size(); ++i)
	{
		Ref< IComponentPanelEditor > componentEditor = applicableFactories[i]->createComponentPanelEditor(*applicableTypes[i]);
		if (!componentEditor)
		{
			log::error << L"Unable to create component editor for type \"" << applicableTypes[i]->getName() << L"\"." << Endl;
			continue;
		}

		// Each editor gets a panel of its own so it docks alongside the other
		// panels instead of being nested in a shared tab.
		Ref< ui::Container > componentPanel = new ui::Container();
		if (!componentPanel->create(m_parent, ui::WsNone, new ui::FloodLayout()))
			continue;

		componentPanel->setText(componentEditor->getTitle());

		if (!componentEditor->create(m_context, componentPanel))
		{
			log::error << L"Unable to create component editor for type \"" << applicableTypes[i]->getName() << L"\"; create failed." << Endl;
			safeDestroy(componentPanel);
			continue;
		}

		componentPanelEditors.push_back(componentEditor);

		// Editors which only draw guides do not create any UI; no need for a panel.
		if (componentPanel->getFirstChild() != nullptr)
		{
			m_site->createAdditionalPanel(componentPanel, 140_ut, true);

			// Docking alone doesn't lay out the dock; showing the panel does.
			m_site->showAdditionalPanel(componentPanel);

			m_componentPanels.push_back(componentPanel);
		}
		else
			safeDestroy(componentPanel);
	}

	if (!componentPanelEditors.empty())
		m_context->setComponentPanelEditors(componentPanelEditors);

	m_componentPanelEditorTypes = applicableTypes;
	m_componentPanelEditorsCreated = true;
}

void SceneEditorPage::updateScene()
{
	m_context->buildEntities(false);
	m_context->enqueueRedraw(nullptr);
}

bool SceneEditorPage::isEntityFilteredOut(EntityAdapter* entityAdapter) const
{
	if (m_entityFilterType && !filterIncludeEntity(*m_entityFilterType, entityAdapter))
		return true;

	if (!m_entityFilter.empty() && !filterIncludeEntityByName(m_entityFilter, entityAdapter))
		return true;

	return false;
}

void SceneEditorPage::applyEntityFilter()
{
	// Store filter text in lower-case for case-insensitive matching.
	m_entityFilter = toLower(m_entityFilterEdit->getText());

	// De-select any selected entity which is no longer visible due to the filter.
	bool selectionChanged = false;
	for (auto entityAdapter : m_context->getEntities(SceneEditorContext::GfDescendants | SceneEditorContext::GfSelectedOnly))
	{
		if (isEntityFilteredOut(entityAdapter))
		{
			m_context->selectEntity(entityAdapter, false);
			selectionChanged = true;
		}
	}

	// Rebuild grid according to the new filter.
	createInstanceGrid();

	// Reflect the changed selection in the rest of the editor (property view, scene, etc).
	if (selectionChanged)
	{
		m_context->raiseSelect(false);
		m_context->enqueueRedraw(nullptr);
	}
}

Ref< ui::GridRow > SceneEditorPage::createInstanceGridRow(EntityAdapter* entityAdapter)
{
	if (isEntityFilteredOut(entityAdapter))
		return nullptr;

	// Assume root entities are layers.
	const bool layer = (bool)(entityAdapter->getParent() == nullptr);

	Ref< ui::GridRow > row = new ui::GridRow(0);
	row->setData(L"ENTITY", entityAdapter);
	row->setState(
		(entityAdapter->isSelected() ? ui::GridRow::Selected : 0) |
		(entityAdapter->isExpanded() ? ui::GridRow::Expanded : 0));

	if (layer)
	{
		row->setMinimumHeight(32);
		row->setBackground(ui::ColorReference(this, L"background-color-layer"));
		row->setSticky(true);
	}

	std::wstring entityName = entityAdapter->getName();
	if (entityName.empty())
		entityName = i18n::Text(L"SCENE_EDITOR_UNNAMED_ENTITY");

	// Create entity name item.
	Ref< ui::GridItem > item = new ui::GridItem(entityName);

	if (layer)
		item->setFont(m_instanceGridFontHuge);
	else if (entityAdapter->isExternal())
		item->setFont(m_instanceGridFontBold);

	if (entityAdapter->isGroup())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributeGroup"));
	if (entityAdapter->isPrefab())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributePrefab"));
	if (entityAdapter->isExternal())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributeExternal"));

	row->add(item); // c_instanceGridName

	// Create state check boxes.
	row->add(entityAdapter->isDynamic(false) ? m_imageDynamic : m_imageStatic); // c_instanceGridDynamic
	row->add(entityAdapter->isVisible(false) ? m_imageVisible : m_imageHidden); // c_instanceGridVisible
	row->add(entityAdapter->isLocked(false) ? m_imageLocked : m_imageUnlocked); // c_instanceGridLocked
	row->add(entityAdapter->isResident(false) ? m_imageResident : m_imageStreamed); // c_instanceGridResident

	// Recursively add children.
	if (!entityAdapter->isChildrenPrivate())
	{
		for (auto child : entityAdapter->getChildren())
		{
			Ref< ui::GridRow > childRow = createInstanceGridRow(child);
			if (childRow)
				row->addChild(childRow);
		}
	}

	return row;
}

void SceneEditorPage::createInstanceGrid()
{
	m_instanceGrid->removeAllRows();
	for (auto layerEntityAdapter : m_context->getLayerEntityAdapters())
	{
		Ref< ui::GridRow > entityRow = createInstanceGridRow(layerEntityAdapter);
		if (entityRow)
			m_instanceGrid->addRow(entityRow);
	}
	m_instanceGrid->update();
}

void SceneEditorPage::updateInstanceGridRow(ui::GridRow* row)
{
	EntityAdapter* entityAdapter = row->getData< EntityAdapter >(L"ENTITY");

	// Assume root entities are layers.
	const bool layer = (bool)(entityAdapter->getParent() == nullptr);

	row->setState(
		(entityAdapter->isSelected() ? ui::GridRow::Selected : 0) |
		(entityAdapter->isExpanded() ? ui::GridRow::Expanded : 0));

	std::wstring entityName = entityAdapter->getName();
	if (entityName.empty())
		entityName = i18n::Text(L"SCENE_EDITOR_UNNAMED_ENTITY");

	// Create entity name item.
	Ref< ui::GridItem > item = new ui::GridItem(entityName);

	if (layer)
		item->setFont(m_instanceGridFontHuge);
	else if (entityAdapter->isExternal())
		item->setFont(m_instanceGridFontBold);

	if (entityAdapter->isGroup())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributeGroup"));
	if (entityAdapter->isPrefab())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributePrefab"));
	if (entityAdapter->isExternal())
		item->addImage(new ui::StyleBitmap(L"Scene.EntityAttributeExternal"));

	row->set(c_instanceGridName, item);

	// Update state check boxes.
	row->set(c_instanceGridDynamic, entityAdapter->isDynamic(false) ? m_imageDynamic : m_imageStatic);
	row->set(c_instanceGridVisible, entityAdapter->isVisible(false) ? m_imageVisible : m_imageHidden);
	row->set(c_instanceGridLocked, entityAdapter->isLocked(false) ? m_imageLocked : m_imageUnlocked);
	row->set(c_instanceGridResident, entityAdapter->isResident(false) ? m_imageResident : m_imageStreamed);

	for (auto childRow : row->getChildren())
		updateInstanceGridRow(childRow);
}

void SceneEditorPage::updateInstanceGrid(bool ensureSelectedVisible)
{
	for (auto row : m_instanceGrid->getRows())
		updateInstanceGridRow(row);

	if (ensureSelectedVisible)
	{
		ui::GridRow* selectedRow = m_instanceGrid->getSelectedRow();
		if (selectedRow)
		{
			selectedRow->ensureExpanded();
			m_instanceGrid->scrollToRow(selectedRow);
		}
	}

	m_instanceGrid->requestUpdate();
}

void SceneEditorPage::updatePropertyObject()
{
	const RefArray< EntityAdapter > entityAdapters = m_context->getEntities(SceneEditorContext::GfDescendants | SceneEditorContext::GfSelectedOnly);
	if (entityAdapters.size() == 1)
	{
		const EntityAdapter* entityAdapter = entityAdapters.front();
		T_ASSERT(entityAdapter);

		m_propertiesView->setPropertyObject(entityAdapter->getEntityData());
	}
	else
		m_propertiesView->setPropertyObject(m_context->getDocument()->getObject(0));
}

bool SceneEditorPage::addEntity(const TypeInfo* entityType)
{
	Ref< EntityAdapter > parentGroupAdapter;

	// Get selected entity, must be a single item.
	const RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() == 1)
		parentGroupAdapter = selectedEntities[0]->getParentGroup();

	// Ensure add is valid.
	if (!parentGroupAdapter)
		return false;
	if (parentGroupAdapter->isLocked(true))
	{
		log::error << L"Unable to add entity; layer or group is locked" << Endl;
		return false;
	}

	// Select type of entity to create.
	if (!entityType)
	{
		// If there exist more than two EntityData types (EntityData and ExternalEntityData) then
		// the user must select which type to instantiate.
		if (type_of< world::EntityData >().findAllOf().size() > 2)
		{
			if ((entityType = m_context->getEditor()->browseType(makeTypeInfoSet< world::EntityData >(), false, true)) == nullptr)
				return false;
		}
		else
			entityType = &type_of< world::EntityData >();
	}

	Ref< world::EntityData > entityData = checked_type_cast< world::EntityData* >(entityType->createInstance());
	T_ASSERT(entityData);

	entityData->setId(Guid::create());

	m_context->getDocument()->push();

	Ref< EntityAdapter > entityAdapter = new EntityAdapter(m_context);
	entityAdapter->prepare(entityData, nullptr);
	parentGroupAdapter->addChild(nullptr, entityAdapter);

	// Select new entity.
	m_context->selectAllEntities(false);
	m_context->selectEntity(entityAdapter);

	updateScene();
	createInstanceGrid();
	updatePropertyObject();

	return true;
}

bool SceneEditorPage::addComponent()
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() != 1)
		return false;

	auto entityData = selectedEntities[0]->getEntityData();

	// Browse for component data type.
	const TypeInfo* componentType = m_context->getEditor()->browseType(makeTypeInfoSet< world::IEntityComponentData >(), false, true);
	if (componentType)
	{
		Ref< world::IEntityComponentData > componentData = dynamic_type_cast< world::IEntityComponentData* >(componentType->createInstance());
		if (componentData)
			entityData->setComponent(componentData);
	}
	else
		return false;

	updatePropertyObject();
	return true;
}

bool SceneEditorPage::createExternal()
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() != 1)
		return false;

	Ref< db::Group > group = m_editor->browseGroup();
	if (!group)
		return false;

	Ref< world::EntityData > entityData = selectedEntities[0]->getEntityData();
	T_FATAL_ASSERT(entityData != nullptr);

	std::wstring instanceName = entityData->getName();
	if (instanceName.empty())
		instanceName = L"Unnamed";

	Ref< db::Instance > instance = group->createInstance(instanceName);
	if (!instance)
		return false;

	instance->setObject(entityData);
	if (!instance->commit())
	{
		instance->revert();
		return false;
	}

	// \tbd Replace selected entity with external reference to entity.

	m_editor->updateDatabaseView();
	return true;
}

bool SceneEditorPage::resolveExternal()
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants | SceneEditorContext::GfExternalOnly);
	if (selectedEntities.size() != 1)
		return false;

	auto externalAdapter = selectedEntities.front();

	Guid externalId;
	if (!externalAdapter->getExternalGuid(externalId))
		return false;

	Ref< world::EntityData > resolvedEntityData = m_context->getSourceDatabase()->getObjectReadOnly< world::EntityData >(externalId);
	if (!resolvedEntityData)
	{
		log::error << L"Unable to resolve external; failed to read entity from database." << Endl;
		return false;
	}

	resolvedEntityData->setName(externalAdapter->getName());
	resolvedEntityData->setTransform(externalAdapter->getTransform0());

	for (auto componentData : externalAdapter->getEntityData()->getComponents())
	{
		// Groups are merged and not replaced if group also exist in resolved entity.
		if (const world::GroupComponentData* externalGroupComponentData = dynamic_type_cast< const world::GroupComponentData* >(componentData))
		{
			world::GroupComponentData* resolvedGroupComponentData = resolvedEntityData->getComponent< world::GroupComponentData >();
			if (resolvedGroupComponentData)
			{
				for (auto externalEntityData : externalGroupComponentData->getEntityData())
					resolvedGroupComponentData->addEntityData(externalEntityData);
				continue;
			}
		}

		// Not group or other kind of component; replace in resolved if already existing.
		resolvedEntityData->setComponent(componentData);
	}

	auto parent = externalAdapter->getParent();
	T_FATAL_ASSERT(parent != nullptr);

	m_context->getDocument()->push();

	Ref< EntityAdapter > resolvedEntityAdapter = new EntityAdapter(m_context);
	resolvedEntityAdapter->prepare(resolvedEntityData, nullptr);

	// Select resolved entity in place of external.
	m_context->selectAllEntities(false);
	m_context->selectEntity(resolvedEntityAdapter);

	parent->addChild(externalAdapter, resolvedEntityAdapter);
	parent->removeChild(externalAdapter);

	updateScene();
	createInstanceGrid();

	m_context->raiseSelect(false);
	return true;
}

bool SceneEditorPage::moveToEntity()
{
	const RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() == 1)
		m_context->moveToEntityAdapter(selectedEntities[0]);
	else
		m_context->moveToEntityAdapter(nullptr);
	return true;
}

bool SceneEditorPage::moveUp()
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() != 1)
		return false;

	EntityAdapter* moving = selectedEntities.back();
	T_ASSERT(moving != nullptr);

	EntityAdapter* parent = moving->getParent();
	if (!parent)
		return false;

	auto& children = parent->getChildren();
	auto it = std::find(children.begin(), children.end(), moving);
	if (it == children.begin() || it == children.end())
		return false;

	EntityAdapter* previousSibling = *(it - 1);
	T_ASSERT(previousSibling != nullptr);

	parent->swapChildren(moving, previousSibling);
	return true;
}

bool SceneEditorPage::moveDown()
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	if (selectedEntities.size() != 1)
		return false;

	EntityAdapter* moving = selectedEntities.back();
	T_ASSERT(moving != nullptr);

	EntityAdapter* parent = moving->getParent();
	if (!parent)
		return false;

	auto& children = parent->getChildren();
	auto it = std::find(children.begin(), children.end(), moving);
	if (it == children.end() || it + 1 == children.end())
		return false;

	EntityAdapter* nextSibling = *(it + 1);
	T_ASSERT(nextSibling != nullptr);

	parent->swapChildren(moving, nextSibling);
	return true;
}

void SceneEditorPage::placeOnGround()
{
	const physics::QueryFilter filter;
	for (auto entity : m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants))
	{
		const Transform transform = entity->getTransform();
		const Aabb3 boundingBox = entity->getBoundingBox();

		Vector4 corners[8];
		boundingBox.getExtents(corners);

		// Get bottom most position.
		Vector4 position = transform.translation().xyz1();
		for (int32_t i = 0; i < sizeof_array(corners); ++i)
		{
			const Scalar y = (transform * corners[i]).y();
			if (y < position.y())
				position.set(1, y);
		}

		physics::QueryResult result;
		if (m_context->getPhysicsManager()->queryRay(
				position,
				Vector4(0.0f, -1.0f, 0.0f),
				1000.0f,
				filter,
				false,
				result))
		{
			const Quaternion Qrot(
				transform.axisY(),
				result.normal);

			entity->setTransform(Transform(
				result.position,
				Qrot * transform.rotation()));
		}
	}
}

void SceneEditorPage::requestPlaceEntities(uint32_t viewIndex, const RefArray< world::EntityData >& entityData, EntityAdapter* parent, bool select)
{
	if (!m_placeEntityData.empty())
		placeEntities(Vector4::zero());

	m_placeEntityData = entityData;
	m_placeParent = parent;
	m_placeViewIndex = viewIndex;
	m_placeFrame = m_postFrameCount;
	m_placeSelect = select;

	// Surface at center of view is read back from the GPU, entities are placed in post frame when resolved.
	ISceneRenderControl* renderControl = m_editControl->getRenderControl(viewIndex);
	if (renderControl && renderControl->requestEntity(Vector2(0.5f, 0.5f)))
		m_context->enqueueRedraw(renderControl);
	else
		placeEntities(Vector4::zero());
}

void SceneEditorPage::placeEntities(const Vector4& surfacePosition)
{
	const Camera* camera = m_context->getCamera(m_placeViewIndex);
	T_ASSERT(camera);

	// Place in front of camera, or on surface if closer so entities aren't hidden behind geometry.
	Vector4 position = getPlacementPosition(camera);
	if (surfacePosition.w() > 0.0_simd && (surfacePosition - camera->getPosition()).xyz0().length() < Scalar(c_placementDistance))
		position = surfacePosition.xyz1();

	// Move center of entities to position, preserving relative offsets between entities.
	Vector4 center = Vector4::zero();
	for (auto entityData : m_placeEntityData)
		center += entityData->getTransform().translation().xyz0();
	center /= Scalar((float)m_placeEntityData.size());

	const Vector4 offset = (position - center).xyz0();

	m_context->getDocument()->push();

	RefArray< EntityAdapter > entityAdapters;
	for (auto entityData : m_placeEntityData)
	{
		const Transform transform = entityData->getTransform();
		entityData->setTransform(Transform(
			transform.translation() + offset,
			transform.rotation()));

		Ref< EntityAdapter > entityAdapter = new EntityAdapter(m_context);
		entityAdapter->prepare(entityData, nullptr);
		m_placeParent->addChild(nullptr, entityAdapter);
		entityAdapters.push_back(entityAdapter);
	}

	m_placeEntityData.clear();
	m_placeParent = nullptr;

	updateScene();
	createInstanceGrid();

	if (m_placeSelect)
	{
		m_context->selectAllEntities(false);
		for (auto entityAdapter : entityAdapters)
			m_context->selectEntity(entityAdapter);
	}
	m_context->raiseSelect(m_placeSelect);
}

void SceneEditorPage::eventEntityToolClick(ui::ToolBarButtonClickEvent* event)
{
	handleCommand(event->getCommand());
}

void SceneEditorPage::eventEntityFilterChange(ui::ContentChangeEvent* event)
{
	applyEntityFilter();
}

void SceneEditorPage::eventGuideClick(ui::GridColumnClickEvent* event)
{
	if (event->getColumn() == 1)
	{
		ui::GridRow* row = event->getRow();
		const std::wstring id = row->get(0)->getText();

		const bool shouldDraw = !m_context->shouldDrawGuide(id);
		m_context->setDrawGuide(id, shouldDraw);

		row->set(1, new ui::GridItem(shouldDraw ? m_imageVisible : m_imageHidden));
		m_gridGuides->requestUpdate();

		m_editor->checkoutGlobalSettings()->setProperty< PropertyBoolean >(L"SceneEditor.Guides/" + id, shouldDraw);
		m_editor->commitGlobalSettings();

		m_context->enqueueRedraw(nullptr);
	}
}

void SceneEditorPage::eventInstanceSelect(ui::SelectionChangeEvent* event)
{
	// De-select all entities.
	m_context->selectAllEntities(false);

	// Select only entities which is selected in the grid.
	for (auto selectedRow : m_instanceGrid->getRows(ui::GridView::GfDescendants | ui::GridView::GfSelectedOnly))
	{
		EntityAdapter* entityAdapter = selectedRow->getData< EntityAdapter >(L"ENTITY");
		T_ASSERT(entityAdapter);

		m_context->selectEntity(entityAdapter);
	}

	// Raise context select event and the ensure scene is redrawn.
	m_context->raiseSelect(false);
	m_context->enqueueRedraw(nullptr);
}

void SceneEditorPage::eventInstanceExpand(ui::GridRowStateChangeEvent* event)
{
	ui::GridRow* row = event->getRow();
	EntityAdapter* entityAdapter = row->getData< EntityAdapter >(L"ENTITY");
	entityAdapter->setExpanded((row->getState() & ui::GridRow::Expanded) != 0);
}

void SceneEditorPage::eventInstanceButtonDown(ui::GridRowMouseButtonDownEvent* event)
{
	if (event->getButton() == ui::MbtRight)
	{
		const ui::MenuItem* selectedItem = nullptr;

		const RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
		if (selectedEntities.size() == 1)
		{
			if (selectedEntities[0]->isExternal())
				selectedItem = m_entityMenuExternal->showModal(m_instanceGrid, event->getPosition());
			else if (selectedEntities[0]->isGroup())
				selectedItem = m_entityMenuGroup->showModal(m_instanceGrid, event->getPosition());
			else
				selectedItem = m_entityMenuDefault->showModal(m_instanceGrid, event->getPosition());
		}

		if (selectedItem)
		{
			if (handleCommand(selectedItem->getCommand()))
				event->consume();
		}
	}
}

void SceneEditorPage::eventInstanceClick(ui::GridColumnClickEvent* event)
{
	ui::GridRow* row = event->getRow();

	EntityAdapter* entityAdapter = row->getData< EntityAdapter >(L"ENTITY");
	T_ASSERT(entityAdapter);

	const int32_t column = event->getColumn();
	if (column != c_instanceGridDynamic && column != c_instanceGridVisible && column != c_instanceGridLocked && column != c_instanceGridResident)
		return;

	// Determine the new state from the clicked entity.
	bool newState = false;
	if (column == c_instanceGridDynamic)
		newState = !entityAdapter->isDynamic(false);
	else if (column == c_instanceGridVisible)
		newState = !entityAdapter->isVisible(false);
	else if (column == c_instanceGridLocked)
		newState = !entityAdapter->isLocked(false);
	else if (column == c_instanceGridResident)
		newState = !entityAdapter->isResident(false);

	// Apply the new state to all selected entities when the clicked entity is part of the
	// selection; otherwise only to the clicked entity.
	RefArray< EntityAdapter > targets;
	if (entityAdapter->isSelected())
		targets = m_context->getEntities(SceneEditorContext::GfDescendants | SceneEditorContext::GfSelectedOnly);
	else
		targets.push_back(entityAdapter);

	for (auto target : targets)
		if (column == c_instanceGridDynamic)
			target->setDynamic(newState);
		else if (column == c_instanceGridVisible)
			target->setVisible(newState);
		else if (column == c_instanceGridLocked)
			target->setLocked(newState);
		else if (column == c_instanceGridResident)
			target->setResident(newState);

	updateInstanceGrid(false);
	m_context->enqueueRedraw(nullptr);

	// Entities which scene operators derive into hidden entities are hidden.
	if (column == c_instanceGridVisible)
		m_context->raisePostModify(true);
}

void SceneEditorPage::eventInstanceRename(ui::GridItemContentChangeEvent* event)
{
	const std::wstring renameFrom = event->getOriginalText();
	const std::wstring renameTo = event->getItem()->getText();

	if (renameFrom == renameTo)
		return;

	ui::GridItem* item = event->getItem();
	if (item == nullptr || item->getRow() == nullptr)
		return;

	EntityAdapter* entityAdapter = item->getRow()->getData< EntityAdapter >(L"ENTITY");
	T_ASSERT(entityAdapter);

	m_context->getDocument()->push();

	entityAdapter->getEntityData()->setName(renameTo);
	updatePropertyObject();

	event->consume();
}

void SceneEditorPage::eventPropertiesChanging(ui::ContentChangingEvent* event)
{
	m_context->getDocument()->push();
}

void SceneEditorPage::eventPropertiesChanged(ui::ContentChangeEvent* event)
{
	RefArray< EntityAdapter > selectedEntities = m_context->getEntities(SceneEditorContext::GfSelectedOnly | SceneEditorContext::GfDescendants);
	const ui::PropertyContentChangeEvent* propChange = dynamic_type_cast< const ui::PropertyContentChangeEvent* >(event);
	const bool trivialChange = (selectedEntities.size() == 1 && propChange != nullptr && is_a< ui::NumericPropertyItem >(propChange->getItem()));
	const bool rebuildWorld = selectedEntities.empty();

	m_context->buildEntities(rebuildWorld);
	m_context->enqueueRedraw(nullptr);

	if (!trivialChange)
	{
		createInstanceGrid();

		// Notify component panel editors as well.
		for (auto componentPanelEditor : m_context->getComponentPanelEditors())
			componentPanelEditor->propertiesChanged();

		// Propagate to editor controls.
		m_editControl->handleCommand(ui::Command(L"Editor.PropertiesChanged"));
	}
}

void SceneEditorPage::eventContextPostBuild(PostBuildEvent* event)
{
	createInstanceGrid();

	// Components might have been added to, or removed from, entities.
	createComponentPanelEditors();
}

void SceneEditorPage::eventContextSelect(SceneSelectionChangeEvent* event)
{
	updateInstanceGrid(event->shouldEnsureEntityVisible());
	updatePropertyObject();
}

void SceneEditorPage::eventContextPreModify(PreModifyEvent* event)
{
	m_context->getDocument()->push();
}

void SceneEditorPage::eventContextPostModify(PostModifyEvent* event)
{
	updatePropertyObject();
}

void SceneEditorPage::eventContextCameraMoved(CameraMovedEvent* event)
{
}

void SceneEditorPage::eventContextPostFrame(PostFrameEvent* event)
{
	m_postFrameCount++;

	if (!m_placeEntityData.empty())
	{
		ISceneRenderControl* renderControl = m_editControl->getRenderControl(m_placeViewIndex);
		Ref< world::Entity > entity;
		Vector4 surfacePosition;
		if (renderControl && renderControl->pollEntity(entity, surfacePosition))
			placeEntities(surfacePosition);
		else if (renderControl && m_postFrameCount - m_placeFrame < c_placementFrames)
			m_context->enqueueRedraw(renderControl);
		else
			placeEntities(Vector4::zero());
	}

	// Only measure render passes while measurements are visible since measuring isn't free.
	const bool measurementsVisible = m_gridMeasurements->isVisible(true);
	m_context->setMeasurementEnable(measurementsVisible);
	if (measurementsVisible)
	{
		// Discard viewports which are no longer measured, such as when view or layout has changed.
		for (auto it = m_measurements.begin(); it != m_measurements.end();)
			if (m_postFrameCount - it->second.updated > c_measurementViewportFrames)
			{
				it = m_measurements.erase(it);
				m_measurementsDirty = true;
			}
			else
				++it;

		if (m_measurementsDirty)
		{
			const std::wstring queues[] = {
				i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_QUEUE_GRAPHICS"),
				i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_QUEUE_ASYNC_COMPUTE")
			};

			m_gridMeasurements->removeAllRows();
			for (const auto& it : m_measurements)
			{
				// Separate viewports if more than one viewport is measured.
				if (m_measurements.size() > 1)
				{
					Ref< ui::GridRow > row = new ui::GridRow();
					row->add(L"");
					row->add(i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_VIEWPORT").str() + L" " + toString(it.first + 1), m_instanceGridFontBold);
					row->add(L"");
					row->add(L"");
					m_gridMeasurements->addRow(row);
				}

				// Asynchronous compute passes overlap graphics passes; thus totals are accumulated per queue.
				double totals[] = { 0.0, 0.0 };
				int32_t counts[] = { 0, 0 };

				for (const auto& measurement : it.second.measurements)
				{
					const int32_t queue = measurement.asynchronous ? 1 : 0;

					Ref< ui::GridRow > row = new ui::GridRow();
					row->add(str(L"%d [%d]", measurement.pass, measurement.level));
					row->add(measurement.name);
					row->add(queues[queue]);
					row->add(str(L"%d \xb5s", (int32_t)(measurement.duration * 1000000.0)));
					m_gridMeasurements->addRow(row);

					totals[queue] += measurement.duration;
					counts[queue]++;
				}

				for (int32_t queue = 0; queue < 2; ++queue)
				{
					if (counts[queue] <= 0)
						continue;

					Ref< ui::GridRow > row = new ui::GridRow();
					row->add(L"");
					row->add(i18n::Text(L"SCENE_EDITOR_MEASUREMENTS_TOTAL"), m_instanceGridFontBold);
					row->add(queues[queue], m_instanceGridFontBold);
					row->add(str(L"%d \xb5s", (int32_t)(totals[queue] * 1000000.0)), m_instanceGridFontBold);
					m_gridMeasurements->addRow(row);
				}
			}
			m_measurementsDirty = false;
		}
	}
	else if (!m_measurements.empty())
	{
		m_measurements.clear();
		m_measurementsDirty = true;
	}

	if (m_gridResources->isVisible(true))
	{
		m_gridResources->removeAllRows();

		render::RenderSystemStatistics rss;
		m_context->getRenderSystem()->getStatistics(rss);

		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Buffers");
			row->add(str(L"%d", rss.buffers));
			m_gridResources->addRow(row);
		}
		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Textures (2D)");
			row->add(str(L"%d", rss.simpleTextures));
			m_gridResources->addRow(row);
		}
		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Textures (Cube)");
			row->add(str(L"%d", rss.cubeTextures));
			m_gridResources->addRow(row);
		}
		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Textures (3D)");
			row->add(str(L"%d", rss.volumeTextures));
			m_gridResources->addRow(row);
		}
		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Render target sets");
			row->add(str(L"%d", rss.renderTargetSets));
			m_gridResources->addRow(row);
		}
		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Programs");
			row->add(str(L"%d", rss.programs));
			m_gridResources->addRow(row);
		}

		physics::PhysicsStatistics pms;
		m_context->getPhysicsManager()->getStatistics(pms);

		{
			Ref< ui::GridRow > row = new ui::GridRow();
			row->add(L"Physics bodies");
			row->add(str(L"%d", pms.bodyCount));
			m_gridResources->addRow(row);
		}
	}
}

void SceneEditorPage::eventContextMeasurement(MeasurementEvent* event)
{
	if (!m_gridMeasurements->isVisible(true))
		return;

	auto& vm = m_measurements[event->getViewport()];
	vm.updated = m_postFrameCount;

	// Passes of a frame are reported in order; thus a new frame begins when pass doesn't increase.
	if (event->getPass() <= vm.lastPass)
	{
		vm.frame++;
		vm.occurrences.reset();
		vm.measurements.resize(0);

		// Discard history of passes which are no longer measured.
		for (auto it = vm.history.begin(); it != vm.history.end();)
			if (vm.frame - it->second.frame > c_measurementHistoryFrames)
				it = vm.history.erase(it);
			else
				++it;
	}
	vm.lastPass = event->getPass();

	// Pass names aren't necessarily unique; thus identify pass by name and occurrence.
	const int32_t occurrence = vm.occurrences[event->getName()]++;
	auto& history = vm.history[event->getName() + L"#" + toString(occurrence)];
	history.durations.push_back(event->getDuration());
	history.frame = vm.frame;

	double total = 0.0;
	for (uint32_t i = 0; i < history.durations.size(); ++i)
		total += history.durations[i];

	auto& measurement = vm.measurements.push_back();
	measurement.pass = event->getPass();
	measurement.level = event->getLevel();
	measurement.asynchronous = event->isAsynchronous();
	measurement.name = event->getName();
	measurement.duration = total / (double)history.durations.size();

	m_measurementsDirty = true;
}

}

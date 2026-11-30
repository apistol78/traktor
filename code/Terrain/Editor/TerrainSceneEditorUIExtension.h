/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Core/Containers/AlignedVector.h"
#include "Scene/Editor/ISceneEditorUIExtension.h"
#include "Ui/Events/AllEvents.h"

#include <string>

namespace traktor::scene
{

class ModifierChangedEvent;

}

namespace traktor::ui
{

class ColorControl;
class Slider;
class Static;
class ToolBarButton;
class ToolBarDropDown;
class ToolBarEmbed;
class ToolBarItemGroup;

}

namespace traktor::terrain
{

class TerrainEditModifier;

class TerrainSceneEditorUIExtension : public scene::ISceneEditorUIExtension
{
	T_RTTI_CLASS;

public:
	explicit TerrainSceneEditorUIExtension(scene::SceneEditorContext* context);

	virtual bool create(ui::Widget* parent, ui::ToolBar* toolBar) override final;

	virtual bool handleCommand(const ui::Command& command) override final;

	virtual void handleDatabaseEvent(db::Database* database, const Guid& eventId) override final;

	//! Set names of materials which are selectable; selection is kept if possible.
	void setMaterialNames(const AlignedVector< std::wstring >& names);

	//! Set names of edit layers which are selectable, and which is selected.
	void setEditLayers(const AlignedVector< std::wstring >& names, int32_t selected);

private:
	scene::SceneEditorContext* m_context;
	Ref< TerrainEditModifier > m_terrainEditModifier;
	Ref< ui::Widget > m_parent;
	Ref< ui::ToolBarButton > m_toolToggleEditTerrain;
	Ref< ui::ToolBarButton > m_toolToggleMaterial;
	Ref< ui::ToolBarButton > m_toolToggleColor;
	Ref< ui::ToolBarButton > m_toolToggleElevate;
	Ref< ui::ToolBarButton > m_toolToggleFlatten;
	Ref< ui::ToolBarButton > m_toolToggleSmooth;
	Ref< ui::ToolBarButton > m_toolToggleNoise;
	Ref< ui::ToolBarButton > m_toolToggleCut;
	Ref< ui::ToolBarButton > m_toolToggleAttribute;
	Ref< ui::ToolBarButton > m_toolToggleFallOffSmooth;
	Ref< ui::ToolBarButton > m_toolToggleFallOffSharp;
	Ref< ui::ToolBarButton > m_toolToggleFallOffImage;
	Ref< ui::Slider > m_sliderStrength;
	Ref< ui::ToolBarEmbed > m_toolStrength;
	Ref< ui::ColorControl > m_colorControl;
	Ref< ui::ToolBarEmbed > m_toolColor;
	Ref< ui::ToolBarDropDown > m_toolLayer;
	Ref< ui::ToolBarDropDown > m_toolMaterial;
	Ref< ui::ToolBarDropDown > m_toolAttribute;
	Ref< ui::ToolBarDropDown > m_toolVisualize;
	Ref< ui::ToolBarItemGroup > m_toolGroup;

	void updateModifierState();

	void flattenUnderSpline();

	void eventSliderStrengthChange(ui::ContentChangeEvent* event);

	void eventColorClick(ui::MouseButtonUpEvent* event);

	void eventModifierChanged(scene::ModifierChangedEvent* event);
};

}

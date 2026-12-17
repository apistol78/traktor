/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "Editor/IObjectEditor.h"
#include "Ui/Events/AllEvents.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_MESH_EDITOR_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::db
{

class Instance;

}

namespace traktor::drawing
{

class Image;

}

namespace traktor::editor
{

class IEditor;

}

namespace traktor::ui
{

class Container;
class CheckBox;
class DropDown;
class Edit;
class Image;
class GridView;
class Slider;
class Static;
class ToolBarButtonClickEvent;

}

namespace traktor::model
{

class Model;

}

namespace traktor::mesh
{

class MeshAsset;

class T_DLLCLASS MeshAssetEditor : public editor::IObjectEditor
{
	T_RTTI_CLASS;

public:
	explicit MeshAssetEditor(editor::IEditor* editor);

	virtual bool create(ui::Widget* parent, db::Instance* instance, ISerializable* object) override final;

	virtual void destroy() override final;

	virtual void apply() override final;

	virtual bool handleCommand(const ui::Command& command) override final;

	virtual void handleDatabaseEvent(db::Database* database, const Guid& eventId) override final;

	virtual ui::Size getPreferredSize() const override final;

private:
	editor::IEditor* m_editor;
	std::wstring m_assetPath;
	Ref< db::Instance > m_instance;
	Ref< MeshAsset > m_asset;
	Ref< const model::Model > m_model;
	Ref< const model::Model > m_sourceModel;
	Ref< ui::Edit > m_editFileName;
	Ref< ui::Edit > m_editImportFilter;
	Ref< ui::Container > m_containerMaterials;
	Ref< ui::DropDown > m_dropMeshType;
	Ref< ui::CheckBox > m_checkRenormalize;
	Ref< ui::DropDown > m_dropCenter;
	Ref< ui::CheckBox > m_checkGrounded;
	Ref< ui::CheckBox > m_checkDecalResponse;
	Ref< ui::CheckBox > m_checkEnableRaytracing;
	Ref< ui::CheckBox > m_checkEnableDeform;
	Ref< ui::Edit > m_editScaleFactor[3];
	Ref< ui::Edit > m_editReduce;
	Ref< ui::Edit > m_editRaytracingReduce;
	Ref< ui::Slider > m_sliderPreviewAngle;
	Ref< ui::Image > m_imagePreview;
	Ref< ui::GridView > m_materialShaderList;
	Ref< ui::GridView > m_materialTextureList;

	const model::Model* getSourceModel();

	void updateFile();

	void updatePreview();

	void updateMaterialList();

	void createMaterialShader();

	Ref< db::Instance > createEmbeddedTexture(const std::wstring& textureName, const drawing::Image* image, bool normalMap);

	void browseMaterialShader();

	void removeMaterialShader();

	void createMaterialTexture();

	void browseMaterialTexture();

	void removeMaterialTexture();

	void extractMaterialTexture();

	void eventMeshTypeChange(ui::SelectionChangeEvent* event);

	void eventPreviewAngleChange(ui::ContentChangeEvent* event);

	void eventBrowseClick(ui::ButtonClickEvent* event);

	void eventPreviewModelClick(ui::ButtonClickEvent* event);

	void eventEditModelClick(ui::ButtonClickEvent* event);

	void eventMaterialShaderToolClick(ui::ToolBarButtonClickEvent* event);

	void eventMaterialShaderListDoubleClick(ui::MouseDoubleClickEvent* event);

	void eventMaterialTextureToolClick(ui::ToolBarButtonClickEvent* event);

	void eventMaterialTextureListDoubleClick(ui::MouseDoubleClickEvent* event);
};

}

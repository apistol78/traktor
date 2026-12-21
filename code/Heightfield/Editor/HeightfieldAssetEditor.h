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
#include "Core/Containers/SmallMap.h"
#include "Core/Ref.h"
#include "Editor/IEditorPage.h"
#include "Heightfield/Heightfield.h"
#include "Ui/Rect.h"

#include <functional>

namespace traktor::drawing
{

class Image;

}

namespace traktor::editor
{

class IDocument;
class IEditor;
class IEditorPageSite;
class PropertiesView;

}

namespace traktor::ui
{

class Bitmap;
class Canvas;
class ContentChangeEvent;
class GridView;
class MouseButtonDownEvent;
class PaintEvent;
class RangeSlider;
class SelectionChangeEvent;
class StatusBar;
class TimerEvent;
class ToolBar;
class ToolBarButtonClickEvent;
class ToolBarDropDown;
class Widget;

}

namespace traktor::hf
{

class Heightfield;
class HeightfieldAsset;
class TileStorage;

class HeightfieldAssetEditor : public editor::IEditorPage
{
	T_RTTI_CLASS;

public:
	explicit HeightfieldAssetEditor(editor::IEditor* editor, editor::IEditorPageSite* site, editor::IDocument* document);

	virtual bool create(ui::Container* parent) override final;

	virtual void destroy() override final;

	virtual bool dropInstance(db::Instance* instance, const ui::Point& position) override final;

	virtual bool handleCommand(const ui::Command& command) override final;

private:
	//! Channels of previews, imports and clears; weight of each material, and density of each attribute, is a channel.
	enum Channel
	{
		ChHeights,
		ChCuts,
		ChMaterials,
		ChAttributes = ChMaterials + Heightfield::MaxMaterials,
		ChColors = ChAttributes + Heightfield::MaxAttributes,
		ChMask,
		ChCount
	};

	//! Preview of output of a layer, and stamp of output of each tile when it was read.
	struct Preview
	{
		Ref< drawing::Image > images[ChCount];
		AlignedVector< float > heights; //!< Unit height of each pixel, colored into image of heights by selected range.
		AlignedVector< uint64_t > stamps;
	};

	//! SVG file of layer when its shapes were last imported.
	struct ShapeFile
	{
		std::wstring path;
		uint64_t lastWriteTime = 0;
		uint64_t size = 0;
	};

	editor::IEditor* m_editor;
	editor::IEditorPageSite* m_site;
	editor::IDocument* m_document;
	Ref< db::Instance > m_instance;
	Ref< HeightfieldAsset > m_asset;
	SmallMap< int32_t, Preview > m_previews;	 //!< Previews by identifier of layer, -1 for all layers merged.
	SmallMap< int32_t, ShapeFile > m_shapeFiles; //!< Files of shape, mountain, attribute and splat layers by identifier of layer.
	Ref< drawing::Image > m_previewImages[ChCount];
	Ref< drawing::Image > m_tilePreviewImages[ChCount];
	AlignedVector< float > m_tilePreviewHeights;
	Ref< ui::Bitmap > m_previewBitmap;
	Ref< ui::Bitmap > m_tilePreviewBitmap;
	Ref< ui::Container > m_container;
	Ref< ui::ToolBar > m_toolBar;
	Ref< ui::ToolBarDropDown > m_toolTiles;
	Ref< ui::ToolBarDropDown > m_toolChannel;
	Ref< ui::ToolBarDropDown > m_toolNumber;
	Ref< ui::GridView > m_gridLayers;
	Ref< ui::Widget > m_previewControl;
	Ref< ui::Widget > m_tilePreviewControl;
	Ref< ui::RangeSlider > m_rangeHeight;
	Ref< ui::StatusBar > m_statusBar;
	Ref< editor::PropertiesView > m_propertiesView;
	int32_t m_tileSize = 0;
	int32_t m_previewStep = 1;
	int32_t m_tilePreviewStep = 1;
	int32_t m_selectedTileX = 0;
	int32_t m_selectedTileZ = 0;
	int32_t m_layer = -1;
	bool m_layerDelta = false; //!< Delta option of selected edit layer which its heights are stored as.

	//! Selected channel; material and attribute by selected number.
	int32_t getChannel() const;

	//! Read, modify and write tiles, and masks, of selected layer in range, inclusive, row by row; modify return false to abort.
	bool modifyTiles(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1, const std::function< bool(Heightfield* tile, uint16_t* mask, int32_t tileX, int32_t tileZ) >& modify);

	//! Import raw file covering tiles in range into selected channel of selected layer.
	bool importRaw(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1);

	//! Clear selected channel of selected layer of tiles in range.
	bool clear(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1);

	bool remapHeights();

	//! Transform unit heights of all tiles of selected layer, h * scale + offset.
	bool scaleHeights(float scale, float offset);

	//! Ask for new resolution, in heights per metre, and resample every layer into it.
	bool changeResolution();

	//! Redistribute every layer over new number of tiles; total size and world extent are kept.
	bool redistributeTiles(int32_t tileCount);

	//! Resample every layer into tiles of new size; tile count and world extent are kept.
	bool resampleTiles(int32_t tileSize);

	//! Import shapes of shape layers, and footprints of mountain layers, which file has changed, or was renamed, since last imported.
	void importModifiedShapes();

	//! Select layer which previews, properties and tools operate on; -1 previews all layers merged.
	void selectLayer(int32_t layer);

	//! Update layers, tile counts and status from asset.
	void updateFields();

	//! Mask of samples without stored mask in selected layer.
	uint16_t getDefaultMask() const;

	//! Read mask of tile of selected layer; full if no layer is selected.
	void readMask(const TileStorage& storage, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >& outMask) const;

	//! Read tiles which output has changed, output of selected layer or of all layers if none is selected, and mask of selected layer into preview images.
	bool readPreview();

	//! Read selected tile, output of selected layer or of all layers if none is selected, and mask of selected layer into tile preview images.
	bool readTilePreview();

	//! Box filter heightfield and mask, by step, into channel images at x0, z0; heights into unit heights, of same size as images, instead of image.
	void updatePreview(const Heightfield* heightfield, const uint16_t* mask, int32_t step, int32_t x0, int32_t z0, Ref< drawing::Image >* images, AlignedVector< float >& outHeights);

	//! Color unit heights into image, selected range of heights span entire ramp of colors.
	void updateHeightImage(const AlignedVector< float >& heights, drawing::Image* image) const;

	void updatePreviewImage();

	ui::Rect getPreviewRect(const ui::Widget* control) const;

	void paintPreview(ui::Canvas& canvas, ui::Widget* control, ui::Bitmap* bitmap) const;

	void eventToolBar(ui::ToolBarButtonClickEvent* event);

	void eventLayerSelect(ui::SelectionChangeEvent* event);

	void eventPropertiesChanged(ui::ContentChangeEvent* event);

	void eventRangeHeightChange(ui::ContentChangeEvent* event);

	void eventPreviewPaint(ui::PaintEvent* event);

	void eventPreviewButtonDown(ui::MouseButtonDownEvent* event);

	void eventTilePreviewPaint(ui::PaintEvent* event);

	void eventTimer(ui::TimerEvent* event);
};

}

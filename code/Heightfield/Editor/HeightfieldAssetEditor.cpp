/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Containers/AlignedVector.h"
#include "Core/Date/DateTime.h"
#include "Core/Io/File.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/IStream.h"
#include "Core/Log/Log.h"
#include "Core/Math/Float.h"
#include "Core/Math/MathUtils.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Misc/String.h"
#include "Core/Serialization/DeepHash.h"
#include "Core/Settings/PropertyGroup.h"
#include "Core/Settings/PropertyString.h"
#include "Core/Thread/Job.h"
#include "Core/Thread/JobManager.h"
#include "Database/Instance.h"
#include "Drawing/Filters/SwizzleFilter.h"
#include "Drawing/Image.h"
#include "Drawing/PixelFormat.h"
#include "Editor/IDocument.h"
#include "Editor/IEditor.h"
#include "Editor/IEditorPageSite.h"
#include "Editor/PropertiesView.h"
#include "Heightfield/Heightfield.h"
#include "Heightfield/Editor/AttributeLayer.h"
#include "Heightfield/Editor/EditLayer.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldAssetEditor.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/MountainLayer.h"
#include "Heightfield/Editor/ShapeLayer.h"
#include "Heightfield/Editor/SplatLayer.h"
#include "Heightfield/Editor/TileStorage.h"
#include "I18N/Format.h"
#include "I18N/Text.h"
#include "Ui/Bitmap.h"
#include "Ui/Container.h"
#include "Ui/Events/TimerEvent.h"
#include "Ui/FileDialog.h"
#include "Ui/GridView/GridColumn.h"
#include "Ui/GridView/GridRow.h"
#include "Ui/GridView/GridView.h"
#include "Ui/InputDialog.h"
#include "Ui/NumericEditValidator.h"
#include "Ui/RangeSlider.h"
#include "Ui/Splitter.h"
#include "Ui/StatusBar/StatusBar.h"
#include "Ui/StyleSheet.h"
#include "Ui/TableLayout.h"
#include "Ui/ToolBar/ToolBar.h"
#include "Ui/ToolBar/ToolBarButton.h"
#include "Ui/ToolBar/ToolBarButtonClickEvent.h"
#include "Ui/ToolBar/ToolBarDropDown.h"
#include "Ui/ToolBar/ToolBarSeparator.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace traktor::hf
{
	namespace
	{

const wchar_t* c_rawBitsHeights[] = { L"16-bit", L"16", L"8-bit", L"8", L"32-bit", L"32", nullptr };
const wchar_t* c_rawBits[] = { L"8-bit", L"8", L"16-bit", L"16", L"32-bit", L"32", nullptr };
const wchar_t* c_rawByteOrders[] = { L"Little endian", L"Big endian", nullptr };
const wchar_t* c_rawSigns[] = { L"Unsigned", L"Signed", nullptr };
const wchar_t* c_rawHorizontalAlignments[] = { L"Left", L"Right", nullptr };
const wchar_t* c_rawVerticalAlignments[] = { L"Top", L"Bottom", nullptr };
const wchar_t* c_rawSizes[] = { L"Keep raw size", L"Resize to target", nullptr };
const int32_t c_maxPreviewSize = 1024;
const int32_t c_tilesPerBatch = 32; //!< Preview tiles read at once; bounds memory of tiles evaluated in parallel.
const int32_t c_rowsPerTask = 32;
const int32_t c_heightRangeSteps = 1000; //!< Steps of height range slider over world height.
const int32_t c_maxTileCount = 64;
const int32_t c_maxTileSize = 8192;
const float c_extentEpsilon = 0.01f;
const Color4f c_clearColor(128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 0.0f);

//! Low heights are blue, high heights are red.
Color4f heightColor(float unitHeight)
{
	const float h = 1.0f - unitHeight;
	if (h <= 0.5f)
		return Color4f(1.0f - h * 2.0f, h * 2.0f, 0.0f, 1.0f);
	else
		return Color4f(0.0f, 2.0f - h * 2.0f, h * 2.0f - 1.0f, 1.0f);
}

struct RawFormat
{
	int32_t bytes;
	bool bigEndian;
	bool isSigned;
};

//! Normalized value of raw component; signed values are offset so minimum is zero.
float decodeComponent(const uint8_t* data, const RawFormat& format)
{
	uint32_t value = 0;
	for (int32_t i = 0; i < format.bytes; ++i)
		value |= (uint32_t)data[i] << (8 * (format.bigEndian ? format.bytes - 1 - i : i));
	if (format.isSigned)
		value ^= 1u << (8 * format.bytes - 1);
	return (float)(value / (double)(0xffffffffu >> (32 - 8 * format.bytes)));
}

//! Read span of raw row, starting at column c0, as normalized components.
bool readRawRow(IStream* stream, const RawFormat& format, int32_t rawSize, int32_t components, int32_t row, int32_t c0, int32_t span, AlignedVector< uint8_t >& bytes, AlignedVector< float >& outRow)
{
	const int32_t sampleBytes = components * format.bytes;
	bytes.resize((size_t)span * sampleBytes);
	stream->seek(IStream::SeekSet, ((int64_t)row * rawSize + c0) * sampleBytes);
	if (stream->read(bytes.ptr(), bytes.size()) != (int64_t)bytes.size())
		return false;

	outRow.resize((size_t)span * components);
	for (size_t i = 0; i < outRow.size(); ++i)
		outRow[i] = decodeComponent(bytes.c_ptr() + i * format.bytes, format);
	return true;
}

//! Raw coordinate of target sample, either resized to fit or aligned to start or end; false if outside of raw.
bool rawCoordinate(int32_t target, int32_t targetSize, int32_t rawSize, bool resize, bool alignEnd, float& outRaw)
{
	if (resize)
	{
		outRaw = (float)clamp((target + 0.5) * rawSize / targetSize - 0.5, 0.0, (double)(rawSize - 1));
		return true;
	}
	outRaw = (float)(target - (alignEnd ? targetSize - rawSize : 0));
	return outRaw >= 0.0f && outRaw < (float)rawSize;
}

//! Copy region, width * height samples with all channels and mask, from source at sx, sz into target at tx, tz.
void copyRegion(const Heightfield* source, const AlignedVector< uint16_t >& sourceMask, int32_t sx, int32_t sz, Heightfield* target, AlignedVector< uint16_t >& targetMask, int32_t tx, int32_t tz, int32_t width, int32_t height)
{
	const size_t sourceSize = source->getSize();
	const size_t targetSize = target->getSize();

	for (int32_t z = 0; z < height; ++z)
	{
		std::memcpy(target->getHeights() + tx + (tz + z) * targetSize, source->getHeights() + sx + (sz + z) * sourceSize, width * sizeof(height_t));
		std::memcpy(targetMask.ptr() + tx + (tz + z) * targetSize, sourceMask.c_ptr() + sx + (sz + z) * sourceSize, width * sizeof(uint16_t));
		for (int32_t x = 0; x < width; ++x)
			target->setGridCut(tx + x, tz + z, source->getGridCut(sx + x, sz + z));
	}

	for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
	{
		const uint8_t* sourceAttributes = source->getAttributes(a);
		if (!sourceAttributes)
			continue;

		uint8_t* targetAttributes = target->createAttributes(a);
		for (int32_t z = 0; z < height; ++z)
			std::memcpy(targetAttributes + tx + (tz + z) * targetSize, sourceAttributes + sx + (sz + z) * sourceSize, width);
	}

	if (const uint8_t* sourceSplats = source->getSplats())
	{
		uint8_t* targetSplats = target->createSplats();
		for (int32_t z = 0; z < height; ++z)
			std::memcpy(targetSplats + (tx + (tz + z) * targetSize) * 4, sourceSplats + (sx + (sz + z) * sourceSize) * 4, width * 4);
	}

	if (const uint8_t* sourceColors = source->getColors())
	{
		uint8_t* targetColors = target->createColors();
		for (int32_t z = 0; z < height; ++z)
			std::memcpy(targetColors + (tx + (tz + z) * targetSize) * 4, sourceColors + (sx + (sz + z) * sourceSize) * 4, width * 4);
	}

	if (const uint8_t* sourceIndices = source->getIndices())
	{
		uint8_t* targetIndices = target->createIndices();
		for (int32_t z = 0; z < height; ++z)
			std::memcpy(targetIndices + (tx + (tz + z) * targetSize) * 4, sourceIndices + (sx + (sz + z) * sourceSize) * 4, width * 4);
	}
}

//! Two old samples, as tile and local coordinates, which are filtered into a new sample along one axis.
struct ResampleAxis
{
	int32_t tile[2];
	int32_t local[2];
	float f;
};

//! Old samples along one axis for tile size new samples starting at global sample n0; samples are cell centered.
void calculateResampleAxis(int32_t n0, int32_t tileSize, int32_t size, int32_t oldTileSize, int32_t oldSize, AlignedVector< ResampleAxis >& outAxis)
{
	outAxis.resize(tileSize);
	for (int32_t i = 0; i < tileSize; ++i)
	{
		const double u = clamp((n0 + i + 0.5) * oldSize / size - 0.5, 0.0, (double)(oldSize - 1));
		const int32_t s0 = (int32_t)u;
		const int32_t s1 = std::min(s0 + 1, oldSize - 1);
		outAxis[i] = { { s0 / oldTileSize, s1 / oldTileSize }, { s0 % oldTileSize, s1 % oldTileSize }, (float)(u - s0) };
	}
}

//! Resample new tile, and mask, from count * count old tiles; all channels are bilinear filtered except cuts which are nearest.
Ref< Heightfield > resampleTile(const RefArray< const Heightfield >& oldTiles, const AlignedVector< AlignedVector< uint16_t > >& oldMasks, int32_t count, const AlignedVector< ResampleAxis >& columns, const AlignedVector< ResampleAxis >& rows, const Vector4& worldExtent, AlignedVector< uint16_t >& outMask)
{
	const int32_t tileSize = (int32_t)columns.size();
	Ref< Heightfield > tile = new Heightfield(tileSize, worldExtent, Vector4::zero());
	outMask.resize((size_t)tileSize * tileSize);

	// Optional layers are created when any contributing old tile has them.
	bool haveSplats = false;
	bool haveColors = false;
	bool haveAttributes[Heightfield::MaxAttributes] = { false };
	for (int32_t oz = rows.front().tile[0]; oz <= rows.back().tile[1]; ++oz)
	{
		for (int32_t ox = columns.front().tile[0]; ox <= columns.back().tile[1]; ++ox)
		{
			const Heightfield* old = oldTiles[ox + oz * count];
			haveSplats |= (old->getSplats() != nullptr);
			haveColors |= (old->getColors() != nullptr);
			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
				haveAttributes[a] |= (old->getAttributes(a) != nullptr);
		}
	}

	for (int32_t z = 0; z < tileSize; ++z)
	{
		const ResampleAxis& r = rows[z];
		for (int32_t x = 0; x < tileSize; ++x)
		{
			const ResampleAxis& c = columns[x];
			const Heightfield* old[] =
			{
				oldTiles[c.tile[0] + r.tile[0] * count],
				oldTiles[c.tile[1] + r.tile[0] * count],
				oldTiles[c.tile[0] + r.tile[1] * count],
				oldTiles[c.tile[1] + r.tile[1] * count]
			};
			const int32_t lx[] = { c.local[0], c.local[1], c.local[0], c.local[1] };
			const int32_t lz[] = { r.local[0], r.local[0], r.local[1], r.local[1] };
			const int32_t mi[] = { c.tile[0] + r.tile[0] * count, c.tile[1] + r.tile[0] * count, c.tile[0] + r.tile[1] * count, c.tile[1] + r.tile[1] * count };

			float h[4];
			float m[4];
			for (int32_t i = 0; i < 4; ++i)
			{
				h[i] = old[i]->getGridHeightNearestUnsafe(lx[i], lz[i]);
				m[i] = oldMasks[mi[i]][lx[i] + lz[i] * old[i]->getSize()];
			}
			tile->setGridHeight(x, z, lerp(lerp(h[0], h[1], c.f), lerp(h[2], h[3], c.f), r.f));
			outMask[x + z * tileSize] = (uint16_t)(lerp(lerp(m[0], m[1], c.f), lerp(m[2], m[3], c.f), r.f) + 0.5f);

			const int32_t nearest = ((c.f < 0.5f) ? 0 : 1) + ((r.f < 0.5f) ? 0 : 2);
			tile->setGridCut(x, z, old[nearest]->getGridCut(lx[nearest], lz[nearest]));

			if (haveSplats)
			{
				float s[4][Heightfield::MaxMaterials];
				for (int32_t i = 0; i < 4; ++i)
					old[i]->getGridMaterials(lx[i], lz[i], s[i]);
				float weights[Heightfield::MaxMaterials];
				for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
					weights[i] = lerp(lerp(s[0][i], s[1][i], c.f), lerp(s[2][i], s[3][i], c.f), r.f);
				tile->setGridMaterials(x, z, weights);
			}

			if (haveColors)
			{
				const Color4f c0 = lerp(old[0]->getGridColor(lx[0], lz[0]), old[1]->getGridColor(lx[1], lz[1]), Scalar(c.f));
				const Color4f c1 = lerp(old[2]->getGridColor(lx[2], lz[2]), old[3]->getGridColor(lx[3], lz[3]), Scalar(c.f));
				tile->setGridColor(x, z, lerp(c0, c1, Scalar(r.f)));
			}

			for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
			{
				if (!haveAttributes[a])
					continue;
				float d[4];
				for (int32_t i = 0; i < 4; ++i)
					d[i] = old[i]->getGridAttributeDensity(lx[i], lz[i], a);
				tile->setGridAttribute(x, z, a, (uint8_t)(lerp(lerp(d[0], d[1], c.f), lerp(d[2], d[3], c.f), r.f) + 0.5f));
			}
		}
	}

	return tile;
}

//! Smallest power of two step, dividing tile size, which keeps count tiles within preview size limit.
int32_t calculatePreviewStep(int32_t tileSize, int32_t count)
{
	int32_t step = 1;
	while ((tileSize % (step * 2)) == 0 && tileSize * count / step > c_maxPreviewSize)
		step *= 2;
	return step;
}

//! Tile counts which divide size.
AlignedVector< int32_t > validTileCounts(int32_t size)
{
	AlignedVector< int32_t > tileCounts;
	for (int32_t i = 1; i <= c_maxTileCount; ++i)
		if ((size % i) == 0)
			tileCounts.push_back(i);
	return tileCounts;
}

	}

T_IMPLEMENT_RTTI_CLASS(L"traktor.hf.HeightfieldAssetEditor", HeightfieldAssetEditor, editor::IEditorPage)

HeightfieldAssetEditor::HeightfieldAssetEditor(editor::IEditor* editor, editor::IEditorPageSite* site, editor::IDocument* document)
:	m_editor(editor)
,	m_site(site)
,	m_document(document)
{
}

bool HeightfieldAssetEditor::create(ui::Container* parent)
{
	m_instance = m_document->getInstance(0);
	m_asset = m_document->getObject< HeightfieldAsset >(0);
	if (!m_instance || !m_asset)
		return false;


	m_tileSize = TileStorage(m_instance, m_asset).readSize() / m_asset->getTileCount();
	m_layer = -1;
	if (m_tileSize <= 0 || !readPreview() || !readTilePreview())
	{
		log::error << L"Heightfield asset editor failed; unable to read heights." << Endl;
		return false;
	}

	m_container = new ui::Container();
	m_container->create(parent, ui::WsNone, new ui::TableLayout(L"100%", L"*,100%,*", 0_ut, 0_ut));

	// Tile counts are listed by update fields.
	m_toolTiles = new ui::ToolBarDropDown(ui::Command(L"HeightfieldAssetEditor.Tiles"), 100_ut, i18n::Text(L"HEIGHTFIELD_ASSET_TILES"));

	m_toolChannel = new ui::ToolBarDropDown(ui::Command(L"HeightfieldAssetEditor.Channel"), 100_ut, L"Channel");
	m_toolChannel->add(L"Heights");
	m_toolChannel->add(L"Cuts");
	m_toolChannel->add(L"Material");
	m_toolChannel->add(L"Attribute");
	m_toolChannel->add(L"Colors");
	m_toolChannel->add(L"Mask");
	m_toolChannel->select(0);

	// Numbers are listed when material or attribute is selected.
	m_toolNumber = new ui::ToolBarDropDown(ui::Command(L"HeightfieldAssetEditor.Number"), 50_ut, L"Number");
	m_toolNumber->setEnable(false);

	m_toolBar = new ui::ToolBar();
	m_toolBar->create(m_container);
	m_toolBar->addItem(new ui::ToolBarButton(L"Add layer...", ui::Command(L"HeightfieldAssetEditor.AddLayer")));
	m_toolBar->addItem(new ui::ToolBarButton(L"Remove layer", ui::Command(L"HeightfieldAssetEditor.RemoveLayer")));
	m_toolBar->addItem(new ui::ToolBarButton(L"Move layer up", ui::Command(L"HeightfieldAssetEditor.MoveLayerUp")));
	m_toolBar->addItem(new ui::ToolBarButton(L"Move layer down", ui::Command(L"HeightfieldAssetEditor.MoveLayerDown")));
	m_toolBar->addItem(new ui::ToolBarSeparator());
	m_toolBar->addItem(m_toolChannel);
	m_toolBar->addItem(m_toolNumber);
	m_toolBar->addItem(new ui::ToolBarSeparator());
	m_toolBar->addItem(new ui::ToolBarButton(L"Import raw...", ui::Command(L"HeightfieldAssetEditor.ImportRaw")));
	m_toolBar->addItem(new ui::ToolBarButton(L"Import raw into selected tile...", ui::Command(L"HeightfieldAssetEditor.ImportRawTile")));
	m_toolBar->addItem(new ui::ToolBarSeparator());
	m_toolBar->addItem(new ui::ToolBarButton(L"Clear", ui::Command(L"HeightfieldAssetEditor.Clear")));
	m_toolBar->addItem(new ui::ToolBarButton(L"Clear selected tile", ui::Command(L"HeightfieldAssetEditor.ClearTile")));
	m_toolBar->addItem(new ui::ToolBarSeparator());
	m_toolBar->addItem(new ui::ToolBarButton(L"Remap heights...", ui::Command(L"HeightfieldAssetEditor.RemapHeights")));
	m_toolBar->addItem(new ui::ToolBarSeparator());
	m_toolBar->addItem(m_toolTiles);
	m_toolBar->addItem(new ui::ToolBarButton(L"Change resolution...", ui::Command(L"HeightfieldAssetEditor.ChangeResolution")));
	m_toolBar->addEventHandler< ui::ToolBarButtonClickEvent >(this, &HeightfieldAssetEditor::eventToolBar);

	Ref< ui::Splitter > splitter = new ui::Splitter();
	splitter->create(m_container, true, 250_ut);

	// Layers are listed top first, thus evaluated from bottom of list and up; no layer selected previews all layers merged.
	m_gridLayers = new ui::GridView();
	m_gridLayers->create(splitter, ui::GridView::WsColumnHeader | ui::WsDoubleBuffer);
	m_gridLayers->addColumn(new ui::GridColumn(i18n::Text(L"HEIGHTFIELD_ASSET_LAYER"), 140_ut));
	m_gridLayers->addColumn(new ui::GridColumn(i18n::Text(L"HEIGHTFIELD_ASSET_LAYER_TYPE"), 100_ut));
	m_gridLayers->addEventHandler< ui::SelectionChangeEvent >(this, &HeightfieldAssetEditor::eventLayerSelect);

	Ref< ui::Container > containerPage = new ui::Container();
	containerPage->create(splitter, ui::WsNone, new ui::TableLayout(L"100%", L"100%,*", 4_ut, 4_ut));

	Ref< ui::Container > containerPreviews = new ui::Container();
	containerPreviews->create(containerPage, ui::WsNone, new ui::TableLayout(L"50%,50%", L"100%", 4_ut, 4_ut));

	m_previewControl = new ui::Widget();
	m_previewControl->create(containerPreviews, ui::WsDoubleBuffer);
	m_previewControl->addEventHandler< ui::PaintEvent >(this, &HeightfieldAssetEditor::eventPreviewPaint);
	m_previewControl->addEventHandler< ui::MouseButtonDownEvent >(this, &HeightfieldAssetEditor::eventPreviewButtonDown);

	m_tilePreviewControl = new ui::Widget();
	m_tilePreviewControl->create(containerPreviews, ui::WsDoubleBuffer);
	m_tilePreviewControl->addEventHandler< ui::PaintEvent >(this, &HeightfieldAssetEditor::eventTilePreviewPaint);

	m_rangeHeight = new ui::RangeSlider();
	m_rangeHeight->create(containerPage);
	m_rangeHeight->setLimits({ 0, c_heightRangeSteps });
	m_rangeHeight->setRange({ 0, c_heightRangeSteps });
	m_rangeHeight->addEventHandler< ui::ContentChangeEvent >(this, &HeightfieldAssetEditor::eventRangeHeightChange);

	m_statusBar = new ui::StatusBar();
	m_statusBar->create(m_container);
	m_statusBar->addColumn(-1);

	m_propertiesView = m_site->createPropertiesView(parent, {});
	m_propertiesView->setPropertyObject(m_asset);
	m_propertiesView->addEventHandler< ui::ContentChangeEvent >(this, &HeightfieldAssetEditor::eventPropertiesChanged);
	m_site->createAdditionalPanel(m_propertiesView, 400_ut, false);

	// Files of shape layers are polled so shapes are imported again when files change.
	m_container->addEventHandler< ui::TimerEvent >(this, &HeightfieldAssetEditor::eventTimer);
	m_container->startTimer(1000);

	updateFields();
	updatePreviewImage();
	importModifiedShapes();
	return true;
}

void HeightfieldAssetEditor::destroy()
{
	if (m_container)
		m_container->stopTimer();

	if (m_propertiesView)
		m_site->destroyAdditionalPanel(m_propertiesView);

	safeDestroy(m_propertiesView);

	m_instance = nullptr;
	m_asset = nullptr;
	m_site = nullptr;
}

bool HeightfieldAssetEditor::dropInstance(db::Instance* instance, const ui::Point& position)
{
	return false;
}

bool HeightfieldAssetEditor::handleCommand(const ui::Command& command)
{
	if (m_propertiesView->handleCommand(command))
		return true;

	const int32_t count = m_asset->getTileCount();

	// Only what selected layer store can be modified.
	const bool modifyMask =
		command == L"HeightfieldAssetEditor.ImportRaw" ||
		command == L"HeightfieldAssetEditor.ImportRawTile" ||
		command == L"HeightfieldAssetEditor.Clear" ||
		command == L"HeightfieldAssetEditor.ClearTile";
	const bool modify = modifyMask || command == L"HeightfieldAssetEditor.RemapHeights";
	const HeightfieldAssetLayer* selectedLayer = (m_layer >= 0) ? m_asset->getLayers()[m_layer].c_ptr() : nullptr;
	if (modify && !(selectedLayer && (selectedLayer->haveData() || (modifyMask && selectedLayer->haveMask() && getChannel() == ChMask))))
	{
		log::error << L"Unable to modify heightfield; select a layer with data, or mask of a layer with mask." << Endl;
		return true;
	}

	if (command == L"HeightfieldAssetEditor.AddLayer")
	{
		const TypeInfo* layerType = m_editor->browseType(makeTypeInfoSet< HeightfieldAssetLayer >(), false, true);
		Ref< HeightfieldAssetLayer > layer = layerType ? dynamic_type_cast< HeightfieldAssetLayer* >(layerType->createInstance()) : nullptr;
		if (!layer)
			return true;

		layer->setName(std::wstring(i18n::Text(L"HEIGHTFIELD_ASSET_NEW_LAYER")) + L" " + toString((int32_t)m_asset->getLayers().size()));
		m_asset->addLayer(layer);
		m_document->setModified();
		selectLayer((int32_t)m_asset->getLayers().size() - 1);
		updateFields();
	}
	else if (command == L"HeightfieldAssetEditor.RemoveLayer")
	{
		// Data of removed layer is left in instance; layer identifiers are never reused.
		if (m_layer <= 0)
		{
			log::error << L"Unable to remove layer; " << ((m_layer < 0) ? L"no layer selected." : L"base layer can't be removed.") << Endl;
			return true;
		}
		m_asset->getLayers().erase(m_asset->getLayers().begin() + m_layer);
		m_document->setModified();
		selectLayer(-1);
		updateFields();
	}
	else if (command == L"HeightfieldAssetEditor.MoveLayerUp" || command == L"HeightfieldAssetEditor.MoveLayerDown")
	{
		// Base layer stays at bottom.
		RefArray< HeightfieldAssetLayer >& layers = m_asset->getLayers();
		const int32_t to = m_layer + ((command == L"HeightfieldAssetEditor.MoveLayerUp") ? 1 : -1);
		if (m_layer <= 0 || to <= 0 || to >= (int32_t)layers.size())
			return true;

		Ref< HeightfieldAssetLayer > layer = layers[m_layer];
		layers.erase(layers.begin() + m_layer);
		layers.insert(layers.begin() + to, layer);
		m_document->setModified();
		selectLayer(to);
		updateFields();
	}
	else if (command == L"HeightfieldAssetEditor.Channel")
	{
		// Selected number is kept, within range, when changing between material and attribute.
		const int32_t channel = getChannel();
		const int32_t numbers = (channel >= ChMaterials && channel < ChAttributes) ? (int32_t)Heightfield::MaxMaterials : ((channel >= ChAttributes && channel < ChColors) ? (int32_t)Heightfield::MaxAttributes : 0);
		const int32_t number = channel - ((channel < ChAttributes) ? ChMaterials : ChAttributes);
		m_toolNumber->removeAll();
		for (int32_t i = 0; i < numbers; ++i)
			m_toolNumber->add(toString(i));
		m_toolNumber->select((numbers > 0) ? number : -1);
		m_toolNumber->setEnable(numbers > 0);
		m_toolBar->update();
		updatePreviewImage();
	}
	else if (command == L"HeightfieldAssetEditor.Number")
		updatePreviewImage();
	else if (command == L"HeightfieldAssetEditor.ImportRaw")
		importRaw(0, 0, count - 1, count - 1);
	else if (command == L"HeightfieldAssetEditor.ImportRawTile")
		importRaw(m_selectedTileX, m_selectedTileZ, m_selectedTileX, m_selectedTileZ);
	else if (command == L"HeightfieldAssetEditor.Clear")
		clear(0, 0, count - 1, count - 1);
	else if (command == L"HeightfieldAssetEditor.ClearTile")
		clear(m_selectedTileX, m_selectedTileZ, m_selectedTileX, m_selectedTileZ);
	else if (command == L"HeightfieldAssetEditor.RemapHeights")
		remapHeights();
	else if (command == L"HeightfieldAssetEditor.Tiles")
	{
		const AlignedVector< int32_t > tileCounts = validTileCounts(m_tileSize * count);
		const int32_t tileCount = tileCounts[clamp(m_toolTiles->getSelected(), 0, (int32_t)tileCounts.size() - 1)];
		if (tileCount != m_asset->getTileCount() && !redistributeTiles(tileCount))
			log::error << L"Unable to change number of heightfield tiles." << Endl;
		updateFields();
	}
	else if (command == L"HeightfieldAssetEditor.ChangeResolution")
	{
		changeResolution();
		updateFields();
	}
	else
		return false;

	return true;
}

int32_t HeightfieldAssetEditor::getChannel() const
{
	// Entries of channel drop down, in order.
	const int32_t number = std::max(m_toolNumber->getSelected(), 0);
	switch (m_toolChannel->getSelected())
	{
	case 1:
		return ChCuts;
	case 2:
		return ChMaterials + std::min(number, (int32_t)Heightfield::MaxMaterials - 1);
	case 3:
		return ChAttributes + std::min(number, (int32_t)Heightfield::MaxAttributes - 1);
	case 4:
		return ChColors;
	case 5:
		return ChMask;
	default:
		return ChHeights;
	}
}

bool HeightfieldAssetEditor::modifyTiles(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1, const std::function< bool(Heightfield* tile, uint16_t* mask, int32_t tileX, int32_t tileZ) >& modify)
{
	const TileStorage storage(m_instance, m_asset);
	const Vector4 worldExtent = m_asset->getWorldExtent();

	bool result = true;
	for (int32_t tz = tileZ0; tz <= tileZ1 && result; ++tz)
	{
		// Tiles of a row are modified in parallel.
		RefArray< const Heightfield > tiles(tileX1 - tileX0 + 1);
		AlignedVector< AlignedVector< uint16_t > > masks(tileX1 - tileX0 + 1);
		AlignedVector< Job::task_t > tasks;
		for (int32_t tx = tileX0; tx <= tileX1; ++tx)
			tasks.push_back([&, tx]() {
				AlignedVector< uint16_t >& mask = masks[tx - tileX0];
				Ref< Heightfield > tile = storage.readLayerTile(m_layer, worldExtent, tx, tz, &mask);
				if (!tile || !modify(tile, mask.ptr(), tx, tz))
					return;
				tiles[tx - tileX0] = tile;
			});
		JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

		for (const Heightfield* tile : tiles)
			result &= (tile != nullptr);

		result = result && storage.writeLayerTiles(m_layer, tileX0, tz, tileX1, tz, tiles, &masks);
	}

	m_document->setModified();
	readPreview();
	readTilePreview();
	updatePreviewImage();
	return result;
}

bool HeightfieldAssetEditor::importRaw(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1)
{
	ui::FileDialog fileDialog;
	if (!fileDialog.create(m_container, type_name(this), i18n::Text(L"IMPORT_HEIGHTFIELD_WIZARDTOOL_FILE_TITLE"), L"All files;*.*", L""))
		return false;

	Path fileName;
	if (fileDialog.showModal(fileName) != ui::DialogResult::Ok)
	{
		fileDialog.destroy();
		return false;
	}
	fileDialog.destroy();

	Ref< IStream > file = FileSystem::getInstance().open(fileName, File::FmRead);
	if (!file)
	{
		log::error << L"Unable to import raw; failed to open \"" << fileName.getPathName() << L"\"." << Endl;
		return false;
	}
	const int64_t fileSize = file->available();
	file->close();

	const int32_t channel = getChannel();
	const float worldHeight = m_asset->getWorldExtent().y();
	if (channel == ChMask && m_layer == 0)
	{
		log::error << L"Unable to import raw; base layer has no mask." << Endl;
		return false;
	}

	ui::InputDialog::Field fields[] =
	{
		ui::InputDialog::Field(L"Component", L"", nullptr, new ui::InputDialog::KeyValueArrayEnumerator(channel == ChHeights ? c_rawBitsHeights : c_rawBits)),
		ui::InputDialog::Field(L"Byte order", L"", nullptr, new ui::InputDialog::StringArrayEnumerator(c_rawByteOrders)),
		ui::InputDialog::Field(L"Sign", L"", nullptr, new ui::InputDialog::StringArrayEnumerator(c_rawSigns)),
		ui::InputDialog::Field(L"Horizontal alignment", L"", nullptr, new ui::InputDialog::StringArrayEnumerator(c_rawHorizontalAlignments)),
		ui::InputDialog::Field(L"Vertical alignment", L"", nullptr, new ui::InputDialog::StringArrayEnumerator(c_rawVerticalAlignments)),
		ui::InputDialog::Field(L"Size", L"", nullptr, new ui::InputDialog::StringArrayEnumerator(c_rawSizes)),
		ui::InputDialog::Field(L"Minimum height (m)", toString(-worldHeight * 0.5f), new ui::NumericEditValidator(true)),
		ui::InputDialog::Field(L"Maximum height (m)", toString(worldHeight * 0.5f), new ui::NumericEditValidator(true)),
		ui::InputDialog::Field(L"Ocean elevation (m)", L"0", new ui::NumericEditValidator(true))
	};

	// Height mapping only applies to heights, thus last three fields are only shown for heights.
	ui::InputDialog inputDialog;
	inputDialog.create(
		m_container,
		i18n::Text(L"HEIGHTFIELD_ASSET_IMPORT_RAW_TITLE"),
		i18n::Text(channel == ChHeights ? L"HEIGHTFIELD_ASSET_IMPORT_RAW_HEIGHTS_MESSAGE" : L"HEIGHTFIELD_ASSET_IMPORT_RAW_MESSAGE"),
		fields,
		sizeof_array(fields) - ((channel == ChHeights) ? 0 : 3)
	);

	if (inputDialog.showModal() == ui::DialogResult::Cancel)
	{
		inputDialog.destroy();
		return false;
	}

	inputDialog.destroy();

	const RawFormat format = { parseString< int32_t >(fields[0].value) / 8, fields[1].selectedIndex == 1, fields[2].selectedIndex == 1 };
	const bool alignRight = (fields[3].selectedIndex == 1);
	const bool alignBottom = (fields[4].selectedIndex == 1);
	const bool resize = (fields[5].selectedIndex == 1);

	const int32_t components = (channel == ChColors) ? 4 : 1;
	const int32_t sampleBytes = components * format.bytes;
	const int32_t size = (tileX1 - tileX0 + 1) * m_tileSize;
	const int32_t rawSize = (int32_t)std::sqrt((double)(fileSize / sampleBytes));
	if (rawSize <= 0 || (int64_t)rawSize * rawSize * sampleBytes != fileSize)
	{
		log::error << L"Unable to import raw; file isn't a square of " << sampleBytes << L" byte samples." << Endl;
		return false;
	}

	// Only tiles overlapped by raw are modified.
	int32_t range[] = { tileX0, tileZ0, tileX1, tileZ1 };
	if (!resize)
	{
		const int32_t ox = alignRight ? size - rawSize : 0;
		const int32_t oz = alignBottom ? size - rawSize : 0;
		range[0] = tileX0 + std::max(ox, 0) / m_tileSize;
		range[1] = tileZ0 + std::max(oz, 0) / m_tileSize;
		range[2] = tileX0 + (std::min(ox + rawSize, size) - 1) / m_tileSize;
		range[3] = tileZ0 + (std::min(oz + rawSize, size) - 1) / m_tileSize;
	}

	// Signed zero isn't zero when normalized.
	const uint8_t zeroBytes[] = { 0, 0, 0, 0 };
	const float zero = decodeComponent(zeroBytes, format);

	// Lowest and highest raw values are minimum and maximum height; ocean elevation, in same heights, is moved to world zero.
	const float minHeight = parseString< float >(fields[6].value, -worldHeight * 0.5f);
	const float maxHeight = parseString< float >(fields[7].value, worldHeight * 0.5f);
	const float oceanElevation = parseString< float >(fields[8].value, 0.0f);
	const float heightScale = (maxHeight - minHeight) / worldHeight;
	const float heightOffset = (minHeight - oceanElevation) / worldHeight + 0.5f;
	if (channel == ChHeights && (minHeight - oceanElevation < -worldHeight * 0.5f - c_extentEpsilon || maxHeight - oceanElevation > worldHeight * 0.5f + c_extentEpsilon))
		log::warning << L"Imported heights, " << minHeight - oceanElevation << L" to " << maxHeight - oceanElevation << L" m, exceed world size Y of " << worldHeight << L" m (+/- " << worldHeight * 0.5f << L" m); heights outside are clamped." << Endl;

	return modifyTiles(range[0], range[1], range[2], range[3], [&](Heightfield* tile, uint16_t* mask, int32_t tileX, int32_t tileZ) {
		Ref< IStream > stream = FileSystem::getInstance().open(fileName, File::FmRead);
		if (!stream)
			return false;

		const int32_t x0 = (tileX - tileX0) * m_tileSize;
		const int32_t z0 = (tileZ - tileZ0) * m_tileSize;

		// Span of raw columns sampled by tile.
		float u0, u1;
		rawCoordinate(x0, size, rawSize, resize, alignRight, u0);
		rawCoordinate(x0 + m_tileSize - 1, size, rawSize, resize, alignRight, u1);
		const int32_t c0 = clamp((int32_t)std::floor(u0), 0, rawSize - 1);
		const int32_t c1 = clamp((int32_t)std::floor(u1) + 1, 0, rawSize - 1);

		// Rows are kept in slots by parity since bilinear sampling reads two adjacent rows.
		AlignedVector< uint8_t > bytes;
		AlignedVector< float > rows[2];
		int32_t rowIndices[] = { -1, -1 };

		for (int32_t z = 0; z < m_tileSize; ++z)
		{
			float v;
			if (!rawCoordinate(z0 + z, size, rawSize, resize, alignBottom, v))
				continue;

			const int32_t r0 = (int32_t)v;
			const float fv = v - r0;
			const int32_t r1 = (fv > 0.0f) ? r0 + 1 : r0;
			for (const int32_t r : { r0, r1 })
			{
				if (rowIndices[r & 1] == r)
					continue;

				if (!readRawRow(stream, format, rawSize, components, r, c0, c1 - c0 + 1, bytes, rows[r & 1]))
				{
					log::error << L"Unable to import raw; failed to read \"" << fileName.getPathName() << L"\"." << Endl;
					stream->close();
					return false;
				}
				rowIndices[r & 1] = r;
			}

			const float* row0 = rows[r0 & 1].c_ptr();
			const float* row1 = rows[r1 & 1].c_ptr();

			for (int32_t x = 0; x < m_tileSize; ++x)
			{
				float u;
				if (!rawCoordinate(x0 + x, size, rawSize, resize, alignRight, u))
					continue;

				const float fu = u - (int32_t)u;
				const int32_t k0 = ((int32_t)u - c0) * components;
				const int32_t k1 = (fu > 0.0f) ? k0 + components : k0;

				// Cuts are sampled nearest, everything else bilinear.
				if (channel == ChCuts)
				{
					const float* row = (fv < 0.5f) ? row0 : row1;
					tile->setGridCut(x, z, row[(fu < 0.5f) ? k0 : k1] != zero);
					continue;
				}

				float values[4];
				for (int32_t c = 0; c < components; ++c)
					values[c] = lerp(lerp(row0[k0 + c], row0[k1 + c], fu), lerp(row1[k0 + c], row1[k1 + c], fu), fv);

				if (channel == ChHeights)
					tile->setGridHeight(x, z, values[0] * heightScale + heightOffset);
				else if (channel >= ChMaterials && channel < ChAttributes)
				{
					float weights[Heightfield::MaxMaterials];
					tile->getGridMaterials(x, z, weights);
					weights[channel - ChMaterials] = values[0];
					tile->setGridMaterials(x, z, weights);
				}
				else if (channel >= ChAttributes && channel < ChColors)
					tile->setGridAttribute(x, z, (uint8_t)(channel - ChAttributes), (uint8_t)(clamp(values[0], 0.0f, 1.0f) * 255.0f + 0.5f));
				else if (channel == ChColors)
					tile->setGridColor(x, z, Color4f(values[0], values[1], values[2], values[3]));
				else
					mask[x + z * m_tileSize] = (uint16_t)(clamp(values[0], 0.0f, 1.0f) * 65535.0f + 0.5f);
			}
		}

		stream->close();
		return true;
	});
}

bool HeightfieldAssetEditor::clear(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1)
{
	const int32_t channel = getChannel();
	if (channel == ChMask && m_layer == 0)
	{
		log::error << L"Unable to clear; base layer has no mask." << Endl;
		return false;
	}

	return modifyTiles(tileX0, tileZ0, tileX1, tileZ1, [&](Heightfield* tile, uint16_t* mask, int32_t tileX, int32_t tileZ) {
		const bool haveChannel =
			(channel == ChHeights || channel == ChCuts || channel == ChMask) ||
			(channel >= ChMaterials && channel < ChAttributes && tile->getSplats() != nullptr) ||
			(channel >= ChAttributes && channel < ChColors && tile->getAttributes((uint8_t)(channel - ChAttributes)) != nullptr) ||
			(channel == ChColors && tile->getColors() != nullptr);
		if (!haveChannel)
			return true;

		// Cleared mask is reset to default.
		if (channel == ChMask)
		{
			std::fill_n(mask, (size_t)m_tileSize * m_tileSize, getDefaultMask());
			return true;
		}

		for (int32_t z = 0; z < m_tileSize; ++z)
		{
			for (int32_t x = 0; x < m_tileSize; ++x)
				if (channel == ChHeights)
					tile->setGridHeight(x, z, 0.5f);
				else if (channel == ChCuts)
					tile->setGridCut(x, z, true);
				else if (channel >= ChMaterials && channel < ChAttributes)
				{
					float weights[Heightfield::MaxMaterials];
					tile->getGridMaterials(x, z, weights);
					weights[channel - ChMaterials] = 0.0f;
					tile->setGridMaterials(x, z, weights);
				}
				else if (channel >= ChAttributes && channel < ChColors)
					tile->setGridAttribute(x, z, (uint8_t)(channel - ChAttributes), 0);
				else if (channel == ChColors)
					tile->setGridColor(x, z, c_clearColor);
		}
		return true;
	});
}

bool HeightfieldAssetEditor::remapHeights()
{
	const float height = m_asset->getWorldExtent().y();

	ui::InputDialog::Field fields[] =
	{
		ui::InputDialog::Field(L"From minimum", toString(-height * 0.5f), new ui::NumericEditValidator(true)),
		ui::InputDialog::Field(L"From maximum", toString(height * 0.5f), new ui::NumericEditValidator(true)),
		ui::InputDialog::Field(L"To minimum", toString(-height * 0.5f), new ui::NumericEditValidator(true)),
		ui::InputDialog::Field(L"To maximum", toString(height * 0.5f), new ui::NumericEditValidator(true))
	};

	ui::InputDialog inputDialog;
	inputDialog.create(
		m_container,
		i18n::Text(L"HEIGHTFIELD_ASSET_REMAP_HEIGHTS_TITLE"),
		i18n::Text(L"HEIGHTFIELD_ASSET_REMAP_HEIGHTS_MESSAGE"),
		fields,
		sizeof_array(fields)
	);

	if (inputDialog.showModal() == ui::DialogResult::Cancel)
	{
		inputDialog.destroy();
		return false;
	}

	inputDialog.destroy();

	const float fromMin = parseString< float >(fields[0].value);
	const float fromMax = parseString< float >(fields[1].value);
	const float toMin = parseString< float >(fields[2].value);
	const float toMax = parseString< float >(fields[3].value);
	if (fromMax <= fromMin)
	{
		log::error << L"Unable to remap heights; source range is empty." << Endl;
		return false;
	}

	// World heights are mapped linearly, expressed as a transform of unit heights.
	const float scale = (toMax - toMin) / (fromMax - fromMin);
	return scaleHeights(scale, (toMin - fromMin * scale) / height + 0.5f - 0.5f * scale);
}

bool HeightfieldAssetEditor::scaleHeights(float scale, float offset)
{
	const int32_t count = m_asset->getTileCount();
	return modifyTiles(0, 0, count - 1, count - 1, [&](Heightfield* tile, uint16_t* mask, int32_t tileX, int32_t tileZ) {
		for (int32_t z = 0; z < m_tileSize; ++z)
			for (int32_t x = 0; x < m_tileSize; ++x)
				tile->setGridHeight(x, z, tile->getGridHeightNearestUnsafe(x, z) * scale + offset);
		return true;
	});
}

bool HeightfieldAssetEditor::changeResolution()
{
	const int32_t count = m_asset->getTileCount();
	const float worldWidth = m_asset->getWorldExtent().x();

	ui::InputDialog::Field fields[] =
	{
		ui::InputDialog::Field(L"Heights per metre", toString(m_tileSize * count / worldWidth), new ui::NumericEditValidator(true, 0.0f))
	};

	ui::InputDialog inputDialog;
	inputDialog.create(
		m_container,
		i18n::Text(L"HEIGHTFIELD_ASSET_RESOLUTION_TITLE"),
		i18n::Text(L"HEIGHTFIELD_ASSET_RESOLUTION_MESSAGE"),
		fields,
		sizeof_array(fields)
	);

	if (inputDialog.showModal() == ui::DialogResult::Cancel)
	{
		inputDialog.destroy();
		return false;
	}

	inputDialog.destroy();

	// Resolution is along world size X; world size is kept.
	const float resolution = parseString< float >(fields[0].value, 0.0f);
	const int32_t tileSize = std::max((int32_t)std::round(worldWidth * resolution / count), 1);
	if (resolution <= 0.0f || tileSize == m_tileSize)
		return true;

	if (tileSize > c_maxTileSize)
	{
		log::error << L"Unable to change heightfield resolution; tile would have " << tileSize << L" heights, more than " << c_maxTileSize << L", use more tiles." << Endl;
		return false;
	}

	if (!resampleTiles(tileSize))
	{
		log::error << L"Unable to change heightfield resolution." << Endl;
		return false;
	}

	return true;
}

bool HeightfieldAssetEditor::redistributeTiles(int32_t tileCount)
{
	const int32_t oldCount = m_asset->getTileCount();
	const int32_t size = m_tileSize * oldCount;
	if ((size % tileCount) != 0)
	{
		log::error << L"Unable to change number of heightfield tiles; size " << size << L" isn't divisible into " << tileCount << L" tiles." << Endl;
		return false;
	}

	const int32_t tileSize = size / tileCount;
	const Vector4 worldExtent = m_asset->getWorldExtent();
	const TileStorage source(m_instance, m_asset, oldCount);
	const TileStorage target(m_instance, m_asset, tileCount);

	// Every channel is rewritten since tiles are named by their coordinates.
	if (!m_instance->removeAllData())
		return false;

	m_document->setModified();

	// New row tz overwrites old row tz; when tiles shrink rows are written bottom up so old rows are read first.
	const bool bottomUp = (tileSize < m_tileSize);

	// Layers without stored data are skipped.
	for (int32_t layer = (int32_t)m_asset->getLayers().size() - 1; layer >= 0; --layer)
	{
		if (!m_asset->getLayers()[layer]->haveData() && !m_asset->getLayers()[layer]->haveMask())
			continue;

		// Old tiles are read when first overlapped by a new row and released once passed.
		RefArray< const Heightfield > oldTiles(oldCount * oldCount);
		AlignedVector< AlignedVector< uint16_t > > oldMasks(oldCount * oldCount);
		for (int32_t i = 0; i < tileCount; ++i)
		{
			const int32_t tz = bottomUp ? tileCount - 1 - i : i;
			const int32_t z0 = tz * tileSize;
			const int32_t oz0 = z0 / m_tileSize;
			const int32_t oz1 = (z0 + tileSize - 1) / m_tileSize;

			for (int32_t j = 0; j < oldCount * oldCount; ++j)
			{
				if (j / oldCount < oz0 || j / oldCount > oz1)
				{
					oldTiles[j] = nullptr;
					oldMasks[j].clear();
				}
			}

			for (int32_t oz = oz0; oz <= oz1; ++oz)
			{
				if (oldTiles[oz * oldCount] != nullptr)
					continue;

				AlignedVector< Job::task_t > tasks;
				for (int32_t ox = 0; ox < oldCount; ++ox)
					tasks.push_back([&, ox, oz]() {
						oldTiles[ox + oz * oldCount] = source.readLayerTile(layer, worldExtent, ox, oz, &oldMasks[ox + oz * oldCount]);
					});
				JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

				for (int32_t ox = 0; ox < oldCount; ++ox)
					if (oldTiles[ox + oz * oldCount] == nullptr)
						return false;
			}

			// New tiles of a row are composed from overlapping old tiles in parallel.
			RefArray< const Heightfield > tiles(tileCount);
			AlignedVector< AlignedVector< uint16_t > > masks(tileCount);
			AlignedVector< Job::task_t > tasks;
			for (int32_t tx = 0; tx < tileCount; ++tx)
				tasks.push_back([&, tx]() {
					Ref< Heightfield > tile = new Heightfield(tileSize, worldExtent, Vector4::zero());
					masks[tx].resize((size_t)tileSize * tileSize);
					const int32_t x0 = tx * tileSize;
					for (int32_t oz = oz0; oz <= oz1; ++oz)
					{
						for (int32_t ox = x0 / m_tileSize; ox <= (x0 + tileSize - 1) / m_tileSize; ++ox)
						{
							const int32_t ix0 = std::max(x0, ox * m_tileSize);
							const int32_t ix1 = std::min(x0 + tileSize, (ox + 1) * m_tileSize);
							const int32_t iz0 = std::max(z0, oz * m_tileSize);
							const int32_t iz1 = std::min(z0 + tileSize, (oz + 1) * m_tileSize);
							copyRegion(oldTiles[ox + oz * oldCount], oldMasks[ox + oz * oldCount], ix0 - ox * m_tileSize, iz0 - oz * m_tileSize, tile, masks[tx], ix0 - x0, iz0 - z0, ix1 - ix0, iz1 - iz0);
						}
					}
					tiles[tx] = tile;
				});
			JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

			if (!target.writeLayerTiles(layer, 0, tz, tileCount - 1, tz, tiles, &masks))
				return false;
		}
	}

	m_tileSize = tileSize;
	m_asset->setTileCount(tileCount);

	m_selectedTileX = std::min(m_selectedTileX, tileCount - 1);
	m_selectedTileZ = std::min(m_selectedTileZ, tileCount - 1);

	if (!readPreview() || !readTilePreview())
		return false;

	updatePreviewImage();
	return true;
}

bool HeightfieldAssetEditor::resampleTiles(int32_t tileSize)
{
	const int32_t count = m_asset->getTileCount();
	const int32_t oldSize = m_tileSize * count;
	const int32_t size = tileSize * count;
	const Vector4 worldExtent = m_asset->getWorldExtent();
	const TileStorage storage(m_instance, m_asset);

	m_document->setModified();

	// Layers without stored data are skipped.
	for (int32_t layer = (int32_t)m_asset->getLayers().size() - 1; layer >= 0; --layer)
	{
		if (!m_asset->getLayers()[layer]->haveData() && !m_asset->getLayers()[layer]->haveMask())
			continue;

		// New row tz overwrites old row tz; old rows are kept until no following row reference them.
		RefArray< const Heightfield > oldTiles(count * count);
		AlignedVector< AlignedVector< uint16_t > > oldMasks(count * count);
		AlignedVector< ResampleAxis > rows;
		for (int32_t tz = 0; tz < count; ++tz)
		{
			calculateResampleAxis(tz * tileSize, tileSize, size, m_tileSize, oldSize, rows);
			const int32_t oz0 = rows.front().tile[0];
			const int32_t oz1 = rows.back().tile[1];

			for (int32_t j = 0; j < oz0 * count; ++j)
			{
				oldTiles[j] = nullptr;
				oldMasks[j].clear();
			}

			for (int32_t oz = oz0; oz <= oz1; ++oz)
			{
				if (oldTiles[oz * count] != nullptr)
					continue;

				AlignedVector< Job::task_t > tasks;
				for (int32_t ox = 0; ox < count; ++ox)
					tasks.push_back([&, ox, oz]() {
						oldTiles[ox + oz * count] = storage.readLayerTile(layer, worldExtent, ox, oz, &oldMasks[ox + oz * count]);
					});
				JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

				for (int32_t ox = 0; ox < count; ++ox)
					if (oldTiles[ox + oz * count] == nullptr)
						return false;
			}

			// New tiles of a row are resampled in parallel.
			RefArray< const Heightfield > tiles(count);
			AlignedVector< AlignedVector< uint16_t > > masks(count);
			AlignedVector< Job::task_t > tasks;
			for (int32_t tx = 0; tx < count; ++tx)
				tasks.push_back([&, tx]() {
					AlignedVector< ResampleAxis > columns;
					calculateResampleAxis(tx * tileSize, tileSize, size, m_tileSize, oldSize, columns);
					tiles[tx] = resampleTile(oldTiles, oldMasks, count, columns, rows, worldExtent, masks[tx]);
				});
			JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());

			if (!storage.writeLayerTiles(layer, 0, tz, count - 1, tz, tiles, &masks))
				return false;
		}
	}

	m_tileSize = tileSize;

	if (!readPreview() || !readTilePreview())
		return false;

	updatePreviewImage();
	return true;
}

void HeightfieldAssetEditor::importModifiedShapes()
{
	const std::wstring assetPath = m_editor->getSettings()->getProperty< std::wstring >(L"Pipeline.AssetPath", L"");
	DateTime saved;
	const uint64_t savedTime = m_instance->getLastModifyDate(saved) ? saved.getSecondsSinceEpoch() : 0;
	bool modified = false;

	for (auto layer : m_asset->getLayers())
	{
		ShapeLayer* shapeLayer = dynamic_type_cast< ShapeLayer* >(layer);
		MountainLayer* mountainLayer = dynamic_type_cast< MountainLayer* >(layer);
		AttributeLayer* attributeLayer = dynamic_type_cast< AttributeLayer* >(layer);
		SplatLayer* splatLayer = dynamic_type_cast< SplatLayer* >(layer);

		Path fileName;
		if (shapeLayer)
			fileName = shapeLayer->getFileName();
		else if (mountainLayer)
			fileName = mountainLayer->getFootprint();
		else if (attributeLayer)
			fileName = attributeLayer->getFileName();
		else if (splatLayer)
			fileName = splatLayer->getFileName();
		else
			continue;

		ShapeFile file;
		if (!fileName.empty())
		{
			file.path = FileSystem::getInstance().getAbsolutePath(Path(assetPath) + fileName).getPathName();
			if (Ref< File > info = FileSystem::getInstance().get(file.path))
			{
				file.lastWriteTime = info->getLastWriteTime();
				file.size = info->getSize();
			}
		}

		// Shapes saved with asset are current, unless file was written after asset was saved.
		const auto it = m_shapeFiles.find(layer->getId());
		const bool current = (it != m_shapeFiles.end()) ? (it->second.path == file.path && it->second.lastWriteTime == file.lastWriteTime && it->second.size == file.size) : (file.lastWriteTime <= savedTime);
		m_shapeFiles[layer->getId()] = file;
		if (current)
			continue;

		// Document is only modified if imported shapes differ from shapes of layer.
		const uint32_t hash = DeepHash(layer).get();
		if (shapeLayer)
			shapeLayer->importShapes(assetPath);
		else if (mountainLayer)
			mountainLayer->importFootprint(assetPath);
		else if (attributeLayer)
			attributeLayer->importShapes(assetPath);
		else
			splatLayer->importShapes(assetPath);
		modified |= (DeepHash(layer).get() != hash);
	}

	// Layer is selected again so properties show imported shapes, as properties are applied back onto layers.
	if (modified)
	{
		m_document->setModified();
		selectLayer(m_layer);
	}
}

void HeightfieldAssetEditor::selectLayer(int32_t layer)
{
	m_layer = (layer >= 0 && layer < (int32_t)m_asset->getLayers().size()) ? layer : -1;
	const EditLayer* editLayer = (m_layer >= 0) ? dynamic_type_cast< const EditLayer* >(m_asset->getLayers()[m_layer]) : nullptr;
	m_layerDelta = editLayer && editLayer->isDelta();
	m_propertiesView->setPropertyObject((m_layer >= 0) ? (ISerializable*)m_asset->getLayers()[m_layer] : m_asset);
	readPreview();
	readTilePreview();
	updatePreviewImage();
}

void HeightfieldAssetEditor::updateFields()
{
	const int32_t tileCount = m_asset->getTileCount();
	const int32_t size = m_tileSize * tileCount;
	const float worldWidth = m_asset->getWorldExtent().x();

	m_gridLayers->removeAllRows();
	const auto& layers = m_asset->getLayers();
	for (int32_t i = (int32_t)layers.size() - 1; i >= 0; --i)
	{
		const std::wstring typeName = type_name(layers[i]);
		ui::GridRow* row = m_gridLayers->addRow({ layers[i]->getName(), typeName.substr(typeName.rfind(L'.') + 1) });
		if (i == m_layer)
			row->setState(row->getState() | ui::GridRow::Selected);
	}

	m_toolTiles->removeAll();
	for (const int32_t count : validTileCounts(size))
	{
		m_toolTiles->add(i18n::Format(L"HEIGHTFIELD_ASSET_TILE_COUNT", count));
		if (count == tileCount)
			m_toolTiles->select(m_toolTiles->count() - 1);
	}

	m_toolBar->update();

	m_statusBar->setText(0, i18n::Format(L"HEIGHTFIELD_ASSET_STATUS", size, m_tileSize, TileStorage::calculateOverviewSize(size, worldWidth), size / worldWidth));
	m_statusBar->update();
}

uint16_t HeightfieldAssetEditor::getDefaultMask() const
{
	// Base layer and layers without data cover everything, edit layers nothing.
	return (m_layer <= 0 || !m_asset->getLayers()[m_layer]->haveData()) ? 65535 : 0;
}

void HeightfieldAssetEditor::readMask(const TileStorage& storage, int32_t tileX, int32_t tileZ, AlignedVector< uint16_t >& outMask) const
{
	if (m_layer > 0 && storage.readStoredMask(m_layer, tileX, tileZ, m_tileSize, outMask))
		return;

	outMask.resize(0);
	outMask.resize((size_t)m_tileSize * m_tileSize, getDefaultMask());
}

bool HeightfieldAssetEditor::readPreview()
{
	const TileStorage storage(m_instance, m_asset, m_editor->getPersistentCache());
	const Vector4 worldExtent = m_asset->getWorldExtent();
	const int32_t count = m_asset->getTileCount();
	const int32_t layer = (m_layer >= 0) ? m_layer : (int32_t)m_asset->getLayers().size() - 1;

	m_previewStep = calculatePreviewStep(m_tileSize, count);
	const int32_t previewTileSize = m_tileSize / m_previewStep;

	Preview& preview = m_previews[(m_layer >= 0) ? m_asset->getLayers()[m_layer]->getId() : -1];
	if (preview.stamps.size() != (size_t)count * count || preview.images[0]->getWidth() != previewTileSize * count)
	{
		// Weight of each material, and density of each attribute, is a single channel.
		for (int32_t i = 0; i < ChCount; ++i)
			preview.images[i] = new drawing::Image((i >= ChMaterials && i < ChColors) ? drawing::PixelFormat::getR8() : drawing::PixelFormat::getR8G8B8(), previewTileSize * count, previewTileSize * count);
		preview.heights.resize(0);
		preview.heights.resize((size_t)previewTileSize * count * previewTileSize * count, 0.0f);
		preview.stamps.resize(0);
		preview.stamps.resize((size_t)count * count, 0);
	}

	// Only tiles which output has changed since preview was read are read again.
	AlignedVector< int32_t > stale;
	for (int32_t i = 0; i < count * count; ++i)
		if (preview.stamps[i] != storage.getStamp(layer, i % count, i / count))
			stale.push_back(i);

	std::atomic< bool > result = true;
	for (size_t first = 0; first < stale.size(); first += c_tilesPerBatch)
	{
		AlignedVector< Job::task_t > tasks;
		for (size_t i = first; i < std::min(first + c_tilesPerBatch, stale.size()); ++i)
			tasks.push_back([&, i]() {
				const int32_t tx = stale[i] % count;
				const int32_t tz = stale[i] / count;
				AlignedVector< uint16_t > mask;
				readMask(storage, tx, tz, mask);
				Ref< const Heightfield > tile = storage.readMergedTile(worldExtent, tx, tz, layer + 1);
				if (tile)
				{
					updatePreview(tile, mask.c_ptr(), m_previewStep, tx * previewTileSize, tz * previewTileSize, preview.images, preview.heights);
					preview.stamps[stale[i]] = storage.getStamp(layer, tx, tz);
				}
				else
					result = false;
			});
		JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());
	}

	updateHeightImage(preview.heights, preview.images[ChHeights]);
	for (int32_t i = 0; i < sizeof_array(m_previewImages); ++i)
		m_previewImages[i] = preview.images[i];

	return result;
}

bool HeightfieldAssetEditor::readTilePreview()
{
	const TileStorage storage(m_instance, m_asset, m_editor->getPersistentCache());
	AlignedVector< uint16_t > mask;
	readMask(storage, m_selectedTileX, m_selectedTileZ, mask);
	Ref< const Heightfield > tile = storage.readMergedTile(m_asset->getWorldExtent(), m_selectedTileX, m_selectedTileZ, (m_layer >= 0) ? m_layer + 1 : -1);
	if (!tile)
		return false;

	m_tilePreviewStep = calculatePreviewStep(m_tileSize, 1);

	// Weight of each material, and density of each attribute, is a single channel.
	const int32_t size = m_tileSize / m_tilePreviewStep;
	for (int32_t i = 0; i < ChCount; ++i)
		m_tilePreviewImages[i] = new drawing::Image((i >= ChMaterials && i < ChColors) ? drawing::PixelFormat::getR8() : drawing::PixelFormat::getR8G8B8(), size, size);
	m_tilePreviewHeights.resize((size_t)size * size);

	updatePreview(tile, mask.c_ptr(), m_tilePreviewStep, 0, 0, m_tilePreviewImages, m_tilePreviewHeights);
	updateHeightImage(m_tilePreviewHeights, m_tilePreviewImages[ChHeights]);
	return true;
}

void HeightfieldAssetEditor::updatePreview(const Heightfield* heightfield, const uint16_t* mask, int32_t step, int32_t x0, int32_t z0, Ref< drawing::Image >* images, AlignedVector< float >& outHeights)
{
	const int32_t size = heightfield->getSize() / step;
	const int32_t n = step * step;
	const int32_t width = images[ChHeights]->getWidth();

	// Attribute layers never written have no density.
	const uint8_t* attributes[Heightfield::MaxAttributes];
	for (uint8_t a = 0; a < Heightfield::MaxAttributes; ++a)
		attributes[a] = heightfield->getAttributes(a);

	// Previews are seen from above, top row is +Z.
	for (int32_t z = 0; z < size; ++z)
	{
		const int32_t row = images[ChHeights]->getHeight() - 1 - (z0 + z);
		for (int32_t x = 0; x < size; ++x)
		{
			float height = 0.0f;
			int32_t cuts = 0;
			int64_t weights = 0;
			float materials[Heightfield::MaxMaterials] = { 0.0f };
			int32_t densities[Heightfield::MaxAttributes] = { 0 };
			Color4f color(0.0f, 0.0f, 0.0f, 0.0f);

			for (int32_t iz = z * step; iz < (z + 1) * step; ++iz)
			{
				for (int32_t ix = x * step; ix < (x + 1) * step; ++ix)
				{
					const int32_t sampleIndex = ix + iz * heightfield->getSize();
					height += heightfield->getGridHeightNearestUnsafe(ix, iz);
					cuts += heightfield->getGridCut(ix, iz) ? 1 : 0;
					weights += mask[sampleIndex];

					float sample[Heightfield::MaxMaterials];
					heightfield->getGridMaterials(ix, iz, sample);
					for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
						materials[i] += sample[i];

					for (int32_t a = 0; a < Heightfield::MaxAttributes; ++a)
						if (attributes[a])
							densities[a] += attributes[a][sampleIndex];

					color += heightfield->getGridColor(ix, iz);
				}
			}

			// Cut is majority of samples.
			const float solid = (cuts * 2 >= n) ? 1.0f : 0.0f;
			outHeights[(x0 + x) + (size_t)row * width] = height / n;
			images[ChCuts]->setPixel(x0 + x, row, Color4f(solid, solid, solid, 1.0f));
			for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
				images[ChMaterials + i]->setPixel(x0 + x, row, Color4f(materials[i] / n, 0.0f, 0.0f, 1.0f));
			for (int32_t a = 0; a < Heightfield::MaxAttributes; ++a)
				images[ChAttributes + a]->setPixel(x0 + x, row, Color4f(densities[a] / (255.0f * n), 0.0f, 0.0f, 1.0f));
			images[ChColors]->setPixel(x0 + x, row, (color / Scalar((float)n)).rgb1());

			const float weight = weights / (65535.0f * n);
			images[ChMask]->setPixel(x0 + x, row, Color4f(weight, weight, weight, 1.0f));
		}
	}
}

void HeightfieldAssetEditor::updateHeightImage(const AlignedVector< float >& heights, drawing::Image* image) const
{
	// Selected range of heights span entire ramp of colors; rows are colored in parallel.
	const Range< int32_t > range = m_rangeHeight ? m_rangeHeight->getRange() : Range< int32_t >(0, c_heightRangeSteps);
	const float low = std::min(range.min, range.max) / (float)c_heightRangeSteps;
	const float span = std::max(std::abs(range.max - range.min), 1) / (float)c_heightRangeSteps;
	const int32_t width = image->getWidth();
	const int32_t height = image->getHeight();

	AlignedVector< Job::task_t > tasks;
	for (int32_t z0 = 0; z0 < height; z0 += c_rowsPerTask)
		tasks.push_back([&, z0]() {
			for (int32_t z = z0; z < std::min(z0 + c_rowsPerTask, height); ++z)
				for (int32_t x = 0; x < width; ++x)
					image->setPixel(x, z, heightColor(clamp((heights[x + (size_t)z * width] - low) / span, 0.0f, 1.0f)));
		});
	JobManager::getInstance().fork(tasks.c_ptr(), tasks.size());
}

void HeightfieldAssetEditor::updatePreviewImage()
{
	const int32_t channel = getChannel();
	Ref< drawing::Image > images[] = { m_previewImages[channel], m_tilePreviewImages[channel] };

	// Weight of material, and density of attribute, is shown as grey.
	if (channel >= ChMaterials && channel < ChColors)
	{
		const drawing::SwizzleFilter grey(L"RRR1");
		for (auto& image : images)
		{
			image = image->clone();
			image->convert(drawing::PixelFormat::getR8G8B8());
			image->apply(&grey);
		}
	}

	m_previewBitmap = new ui::Bitmap(images[0]);
	m_tilePreviewBitmap = new ui::Bitmap(images[1]);
	m_previewControl->update();
	m_tilePreviewControl->update();
}

ui::Rect HeightfieldAssetEditor::getPreviewRect(const ui::Widget* control) const
{
	const ui::Rect rcInner = control->getInnerRect();
	const int32_t size = std::min(rcInner.getWidth(), rcInner.getHeight());
	return ui::Rect(
		ui::Point(rcInner.left + (rcInner.getWidth() - size) / 2, rcInner.top + (rcInner.getHeight() - size) / 2),
		ui::Size(size, size)
	);
}

void HeightfieldAssetEditor::paintPreview(ui::Canvas& canvas, ui::Widget* control, ui::Bitmap* bitmap) const
{
	const ui::StyleSheet* ss = control->getStyleSheet();

	canvas.setBackground(ss->getColor(control, L"background-color"));
	canvas.fillRect(control->getInnerRect());

	const ui::Rect rc = getPreviewRect(control);
	if (rc.getWidth() <= 0 || !bitmap)
		return;

	canvas.drawBitmap(
		rc.getTopLeft(),
		rc.getSize(),
		ui::Point(0, 0),
		bitmap->getSize(control),
		bitmap,
		ui::BlendMode::Opaque,
		ui::Filter::Linear
	);

	canvas.setForeground(ss->getColor(control, L"border-color"));
	canvas.drawRect(rc);
}

void HeightfieldAssetEditor::eventToolBar(ui::ToolBarButtonClickEvent* event)
{
	handleCommand(event->getCommand());
}

void HeightfieldAssetEditor::eventLayerSelect(ui::SelectionChangeEvent* event)
{
	const RefArray< ui::GridRow >& rows = m_gridLayers->getRows();
	const ui::GridRow* selectedRow = m_gridLayers->getSelectedRow();

	// Rows are listed top layer first.
	int32_t layer = -1;
	for (int32_t i = 0; i < (int32_t)rows.size(); ++i)
	{
		if (rows[i] == selectedRow)
			layer = (int32_t)rows.size() - 1 - i;
	}

	selectLayer(layer);
}

void HeightfieldAssetEditor::eventPropertiesChanged(ui::ContentChangeEvent* event)
{
	// Stored heights of edit layer are converted when delta option change, so output of layer is kept.
	const EditLayer* editLayer = (m_layer >= 0) ? dynamic_type_cast< const EditLayer* >(m_asset->getLayers()[m_layer]) : nullptr;
	if (editLayer && editLayer->isDelta() != m_layerDelta)
	{
		const TileStorage storage(m_instance, m_asset, m_editor->getPersistentCache());
		m_document->setModified();
		if (!editLayer->convertHeights(&storage, m_layer, m_asset->getWorldExtent(), editLayer->isDelta()))
			log::error << L"Unable to convert heights of edit layer; layer output changed." << Endl;
		m_layerDelta = editLayer->isDelta();
	}

	updateFields();
	readPreview();
	readTilePreview();
	updatePreviewImage();
}

void HeightfieldAssetEditor::eventRangeHeightChange(ui::ContentChangeEvent* event)
{
	// Only colors of heights change, previews keep their heights.
	auto it = m_previews.find((m_layer >= 0) ? m_asset->getLayers()[m_layer]->getId() : -1);
	if (it != m_previews.end())
		updateHeightImage(it->second.heights, it->second.images[ChHeights]);
	updateHeightImage(m_tilePreviewHeights, m_tilePreviewImages[ChHeights]);
	updatePreviewImage();
}

void HeightfieldAssetEditor::eventPreviewPaint(ui::PaintEvent* event)
{
	ui::Canvas& canvas = event->getCanvas();
	const ui::StyleSheet* ss = m_previewControl->getStyleSheet();

	paintPreview(canvas, m_previewControl, m_previewBitmap);

	const ui::Rect rc = getPreviewRect(m_previewControl);
	if (rc.getWidth() <= 0)
		return;

	// Tile grid.
	const int32_t count = m_asset->getTileCount();
	canvas.setForeground(ss->getColor(m_previewControl, L"border-color"));
	for (int32_t i = 1; i < count; ++i)
	{
		const int32_t x = rc.left + rc.getWidth() * i / count;
		const int32_t y = rc.top + rc.getHeight() * i / count;
		canvas.drawLine(x, rc.top, x, rc.bottom);
		canvas.drawLine(rc.left, y, rc.right, y);
	}

	// Selected tile; outlined twice as to be visible on both bright and dark layers, top row of tiles is +Z.
	const ui::Rect rcTile(
		rc.left + rc.getWidth() * m_selectedTileX / count,
		rc.top + rc.getHeight() * (count - 1 - m_selectedTileZ) / count,
		rc.left + rc.getWidth() * (m_selectedTileX + 1) / count,
		rc.top + rc.getHeight() * (count - m_selectedTileZ) / count
	);
	canvas.setForeground(ss->getColor(m_previewControl, L"background-color"));
	canvas.drawRect(rcTile.inflate(1, 1));
	canvas.setForeground(ss->getColor(m_previewControl, L"color"));
	canvas.drawRect(rcTile);

	event->consume();
}

void HeightfieldAssetEditor::eventPreviewButtonDown(ui::MouseButtonDownEvent* event)
{
	const ui::Rect rc = getPreviewRect(m_previewControl);
	const ui::Point position = event->getPosition();
	if (rc.getWidth() <= 0 || !rc.inside(position, false))
		return;

	const int32_t count = m_asset->getTileCount();
	m_selectedTileX = clamp((position.x - rc.left) * count / rc.getWidth(), 0, count - 1);
	m_selectedTileZ = count - 1 - clamp((position.y - rc.top) * count / rc.getHeight(), 0, count - 1);

	readTilePreview();
	updatePreviewImage();

	event->consume();
}

void HeightfieldAssetEditor::eventTilePreviewPaint(ui::PaintEvent* event)
{
	paintPreview(event->getCanvas(), m_tilePreviewControl, m_tilePreviewBitmap);
	event->consume();
}

void HeightfieldAssetEditor::eventTimer(ui::TimerEvent* event)
{
	importModifiedShapes();
}

}

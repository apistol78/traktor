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
#include "Heightfield/Editor/EditLayerData.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldAssetEditor.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/LayerMask.h"
#include "Heightfield/Editor/MountainLayer.h"
#include "Heightfield/Editor/RearrangeHeightfield.h"
#include "Heightfield/Editor/ShapeLayer.h"
#include "Heightfield/Editor/SplatLayer.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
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

	// Heightfields which never has been evaluated have same size as painted samples.
	m_tileSize = VirtualHeightfield(m_instance, m_asset).getSize() / m_asset->getTileCount();
	for (const HeightfieldAssetLayer* layer : m_asset->getLayers())
		if (m_tileSize <= 0 && is_a< EditLayer >(layer))
			m_tileSize = EditLayerData::readTileSize(m_instance, m_asset, layer->getId());

	m_heightfield = new VirtualHeightfield(m_instance, m_asset, m_asset->getTileCount(), std::max(m_tileSize, 0));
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
	m_toolBar->addItem(new ui::ToolBarButton(L"Evaluate layers", ui::Command(L"HeightfieldAssetEditor.Evaluate")));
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

	// Edit layers can be painted, of other layers only their mask.
	const HeightfieldAssetLayer* selectedLayer = (m_layer >= 0) ? m_asset->getLayers()[m_layer].c_ptr() : nullptr;
	const bool modifyMask =
		command == L"HeightfieldAssetEditor.ImportRaw" ||
		command == L"HeightfieldAssetEditor.ImportRawTile" ||
		command == L"HeightfieldAssetEditor.Clear" ||
		command == L"HeightfieldAssetEditor.ClearTile";
	const bool modify = modifyMask || command == L"HeightfieldAssetEditor.RemapHeights";
	if (modify && !(selectedLayer && (is_a< EditLayer >(selectedLayer) || (modifyMask && getChannel() == ChMask && !is_a< ShapeLayer >(selectedLayer)))))
	{
		log::error << L"Unable to modify heightfield; select an edit layer, or mask of a layer with mask." << Endl;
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
	else if (command == L"HeightfieldAssetEditor.Evaluate")
		evaluate();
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

bool HeightfieldAssetEditor::evaluate()
{
	m_heightfield = new VirtualHeightfield(m_instance, m_asset, m_asset->getTileCount(), m_tileSize);
	m_asset->evaluate(m_heightfield);

	const bool result = m_heightfield->save();
	if (!result)
		log::error << L"Unable to save output of heightfield layers." << Endl;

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

	Ref< IStream > stream = FileSystem::getInstance().open(fileName, File::FmRead);
	if (!stream)
		return false;

	const int32_t layerId = m_asset->getLayers()[m_layer]->getId();
	Ref< EditLayerData > data = is_a< EditLayer >(m_asset->getLayers()[m_layer]) ? new EditLayerData(m_heightfield, layerId) : nullptr;
	Ref< LayerMask > layerMask = !data ? new LayerMask(m_heightfield, layerId) : nullptr;

	// Rows are kept in slots by parity since bilinear sampling reads two adjacent rows.
	AlignedVector< uint8_t > bytes;
	AlignedVector< float > rows[2];
	int32_t rowIndices[] = { -1, -1 };

	for (int32_t z = 0; z < size; ++z)
	{
		float v;
		if (!rawCoordinate(z, size, rawSize, resize, alignBottom, v))
			continue;

		const int32_t r0 = (int32_t)v;
		const float fv = v - r0;
		const int32_t r1 = (fv > 0.0f) ? r0 + 1 : r0;
		for (const int32_t r : { r0, r1 })
		{
			if (rowIndices[r & 1] == r)
				continue;

			if (!readRawRow(stream, format, rawSize, components, r, 0, rawSize, bytes, rows[r & 1]))
			{
				log::error << L"Unable to import raw; failed to read \"" << fileName.getPathName() << L"\"." << Endl;
				return false;
			}
			rowIndices[r & 1] = r;
		}

		const float* row0 = rows[r0 & 1].c_ptr();
		const float* row1 = rows[r1 & 1].c_ptr();
		const int32_t gridZ = tileZ0 * m_tileSize + z;

		for (int32_t x = 0; x < size; ++x)
		{
			float u;
			if (!rawCoordinate(x, size, rawSize, resize, alignRight, u))
				continue;

			const float fu = u - (int32_t)u;
			const int32_t k0 = (int32_t)u * components;
			const int32_t k1 = (fu > 0.0f) ? k0 + components : k0;
			const int32_t gridX = tileX0 * m_tileSize + x;

			// Cuts are sampled nearest, everything else bilinear.
			if (channel == ChCuts)
			{
				const float* row = (fv < 0.5f) ? row0 : row1;
				data->paint(gridX, gridZ)->setGridCut(gridX, gridZ, row[(fu < 0.5f) ? k0 : k1] != zero);
				continue;
			}

			float values[4];
			for (int32_t c = 0; c < components; ++c)
				values[c] = lerp(lerp(row0[k0 + c], row0[k1 + c], fu), lerp(row1[k0 + c], row1[k1 + c], fu), fv);

			if (channel == ChHeights)
				data->paint(gridX, gridZ)->setGridHeight(gridX, gridZ, values[0] * heightScale + heightOffset);
			else if (channel >= ChMaterials && channel < ChAttributes)
			{
				float weights[Heightfield::MaxMaterials];
				data->getSamples()->getGridMaterials(gridX, gridZ, weights);
				weights[channel - ChMaterials] = values[0];
				data->paint(gridX, gridZ)->setGridMaterials(gridX, gridZ, weights);
			}
			else if (channel >= ChAttributes && channel < ChColors)
				data->paint(gridX, gridZ)->setGridAttribute(gridX, gridZ, (uint8_t)(channel - ChAttributes), (uint8_t)(clamp(values[0], 0.0f, 1.0f) * 255.0f + 0.5f));
			else if (channel == ChColors)
				data->paint(gridX, gridZ)->setGridColor(gridX, gridZ, Color4f(values[0], values[1], values[2], values[3]));
			else
			{
				const uint16_t mask = (uint16_t)(clamp(values[0], 0.0f, 1.0f) * 65535.0f + 0.5f);
				if (data)
					data->setMask(gridX, gridZ, mask);
				else
					layerMask->set(gridX, gridZ, mask);
			}
		}
	}

	return (data ? data->save() : layerMask->save()) && evaluate();
}

bool HeightfieldAssetEditor::clear(int32_t tileX0, int32_t tileZ0, int32_t tileX1, int32_t tileZ1)
{
	const int32_t channel = getChannel();
	if (channel == ChMask && m_layer == 0)
	{
		log::error << L"Unable to clear; base layer has no mask." << Endl;
		return false;
	}

	// Only samples which differ are set, thus nothing is painted where nothing is to clear.
	const int32_t layerId = m_asset->getLayers()[m_layer]->getId();
	Ref< EditLayerData > data = is_a< EditLayer >(m_asset->getLayers()[m_layer]) ? new EditLayerData(m_heightfield, layerId) : nullptr;
	Ref< LayerMask > layerMask = !data ? new LayerMask(m_heightfield, layerId) : nullptr;
	for (int32_t z = tileZ0 * m_tileSize; z < (tileZ1 + 1) * m_tileSize; ++z)
	{
		for (int32_t x = tileX0 * m_tileSize; x < (tileX1 + 1) * m_tileSize; ++x)
		{
			if (channel == ChHeights)
			{
				if (data->getSamples()->getGridHeightNearest(x, z) != 0.5f)
					data->paint(x, z)->setGridHeight(x, z, 0.5f);
			}
			else if (channel == ChCuts)
			{
				if (!data->getSamples()->getGridCut(x, z))
					data->paint(x, z)->setGridCut(x, z, true);
			}
			else if (channel >= ChMaterials && channel < ChAttributes)
			{
				float weights[Heightfield::MaxMaterials];
				data->getSamples()->getGridMaterials(x, z, weights);
				if (weights[channel - ChMaterials] > 0.0f)
				{
					weights[channel - ChMaterials] = 0.0f;
					data->paint(x, z)->setGridMaterials(x, z, weights);
				}
			}
			else if (channel >= ChAttributes && channel < ChColors)
			{
				if (data->getSamples()->getGridAttributeDensity(x, z, (uint8_t)(channel - ChAttributes)) != 0)
					data->paint(x, z)->setGridAttribute(x, z, (uint8_t)(channel - ChAttributes), 0);
			}
			else if (channel == ChColors)
			{
				if (data->getSamples()->getGridColor(x, z) != c_clearColor)
					data->paint(x, z)->setGridColor(x, z, c_clearColor);
			}
			else if (data)
			{
				if (data->getMask(x, z) != 0)
					data->setMask(x, z, 0);
			}
			else if (layerMask->get(x, z) != 65535)
				layerMask->set(x, z, 65535);
		}
	}

	return (data ? data->save() : layerMask->save()) && evaluate();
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
	EditLayerData data(m_heightfield, m_asset->getLayers()[m_layer]->getId());
	for (int32_t z = 0; z < m_heightfield->getSize(); ++z)
		for (int32_t x = 0; x < m_heightfield->getSize(); ++x)
			if (data.getSamples()->haveSamples(x, z))
				data.paint(x, z)->setGridHeight(x, z, data.getSamples()->getGridHeightNearest(x, z) * scale + offset);
	return data.save() && evaluate();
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
	const int32_t size = m_tileSize * m_asset->getTileCount();
	if ((size % tileCount) != 0)
	{
		log::error << L"Unable to change number of heightfield tiles; size " << size << L" isn't divisible into " << tileCount << L" tiles." << Endl;
		return false;
	}

	m_document->setModified();
	if (!RearrangeHeightfield().rearrange(m_instance, m_asset, tileCount, size / tileCount))
		return false;

	m_tileSize = size / tileCount;
	m_asset->setTileCount(tileCount);
	m_heightfield = new VirtualHeightfield(m_instance, m_asset);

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

	m_document->setModified();
	if (!RearrangeHeightfield().rearrange(m_instance, m_asset, count, tileSize, 0, 0, (double)m_tileSize / tileSize))
		return false;

	m_tileSize = tileSize;
	m_heightfield = new VirtualHeightfield(m_instance, m_asset);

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

	m_statusBar->setText(0, i18n::Format(L"HEIGHTFIELD_ASSET_STATUS", size, m_tileSize, m_heightfield->getOverview()->getSize(), size / worldWidth));
	m_statusBar->update();
}

bool HeightfieldAssetEditor::readPreview()
{
	// Weight of each material, and density of each attribute, is a single channel.
	const int32_t count = m_asset->getTileCount();
	const int32_t size = m_tileSize / calculatePreviewStep(m_tileSize, count) * count;
	for (int32_t i = 0; i < ChCount; ++i)
		m_previewImages[i] = new drawing::Image((i >= ChMaterials && i < ChColors) ? drawing::PixelFormat::getR8() : drawing::PixelFormat::getR8G8B8(), size, size);
	m_previewHeights.resize((size_t)size * size);

	updatePreview(m_heightfield->getOverview(), 0, 0, m_heightfield->getOverview()->getSize() / size, size, m_previewImages, m_previewHeights);
	updateHeightImage(m_previewHeights, m_previewImages[ChHeights]);
	return true;
}

bool HeightfieldAssetEditor::readTilePreview()
{
	// Weight of each material, and density of each attribute, is a single channel.
	const int32_t step = calculatePreviewStep(m_tileSize, 1);
	const int32_t size = m_tileSize / step;
	for (int32_t i = 0; i < ChCount; ++i)
		m_tilePreviewImages[i] = new drawing::Image((i >= ChMaterials && i < ChColors) ? drawing::PixelFormat::getR8() : drawing::PixelFormat::getR8G8B8(), size, size);
	m_tilePreviewHeights.resize((size_t)size * size);

	updatePreview(m_heightfield, m_selectedTileX * m_tileSize, m_selectedTileZ * m_tileSize, step, size, m_tilePreviewImages, m_tilePreviewHeights);
	updateHeightImage(m_tilePreviewHeights, m_tilePreviewImages[ChHeights]);
	return true;
}

void HeightfieldAssetEditor::updatePreview(const VirtualHeightfield* heightfield, int32_t x, int32_t z, int32_t step, int32_t size, Ref< drawing::Image >* images, AlignedVector< float >& outHeights) const
{
	// Mask of selected layer; everything if no layer is selected.
	const HeightfieldAssetLayer* layer = (m_layer >= 0) ? m_asset->getLayers()[m_layer].c_ptr() : nullptr;
	Ref< const EditLayerData > data = (layer && is_a< EditLayer >(layer)) ? new EditLayerData(m_heightfield, layer->getId()) : nullptr;
	Ref< const LayerMask > layerMask = (layer && !data) ? new LayerMask(m_heightfield, layer->getId()) : nullptr;
	const int32_t scale = m_heightfield->getSize() / heightfield->getSize();

	// Previews are seen from above, top row is +Z.
	for (int32_t iz = 0; iz < size; ++iz)
	{
		const int32_t row = size - 1 - iz;
		for (int32_t ix = 0; ix < size; ++ix)
		{
			const int32_t gridX = x + ix * step + step / 2;
			const int32_t gridZ = z + iz * step + step / 2;

			outHeights[ix + (size_t)row * size] = heightfield->getGridHeightNearest(gridX, gridZ);

			const float solid = heightfield->getGridCut(gridX, gridZ) ? 1.0f : 0.0f;
			images[ChCuts]->setPixel(ix, row, Color4f(solid, solid, solid, 1.0f));

			float weights[Heightfield::MaxMaterials];
			heightfield->getGridMaterials(gridX, gridZ, weights);
			for (int32_t i = 0; i < Heightfield::MaxMaterials; ++i)
				images[ChMaterials + i]->setPixel(ix, row, Color4f(weights[i], 0.0f, 0.0f, 1.0f));

			for (int32_t a = 0; a < Heightfield::MaxAttributes; ++a)
				images[ChAttributes + a]->setPixel(ix, row, Color4f(heightfield->getGridAttributeDensity(gridX, gridZ, (uint8_t)a) / 255.0f, 0.0f, 0.0f, 1.0f));

			images[ChColors]->setPixel(ix, row, heightfield->getGridColor(gridX, gridZ).rgb1());

			const float mask = (data ? data->getMask(gridX * scale, gridZ * scale) : (layerMask ? layerMask->get(gridX * scale, gridZ * scale) : 65535)) / 65535.0f;
			images[ChMask]->setPixel(ix, row, Color4f(mask, mask, mask, 1.0f));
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
		VirtualHeightfield below(m_instance, m_asset, m_asset->getTileCount(), m_tileSize);
		m_asset->evaluate(&below, m_layer);

		EditLayerData data(m_heightfield, editLayer->getId());
		for (int32_t z = 0; z < below.getSize(); ++z)
		{
			for (int32_t x = 0; x < below.getSize(); ++x)
			{
				if (data.getMask(x, z) == 0)
					continue;

				const float offset = below.getGridHeightNearest(x, z) - EditLayer::ZeroDelta / 65535.0f;
				data.paint(x, z)->setGridHeight(x, z, data.getSamples()->getGridHeightNearest(x, z) + (editLayer->isDelta() ? -offset : offset));
			}
		}

		m_document->setModified();
		if (!data.save())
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
	updateHeightImage(m_previewHeights, m_previewImages[ChHeights]);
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

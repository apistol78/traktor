/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Heightfield/Editor/CropHeightfieldWizardTool.h"

#include "Core/Log/Log.h"
#include "Core/Math/MathUtils.h"
#include "Core/Misc/String.h"
#include "Database/Instance.h"
#include "Heightfield/Editor/HeightfieldAsset.h"
#include "Heightfield/Editor/HeightfieldAssetLayer.h"
#include "Heightfield/Editor/RearrangeHeightfield.h"
#include "Heightfield/Editor/VirtualHeightfield.h"
#include "Heightfield/Heightfield.h"
#include "I18N/Text.h"
#include "Ui/InputDialog.h"
#include "Ui/NumericEditValidator.h"


namespace traktor::hf
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.hf.CropHeightfieldWizardTool", 0, CropHeightfieldWizardTool, editor::IWizardTool)

bool CropHeightfieldWizardTool::create(const PropertyGroup* settings)
{
	return true;
}

std::wstring CropHeightfieldWizardTool::getDescription() const
{
	return i18n::Text(L"CROP_HEIGHTFIELD_WIZARDTOOL_DESCRIPTION");
}

const TypeInfoSet CropHeightfieldWizardTool::getSupportedTypes() const
{
	return makeTypeInfoSet< HeightfieldAsset >();
}

uint32_t CropHeightfieldWizardTool::getFlags() const
{
	return WfInstance;
}

bool CropHeightfieldWizardTool::launch(ui::Widget* parent, editor::IEditor* editor, db::Group* group, db::Instance* instance)
{
	Ref< const HeightfieldAsset > heightfieldAsset = instance->getObject< HeightfieldAsset >();
	if (!heightfieldAsset)
	{
		log::error << L"Unable to get heightfield asset from instance." << Endl;
		return false;
	}

	const VirtualHeightfield source(instance, heightfieldAsset);

	const int32_t originalSize = source.getSize();
	if (originalSize <= 0)
		return false;

	ui::InputDialog::Field fields[] = {
		ui::InputDialog::Field(L"Left", L"0", new ui::NumericEditValidator(false)),
		ui::InputDialog::Field(L"Top", L"0", new ui::NumericEditValidator(false)),
		ui::InputDialog::Field(L"Size", toString(originalSize), new ui::NumericEditValidator(false, 1))
	};

	ui::InputDialog inputDialog;
	inputDialog.create(
		parent,
		i18n::Text(L"CROP_HEIGHTFIELD_WIZARDTOOL_TITLE"),
		i18n::Text(L"CROP_HEIGHTFIELD_WIZARDTOOL_MESSAGE"),
		fields,
		sizeof_array(fields));

	if (inputDialog.showModal() == ui::DialogResult::Cancel)
	{
		inputDialog.destroy();
		return false;
	}

	const int32_t x = parseString< int32_t >(fields[0].value);
	const int32_t y = parseString< int32_t >(fields[1].value);
	const int32_t size = parseString< int32_t >(fields[2].value);

	inputDialog.destroy();

	const int32_t tileCount = heightfieldAsset->getTileCount();
	if (size <= 0 || (size % tileCount) != 0)
	{
		log::error << L"Invalid size; must be a multiple of " << tileCount << L", number of tiles along each side." << Endl;
		return false;
	}

	if (!instance->checkout())
	{
		log::error << L"Unable to checkout heightfield instance." << Endl;
		return false;
	}

	const bool result = RearrangeHeightfield().rearrange(instance, heightfieldAsset, tileCount, size / tileCount, x, y);
	if (!result || !instance->commit())
	{
		log::error << L"Unable to crop heightfield; failed to write heightfield." << Endl;
		instance->revert();
		return false;
	}

	return true;
}

}

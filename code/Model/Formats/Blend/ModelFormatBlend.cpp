/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Model/Formats/Blend/ModelFormatBlend.h"

#include "Core/Io/FileOutputStream.h"
#include "Core/Io/FileSystem.h"
#include "Core/Io/IStream.h"
#include "Core/Io/Utf8Encoding.h"
#include "Core/Log/Log.h"
#include "Core/Misc/String.h"
#include "Core/System/IProcess.h"
#include "Core/System/OS.h"
#include "Core/Thread/Thread.h"
#include "Core/Thread/ThreadManager.h"
#include "Model/Model.h"

namespace traktor::model
{

T_IMPLEMENT_RTTI_FACTORY_CLASS(L"traktor.model.ModelFormatBlend", 0, ModelFormatBlend, ModelFormat)

void ModelFormatBlend::getExtensions(std::wstring& outDescription, std::vector< std::wstring >& outExtensions) const
{
	outDescription = L"Blender";
	outExtensions.push_back(L"blend");
}

bool ModelFormatBlend::supportFormat(const std::wstring& extension) const
{
	return compareIgnoreCase(extension, L"blend") == 0;
}

Ref< Model > ModelFormatBlend::read(const Path& filePath, const std::wstring& filter) const
{
	const std::wstring threadFolder = str(L"%08x", ThreadManager::getInstance().getCurrentThread()->id());
	const std::wstring intermediate = L"intermediate.fbx";

	// Determine working path.
	const std::wstring scratchPath = OS::getInstance().getWritableFolderPath() + L"/Traktor/Blender/" + threadFolder;
	if (!FileSystem::getInstance().makeAllDirectories(scratchPath))
	{
		log::error << L"Unable to create scratch path \"" << scratchPath << L"\"." << Endl;
		return nullptr;
	}

	// Create export script.
	Ref< IStream > file = FileSystem::getInstance().open(scratchPath + L"/__export__.py", File::FmWrite);
	if (!file)
	{
		log::error << L"Unable to create __export__.py" << Endl;
		return nullptr;
	}

	FileOutputStream os(file, new Utf8Encoding());
	os << L"import bpy" << Endl;

	// FBX only carries an armature's rest pose as the bind pose of a skinned mesh; give
	// armatures without one (animation only files) a single vertex mesh so retargeting
	// has the animation rig's rest pose to measure against.
	os << L"scene = bpy.context.scene" << Endl;
	os << L"for arm in [o for o in scene.objects if o.type == 'ARMATURE' and o.visible_get()]:" << Endl;
	os << L"	if any(m.type == 'ARMATURE' and m.object == arm for o in scene.objects if o.type == 'MESH' and o.visible_get() for m in o.modifiers):" << Endl;
	os << L"		continue" << Endl;
	os << L"	me = bpy.data.meshes.new('__rest__')" << Endl;
	os << L"	me.from_pydata([(0.0, 0.0, 0.0)], [], [])" << Endl;
	os << L"	ob = bpy.data.objects.new('__rest__', me)" << Endl;
	os << L"	scene.collection.objects.link(ob)" << Endl;
	os << L"	ob.modifiers.new('Armature', 'ARMATURE').object = arm" << Endl;

	// FBX cannot express alpha clip, either alpha > cutoff or 1 - (alpha < cutoff) as created by glTF importer; tag material as alpha tested.
	os << L"for mat in [m for m in bpy.data.materials if m.node_tree]:" << Endl;
	os << L"	for node in [n for n in mat.node_tree.nodes if n.type == 'BSDF_PRINCIPLED' and n.inputs['Alpha'].links]:" << Endl;
	os << L"		op = node.inputs['Alpha'].links[0].from_node" << Endl;
	os << L"		test = 'GREATER_THAN'" << Endl;
	os << L"		if op.type == 'MATH' and op.operation == 'SUBTRACT' and op.inputs[1].links:" << Endl;
	os << L"			op = op.inputs[1].links[0].from_node" << Endl;
	os << L"			test = 'LESS_THAN'" << Endl;
	os << L"		if op.type == 'MATH' and op.operation == test and op.inputs[0].links and op.inputs[0].links[0].from_node.type == 'TEX_IMAGE':" << Endl;
	os << L"			mat['Traktor_AlphaTest'] = 1.0" << Endl;

	os << L"bpy.ops.export_scene.fbx(" << Endl;
	os << L"	filepath=\"" << scratchPath << L"/" << intermediate << L"\"," << Endl;
	os << L"    object_types={'ARMATURE', 'MESH', 'OTHER'}," << Endl;
	os << L"	axis_forward=\"Z\"," << Endl;
	os << L"	axis_up=\"Y\"," << Endl;
	os << L"	use_selection=False," << Endl;
	os << L"	use_visible=True," << Endl;
	os << L"	global_scale=1," << Endl;
	os << L"	use_custom_props=True," << Endl;
	os << L"	use_mesh_modifiers=True," << Endl;
	os << L"    use_mesh_edges=True," << Endl;
	os << L"	add_leaf_bones=True," << Endl;
	os << L"	primary_bone_axis=\"Y\"," << Endl;
	os << L"	secondary_bone_axis=\"-X\"," << Endl;
	os << L"	bake_anim=True," << Endl;
	os << L"	path_mode=\"COPY\"," << Endl;
	os << L"	embed_textures=True," << Endl;
	os << L"	colors_type=\"LINEAR\"" << Endl;
	os << L")" << Endl;
	os.close();

	file = nullptr;

	// Execute export script through headless blender process.
	std::wstring blenderPath;
	if (!OS::getInstance().whereIs(L"blender", blenderPath))
	{
		std::wstring associatedPath;
		if (OS::getInstance().getAssociatedExecutable(L"blend", associatedPath))
		{
			// Association usually points to the GUI launcher stub; use the console executable next to it.
			const Path associated(associatedPath);
			if (compareIgnoreCase(associated.getFileName(), L"blender-launcher.exe") == 0)
				blenderPath = L"\"" + associated.getPathOnlyOS() + L"/blender.exe\"";
			else
				blenderPath = L"\"" + associated.getPathNameOS() + L"\"";
		}
		else
			blenderPath = L"blender";
	}

	const Path filePathAbs = FileSystem::getInstance().getAbsolutePath(filePath);
	const std::wstring commandLine = blenderPath + L" -b \"" + filePathAbs.getPathNameOS() + L"\" -P \"" + scratchPath + L"/__export__.py\"";

	Ref< IProcess > process = OS::getInstance().execute(
		commandLine,
		scratchPath,
		nullptr,
		OS::EfMute);
	if (!process)
	{
		log::error << L"Unable to spawn \"" << commandLine << L"\"." << Endl;
		return nullptr;
	}
	if (!process->wait())
	{
		log::error << L"Unknown error when waiting for process to terminate." << Endl;
		return nullptr;
	}
	if (process->exitCode() != 0)
	{
		log::error << L"Blender terminated with error code " << process->exitCode() << L" (\"" << commandLine << L"\")." << Endl;
		return nullptr;
	}

	// Import intermediate model.
	Ref< Model > model = ModelFormat::readAny(scratchPath + L"/" + intermediate, filter);
	if (!model)
	{
		log::error << L"Unable to read intermediate export, \"" << scratchPath << L"/" << intermediate << L"\", from blender." << Endl;
		return nullptr;
	}

	// Remove unused materials.
	AlignedVector< int32_t > materialsToRemove(model->getMaterialCount());
	for (uint32_t i = 0; i < model->getMaterialCount(); ++i)
		materialsToRemove[i] = i;
	for (const auto& polygon : model->getPolygons())
		if (polygon.getMaterial() != model::c_InvalidIndex)
			materialsToRemove[polygon.getMaterial()] = c_InvalidIndex;
	auto it = std::remove(materialsToRemove.begin(), materialsToRemove.end(), c_InvalidIndex);
	materialsToRemove.erase(it, materialsToRemove.end());
	for (auto it = materialsToRemove.rbegin(); it != materialsToRemove.rend(); ++it)
		model->removeMaterial(*it);

	return model;
}

bool ModelFormatBlend::write(const Path& filePath, const Model* model) const
{
	return false;
}

}

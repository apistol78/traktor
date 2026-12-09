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

	// Give armatures without a skinned mesh a single vertex mesh so their rest pose is exported as a bind pose.
	os << L"scene = bpy.context.scene" << Endl;
	os << L"for arm in [o for o in scene.objects if o.type == 'ARMATURE' and o.visible_get()]:" << Endl;
	os << L"	if any(m.type == 'ARMATURE' and m.object == arm for o in scene.objects if o.type == 'MESH' and o.visible_get() for m in o.modifiers):" << Endl;
	os << L"		continue" << Endl;
	os << L"	me = bpy.data.meshes.new('__rest__')" << Endl;
	os << L"	me.from_pydata([(0.0, 0.0, 0.0)], [], [])" << Endl;
	os << L"	ob = bpy.data.objects.new('__rest__', me)" << Endl;
	os << L"	scene.collection.objects.link(ob)" << Endl;
	os << L"	ob.modifiers.new('Armature', 'ARMATURE').object = arm" << Endl;

	// Link a Principled BSDF directly to the output, rebuilt from one behind groups or mix shaders, so its textures are exported.
	os << L"def socket(sockets, identifier):" << Endl;
	os << L"	return next(s for s in sockets if s.identifier == identifier)" << Endl;
	os << L"def group_output(node):" << Endl;
	os << L"	return next(n for n in node.node_tree.nodes if n.type == 'GROUP_OUTPUT' and n.is_active_output)" << Endl;
	os << L"def find_image(sock, stack):" << Endl;
	os << L"	while sock and sock.links:" << Endl;
	os << L"		link = sock.links[0]" << Endl;
	os << L"		node = link.from_node" << Endl;
	os << L"		if node.type == 'TEX_IMAGE':" << Endl;
	os << L"			return link.from_socket if node.image else None" << Endl;
	os << L"		elif node.type == 'GROUP' and node.node_tree:" << Endl;
	os << L"			sock, stack = socket(group_output(node).inputs, link.from_socket.identifier), stack + [node]" << Endl;
	os << L"		elif node.type == 'GROUP_INPUT' and stack:" << Endl;
	os << L"			sock, stack = socket(stack[-1].inputs, link.from_socket.identifier), stack[:-1]" << Endl;
	os << L"		elif node.type in ('REROUTE', 'NORMAL_MAP', 'HUE_SAT', 'CURVE_RGB', 'MIX'):" << Endl;
	os << L"			sock = next((i for i in node.inputs if i.name in ('Input', 'Color', 'A') and i.links), None)" << Endl;
	os << L"		else:" << Endl;
	os << L"			return None" << Endl;
	os << L"	return None" << Endl;
	os << L"def find_bsdf(sock, stack, alpha):" << Endl;
	os << L"	node = sock.links[0].from_node if sock.links else None" << Endl;
	os << L"	if node and node.type == 'BSDF_PRINCIPLED':" << Endl;
	os << L"		return node, stack, alpha" << Endl;
	os << L"	elif node and node.type == 'GROUP' and node.node_tree:" << Endl;
	os << L"		return find_bsdf(socket(group_output(node).inputs, sock.links[0].from_socket.identifier), stack + [node], alpha)" << Endl;
	os << L"	elif node and node.type in ('MIX_SHADER', 'ADD_SHADER'):" << Endl;
	os << L"		shaders = [i for i in node.inputs if i.type == 'SHADER']" << Endl;
	os << L"		if node.type == 'MIX_SHADER' and shaders[0].links and shaders[0].links[0].from_node.type == 'BSDF_TRANSPARENT':" << Endl;
	os << L"			alpha = (node.inputs[0], stack)" << Endl;
	os << L"		for i in shaders:" << Endl;
	os << L"			found = find_bsdf(i, stack, alpha)" << Endl;
	os << L"			if found:" << Endl;
	os << L"				return found" << Endl;
	os << L"	return None" << Endl;
	os << L"for mat in [m for m in bpy.data.materials if m.node_tree]:" << Endl;
	os << L"	tree = mat.node_tree" << Endl;
	os << L"	out = next((n for n in tree.nodes if n.type == 'OUTPUT_MATERIAL' and n.is_active_output and n.inputs[0].links), None)" << Endl;
	os << L"	found = find_bsdf(out.inputs[0], [], None) if out else None" << Endl;
	os << L"	if not found or out.inputs[0].links[0].from_node == found[0]:" << Endl;
	os << L"		continue" << Endl;
	os << L"	src, stack, alpha = found" << Endl;
	os << L"	bsdf = tree.nodes.new('ShaderNodeBsdfPrincipled')" << Endl;
	os << L"	for name in ('Base Color', 'Metallic', 'Roughness', 'Alpha', 'Emission Color', 'Emission Strength'):" << Endl;
	os << L"		bsdf.inputs[name].default_value = src.inputs[name].default_value" << Endl;
	os << L"		image = find_image(src.inputs[name], stack) or (find_image(*alpha) if name == 'Alpha' and alpha else None)" << Endl;
	os << L"		if image:" << Endl;
	os << L"			tree.links.new(image, bsdf.inputs[name])" << Endl;
	os << L"	image = find_image(src.inputs['Normal'], stack)" << Endl;
	os << L"	if image:" << Endl;
	os << L"		normal = tree.nodes.new('ShaderNodeNormalMap')" << Endl;
	os << L"		tree.links.new(image, normal.inputs['Color'])" << Endl;
	os << L"		tree.links.new(normal.outputs['Normal'], bsdf.inputs['Normal'])" << Endl;
	os << L"	tree.links.new(bsdf.outputs[0], out.inputs[0])" << Endl;

	// Tag materials which clip image alpha, either alpha > cutoff or 1 - (alpha < cutoff), as alpha tested.
	os << L"for mat in [m for m in bpy.data.materials if m.node_tree]:" << Endl;
	os << L"	for node in [n for n in mat.node_tree.nodes if n.type == 'BSDF_PRINCIPLED' and n.inputs['Alpha'].links]:" << Endl;
	os << L"		op = node.inputs['Alpha'].links[0].from_node" << Endl;
	os << L"		test = 'GREATER_THAN'" << Endl;
	os << L"		if op.type == 'MATH' and op.operation == 'SUBTRACT' and op.inputs[1].links:" << Endl;
	os << L"			op = op.inputs[1].links[0].from_node" << Endl;
	os << L"			test = 'LESS_THAN'" << Endl;
	os << L"		if op.type == 'MATH' and op.operation == test and op.inputs[0].links and op.inputs[0].links[0].from_node.type == 'TEX_IMAGE':" << Endl;
	os << L"			mat['Traktor_AlphaTest'] = 1.0" << Endl;

	// Image alpha of dithered materials is alpha tested; coverage is moved into alpha of the diffuse image.
	os << L"import numpy" << Endl;
	os << L"merged = set()" << Endl;
	os << L"for mat in [m for m in bpy.data.materials if m.node_tree and m.surface_render_method == 'DITHERED']:" << Endl;
	os << L"	for node in [n for n in mat.node_tree.nodes if n.type == 'BSDF_PRINCIPLED' and n.inputs['Alpha'].links and n.inputs['Base Color'].links]:" << Endl;
	os << L"		alpha = node.inputs['Alpha'].links[0].from_socket" << Endl;
	os << L"		color = node.inputs['Base Color'].links[0].from_socket" << Endl;
	os << L"		if alpha.node.type != 'TEX_IMAGE' or color.node.type != 'TEX_IMAGE' or not alpha.node.image or not color.node.image:" << Endl;
	os << L"			continue" << Endl;
	os << L"		diffuse = color.node.image" << Endl;
	os << L"		if (alpha.node.image != diffuse or alpha.name != 'Alpha') and diffuse not in merged:" << Endl;
	os << L"			if diffuse.is_float:" << Endl;
	os << L"				continue" << Endl;
	os << L"			w, h = diffuse.size" << Endl;
	os << L"			mask = alpha.node.image.copy()" << Endl;
	os << L"			mask.scale(w, h)" << Endl;
	os << L"			rgba, coverage = numpy.empty(w * h * 4, numpy.float32), numpy.empty(w * h * 4, numpy.float32)" << Endl;
	os << L"			diffuse.pixels.foreach_get(rgba)" << Endl;
	os << L"			mask.pixels.foreach_get(coverage)" << Endl;
	os << L"			rgba[3::4] = coverage[3::4] if alpha.name == 'Alpha' else coverage[0::4]" << Endl;
	os << L"			image = bpy.data.images.new(diffuse.name, w, h, alpha=True)" << Endl;
	os << L"			image.pixels.foreach_set(rgba)" << Endl;
	os << L"			image.pack()" << Endl;
	os << L"			image.filepath_raw = diffuse.filepath" << Endl;
	os << L"			diffuse.user_remap(image)" << Endl;
	os << L"			merged.add(image)" << Endl;
	os << L"		mat.node_tree.links.new(color.node.outputs['Alpha'], node.inputs['Alpha'])" << Endl;
	os << L"		mat['Traktor_AlphaTest'] = 1.0" << Endl;

	// Re-encode lossy compressed EXR images, such as DWA, with ZIP.
	os << L"def exr_compression(image):" << Endl;
	os << L"	try:" << Endl;
	os << L"		data = image.packed_file.data if image.packed_file else open(bpy.path.abspath(image.filepath), 'rb').read()" << Endl;
	os << L"		at = data.find(b'compression\\0compression\\0')" << Endl;
	os << L"		return data[at + 28] if at >= 0 else 0" << Endl;
	os << L"	except OSError:" << Endl;
	os << L"		return 0" << Endl;
	os << L"scene.render.image_settings.file_format = 'OPEN_EXR'" << Endl;
	os << L"scene.render.image_settings.exr_codec = 'ZIP'" << Endl;
	os << L"scene.render.image_settings.color_depth = '16'" << Endl;
	os << L"images = {n.image for m in bpy.data.materials if m.node_tree for n in m.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image}" << Endl;
	os << L"for image in [i for i in images if i.file_format == 'OPEN_EXR' and exr_compression(i) > 4]:" << Endl;
	os << L"	image.save_render(\"" << scratchPath << L"/__exr__.exr\", scene=scene)" << Endl;
	os << L"	data = open(\"" << scratchPath << L"/__exr__.exr\", 'rb').read()" << Endl;
	os << L"	image.pack(data=data, data_len=len(data))" << Endl;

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

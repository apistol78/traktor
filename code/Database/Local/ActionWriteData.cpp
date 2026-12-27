/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Io/ChunkMemory.h"
#include "Core/Io/ChunkMemoryStream.h"
#include "Core/Io/FileSystem.h"
#include "Core/Log/Log.h"
#include "Core/Misc/SafeDestroy.h"
#include "Core/Thread/Thread.h"
#include "Core/Thread/ThreadManager.h"
#include "Database/Local/ActionWriteData.h"
#include "Database/Local/Context.h"
#include "Database/Local/IFileStore.h"
#include "Database/Local/LocalInstanceMeta.h"
#include "Database/Local/PhysicalAccess.h"

namespace traktor::db
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.db.ActionWriteData", ActionWriteData, Action)

ActionWriteData::ActionWriteData(const Path& instancePath)
:	m_instancePath(instancePath)
{
}

bool ActionWriteData::execute(Context& context)
{
	if (m_data.empty())
		return true;

	IFileStore* fileStore = context.getFileStore();
	const Path instanceMetaPath = getInstanceMetaPath(m_instancePath);

	Ref< LocalInstanceMeta > instanceMeta = readPhysicalObject< LocalInstanceMeta >(instanceMetaPath);
	if (!instanceMeta)
	{
		log::error << L"Unable to read instance meta data, \"" << instanceMetaPath.getPathName() << L"\"." << Endl;
		return false;
	}

	for (auto& data : m_data)
	{
		const Path instanceDataPath = getInstanceDataPath(m_instancePath, data.name);

		data.existing = instanceMeta->haveBlob(data.name);

		// If blob already exist then we need to open it in the file store.
		if (data.existing)
		{
			if (!fileStore->edit(instanceDataPath))
			{
				log::error << L"Unable to open \"" << instanceDataPath.getPathName() << L"\" for edit." << Endl;
				return false;
			}
			data.edit = true;
		}

		// Create output, physical, stream. Retry one time if initially locked.
		Ref< IStream > writeStream = FileSystem::getInstance().open(instanceDataPath, File::FmWrite);
		if (!writeStream)
		{
			ThreadManager::getInstance().getCurrentThread()->sleep(100);
			writeStream = FileSystem::getInstance().open(instanceDataPath, File::FmWrite);
			if (!writeStream)
			{
				log::error << L"Unable to open file \"" << instanceDataPath.getPathName() << L"\"." << Endl;
				return false;
			}
		}

		for (size_t offset = 0; offset < data.memory->size(); )
		{
			const auto chunk = data.memory->getChunk(offset);
			if (!chunk.ptr)
				break;

			const uint8_t* ptr = (const uint8_t*)chunk.ptr;
			size_t write = chunk.size;

			while (write > 0)
			{
				const int64_t written = writeStream->write(ptr, write);
				if (written < 0 || written > (int64_t)write)
				{
					log::error << L"Unable to write " << (uint32_t)write << L" byte(s) to file \"" << instanceDataPath.getPathName() << L"\"." << Endl;
					safeClose(writeStream);
					FileSystem::getInstance().remove(instanceDataPath);
					return false;
				}
				ptr += written;
				write -= (size_t)written;
			}
			offset += chunk.size;
		}

		safeClose(writeStream);
	}

	if (!fileStore->edit(instanceMetaPath))
	{
		log::error << L"Unable to open \"" << instanceMetaPath.getPathName() << L"\" for edit." << Endl;
		return false;
	}
	m_editMeta = true;

	for (const auto& data : m_data)
		instanceMeta->setBlob(data.name);

	if (!writePhysicalObject(instanceMetaPath, instanceMeta, context.preferBinary()))
	{
		log::error << L"Unable to write instance meta \"" << instanceMetaPath.getPathName() << L"\"." << Endl;
		return false;
	}

	// New blobs need to be added to file store.
	for (const auto& data : m_data)
	{
		if (data.existing)
			continue;

		const Path instanceDataPath = getInstanceDataPath(m_instancePath, data.name);
		if (!fileStore->add(instanceDataPath))
		{
			log::error << L"Unable to add file \"" << instanceDataPath.getPathName() << L"\"." << Endl;
			return false;
		}
	}

	return true;
}

bool ActionWriteData::undo(Context& context)
{
	IFileStore* fileStore = context.getFileStore();

	for (auto& data : m_data)
	{
		if (data.edit)
			fileStore->rollback(getInstanceDataPath(m_instancePath, data.name));
		data.edit = false;
	}

	if (m_editMeta)
		fileStore->rollback(getInstanceMetaPath(m_instancePath));
	m_editMeta = false;

	return true;
}

void ActionWriteData::clean(Context& context)
{
	IFileStore* fileStore = context.getFileStore();

	for (const auto& data : m_data)
	{
		if (data.edit)
			fileStore->clean(getInstanceDataPath(m_instancePath, data.name));
	}

	if (m_editMeta)
		fileStore->clean(getInstanceMetaPath(m_instancePath));
}

bool ActionWriteData::redundant(const Action* action) const
{
	return false;
}

Ref< IStream > ActionWriteData::getWriteStream(const std::wstring& dataName)
{
	Data& data = m_data.push_back();
	data.name = dataName;
	data.memory = new ChunkMemory();
	return new ChunkMemoryStream(data.memory, false, true);
}

Ref< IStream > ActionWriteData::getReadStream(const std::wstring& dataName) const
{
	for (const auto& data : m_data)
	{
		if (data.name == dataName)
			return new ChunkMemoryStream(data.memory, true, false);
	}
	return nullptr;
}

void ActionWriteData::removeData(const std::wstring& dataName)
{
	for (auto it = m_data.begin(); it != m_data.end(); ++it)
	{
		if (it->name == dataName)
		{
			m_data.erase(it);
			break;
		}
	}
}

}

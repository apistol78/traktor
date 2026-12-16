/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/Io/FileSystem.h"
#include "Core/Log/Log.h"
#include "Editor/Cache/FilePersistentPutStream.h"

namespace traktor::editor
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.editor.FilePersistentPutStream", FilePersistentPutStream, IStream)

FilePersistentPutStream::FilePersistentPutStream(IStream* file, const std::wstring& path)
:	m_file(file)
,	m_path(path)
{
}

void FilePersistentPutStream::close()
{
	if (m_file)
	{
		m_file->close();
		m_file = nullptr;

		if (!FileSystem::getInstance().move(
			m_path,
			m_path + L"~"
		))
			log::error << L"File persistent cache failed; unable to commit cache entry " << m_path << L"." << Endl;
	}
}

bool FilePersistentPutStream::canRead() const
{
	return m_file->canRead();
}

bool FilePersistentPutStream::canWrite() const
{
	return m_file->canWrite();
}

bool FilePersistentPutStream::canSeek() const
{
	return m_file->canSeek();
}

int64_t FilePersistentPutStream::tell() const
{
	return m_file->tell();
}

int64_t FilePersistentPutStream::available() const
{
	return m_file->available();
}

int64_t FilePersistentPutStream::seek(SeekOriginType origin, int64_t offset)
{
	return m_file->seek(origin, offset);
}

int64_t FilePersistentPutStream::read(void* block, int64_t nbytes)
{
	return m_file->read(block, nbytes);
}

int64_t FilePersistentPutStream::write(const void* block, int64_t nbytes)
{
	return m_file->write(block, nbytes);
}

void FilePersistentPutStream::flush()
{
	return m_file->flush();
}

}

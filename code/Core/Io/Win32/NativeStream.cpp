/*
 * TRAKTOR
 * Copyright (c) 2022-2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#include "Core/System.h"
#include "Core/Io/Win32/NativeStream.h"
#include "Core/Log/Log.h"
#include "Core/Misc/TString.h"

namespace traktor
{

T_IMPLEMENT_RTTI_CLASS(L"traktor.NativeStream", NativeStream, IStream)

NativeStream::NativeStream(void* hFile, uint32_t mode, const std::wstring& tempFileName, const std::wstring& replaceFileName)
:	m_hFile(hFile)
,	m_mode(mode)
,	m_fileSize(0)
,	m_tempFileName(tempFileName)
,	m_replaceFileName(replaceFileName)
{
}

NativeStream::~NativeStream()
{
	T_EXCEPTION_GUARD_BEGIN

	close();

	T_EXCEPTION_GUARD_END
}

void NativeStream::close()
{
	if (m_hFile)
	{
		CloseHandle(m_hFile);
		m_hFile = NULL;

		if (!m_replaceFileName.empty())
		{
			if (!ReplaceFile(wstots(m_replaceFileName).c_str(), wstots(m_tempFileName).c_str(), NULL, REPLACEFILE_IGNORE_MERGE_ERRORS, NULL, NULL))
			{
				const DWORD errorCode = GetLastError();
				log::error << L"Unable to replace file \"" << m_replaceFileName << L"\"; error code " << int32_t(errorCode) << Endl;
				DeleteFile(wstots(m_tempFileName).c_str());
			}
		}
	}
}

bool NativeStream::canRead() const
{
	return m_hFile != 0 && (m_mode & File::FmRead) == File::FmRead;
}

bool NativeStream::canWrite() const
{
	return m_hFile != 0 && ((m_mode & File::FmWrite) == File::FmWrite || (m_mode & File::FmAppend) == File::FmAppend);
}

bool NativeStream::canSeek() const
{
	return m_hFile != 0;
}

int64_t NativeStream::tell() const
{
	if (m_hFile == 0)
		return 0;

	LARGE_INTEGER position = {};
	if (!SetFilePointerEx(m_hFile, LARGE_INTEGER{}, &position, FILE_CURRENT))
		return -1;

	return position.QuadPart;
}

int64_t NativeStream::available() const
{
	if ((m_mode & File::FmRead) == File::FmRead && m_fileSize == 0)
	{
		LARGE_INTEGER fileSize = {};
		GetFileSizeEx(m_hFile, &fileSize);
		m_fileSize = (size_t)fileSize.QuadPart;
	}

	return m_hFile != 0 ? ((int64_t)m_fileSize - tell()) : 0;
}

int64_t NativeStream::seek(SeekOriginType origin, int64_t offset)
{
	if (m_hFile == 0)
		return 0;

	LARGE_INTEGER li;
	li.QuadPart = offset;

	const DWORD c_origins[] = { FILE_CURRENT, FILE_END, FILE_BEGIN };
	li.LowPart = SetFilePointer(m_hFile, li.LowPart, &li.HighPart, c_origins[origin]);
	if (li.LowPart == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR)
		li.QuadPart = -1;

	return li.QuadPart;
}

int64_t NativeStream::read(void* block, int64_t nbytes)
{
	if (m_hFile == 0)
		return 0;

	DWORD nread = 0;
	if (ReadFile(
		m_hFile,
		block,
		(DWORD)nbytes,
		&nread,
		NULL
	) == FALSE)
		return 0;

	T_ASSERT(nread <= nbytes);
	return int64_t(nread);
}

int64_t NativeStream::write(const void* block, int64_t nbytes)
{
	if (m_hFile == 0)
		return 0;

	DWORD nwritten = 0;
	if (WriteFile(
		m_hFile,
		block,
		(DWORD)nbytes,
		&nwritten,
		NULL
	) == FALSE)
		return 0;

	return int64_t(nwritten);
}

void NativeStream::flush()
{
#if 0
	if (m_hFile != 0)
		FlushFileBuffers(m_hFile);
#endif
}

}

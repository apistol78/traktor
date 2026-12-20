/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <functional>
#include <map>
#include "Core/Guid.h"
#include "Core/Timer/Timer.h"
#include "Net/Http/HttpServer.h"

// import/export mechanism.
#undef T_DLLCLASS
#if defined(T_WEBBER_EXPORT)
#	define T_DLLCLASS T_DLLEXPORT
#else
#	define T_DLLCLASS T_DLLIMPORT
#endif

namespace traktor::html
{

class Document;

}

namespace traktor::wbr
{

class IApplication;

/*! HTTP request listener serving one application instance per session.
 * \ingroup Webber
 *
 * Client events carry the values of all inputs; the document is rebuilt and
 * changed subtrees are sent back as JSON keyed by element id. The application's
 * location is sent along so browser back and forward can navigate to it. Pages of
 * the same session show the same view; a page which missed changes gets everything.
 */
class T_DLLCLASS HttpRequestListener : public net::HttpServer::IRequestListener
{
	T_RTTI_CLASS;

public:
	explicit HttpRequestListener(
		const std::function< Ref< IApplication >() >& newapp,
		bool verbose
	);

	virtual int32_t httpClientRequest(
		net::HttpServer* server,
		const net::HttpRequest* request,
		IStream* clientStream,
		OutputStream& os,
		Ref< IStream >& outStream,
		std::map< std::wstring, std::wstring >& outHeaders,
		std::wstring& inoutSession
	) override final;

private:
	struct Session
	{
		Ref< IApplication > app;
		std::wstring revision;	//!< Identifies what is currently shown by client.
		double lastAccess;
	};

	std::function< Ref< IApplication >() > m_newapp;
	std::map< Guid, Session > m_sessions;
	Timer m_timer;
	bool m_verbose;

	/*! Find existing session, null if session is unknown. */
	Session* findSession(const std::wstring& session);

	/*! Create application in a new session; null when session limit is reached. */
	Session* createSession(std::wstring& outSession);

	Ref< html::Document > buildDocument(const Session* session) const;
};

}

// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "EditSession.h"
#include "GetTextExtentEditSession.h"
#include "TfTextLayoutSink.h"

//+---------------------------------------------------------------------------
//
// ctor
//
//----------------------------------------------------------------------------

CGetTextExtentEditSession::CGetTextExtentEditSession(CDIME* service, ITfContext* context,
    CTfTextLayoutSink* sink, ULONG generation, BOOL async)
    : CEditSessionBase(service, context), _sink(sink), _generation(generation), _async(async)
{
    // An asynchronous request can outlive the window and its original view.
    _sink->AddRef();
}

CGetTextExtentEditSession::~CGetTextExtentEditSession()
{
    if (_async) _sink->_FinishLayoutRequest(_generation);
    _sink->Release();
}

STDAPI CGetTextExtentEditSession::DoEditSession(TfEditCookie ec)
{
    return _sink->_RunLayoutSession(_pContext, ec, _generation, _async);
}

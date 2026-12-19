// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#pragma once

#include "EditSession.h"

class CDIME;
class CTfTextLayoutSink;

//////////////////////////////////////////////////////////////////////
//
//    ITfEditSession
//        CEditSessionBase
// CGetTextExtentEditSession class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// CGetTextExtentEditSession
//
//----------------------------------------------------------------------------

class CGetTextExtentEditSession : public CEditSessionBase
{
public:
    CGetTextExtentEditSession(CDIME* service, ITfContext* context, CTfTextLayoutSink* sink,
                              ULONG generation, BOOL async);
    ~CGetTextExtentEditSession() override;

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec);

private:
    CTfTextLayoutSink* _sink;
    ULONG _generation;
    BOOL _async;
};

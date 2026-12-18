// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "Globals.h"
#include "EditSession.h"
#include "DIME.h"

//+---------------------------------------------------------------------------
//
// CStartCompositinoEditSession
//
//----------------------------------------------------------------------------

class CStartCompositionEditSession : public CEditSessionBase
{
public:
    CStartCompositionEditSession(_In_ CDIME *pTextService, _In_ ITfContext *pContext) : CEditSessionBase(pTextService, pContext)
    {
    }

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec);
};

//+---------------------------------------------------------------------------
//
// ITfEditSession::DoEditSession
//
//----------------------------------------------------------------------------

STDAPI CStartCompositionEditSession::DoEditSession(TfEditCookie ec)
{
    return _pTextService->_StartCompositionAt(ec, _pContext);
}

//////////////////////////////////////////////////////////////////////
//
// CDIME class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// _StartCompositionAt
//
// Start composition in the current edit session. Word rejects nested sync
// RequestEditSession calls from inside an existing edit session.
//----------------------------------------------------------------------------

HRESULT CDIME::_StartCompositionAt(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (_IsComposing() || pContext == nullptr)
    {
        return S_OK;
    }

    // 只使用真实选区. 查询插入范围可能带上相邻字符, 插入空串也会删除选区.
    TF_SELECTION currentSelection = {};
    ULONG fetched = 0;
    HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &currentSelection, &fetched);
    if (hr != S_OK || fetched != 1 || !currentSelection.range)
    {
        return FAILED(hr) ? hr : E_FAIL;
    }

    ITfContextComposition* pContextComposition = nullptr;
    ITfComposition* pComposition = nullptr;
    BOOL selectionEmpty = FALSE;
    currentSelection.range->IsEmpty(ec, &selectionEmpty);

    if (FAILED(pContext->QueryInterface(IID_ITfContextComposition, (void **)&pContextComposition)))
    {
        hr = E_FAIL;
        goto Exit;
    }

    if (SUCCEEDED(pContextComposition->StartComposition(ec, currentSelection.range, this, &pComposition)) && (pComposition != nullptr))
    {
        _SetComposition(pComposition);

        // 有选区时保留用户的高亮, 上屏仍按选区替换. 不要改成查询回来的另一段范围.
        // 空选区把插入点维持在原来的光标上.
        if (selectionEmpty && currentSelection.range != nullptr)
        {
            TF_SELECTION tfSelection = {0};
            tfSelection.range = currentSelection.range;
            tfSelection.style.ase = TF_AE_NONE;
            tfSelection.style.fInterimChar = FALSE;
            pContext->SetSelection(ec, 1, &tfSelection);
        }
        _SaveCompositionContext(pContext);
        _OnCompositionStarted(ec, pContext);
        hr = S_OK;
    }
    else
    {
        hr = E_FAIL;
    }

Exit:
    if (currentSelection.range != nullptr)
    {
        currentSelection.range->Release();
    }

    if (pContextComposition != nullptr)
    {
        pContextComposition->Release();
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// _StartComposition
//
// this starts the new (std::nothrow) composition at the selection of the current
// focus context.
//----------------------------------------------------------------------------

void CDIME::_StartComposition(_In_ ITfContext *pContext)
{
    CStartCompositionEditSession* pStartCompositionEditSession = new (std::nothrow) CStartCompositionEditSession(this, pContext);

    if (nullptr != pStartCompositionEditSession)
    {
        HRESULT hr = S_OK;
        pContext->RequestEditSession(_tfClientId, pStartCompositionEditSession, TF_ES_SYNC | TF_ES_READWRITE, &hr);

        pStartCompositionEditSession->Release();
    }
}

//+---------------------------------------------------------------------------
//
// _SaveCompositionContext
//
// this saves the context _pComposition belongs to; we need this to clear
// text attribute in case composition has not been terminated on
// deactivation
//----------------------------------------------------------------------------

void CDIME::_SaveCompositionContext(_In_ ITfContext *pContext)
{
    if (_pContext == pContext)
    {
        return;
    }

    if (_pContext)
    {
        _pContext->Release();
        _pContext = nullptr;
    }

    pContext->AddRef();
    _pContext = pContext;
}

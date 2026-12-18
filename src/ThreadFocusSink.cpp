// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "Globals.h"
#include "DIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"

//+---------------------------------------------------------------------------
//
// ITfTextLayoutSink::OnSetThreadFocus
//
//----------------------------------------------------------------------------

STDAPI CDIME::OnSetThreadFocus()
{
    Global::ResetModifiers();
    if (_pCandidateListUIPresenter)
    {
        ITfDocumentMgr* pCandidateListDocumentMgr = nullptr;
        ITfContext* pTfContext = _pCandidateListUIPresenter->_GetContextDocument();

        if ((nullptr != pTfContext) && SUCCEEDED(pTfContext->GetDocumentMgr(&pCandidateListDocumentMgr)))
        {
            if (pCandidateListDocumentMgr == _pDocMgrLastFocused)
            {
                _pCandidateListUIPresenter->OnSetThreadFocus();
            }

            pCandidateListDocumentMgr->Release();
        }
    }

    _isThreadFocused = TRUE;
    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->ApplySettingsFromRegistryIfNeeded();
        // 切窗获焦后对齐 conversion mode, 防止系统/宿主残留的旧位与当前开关状态不一致.
        _pCompositionProcessorEngine->SyncConversionMode(_pThreadMgr);
        _pCompositionProcessorEngine->ReloadDictionariesIfVersionChanged();
    }
    if (_pStatusWindow)
    {
        _RefreshStatusWindow();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfTextLayoutSink::OnKillThreadFocus
//
//----------------------------------------------------------------------------

STDAPI CDIME::OnKillThreadFocus()
{
    Global::ResetModifiers();
    if (_pCandidateListUIPresenter)
    {
        ITfDocumentMgr* pCandidateListDocumentMgr = nullptr;
        ITfContext* pTfContext = _pCandidateListUIPresenter->_GetContextDocument();

        if ((nullptr != pTfContext) && SUCCEEDED(pTfContext->GetDocumentMgr(&pCandidateListDocumentMgr)))
        {
            if (_pDocMgrLastFocused)
            {
                _pDocMgrLastFocused->Release();
                _pDocMgrLastFocused = nullptr;
            }
            // GetDocumentMgr 已交出一份引用, 直接转给成员, 不要再 AddRef.
            _pDocMgrLastFocused = pCandidateListDocumentMgr;
        }
        _pCandidateListUIPresenter->OnKillThreadFocus();
    }

    _isThreadFocused = FALSE;
    // 切窗口时线程失焦. 组字留在旧范围上, 回来输入会多删或少删已有的字.
    _AbandonCompositionForFocusLoss();
    if (_pStatusWindow)
    {
        _RefreshStatusWindow();
    }
    return S_OK;
}

BOOL CDIME::_InitThreadFocusSink()
{
    ITfSource* pSource = nullptr;

    if (FAILED(_pThreadMgr->QueryInterface(IID_ITfSource, (void **)&pSource)))
    {
        return FALSE;
    }

    if (FAILED(pSource->AdviseSink(IID_ITfThreadFocusSink, (ITfThreadFocusSink *)this, &_dwThreadFocusSinkCookie)))
    {
        _dwThreadFocusSinkCookie = TF_INVALID_COOKIE;
        pSource->Release();
        return FALSE;
    }

    pSource->Release();

    return TRUE;
}

void CDIME::_UninitThreadFocusSink()
{
    ITfSource* pSource = nullptr;

    if (_dwThreadFocusSinkCookie == TF_INVALID_COOKIE || _pThreadMgr == nullptr)
    {
        return;
    }

    if (SUCCEEDED(_pThreadMgr->QueryInterface(IID_ITfSource, (void **)&pSource)))
    {
        pSource->UnadviseSink(_dwThreadFocusSinkCookie);
        pSource->Release();
    }

    _dwThreadFocusSinkCookie = TF_INVALID_COOKIE;
}
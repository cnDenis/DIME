// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "Globals.h"
#include "DIME.h"
#include "CompositionProcessorEngine.h"
#include "DebugLog.h"

//+---------------------------------------------------------------------------
//
// ITfCompositionSink::OnCompositionTerminated
//
// Callback for ITfCompositionSink.  The system calls this method whenever
// someone other than this service ends a composition.
//----------------------------------------------------------------------------

STDAPI CDIME::OnCompositionTerminated(TfEditCookie ecWrite, _In_ ITfComposition *pComposition)
{
    BOOL keepCandidateInput = IsCandidateListActive();
    DWORD_PTR keyLen = _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0;

    DIME_DEBUG_LOG(L"keepCandidate=%d keyLen=%llu isOurComp=%d hasPresenter=%d",
        keepCandidateInput ? 1 : 0,
        keyLen,
        (_pComposition == pComposition) ? 1 : 0,
        _pCandidateListUIPresenter ? 1 : 0);

    // 不是当前这份组字 (焦点丢失时已经摘掉, 或已经换成新的). 不要拆现在的组字和候选.
    if (_pComposition != pComposition)
    {
        DIME_DEBUG_LOG(L"branch=ignoreNotCurrent");
        return S_OK;
    }

    _pComposition->Release();
    _pComposition = nullptr;

    ITfContext* pContext = _pContext;
    if (pContext)
    {
        pContext->AddRef();
    }

    if (keepCandidateInput && pContext)
    {
        DIME_DEBUG_LOG(L"branch=keepCandidateRefresh");
        // Notepad may terminate empty composition; keep encoding in candidate window only.
        _RefreshActiveCandidateUI(ecWrite, pContext);
        pContext->Release();
        return S_OK;
    }

    DIME_DEBUG_LOG(L"branch=fullTeardown");

    _RemoveDummyCompositionForComposing(ecWrite, pComposition);

    // 宿主已经结束了这份组字, 成员指针也已摘掉. 再排队结束会话会在新组字上迟到.
    _DeleteCandidateList(FALSE, pContext);

    if (pContext)
    {
        pContext->Release();
        pContext = nullptr;
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _IsComposing
//
//----------------------------------------------------------------------------

BOOL CDIME::_IsComposing()
{
    return _pComposition != nullptr;
}

BOOL CDIME::IsCandidateListActive()
{
    if (_pCompositionProcessorEngine == nullptr)
    {
        return FALSE;
    }

    if (_pCompositionProcessorEngine->GetVirtualKeyLength() > 0)
    {
        return TRUE;
    }

    // 空缓冲的临时拼音/英文仍有模式和指示窗. 宿主结束空组字时要保留, 不要走完整拆除.
    return _pCompositionProcessorEngine->IsPinyinInput() ||
        _pCompositionProcessorEngine->IsEnglishInput();
}

//+---------------------------------------------------------------------------
//
// _SetComposition
//
//----------------------------------------------------------------------------

void CDIME::_SetComposition(_In_ ITfComposition *pComposition)
{
    _pComposition = pComposition;
}

void CDIME::_OnCompositionStarted(TfEditCookie ec, _In_ ITfContext *pContext)
{
    _ClearCompositionDisplayAttributes(ec, pContext);
}

//+---------------------------------------------------------------------------
//
// _AddComposingAndChar
//
//----------------------------------------------------------------------------

HRESULT CDIME::_AddComposingAndChar(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString)
{
    HRESULT hr = S_OK;

    ULONG fetched = 0;
    TF_SELECTION tfSelection;

    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched) != S_OK || fetched == 0)
        return S_FALSE;

    //
    // make range start to selection
    //
    ITfRange* pAheadSelection = nullptr;
    hr = pContext->GetStart(ec, &pAheadSelection);
    if (SUCCEEDED(hr))
    {
        hr = pAheadSelection->ShiftEndToRange(ec, tfSelection.range, TF_ANCHOR_START);
        if (SUCCEEDED(hr))
        {
            ITfRange* pRange = nullptr;
            BOOL exist_composing = _FindComposingRange(ec, pContext, pAheadSelection, &pRange);

            _SetInputString(ec, pContext, pRange, pstrAddString, exist_composing);

            if (pRange)
            {
                pRange->Release();
            }
        }
    }

    tfSelection.range->Release();

    if (pAheadSelection)
    {
        pAheadSelection->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _AddCharAndFinalize
//
//----------------------------------------------------------------------------

HRESULT CDIME::_AddCharAndFinalize(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString, BOOL appendAtEnd)
{
    if (pContext == nullptr || pstrAddString == nullptr || pstrAddString->Get() == nullptr ||
        pstrAddString->GetLength() == 0)
    {
        return E_FAIL;
    }

    const WCHAR* pText = pstrAddString->Get();
    LONG cch = (LONG)pstrAddString->GetLength();

    // 先写组字范围. Windows Terminal / conhost 只在组字结束时收下这段文字;
    // 写到选区上会被丢掉, 而按键已经吃掉, 命令行就一直是空的.
    if (_pComposition != nullptr)
    {
        ITfRange* pRange = nullptr;
        if (SUCCEEDED(_pComposition->GetRange(&pRange)) && pRange != nullptr)
        {
            // 默认整段替换. 有选区时组字范围盖着选中的字, 先缩到末尾会把那些字留在前面.
            // appendAtEnd 只在已经写过一段、还要再接上时使用: 候选后面的标点, 短语联想.
            // 空组字缩到末尾没有变化, 终端仍从组字范围取字.
            if (appendAtEnd)
            {
                pRange->Collapse(ec, TF_ANCHOR_END);
            }
            HRESULT hr = pRange->SetText(ec, 0, pText, cch);
            if (hr == S_OK)
            {
                pRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION sel = {};
                sel.range = pRange;
                sel.style.ase = TF_AE_NONE;
                sel.style.fInterimChar = FALSE;
                pContext->SetSelection(ec, 1, &sel);
                pRange->Release();
                return S_OK;
            }
            DIME_DEBUG_LOG(L"composition SetText hr=0x%08X", hr);
            pRange->Release();
        }
    }

    ULONG fetched = 0;
    TF_SELECTION tfSelection = {};
    HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched);
    if (hr == S_OK && fetched == 1 && tfSelection.range != nullptr)
    {
        hr = tfSelection.range->SetText(ec, 0, pText, cch);
        if (hr == S_OK)
        {
            tfSelection.range->Collapse(ec, TF_ANCHOR_END);
            pContext->SetSelection(ec, 1, &tfSelection);
            tfSelection.range->Release();
            return S_OK;
        }
        DIME_DEBUG_LOG(L"selection SetText hr=0x%08X", hr);
        tfSelection.range->Release();
    }

    // 选区不可写时, 直接在插入点插入. 仅当前面两次都没写上才走这里, 避免写两遍.
    ITfInsertAtSelection* pias = nullptr;
    hr = pContext->QueryInterface(IID_ITfInsertAtSelection, (void**)&pias);
    if (FAILED(hr) || pias == nullptr)
    {
        return FAILED(hr) ? hr : E_FAIL;
    }

    ITfRange* rangeInsert = nullptr;
    hr = pias->InsertTextAtSelection(ec, 0, pText, cch, &rangeInsert);
    pias->Release();
    if (rangeInsert != nullptr)
    {
        rangeInsert->Release();
    }
    if (FAILED(hr))
    {
        DIME_DEBUG_LOG(L"InsertTextAtSelection hr=0x%08X", hr);
    }
    return hr;
}

//+---------------------------------------------------------------------------
//
// _FindComposingRange
//
//----------------------------------------------------------------------------

BOOL CDIME::_FindComposingRange(TfEditCookie ec, _In_ ITfContext *pContext, _In_ ITfRange *pSelection, _Outptr_result_maybenull_ ITfRange **ppRange)
{
    if (ppRange == nullptr)
    {
        return FALSE;
    }

    *ppRange = nullptr;

    // find GUID_PROP_COMPOSING
    ITfProperty* pPropComp = nullptr;
    IEnumTfRanges* enumComp = nullptr;

    HRESULT hr = pContext->GetProperty(GUID_PROP_COMPOSING, &pPropComp);
    if (FAILED(hr) || pPropComp == nullptr)
    {
        return FALSE;
    }

    hr = pPropComp->EnumRanges(ec, &enumComp, pSelection);
    if (FAILED(hr) || enumComp == nullptr)
    {
        pPropComp->Release();
        return FALSE;
    }

    BOOL isCompExist = FALSE;
    VARIANT var;
    ULONG  fetched = 0;

    while (enumComp->Next(1, ppRange, &fetched) == S_OK && fetched == 1)
    {
        hr = pPropComp->GetValue(ec, *ppRange, &var);
        if (hr == S_OK)
        {
            if (var.vt == VT_I4 && var.lVal != 0)
            {
                isCompExist = TRUE;
                break;
            }
        }
        (*ppRange)->Release();
        *ppRange = nullptr;
    }

    pPropComp->Release();
    enumComp->Release();

    return isCompExist;
}

//+---------------------------------------------------------------------------
//
// _SetInputString
//
//----------------------------------------------------------------------------

HRESULT CDIME::_SetInputString(TfEditCookie ec, _In_ ITfContext *pContext, _Out_opt_ ITfRange *pRange, _In_ CStringRange *pstrAddString, BOOL exist_composing)
{
    ITfRange* pRangeInsert = nullptr;
    if (!exist_composing)
    {
        _InsertAtSelection(ec, pContext, pstrAddString, &pRangeInsert);
        if (pRangeInsert == nullptr)
        {
            return S_OK;
        }
        pRange = pRangeInsert;
    }
    if (pRange != nullptr &&
        SUCCEEDED(pRange->SetText(ec, 0, pstrAddString->Get(), (LONG)pstrAddString->GetLength())))
    {
        // 这段文字是输入法写进文档的临时文本, 取消组字时才允许清掉.
        // 写入失败不能置标志, 否则取消会清掉一段并没有临时文本的范围.
        _wroteCompositionText = TRUE;
    }

    _SetCompositionLanguage(ec, pContext);

    _SetCompositionDisplayAttributes(ec, pContext, _gaDisplayAttributeInput);

    // update the selection, we'll make it an insertion point just past
    // the inserted text.
    ITfRange* pSelection = nullptr;
    TF_SELECTION sel;

    if ((pRange != nullptr) && (pRange->Clone(&pSelection) == S_OK))
    {
        pSelection->Collapse(ec, TF_ANCHOR_END);

        sel.range = pSelection;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        pContext->SetSelection(ec, 1, &sel);
        pSelection->Release();
    }

    if (pRangeInsert)
    {
        pRangeInsert->Release();
    }


    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _InsertAtSelection
//
//----------------------------------------------------------------------------

HRESULT CDIME::_InsertAtSelection(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString, _Outptr_ ITfRange **ppCompRange)
{
    ITfRange* rangeInsert = nullptr;
    ITfInsertAtSelection* pias = nullptr;
    HRESULT hr = S_OK;

    if (ppCompRange == nullptr)
    {
        hr = E_INVALIDARG;
        goto Exit;
    }

    *ppCompRange = nullptr;

    hr = pContext->QueryInterface(IID_ITfInsertAtSelection, (void **)&pias);
    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = pias->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, pstrAddString->Get(), (LONG)pstrAddString->GetLength(), &rangeInsert);

    if ( FAILED(hr) || rangeInsert == nullptr)
    {
        rangeInsert = nullptr;
        pias->Release();
        goto Exit;
    }

    *ppCompRange = rangeInsert;
    pias->Release();
    hr = S_OK;

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _RemoveDummyCompositionForComposing
//
//----------------------------------------------------------------------------

HRESULT CDIME::_RemoveDummyCompositionForComposing(TfEditCookie ec, _In_ ITfComposition *pComposition)
{
    HRESULT hr = S_OK;

    ITfRange* pRange = nullptr;

    // 组字范围在切窗口后可能滑开, 盖住光标旁或选区里已有的字.
    // 那些字不是输入法写的, 清空范围会把它们删掉. 只抹临时文本.
    if (!_wroteCompositionText || !pComposition)
    {
        _wroteCompositionText = FALSE;
        return S_OK;
    }

    hr = pComposition->GetRange(&pRange);
    if (SUCCEEDED(hr) && pRange != nullptr)
    {
        pRange->SetText(ec, 0, nullptr, 0);
        pRange->Release();
    }

    _wroteCompositionText = FALSE;
    return hr;
}

//+---------------------------------------------------------------------------
//
// _SetCompositionLanguage
//
//----------------------------------------------------------------------------

BOOL CDIME::_SetCompositionLanguage(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;
    BOOL ret = TRUE;

    CCompositionProcessorEngine* pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;

    LANGID langidProfile = 0;
    pCompositionProcessorEngine->GetLanguageProfile(&langidProfile);

    ITfRange* pRangeComposition = nullptr;
    ITfProperty* pLanguageProperty = nullptr;

    // we need a range and the context it lives in
    if (!_pComposition)
    {
        return FALSE;
    }
    hr = _pComposition->GetRange(&pRangeComposition);
    if (FAILED(hr) || !pRangeComposition)
    {
        pRangeComposition = nullptr;
        ret = FALSE;
        goto Exit;
    }

    // get our the language property
    hr = pContext->GetProperty(GUID_PROP_LANGID, &pLanguageProperty);
    if (FAILED(hr) || !pLanguageProperty)
    {
        pLanguageProperty = nullptr;
        ret = FALSE;
        goto Exit;
    }

    VARIANT var;
    var.vt = VT_I4;   // we're going to set DWORD
    var.lVal = langidProfile; 

    hr = pLanguageProperty->SetValue(ec, pRangeComposition, &var);
    if (FAILED(hr))
    {
        ret = FALSE;
        goto Exit;
    }

Exit:
    if (pLanguageProperty)
    {
        pLanguageProperty->Release();
        pLanguageProperty = nullptr;
    }
    if (pRangeComposition)
    {
        pRangeComposition->Release();
        pRangeComposition = nullptr;
    }
    return ret;
}

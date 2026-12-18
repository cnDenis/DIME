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
// _AddCharAndFinalize
//
// 将文本写入文档并把光标移到末尾.
// 优先写组字范围以兼容 Windows Terminal / conhost 等只从组字范围取字的宿主,
// 但写入前必须确认不会覆盖组字外或宿主多包进来的原文.
// appendAtEnd 为 TRUE 时只允许在末尾追加 (候选后补标点, 短语联想).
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

    // 先取真实选区作为安全基准; GetSelection 失败时不立即返回, 后续仅尝试安全的组字范围.
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    HRESULT selHr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
    BOOL hasSelection = (selHr == S_OK && fetched == 1 && selection.range != nullptr);
    if (!hasSelection && selection.range != nullptr)
    {
        selection.range->Release();
        selection.range = nullptr;
    }

    // 终端从组字范围取字; 但非终端宿主有时会把相邻原文包进组字范围.
    // 仅当组字范围确认安全时才把 target 切到 composition, 否则只写 selection.range.
    ITfRange* composition = nullptr;
    ITfRange* target = selection.range;
    if (_pComposition && SUCCEEDED(_pComposition->GetRange(&composition)) && composition)
    {
        BOOL empty = FALSE;
        if (hasSelection)
        {
            LONG start = 0, end = 0;
            HRESULT startHr = composition->CompareStart(ec, selection.range, TF_ANCHOR_START, &start);
            HRESULT endHr = composition->CompareEnd(ec, selection.range, TF_ANCHOR_END, &end);
            BOOL selectionEmpty = FALSE;
            if (startHr == S_OK && endHr == S_OK)
            {
                // 正常可比较宿主: 整段替换要求起止与选区完全一致; 追加只要求末端对齐.
                if (end == 0 && (appendAtEnd || start == 0))
                {
                    target = composition;
                }
            }
            else if (selection.range->IsEmpty(ec, &selectionEmpty) == S_OK && selectionEmpty &&
                     (appendAtEnd || (composition->IsEmpty(ec, &empty) == S_OK && empty)) &&
                     (startHr != S_OK || start == 0) && (endHr != S_OK || end == 0))
            {
                // 部分终端无法比较范围: 选区为空时, 允许写空组字, 或 appendAtEnd 折叠到末尾后追加
                // (例如先写候选再补标点时, 组字已含候选非空, 但折叠到末尾不会覆盖原文).
                target = composition;
            }
        }
        else if (appendAtEnd || (composition->IsEmpty(ec, &empty) == S_OK && empty))
        {
            // GetSelection 暂时拿不到时 (如终端切窗格), 只允许写空组字或折叠到末尾追加.
            target = composition;
        }
    }

    HRESULT hr = E_FAIL;
    if (target != nullptr)
    {
        // 追加标点或联想词时不允许覆盖任何文字. 折叠失败就停止写入.
        hr = appendAtEnd ? target->Collapse(ec, TF_ANCHOR_END) : S_OK;
        if (hr == S_OK)
        {
            hr = target->SetText(ec, 0, pText, cch);
        }

        // 组字范围写入失败时, 回退到真实选区 (appendAtEnd 同样必须先折叠成功).
        if (hr != S_OK && target == composition && selection.range != nullptr)
        {
            target = selection.range;
            hr = appendAtEnd ? target->Collapse(ec, TF_ANCHOR_END) : S_OK;
            if (hr == S_OK)
            {
                hr = target->SetText(ec, 0, pText, cch);
            }
        }

        // 写入成功后把光标收拢到新文本末尾.
        if (hr == S_OK && target->Collapse(ec, TF_ANCHOR_END) == S_OK)
        {
            TF_SELECTION caret = {};
            caret.range = target;
            caret.style.ase = TF_AE_NONE;
            pContext->SetSelection(ec, 1, &caret);
        }
    }

    if (composition)
    {
        composition->Release();
    }
    if (selection.range)
    {
        selection.range->Release();
    }

    return hr == S_OK ? S_OK : (FAILED(hr) ? hr : E_FAIL);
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

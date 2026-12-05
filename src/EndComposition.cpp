// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "Globals.h"
#include "EditSession.h"
#include "DIME.h"
#include "CompositionProcessorEngine.h"
#include "DebugLog.h"

//////////////////////////////////////////////////////////////////////
//
//    ITfEditSession
//        CEditSessionBase
// CEndCompositionEditSession class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// CEndCompositionEditSession
//
//----------------------------------------------------------------------------

class CEndCompositionEditSession : public CEditSessionBase
{
public:
    CEndCompositionEditSession(_In_ CDIME *pTextService, _In_ ITfContext *pContext, _In_opt_ ITfComposition *pComposition)
        : CEditSessionBase(pTextService, pContext), _pComposition(pComposition)
    {
        if (_pComposition)
        {
            _pComposition->AddRef();
        }
    }

    ~CEndCompositionEditSession()
    {
        if (_pComposition)
        {
            _pComposition->Release();
            _pComposition = nullptr;
        }
    }

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec)
    {
        _pTextService->_TerminateCompositionIfCurrent(ec, _pContext, _pComposition);
        return S_OK;
    }

private:
    ITfComposition* _pComposition;
};

class CCancelCompositionEditSession : public CEditSessionBase
{
public:
    CCancelCompositionEditSession(_In_ CDIME *pTextService, _In_ ITfContext *pContext, _In_ ITfComposition *pComposition, BOOL orphaned, BOOL clearText)
        : CEditSessionBase(pTextService, pContext), _pComposition(pComposition), _orphaned(orphaned), _clearText(clearText)
    {
        if (_pComposition)
        {
            _pComposition->AddRef();
        }
    }

    ~CCancelCompositionEditSession()
    {
        if (_pComposition)
        {
            _pComposition->Release();
            _pComposition = nullptr;
        }
    }

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec)
    {
        _pTextService->_TerminateCompositionCancel(ec, _pContext, _pComposition, _orphaned, _clearText);
        return S_OK;
    }

private:
    ITfComposition* _pComposition;
    BOOL _orphaned;
    BOOL _clearText;
};

//////////////////////////////////////////////////////////////////////
//
// CDIME class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// _TerminateComposition
//
//----------------------------------------------------------------------------

void CDIME::_TerminateComposition(TfEditCookie ec, _In_ ITfContext *pContext, BOOL isCalledFromDeactivate)
{
	isCalledFromDeactivate;

    if (_pComposition != nullptr)
    {
        // remove the display attribute from the composition range.
        _ClearCompositionDisplayAttributes(ec, pContext);

        if (FAILED(_pComposition->EndComposition(ec)))
        {
            // if we fail to EndComposition, then we need to close the reverse reading window.
            _DeleteCandidateList(TRUE, pContext);
        }

        _pComposition->Release();
        _pComposition = nullptr;

        if (_pContext)
        {
            _pContext->Release();
            _pContext = nullptr;
        }

        // 只清这份组字的模式. 组字已经没了 (或已经换成新的) 时不要动当前拼音/英文.
        _wroteCompositionText = FALSE;

        if (_pCompositionProcessorEngine)
        {
            _pCompositionProcessorEngine->SetPinyinInput(FALSE);
            _pCompositionProcessorEngine->SetEnglishInput(FALSE);
        }
    }
}

void CDIME::_TerminateCompositionIfCurrent(TfEditCookie ec, _In_ ITfContext *pContext, _In_opt_ ITfComposition *pTarget)
{
    if (pTarget == nullptr || _pComposition != pTarget)
    {
        DIME_DEBUG_LOG(L"end session stale");
        return;
    }

    _TerminateComposition(ec, pContext, TRUE);
}
//
//----------------------------------------------------------------------------

void CDIME::_EndComposition(_In_opt_ ITfContext *pContext)
{
    if (!pContext || _pComposition == nullptr)
    {
        return;
    }

    CEndCompositionEditSession *pEditSession = new (std::nothrow) CEndCompositionEditSession(this, pContext, _pComposition);
    HRESULT hr = S_OK;

    if (nullptr != pEditSession)
    {
        pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hr);
        pEditSession->Release();
    }
}

//+---------------------------------------------------------------------------
//
// _TerminateCompositionCancel
//
// 取消组字: 结束前先清空组字范围内的文本, 使文档不留未提交的输入.
//
//----------------------------------------------------------------------------

void CDIME::_TerminateCompositionCancel(TfEditCookie ec, _In_ ITfContext *pContext, _In_opt_ ITfComposition *pTarget, BOOL orphaned, BOOL clearText)
{
    // 排队之后成员已经换成别的组字, 或焦点丢失时已经摘掉. 这个 ec 属于旧上下文.
    if (pTarget == nullptr || _pComposition != pTarget)
    {
        DIME_DEBUG_LOG(L"cancel session stale orphaned=%d clearText=%d", orphaned ? 1 : 0, clearText ? 1 : 0);
        if (orphaned && pTarget != nullptr)
        {
            // 只清排队前输入法写过的临时文本. 成员标志此时已经是 FALSE, 用会话带进来的旧值.
            if (clearText)
            {
                ITfRange* pRange = nullptr;
                if (SUCCEEDED(pTarget->GetRange(&pRange)) && pRange != nullptr)
                {
                    pRange->SetText(ec, 0, L"", 0);
                    pRange->Release();
                }
            }
            if (FAILED(pTarget->EndComposition(ec)))
            {
                DIME_DEBUG_LOG(L"end abandoned composition failed");
            }
            // 这份引用原来挂在 _pComposition 上, 摘掉时没还, 这里还掉.
            pTarget->Release();
        }
        return;
    }

    if (_pComposition != nullptr)
    {
        // 只删除输入法写进文档的临时文本. 组字范围可能盖着用户原有的字.
        if (_wroteCompositionText)
        {
            ITfRange* pRange = nullptr;
            if (SUCCEEDED(_pComposition->GetRange(&pRange)) && pRange != nullptr)
            {
                pRange->SetText(ec, 0, L"", 0);
                pRange->Release();
                pRange = nullptr;
            }
        }
        _wroteCompositionText = FALSE;

        _ClearCompositionDisplayAttributes(ec, pContext);

        if (FAILED(_pComposition->EndComposition(ec)))
        {
            _DeleteCandidateList(TRUE, pContext);
        }

        _pComposition->Release();
        _pComposition = nullptr;

        if (_pContext)
        {
            _pContext->Release();
            _pContext = nullptr;
        }
    }

    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->SetPinyinInput(FALSE);
        _pCompositionProcessorEngine->SetEnglishInput(FALSE);
    }
}

//+---------------------------------------------------------------------------
//
// _CancelComposition
//
//----------------------------------------------------------------------------

BOOL CDIME::_QueueCancelComposition(_In_ ITfContext *pContext, _In_ ITfComposition *pComposition, BOOL orphaned, BOOL clearText)
{
    if (!pContext || !pComposition)
    {
        return FALSE;
    }

    CCancelCompositionEditSession *pEditSession = new (std::nothrow) CCancelCompositionEditSession(this, pContext, pComposition, orphaned, clearText);
    if (pEditSession == nullptr)
    {
        return FALSE;
    }

    HRESULT hr = S_OK;
    HRESULT hrSession = pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hr);
    pEditSession->Release();
    return SUCCEEDED(hrSession);
}

void CDIME::_CancelComposition(_In_opt_ ITfContext *pContext)
{
    if (!pContext || !_pComposition)
    {
        return;
    }

    _QueueCancelComposition(pContext, _pComposition, FALSE, FALSE);
}

//+---------------------------------------------------------------------------
//
// _AbandonCompositionForFocusLoss
//
// 焦点离开时结束组字. 输入法写过的临时文本由取消会话清掉; 没写过的范围不动, 避免删到滑进来的用户字.
//
//----------------------------------------------------------------------------

void CDIME::_AbandonCompositionForFocusLoss()
{
    BOOL hasEngineInput = _pCompositionProcessorEngine &&
        _pCompositionProcessorEngine->GetVirtualKeyLength() > 0;
    if (!_pComposition && !_pCandidateListUIPresenter && !hasEngineInput)
    {
        return;
    }

    DIME_DEBUG_LOG(L"abandon on focus loss composing=%d presenter=%d wroteText=%d",
        _pComposition ? 1 : 0,
        _pCandidateListUIPresenter ? 1 : 0,
        _wroteCompositionText ? 1 : 0);

    // 先摘掉成员再排队. 切走后立刻打字会起新组字, 迟到的会话认指针, 对不上就不清新的.
    // clearText 用摘掉之前的值: 会话执行时成员标志已经是 FALSE.
    BOOL clearText = _wroteCompositionText;
    BOOL wasPinyin = _pCompositionProcessorEngine && _pCompositionProcessorEngine->IsPinyinInput();
    ITfComposition* pOld = _pComposition;
    ITfContext* pContext = _pContext;
    _pComposition = nullptr;
    _wroteCompositionText = FALSE;
    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->SetPinyinInput(FALSE);
    }

    BOOL queued = FALSE;
    if (pOld && pContext)
    {
        queued = _QueueCancelComposition(pContext, pOld, TRUE, clearText);
    }
    if (pOld && !queued)
    {
        // 会话没排上. 指针, 临时文本标志和拼音态都放回去, 编码和候选窗还没动.
        _pComposition = pOld;
        _wroteCompositionText = clearText;
        if (_pCompositionProcessorEngine)
        {
            _pCompositionProcessorEngine->SetPinyinInput(wasPinyin);
        }
        return;
    }

    _DeleteCandidateList(TRUE, pContext);
}

//+---------------------------------------------------------------------------
//
// _DiscardStaleComposition
//
// 当前选区已经不在组字范围内. 用现有编辑会话结束旧组字, 避免再改到旧范围上的字.
//
//----------------------------------------------------------------------------

void CDIME::_DiscardStaleComposition(TfEditCookie ec, _In_ ITfContext *pContext)
{
    DIME_DEBUG_LOG(L"discard stale composition wroteText=%d", _wroteCompositionText ? 1 : 0);
    _RemoveDummyCompositionForComposing(ec, _pComposition);
    _DeleteCandidateList(FALSE, pContext);
    _TerminateComposition(ec, pContext);
}


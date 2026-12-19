// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "DIME.h"
#include "CandidateWindow.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "DIMEBaseStructure.h"
#include "Compartment.h"
#include "DebugLog.h"

//////////////////////////////////////////////////////////////////////
//
// CDIME candidate key handler methods
//
//////////////////////////////////////////////////////////////////////

const int MOVEUP_ONE = -1;
const int MOVEDOWN_ONE = 1;
const int MOVETO_TOP = 0;
const int MOVETO_BOTTOM = -1;

//+---------------------------------------------------------------------------
//
// _RefreshCandidateInputModeStatus
//
//----------------------------------------------------------------------------

void CDIME::_RefreshCandidateInputModeStatus()
{
    // When the input method is turned off (keyboard open == FALSE) while a
    // candidate window is still showing, we must hide the candidate window and
    // terminate any in-progress composition. Otherwise the candidate list stays
    // on screen even though IME input is disabled (e.g. pressing Ctrl+Space).
    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(_pThreadMgr, _tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    if (CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen) == S_OK && !isOpen)
    {
        // _DeleteCandidateList ends the candidate window AND purges the engine's
        // keystroke buffer (e.g. "ab"), so a reopened IME does not resume the
        // previously typed reading.
        DIME_DEBUG_LOG(L"_RefreshCandidateInputModeStatus ime-off -> delete candidate list + purge buffer");
        _DeleteCandidateList(TRUE, _pContext);

        if (_pComposition && _pContext)
        {
            DIME_DEBUG_LOG(L"_RefreshCandidateInputModeStatus ime-off -> cancel composition");
            _CancelComposition(_pContext);
        }
        return;
    }

    if (_pCandidateListUIPresenter)
    {
        _pCandidateListUIPresenter->_RefreshInputModeStatus();
    }
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateFinalize
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandleCandidateFinalize(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;
    DWORD_PTR candidateLen = 0;
    const WCHAR* pCandidateString = nullptr;
    CStringRange candidateString;

    if (nullptr == _pCandidateListUIPresenter)
    {
        goto NoPresenter;
    }

    candidateLen = _pCandidateListUIPresenter->_GetSelectedCandidateString(&pCandidateString);

    candidateString.Set(pCandidateString, candidateLen);

    if (candidateLen)
    {
        if (_TryApplyCmdEng(&candidateString, ec, pContext))
        {
            return S_OK;
        }
        hr = _AddCharAndFinalize(ec, pContext, &candidateString, FALSE);

        if (FAILED(hr))
        {
            return hr;
        }
    }

NoPresenter:

    _HandleComplete(ec, pContext);

    return hr;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateConvert
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandleCandidateConvert(TfEditCookie ec, _In_ ITfContext *pContext)
{
    return _HandleCandidateWorker(ec, pContext);
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateWorker
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandleCandidateWorker(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hrReturn = E_FAIL;
    DWORD_PTR candidateLen = 0;
    const WCHAR* pCandidateString = nullptr;
    BSTR pbstr = nullptr;
    CStringRange candidateString;
    CDIMEArray<CCandidateListItem> candidatePhraseList;

    if (nullptr == _pCandidateListUIPresenter)
    {
        hrReturn = S_OK;
        goto Exit;
    }

    candidateLen = _pCandidateListUIPresenter->_GetSelectedCandidateString(&pCandidateString);
    if (0 == candidateLen)
    {
        hrReturn = S_FALSE;
        goto Exit;
    }

    candidateString.Set(pCandidateString, candidateLen);

    if (_TryApplyCmdEng(&candidateString, ec, pContext))
    {
        hrReturn = S_OK;
        goto Exit;
    }

    BOOL fMakePhraseFromText = _pCompositionProcessorEngine->IsMakePhraseFromText();
    if (fMakePhraseFromText)
    {
        _pCompositionProcessorEngine->GetCandidateStringInConverted(candidateString, &candidatePhraseList);
        LCID locale = _pCompositionProcessorEngine->GetLocale();

        _pCandidateListUIPresenter->RemoveSpecificCandidateFromList(locale, candidatePhraseList, candidateString);
    }

    // We have a candidate list if candidatePhraseList.Cnt is not 0
    // If we are showing reverse conversion, use CCandidateListUIPresenter
    CANDIDATE_MODE tempCandMode = CANDIDATE_NONE;
    CCandidateListUIPresenter* pTempCandListUIPresenter = nullptr;
    if (candidatePhraseList.Count())
    {
        tempCandMode = CANDIDATE_WITH_NEXT_COMPOSITION;

        pTempCandListUIPresenter = new (std::nothrow) CCandidateListUIPresenter(this, Global::AtomCandidateWindow,
            CATEGORY_CANDIDATE,
            _pCompositionProcessorEngine->GetCandidateListIndexRange(),
            FALSE);
        if (nullptr == pTempCandListUIPresenter)
        {
            hrReturn = E_OUTOFMEMORY;
            goto Exit;
        }
    }

    // call _Start*Line for CCandidateListUIPresenter or CReadingLine
    // we don't cache the document manager object so get it from pContext.
    ITfDocumentMgr* pDocumentMgr = nullptr;
    HRESULT hrStartCandidateList = E_FAIL;
    if (pContext->GetDocumentMgr(&pDocumentMgr) == S_OK)
    {
        ITfRange* pRange = nullptr;
        if (_pComposition && _pComposition->GetRange(&pRange) == S_OK)
        {
            if (pTempCandListUIPresenter)
            {
                hrStartCandidateList = pTempCandListUIPresenter->_StartCandidateList(_tfClientId, pDocumentMgr, pContext, pRange, _pCompositionProcessorEngine->GetCandidateWindowWidth());
            } 

            pRange->Release();
        }
        pDocumentMgr->Release();
    }

    // set up candidate list if it is being shown
    if (SUCCEEDED(hrStartCandidateList))
    {
        pTempCandListUIPresenter->_SetTextColor(RGB(0, 0x80, 0), GetSysColor(COLOR_WINDOW));    // Text color is green
        pTempCandListUIPresenter->_SetFillColor((HBRUSH)(COLOR_WINDOW+1));    // Background color is window
        pTempCandListUIPresenter->_SetText(&candidatePhraseList, FALSE);
        pTempCandListUIPresenter->_PresentCandidateWindow(ec);

        // Add composing character
        hrReturn = _AddCharAndFinalize(ec, pContext, &candidateString, FALSE);

        // close candidate list
        if (_pCandidateListUIPresenter)
        {
            _pCandidateListUIPresenter->_EndCandidateList();
            _pCandidateListUIPresenter->Release();
            _pCandidateListUIPresenter = nullptr;

            _candidateMode = CANDIDATE_NONE;
            _isCandidateWithWildcard = FALSE;
        }

        if (hrReturn == S_OK)
        {
            // copy temp candidate
            _pCandidateListUIPresenter = pTempCandListUIPresenter;

            _candidateMode = tempCandMode;
            _isCandidateWithWildcard = FALSE;
        }
        else
        {
            pTempCandListUIPresenter->_EndCandidateList();
            pTempCandListUIPresenter->Release();
            pTempCandListUIPresenter = nullptr;
        }
    }
    else
    {
        if (pTempCandListUIPresenter)
        {
            pTempCandListUIPresenter->Release();
            pTempCandListUIPresenter = nullptr;
        }
        hrReturn = _HandleCandidateFinalize(ec, pContext);
    }

    if (pbstr)
    {
        SysFreeString(pbstr);
    }

Exit:
    return hrReturn;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateArrowKey
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandleCandidateArrowKey(TfEditCookie ec, _In_ ITfContext *pContext, _In_ KEYSTROKE_FUNCTION keyFunction)
{
    ec;
    pContext;

    if (!_pCandidateListUIPresenter)
    {
        return S_OK;
    }

    _pCandidateListUIPresenter->AdviseUIChangedByArrowKey(keyFunction);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateSelectByNumber
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandleCandidateSelectByNumber(TfEditCookie ec, _In_ ITfContext *pContext, _In_ UINT uCode)
{
    if (!_pCompositionProcessorEngine)
    {
        return E_FAIL;
    }

    int iSelectAsNumber = _pCompositionProcessorEngine->GetCandidateListIndexRange()->GetIndex(uCode);
    if (iSelectAsNumber == -1)
    {
        return S_FALSE;
    }

    if (_pCandidateListUIPresenter)
    {
        if (_pCandidateListUIPresenter->_SetSelectionInPage(iSelectAsNumber))
        {
            return _HandleCandidateConvert(ec, pContext);
        }
    }

    return S_FALSE;
}

//+---------------------------------------------------------------------------
//
// _HandlePhraseFinalize
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandlePhraseFinalize(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;

    DWORD phraseLen = 0;
    const WCHAR* pPhraseString = nullptr;

    phraseLen = (DWORD)_pCandidateListUIPresenter->_GetSelectedCandidateString(&pPhraseString);

    CStringRange phraseString;
    phraseString.Set(pPhraseString, phraseLen);

    if (phraseLen)
    {
        if ((hr = _AddCharAndFinalize(ec, pContext, &phraseString, TRUE)) != S_OK)
        {
            return hr;
        }
    }

    _HandleComplete(ec, pContext);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandlePhraseArrowKey
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandlePhraseArrowKey(TfEditCookie ec, _In_ ITfContext *pContext, _In_ KEYSTROKE_FUNCTION keyFunction)
{
    ec;
    pContext;

    if (!_pCandidateListUIPresenter)
    {
        return S_OK;
    }

    _pCandidateListUIPresenter->AdviseUIChangedByArrowKey(keyFunction);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandlePhraseSelectByNumber
//
//----------------------------------------------------------------------------

HRESULT CDIME::_HandlePhraseSelectByNumber(TfEditCookie ec, _In_ ITfContext *pContext, _In_ UINT uCode)
{
    if (!_pCompositionProcessorEngine)
    {
        return E_FAIL;
    }

    int iSelectAsNumber = _pCompositionProcessorEngine->GetCandidateListIndexRange()->GetIndex(uCode);
    if (iSelectAsNumber == -1)
    {
        return S_FALSE;
    }

    if (_pCandidateListUIPresenter)
    {
        if (_pCandidateListUIPresenter->_SetSelectionInPage(iSelectAsNumber))
        {
            return _HandlePhraseFinalize(ec, pContext);
        }
    }

    return S_FALSE;
}

//////////////////////////////////////////////////////////////////////
//
// CCandidateListUIPresenter class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// ctor
//
//----------------------------------------------------------------------------

CCandidateListUIPresenter::CCandidateListUIPresenter(_In_ CDIME *pTextService, ATOM atom, KEYSTROKE_CATEGORY Category, _In_ CCandidateRange *pIndexRange, BOOL hideWindow) : CTfTextLayoutSink(pTextService)
{
    _atom = atom;

    _pIndexRange = pIndexRange;

    _parentWndHandle = nullptr;
    _pCandidateWnd = nullptr;

    _Category = Category;

    _updatedFlags = 0;

    _uiElementId = (DWORD)-1;
    _isShowMode = TRUE;   // store return value from BeginUIElement
    _hideWindow = hideWindow;     // Hide window flag from [Configuration] CandidateList.Phrase.HideWindow

    _pTextService = pTextService;
    _pTextService->AddRef();
}

//+---------------------------------------------------------------------------
//
// dtor
//
//----------------------------------------------------------------------------

CCandidateListUIPresenter::~CCandidateListUIPresenter()
{
    _EndCandidateList();
    _pTextService->Release();
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::QueryInterface
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::QueryInterface(REFIID riid, _Outptr_ void **ppvObj)
{
    if (CTfTextLayoutSink::QueryInterface(riid, ppvObj) == S_OK)
    {
        return S_OK;
    }

    if (ppvObj == nullptr)
    {
        return E_INVALIDARG;
    }

    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_ITfUIElement) ||
        IsEqualIID(riid, IID_ITfCandidateListUIElement))
    {
        *ppvObj = (ITfCandidateListUIElement*)this;
    }
    else if (IsEqualIID(riid, IID_IUnknown) || 
        IsEqualIID(riid, IID_ITfCandidateListUIElementBehavior)) 
    {
        *ppvObj = (ITfCandidateListUIElementBehavior*)this;
    }
    else if (IsEqualIID(riid, __uuidof(ITfIntegratableCandidateListUIElement))) 
    {
        *ppvObj = (ITfIntegratableCandidateListUIElement*)this;
    }

    if (*ppvObj)
    {
        AddRef();
        return S_OK;
    }

    return E_NOINTERFACE;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::AddRef
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CCandidateListUIPresenter::AddRef()
{
    return CTfTextLayoutSink::AddRef();
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::Release
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CCandidateListUIPresenter::Release()
{
    return CTfTextLayoutSink::Release();
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::GetDescription
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetDescription(BSTR *pbstr)
{
    if (pbstr)
    {
        *pbstr = SysAllocString(L"Cand");
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::GetGUID
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetGUID(GUID *pguid)
{
    *pguid = Global::DIMEGuidCandUIElement;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::Show
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Show(BOOL showCandidateWindow)
{
    if (!showCandidateWindow &&
        _pCandidateWnd &&
        _pCandidateWnd->_HasEncodingLine())
    {
        DIME_DEBUG_LOG(L"Show(FALSE) ignored encodingLine=1");
        return S_OK;
    }

    DIME_DEBUG_LOG(L"Show(%d) hasWnd=%d hideWindow=%d isShowMode=%d",
        showCandidateWindow ? 1 : 0,
        _pCandidateWnd ? 1 : 0,
        _hideWindow ? 1 : 0,
        _isShowMode ? 1 : 0);

    if (showCandidateWindow)
    {
        ToShowCandidateWindow();
    }
    else
    {
        ToHideCandidateWindow();
    }
    return S_OK;
}

HRESULT CCandidateListUIPresenter::ToShowCandidateWindow()
{
    _isShowMode = TRUE;
    _PresentCandidateWindow();
    return S_OK;
}

HRESULT CCandidateListUIPresenter::ToHideCandidateWindow()
{
    if (_pCandidateWnd && _pCandidateWnd->_HasEncodingLine())
    {
        DIME_DEBUG_LOG(L"ToHide ignored encodingLine=1");
        return S_OK;
    }

    DIME_DEBUG_LOG(L"ToHide hiding wnd");

	if (_pCandidateWnd)
	{
		_pCandidateWnd->_Show(FALSE);
	}

    _updatedFlags = TF_CLUIE_SELECTION | TF_CLUIE_CURRENTPAGE;
    _UpdateUIElement();

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::IsShown
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::IsShown(BOOL *pIsShow)
{
    if (pIsShow == nullptr)
    {
        return E_INVALIDARG;
    }

    *pIsShow = (_pCandidateWnd != nullptr) ? _pCandidateWnd->_IsWindowVisible() : FALSE;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetUpdatedFlags
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetUpdatedFlags(DWORD *pdwFlags)
{
    *pdwFlags = _updatedFlags;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetDocumentMgr
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetDocumentMgr(ITfDocumentMgr **ppdim)
{
    *ppdim = nullptr;

    return E_NOTIMPL;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetCount
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetCount(UINT *pCandidateCount)
{
    if (_pCandidateWnd)
    {
        *pCandidateCount = _pCandidateWnd->_GetCount();
    }
    else
    {
        *pCandidateCount = 0;
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetSelection
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetSelection(UINT *pSelectedCandidateIndex)
{
    if (_pCandidateWnd)
    {
        *pSelectedCandidateIndex = _pCandidateWnd->_GetSelection();
    }
    else
    {
        *pSelectedCandidateIndex = 0;
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetString
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetString(UINT uIndex, BSTR *pbstr)
{
    if (!_pCandidateWnd || (uIndex >= _pCandidateWnd->_GetCount()))
    {
        return E_FAIL;
    }

    DWORD candidateLen = 0;
    const WCHAR* pCandidateString = nullptr;

    candidateLen = _pCandidateWnd->_GetCandidateString(uIndex, &pCandidateString);

    *pbstr = (candidateLen == 0) ? nullptr : SysAllocStringLen(pCandidateString, candidateLen);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetPageIndex
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetPageIndex(UINT *pIndex, UINT uSize, UINT *puPageCnt)
{
    if (!_pCandidateWnd)
    {
        if (pIndex)
        {
            *pIndex = 0;
        }
        *puPageCnt = 0;
        return S_OK;
    }
    return _pCandidateWnd->_GetPageIndex(pIndex, uSize, puPageCnt);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::SetPageIndex
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetPageIndex(UINT *pIndex, UINT uPageCnt)
{
    if (!_pCandidateWnd)
    {
        return E_FAIL;
    }
    return _pCandidateWnd->_SetPageIndex(pIndex, uPageCnt);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetCurrentPage
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetCurrentPage(UINT *puPage)
{
    if (!_pCandidateWnd)
    {
        *puPage = 0;
        return S_OK;
    }
    return _pCandidateWnd->_GetCurrentPage(puPage);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::SetSelection
// It is related of the mouse clicking behavior upon the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetSelection(UINT nIndex)
{
    if (_pCandidateWnd)
    {
        _pCandidateWnd->_SetSelection(nIndex);
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::Finalize
// It is related of the mouse clicking behavior upon the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Finalize(void)
{
    _CandidateChangeNotification(CAND_ITEM_SELECT);
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::Abort
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Abort(void)
{
    return E_NOTIMPL;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::SetIntegrationStyle
// To show candidateNumbers on the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetIntegrationStyle(GUID guidIntegrationStyle)
{
    return (guidIntegrationStyle == GUID_INTEGRATIONSTYLE_SEARCHBOX) ? S_OK : E_NOTIMPL;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::GetSelectionStyle
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetSelectionStyle(_Out_ TfIntegratableCandidateListSelectionStyle *ptfSelectionStyle)
{
    *ptfSelectionStyle = STYLE_ACTIVE_SELECTION;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::OnKeyDown
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::OnKeyDown(_In_ WPARAM wParam, _In_ LPARAM lParam, _Out_ BOOL *pIsEaten)
{
    wParam;
    lParam;

    *pIsEaten = TRUE;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::ShowCandidateNumbers
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::ShowCandidateNumbers(_Out_ BOOL *pIsShow)
{
    *pIsShow = TRUE;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::FinalizeExactCompositionString
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::FinalizeExactCompositionString()
{
    return E_NOTIMPL;
}


//+---------------------------------------------------------------------------
//
// _StartCandidateList
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_StartCandidateList(TfClientId tfClientId, _In_ ITfDocumentMgr *pDocumentMgr, _In_ ITfContext *pContextDocument, _In_opt_ ITfRange *pRangeComposition, UINT wndWidth)
{
	pDocumentMgr;tfClientId;

    HRESULT hr = E_FAIL;

    _focusLost = false;
    _hasPositioned = false;
    if (FAILED(_StartLayout(pContextDocument, pRangeComposition)))
    {
        goto Exit;
    }

    BeginUIElement();

    // Position only after the first content update establishes the window size.
    hr = MakeCandidateWindow(pContextDocument, wndWidth);

Exit:
    if (SUCCEEDED(hr))
    {
        DIME_DEBUG_LOG(L"StartCandidateList OK hasWnd=%d", _pCandidateWnd ? 1 : 0);
    }
    else
    {
        BOOL keepLayout = (_pTextService && _pTextService->IsCandidateListActive());
        DIME_WARNING_LOG(L"StartCandidateList FAIL hr=0x%08X keepLayout=%d", hr, keepLayout ? 1 : 0);
        if (keepLayout)
        {
            _EndLayout();
        }
        else
        {
            _EndCandidateList();
        }
    }
    return hr;
}

//+---------------------------------------------------------------------------
//
// _EndCandidateList
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_EndCandidateList()
{
    DIME_DEBUG_LOG(L"EndCandidateList hasWnd=%d", _pCandidateWnd ? 1 : 0);

    _showWhenPositioned = false;
    _hasPositioned = false;
    EndUIElement();
    _uiElementId = (DWORD)-1;

    DisposeCandidateWindow();

    _EndLayout();
}

//+---------------------------------------------------------------------------
//
// _SetText
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_EnsureCandidateWindowVisible()
{
    if (_isShowMode && _pCandidateWnd && !_pCandidateWnd->_IsWindowVisible())
    {
        _PresentCandidateWindow();
    }
}

void CCandidateListUIPresenter::_PresentCandidateWindow(TfEditCookie ec)
{
    if (!_pCandidateWnd || !_isShowMode || _focusLost || !_pCandidateWnd->_HasEncodingLine()) return;
    if (_hideWindow)
    {
        _showWhenPositioned = false;
        _pCandidateWnd->_Show(FALSE);
        return;
    }

    // A layout read can re-enter TSF and end this candidate list.
    AddRef();
    const bool visible = _pCandidateWnd->_IsWindowVisible() != FALSE;
    _showWhenPositioned = !visible;
    {
        DIME_CANDIDATE_TIMER(L"position");
        if (ec == TF_INVALID_EDIT_COOKIE)
        {
            _RequestLayout(FALSE); // focus and UI callbacks have no edit cookie
        }
        else if (FAILED(_RefreshLayout(ec)))
        {
            // 先兜底显示再安排一次异步定位校正(裁剪坐标已显示时兜底回调为空操作)。
            _LayoutUnavailableNotification();
            _RequestLayout(TRUE);
        }
    }
    // A transient layout miss should not blank an already positioned window.
    if (visible && _pCandidateWnd && !_focusLost && _pCandidateWnd->_IsWindowVisible())
    {
        HWND hwnd = _pCandidateWnd->_GetWnd();
        if (hwnd) RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    }
    Release();
}

void CCandidateListUIPresenter::_SyncInputModeStatus()
{
    if (!_pCandidateWnd || !_pTextService)
    {
        return;
    }

    ITfThreadMgr* pThreadMgr = _pTextService->_GetThreadMgr();
    if (!pThreadMgr)
    {
        return;
    }

    BOOL isFullWidth = FALSE;
    BOOL isChinesePunctuation = FALSE;
    CCompartment compartmentFullWidth(pThreadMgr, _pTextService->_GetClientId(), Global::DIMEGuidCompartmentDoubleSingleByte);
    CCompartment compartmentPunctuation(pThreadMgr, _pTextService->_GetClientId(), Global::DIMEGuidCompartmentPunctuation);
    compartmentFullWidth._GetCompartmentBOOL(isFullWidth);
    compartmentPunctuation._GetCompartmentBOOL(isChinesePunctuation);
    DIME_DEBUG_LOG(L"SyncInputMode full=%d punct=%d", isFullWidth ? 1 : 0, isChinesePunctuation ? 1 : 0);
    _pCandidateWnd->_SetInputModeStatus(isFullWidth, isChinesePunctuation);

    CCompositionProcessorEngine* pEngine = _pTextService ? _pTextService->GetCompositionProcessorEngine() : nullptr;
    if (pEngine)
    {
        _pCandidateWnd->_SetOnlyCommonMode(pEngine->IsOnlyCommon());
    }
}

void CCandidateListUIPresenter::_RefreshInputModeStatus()
{
    if (!_pCandidateWnd)
    {
        return;
    }

    _SyncInputModeStatus();
    if (_isShowMode)
    {
        _pCandidateWnd->_InvalidateHeader();
    }
}

void CCandidateListUIPresenter::_RefreshCandidateContent(
    TfEditCookie ec, _In_opt_ CStringRange *pKeystrokeCode,
    _In_opt_ CDIMEArray<CCandidateListItem> *pCandidateList)
{
    if (!_pCandidateWnd)
    {
        DIME_DEBUG_LOG(L"Refresh skip noWnd keystrokeLen=%llu candidates=%u",
            pKeystrokeCode ? pKeystrokeCode->GetLength() : 0,
            pCandidateList ? pCandidateList->Count() : 0);
        return;
    }

    // 同步临时拼音 / 英文态到候选窗: 标题行 "拼" / "英", 以及拼音前缀 z.
    BOOL isPinyinMode = FALSE;
    BOOL isEnglishMode = FALSE;
    BOOL hasPinyinPrefixZ = FALSE;
    CCompositionProcessorEngine* pEngine = _pTextService ? _pTextService->GetCompositionProcessorEngine() : nullptr;
    if (pEngine)
    {
        isPinyinMode = pEngine->IsPinyinInput();
        isEnglishMode = pEngine->IsEnglishInput();
        hasPinyinPrefixZ = pEngine->HasPinyinPrefixZ();
    }
    if (_pCandidateWnd)
    {
        _pCandidateWnd->_SetPinyinMode(isPinyinMode);
        _pCandidateWnd->_SetEnglishMode(isEnglishMode);
        _pCandidateWnd->_SetPinyinPrefixZ(hasPinyinPrefixZ);
    }

    _pCandidateWnd->_ClearList();

    if (pKeystrokeCode && pKeystrokeCode->GetLength() > 0)
    {
        _pCandidateWnd->_SetKeystrokeCode(pKeystrokeCode->Get(), pKeystrokeCode->GetLength());
    }
    else
    {
        _pCandidateWnd->_SetKeystrokeCode(nullptr, 0);
    }

    if (pCandidateList && pCandidateList->Count() > 0)
    {
        AddCandidateToCandidateListUI(pCandidateList, TRUE);
    }

    if ((pKeystrokeCode && pKeystrokeCode->GetLength() > 0) ||
        (pCandidateList && pCandidateList->Count() > 0))
    {
        SetPageIndexWithScrollInfo();
    }

    {
        DIME_CANDIDATE_TIMER(L"status + layout");
        _SyncInputModeStatus();
        _pCandidateWnd->_UpdateLayout();
    }

    BOOL hasContent = (pKeystrokeCode && pKeystrokeCode->GetLength() > 0) ||
        (pCandidateList && pCandidateList->Count() > 0) ||
        isPinyinMode || isEnglishMode || hasPinyinPrefixZ;

    DIME_DEBUG_LOG(L"Refresh keystrokeLen=%llu candidates=%u hasContent=%d isShowMode=%d",
        pKeystrokeCode ? pKeystrokeCode->GetLength() : 0,
        pCandidateList ? pCandidateList->Count() : 0,
        hasContent ? 1 : 0,
        _isShowMode ? 1 : 0);

    if (!_isShowMode)
    {
        _updatedFlags = TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING |
            TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE;
        _UpdateUIElement();
    }
    else if (hasContent)
    {
        _PresentCandidateWindow(ec);
    }
    else
    {
        _showWhenPositioned = false;
        DIME_DEBUG_LOG(L"Refresh hasContent=0 -> Show(FALSE)");
        _pCandidateWnd->_Show(FALSE);
    }
}

void CCandidateListUIPresenter::_SetKeystrokeCode(_In_ CStringRange *pKeystrokeCode)
{
    if (!_pCandidateWnd)
    {
        return;
    }

    if (pKeystrokeCode && pKeystrokeCode->GetLength() > 0)
    {
        _pCandidateWnd->_SetKeystrokeCode(pKeystrokeCode->Get(), pKeystrokeCode->GetLength());
    }
    else
    {
        _pCandidateWnd->_SetKeystrokeCode(nullptr, 0);
    }

    _pCandidateWnd->_UpdateLayout();
    if (_isShowMode)
    {
        _pCandidateWnd->_InvalidateRect();
    }
}

void CCandidateListUIPresenter::_SetText(_In_ CDIMEArray<CCandidateListItem> *pCandidateList, BOOL isAddFindKeyCode)
{
    if (!_pCandidateWnd)
    {
        return;
    }
    AddCandidateToCandidateListUI(pCandidateList, isAddFindKeyCode);

    SetPageIndexWithScrollInfo();
    _pCandidateWnd->_UpdateLayout();

    if (_isShowMode)
    {
        _pCandidateWnd->_InvalidateRect();
    }
    else
    {
        _updatedFlags = TF_CLUIE_COUNT       |
            TF_CLUIE_SELECTION   |
            TF_CLUIE_STRING      |
            TF_CLUIE_PAGEINDEX   |
            TF_CLUIE_CURRENTPAGE;
        _UpdateUIElement();
    }
}

void CCandidateListUIPresenter::AddCandidateToCandidateListUI(_In_ CDIMEArray<CCandidateListItem> *pCandidateList, BOOL isAddFindKeyCode)
{
    if (!_pCandidateWnd || !pCandidateList)
    {
        return;
    }
    DIME_CANDIDATE_TIMER(L"copy");
    for (UINT index = 0; index < pCandidateList->Count(); index++)
    {
        _pCandidateWnd->_AddString(pCandidateList->GetAt(index), isAddFindKeyCode);
    }
}

void CCandidateListUIPresenter::SetPageIndexWithScrollInfo()
{
    if (!_pCandidateWnd)
    {
        return;
    }
    // 页数向上取整. 候选数恰为页大小整数倍时不能多出一个空页, 否则末页按 '=' 会把高亮钳到末项.
    // 空列表仍保留一页 {0}, 供只有编码行的窗口使用.
    if (!_pIndexRange || _pIndexRange->Count() <= 0)
    {
        return;
    }
    UINT candCntInPage = static_cast<UINT>(_pIndexRange->Count());
    _pCandidateWnd->_ResetPageIndex(candCntInPage);
    _pCandidateWnd->_SetScrollInfo(_pCandidateWnd->_GetCount(), candCntInPage);
}

//+---------------------------------------------------------------------------
//
// _ClearList
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_ClearList()
{
    if (!_pCandidateWnd)
    {
        return;
    }
    _pCandidateWnd->_ClearList();
    _pCandidateWnd->_InvalidateRect();
}

//+---------------------------------------------------------------------------
//
// _SetTextColor
// _SetFillColor
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_SetTextColor(COLORREF crColor, COLORREF crBkColor)
{
    if (_pCandidateWnd)
    {
        _pCandidateWnd->_SetTextColor(crColor, crBkColor);
    }
}

void CCandidateListUIPresenter::_SetFillColor(HBRUSH hBrush)
{
    if (_pCandidateWnd)
    {
        _pCandidateWnd->_SetFillColor(hBrush);
    }
}

//+---------------------------------------------------------------------------
//
// _GetSelectedCandidateString
//
//----------------------------------------------------------------------------

DWORD_PTR CCandidateListUIPresenter::_GetSelectedCandidateString(_Outptr_result_maybenull_ const WCHAR **ppwchCandidateString)
{
    if (!_pCandidateWnd)
    {
        if (ppwchCandidateString)
        {
            *ppwchCandidateString = nullptr;
        }
        return 0;
    }
    return _pCandidateWnd->_GetSelectedCandidateString(ppwchCandidateString);
}

//+---------------------------------------------------------------------------
//
// _MoveSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_MoveSelection(_In_ int offSet)
{
    if (!_pCandidateWnd)
    {
        return FALSE;
    }
    BOOL ret = _pCandidateWnd->_MoveSelection(offSet, TRUE);
    if (ret)
    {
        if (_isShowMode)
        {
            _pCandidateWnd->_InvalidateRect();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _SetSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_SetSelection(_In_ int selectedIndex)
{
    if (!_pCandidateWnd)
    {
        return FALSE;
    }
    BOOL ret = _pCandidateWnd->_SetSelection(selectedIndex, TRUE);
    if (ret)
    {
        if (_isShowMode)
        {
            _pCandidateWnd->_InvalidateRect();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION |
                TF_CLUIE_CURRENTPAGE;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _MovePage
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_NeedsExpandBeforePageDown(_In_ int pageOffset) const
{
    if (pageOffset <= 0 || !_pTextService || !_pCandidateWnd)
    {
        return FALSE;
    }

    CCompositionProcessorEngine *pEngine = _pTextService->GetCompositionProcessorEngine();
    if (!pEngine || !pEngine->AreCandidatesTruncated())
    {
        return FALSE;
    }

    int currentPage = 0;
    if (FAILED(_pCandidateWnd->_GetCurrentPage(&currentPage)))
    {
        return FALSE;
    }

    UINT pages = 0;
    _pCandidateWnd->_GetPageIndex(nullptr, 0, &pages);
    return static_cast<UINT>(currentPage + pageOffset) >= pages;
}

BOOL CCandidateListUIPresenter::_ExpandCandidateListIfNeeded()
{
    if (!_pTextService || !_pCandidateWnd)
    {
        return FALSE;
    }

    CCompositionProcessorEngine *pEngine = _pTextService->GetCompositionProcessorEngine();
    if (!pEngine || !pEngine->AreCandidatesTruncated())
    {
        return TRUE;
    }

    CDIMEArray<CCandidateListItem> candidateList;
    pEngine->LoadNextCandidateBatch(&candidateList);

    if (candidateList.Count() == 0)
    {
        return FALSE;
    }

    // The page size and header are unchanged. Let _MovePage invalidate the list.
    AddCandidateToCandidateListUI(&candidateList, TRUE);
    SetPageIndexWithScrollInfo();
    if (!_isShowMode)
    {
        _updatedFlags = TF_CLUIE_COUNT | TF_CLUIE_STRING | TF_CLUIE_PAGEINDEX;
        _UpdateUIElement();
    }
    return TRUE;
}

BOOL CCandidateListUIPresenter::_MovePage(_In_ int offSet)
{
    if (!_pCandidateWnd)
    {
        return FALSE;
    }
    if (_NeedsExpandBeforePageDown(offSet))
    {
        if (!_ExpandCandidateListIfNeeded())
        {
            return FALSE;
        }
    }

    BOOL ret = _pCandidateWnd->_MovePage(offSet, TRUE);
    if (ret)
    {
        if (_isShowMode)
        {
            _pCandidateWnd->_InvalidateList();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION |
                TF_CLUIE_CURRENTPAGE;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _LayoutChangeNotification
//
//----------------------------------------------------------------------------

VOID CCandidateListUIPresenter::_LayoutChangeNotification(_In_ RECT *lpRect)
{
    if (!_pCandidateWnd || !lpRect || !_isShowMode || _focusLost || _hideWindow ||
        !_pCandidateWnd->_HasEncodingLine()) return;

    RECT client = {};
    POINT target = {};
    if (!_pCandidateWnd->_GetClientRect(&client) || IsRectEmpty(&client) ||
        FAILED(_pCandidateWnd->_GetWindowExtent(lpRect, &client, &target))) return;
    DIME_DEBUG_LOG(L"anchor=(%ld,%ld,%ld,%ld) candidate=(%ld,%ld) pending=%d",
        lpRect->left, lpRect->top, lpRect->right, lpRect->bottom,
        target.x, target.y, _showWhenPositioned);
    _pCandidateWnd->_Move(target.x, target.y, !_showWhenPositioned);
    _hasPositioned = true;
    if (!_showWhenPositioned || !_pCandidateWnd || _focusLost) return;
    _showWhenPositioned = false;
    HWND hwnd = _pCandidateWnd->_GetWnd();
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    _pCandidateWnd->_Show(TRUE);
    if (hwnd) UpdateWindow(hwnd);
}

VOID CCandidateListUIPresenter::_LayoutUnavailableNotification()
{
    if (!_showWhenPositioned || !_pCandidateWnd || !_isShowMode || _focusLost || _hideWindow ||
        !_pCandidateWnd->_HasEncodingLine() || !_HasLayoutFocus()) return;

    // 兜底显示原则: 位置有偏差仍可继续选词, 完全不显示会直接中断输入。
    // 已有历史定位时沿用原位置; 首次定位失败则贴近当前焦点/前台窗口底部(或鼠标位置)并钳制进工作区。
    RECT client = {};
    if (!_pCandidateWnd->_GetClientRect(&client) || IsRectEmpty(&client)) return;

    if (!_hasPositioned)
    {
        RECT anchor = {};
        HWND hostWnd = GetFocus();
        if (!hostWnd) hostWnd = GetForegroundWindow();
        if (hostWnd && GetWindowRect(hostWnd, &anchor) && !IsRectEmpty(&anchor))
        {
            const LONG height = anchor.bottom - anchor.top;
            anchor.top = anchor.bottom - min(height, 40L);
            anchor.right = anchor.left + 1;
        }
        else
        {
            POINT pt = {};
            GetCursorPos(&pt);
            anchor = {pt.x, pt.y, pt.x + 1, pt.y + 1};
        }
        POINT target = {};
        if (SUCCEEDED(_pCandidateWnd->_GetWindowExtent(&anchor, &client, &target)))
        {
            _pCandidateWnd->_Move(target.x, target.y, FALSE);
        }
    }

    DIME_DEBUG_LOG(L"LayoutUnavailable -> fallback show hasPositioned=%d", _hasPositioned ? 1 : 0);
    _showWhenPositioned = false;
    HWND hwnd = _pCandidateWnd->_GetWnd();
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    _pCandidateWnd->_Show(TRUE);
    if (hwnd) UpdateWindow(hwnd);
}

//+---------------------------------------------------------------------------
//
// _LayoutDestroyNotification
//
//----------------------------------------------------------------------------

VOID CCandidateListUIPresenter::_LayoutDestroyNotification()
{
    DIME_DEBUG_LOG(L"LayoutDestroy ignored hasWnd=%d encodingLine=%d",
        _pCandidateWnd ? 1 : 0,
        (_pCandidateWnd && _pCandidateWnd->_HasEncodingLine()) ? 1 : 0);
    // TF_LC_DESTROY may fire for empty composition anchors; do not tear down the candidate window.
}

//+---------------------------------------------------------------------------
//
// _CandidateChangeNotifiction
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_CandidateChangeNotification(_In_ enum CANDWND_ACTION action)
{
    HRESULT hr = E_FAIL;

    TfClientId tfClientId = _pTextService->_GetClientId();
    ITfThreadMgr* pThreadMgr = nullptr;
    ITfDocumentMgr* pDocumentMgr = nullptr;
    ITfContext* pContext = nullptr;

    _KEYSTROKE_STATE KeyState;
    KeyState.Category = _Category;
    KeyState.Function = FUNCTION_FINALIZE_CANDIDATELIST;

    if (CAND_BEFORE_PAGE_DOWN == action)
    {
        if (_NeedsExpandBeforePageDown(1))
        {
            _ExpandCandidateListIfNeeded();
        }
        hr = S_OK;
        goto Exit;
    }

    if (CAND_ITEM_SELECT != action)
    {
        goto Exit;
    }

    pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr == pThreadMgr)
    {
        goto Exit;
    }

    hr = pThreadMgr->GetFocus(&pDocumentMgr);
    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = pDocumentMgr->GetTop(&pContext);
    if (FAILED(hr))
    {
        pDocumentMgr->Release();
        goto Exit;
    }

    CKeyHandlerEditSession *pEditSession = new (std::nothrow) CKeyHandlerEditSession(_pTextService, pContext, 0, 0, KeyState);
    if (nullptr != pEditSession)
    {
        HRESULT hrSession = S_OK;
        hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
        if (hrSession == TF_E_SYNCHRONOUS || hrSession == TS_E_READONLY)
        {
            hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
        }
        pEditSession->Release();
    }

    pContext->Release();
    pDocumentMgr->Release();

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _CandWndCallback
//
//----------------------------------------------------------------------------

// static
HRESULT CCandidateListUIPresenter::_CandWndCallback(_In_ void *pv, _In_ enum CANDWND_ACTION action)
{
    CCandidateListUIPresenter* fakeThis = (CCandidateListUIPresenter*)pv;

    return fakeThis->_CandidateChangeNotification(action);
}

//+---------------------------------------------------------------------------
//
// _UpdateUIElement
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_UpdateUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr* pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr == pThreadMgr)
    {
        return S_OK;
    }

    ITfUIElementMgr* pUIElementMgr = nullptr;

    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    if (hr == S_OK)
    {
        pUIElementMgr->UpdateUIElement(_uiElementId);
        pUIElementMgr->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// OnSetThreadFocus
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::OnSetThreadFocus()
{
    _focusLost = false;
    if (!_isShowMode || !_pTextService || !_pTextService->IsCandidateListActive())
    {
        return S_OK;
    }

    CCompositionProcessorEngine *pEngine = _pTextService->GetCompositionProcessorEngine();
    if (!pEngine)
    {
        return S_OK;
    }

    DWORD_PTR keyLen = pEngine->GetVirtualKeyLength();
    // 临时拼音/英文允许缓冲为空, 只显示标题行. 切走时窗口已被隐藏, 切回仍要恢复.
    BOOL keepEmptyMode = (keyLen == 0) && (pEngine->IsPinyinInput() || pEngine->IsEnglishInput());
    if (keyLen == 0 && !keepEmptyMode)
    {
        return S_OK;
    }

    CDIMEArray<CCandidateListItem> candidateList;
    CStringRange keystroke;
    if (keyLen > 0)
    {
        pEngine->GetCandidateList(&candidateList, TRUE, FALSE);
        keystroke.Set(pEngine->GetKeystrokeBuffer()->Get(), keyLen);
    }

    _RefreshCandidateContent(TF_INVALID_EDIT_COOKIE,
        &keystroke,
        candidateList.Count() > 0 ? &candidateList : nullptr);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// OnKillThreadFocus
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::OnKillThreadFocus()
{
    _focusLost = true;
    _showWhenPositioned = false;
    _InvalidateLayoutRequests();
    BOOL active = (_pTextService && _pTextService->IsCandidateListActive());
    DIME_DEBUG_LOG(L"OnKillThreadFocus isShowMode=%d active=%d", _isShowMode ? 1 : 0, active ? 1 : 0);
    if (_pCandidateWnd)
    {
        // 切换程序时须隐藏窗口; 不走 Show(FALSE), 避免编码行保护拦截.
        _pCandidateWnd->_Show(FALSE);
    }
    return S_OK;
}

void CCandidateListUIPresenter::RemoveSpecificCandidateFromList(_In_ LCID Locale, _Inout_ CDIMEArray<CCandidateListItem> &candidateList, _In_ CStringRange &candidateString)
{
    for (UINT index = 0; index < candidateList.Count();)
    {
        CCandidateListItem* pLI = candidateList.GetAt(index);

        if (CStringRange::Compare(Locale, &candidateString, &pLI->_ItemString) == CSTR_EQUAL)
        {
            candidateList.RemoveAt(index);
            continue;
        }

        index++;
    }
}

void CCandidateListUIPresenter::AdviseUIChangedByArrowKey(_In_ KEYSTROKE_FUNCTION arrowKey)
{
    switch (arrowKey)
    {
    // Arrow-key (Up/Down) selection movement is disabled; candidates are
    // chosen by number keys. Paging via '-' / '=' is kept below.
    case FUNCTION_MOVE_PAGE_UP:
        {
            _MovePage(MOVEUP_ONE);
            break;
        }
    case FUNCTION_MOVE_PAGE_DOWN:
        {
            _MovePage(MOVEDOWN_ONE);
            break;
        }
    default:
        break;
    }
}

HRESULT CCandidateListUIPresenter::BeginUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr* pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr ==pThreadMgr)
    {
        hr = E_FAIL;
        goto Exit;
    }

    ITfUIElementMgr* pUIElementMgr = nullptr;
    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    if (hr == S_OK)
    {
        pUIElementMgr->BeginUIElement(this, &_isShowMode, &_uiElementId);
        pUIElementMgr->Release();
    }

Exit:
    return hr;
}

HRESULT CCandidateListUIPresenter::EndUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr* pThreadMgr = _pTextService->_GetThreadMgr();
    if ((nullptr == pThreadMgr) || (-1 == _uiElementId))
    {
        hr = E_FAIL;
        goto Exit;
    }

    ITfUIElementMgr* pUIElementMgr = nullptr;
    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    if (hr == S_OK)
    {
        pUIElementMgr->EndUIElement(_uiElementId);
        pUIElementMgr->Release();
    }

Exit:
    return hr;
}

HRESULT CCandidateListUIPresenter::MakeCandidateWindow(_In_ ITfContext *pContextDocument, _In_ UINT wndWidth)
{
    HRESULT hr = S_OK;

    if (nullptr != _pCandidateWnd)
    {
        return hr;
    }

    _pCandidateWnd = new (std::nothrow) CCandidateWindow(_CandWndCallback, this, _pIndexRange, _pTextService->_IsStoreAppMode());
    if (_pCandidateWnd != nullptr)
    {
        _pCandidateWnd->_SetStatusWindow(_pTextService->_GetStatusWindow());
        _pCandidateWnd->_SetTextService(_pTextService);
    }
    if (_pCandidateWnd == nullptr)
    {
        hr = E_OUTOFMEMORY;
        goto Exit;
    }

    HWND parentWndHandle = nullptr;
    ITfContextView* pView = nullptr;
    if (SUCCEEDED(pContextDocument->GetActiveView(&pView)) && pView)
    {
        pView->GetWnd(&parentWndHandle);
        pView->Release();
        pView = nullptr;
    }

    if (!_pCandidateWnd->_Create(_atom, wndWidth, parentWndHandle))
    {
        DisposeCandidateWindow();
        hr = E_OUTOFMEMORY;
        goto Exit;
    }

Exit:
    return hr;
}

void CCandidateListUIPresenter::DisposeCandidateWindow()
{
    if (nullptr == _pCandidateWnd)
    {
        return;
    }

    _pCandidateWnd->_Destroy();

    delete _pCandidateWnd;
    _pCandidateWnd = nullptr;
}
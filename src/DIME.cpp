// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "globals.h"
#include "DIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "Compartment.h"
#include "StatusWindow.h"
#include "ConfigDialog.h"
#include "DebugLog.h"

#include <vector>
#include <algorithm>

// 进程内已激活的 CDIME, 以及一个进程级前台窗口钩子.
// 钩子回调只跑在装钩线程上, 这里只抄出各状态栏 HWND 再 PostMessage,
// 由窗口所在线程自己刷新, 避免跨线程调用 CDIME.
// 装钩线程反激活而其它实例还在时, 卸掉钩子并请那些线程重新装上.
static std::vector<CDIME*> s_activeDIMEs;
static HWINEVENTHOOK s_hForeHook = nullptr;
static DWORD s_hookThreadId = 0;

static const int kMaxStatusHwnds = 64;

static int _CollectStatusHwnds(HWND* hwnds, int capacity)
{
    int count = 0;
    for (CDIME* p : s_activeDIMEs)
    {
        if (count >= capacity)
        {
            break;
        }
        if (p == nullptr)
        {
            continue;
        }
        CStatusWindow* sw = p->_GetStatusWindow();
        HWND hwnd = (sw != nullptr) ? sw->_GetWnd() : nullptr;
        if (hwnd != nullptr)
        {
            hwnds[count++] = hwnd;
        }
    }
    return count;
}

static void _PostToStatusWindows(UINT msg)
{
    HWND hwnds[kMaxStatusHwnds];
    EnterCriticalSection(&Global::CS);
    int count = _CollectStatusHwnds(hwnds, kMaxStatusHwnds);
    LeaveCriticalSection(&Global::CS);

    for (int i = 0; i < count; ++i)
    {
        PostMessage(hwnds[i], msg, 0, 0);
    }
}

static void CALLBACK _ForegroundWinEventProc(
    HWINEVENTHOOK hHook,
    DWORD event,
    HWND hwnd,
    LONG idObject,
    LONG idChild,
    DWORD idEventThread,
    DWORD dwmsEventTime)
{
    hHook; hwnd; idObject; idChild; idEventThread; dwmsEventTime;
    if (event != EVENT_SYSTEM_FOREGROUND)
    {
        return;
    }

    _PostToStatusWindows(WM_DIME_REFRESH_STATUS);
}

// 调用方已持有 Global::CS.
static void _InstallForegroundHookLocked()
{
    if (s_hForeHook != nullptr || s_activeDIMEs.empty())
    {
        return;
    }

    s_hForeHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, _ForegroundWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    s_hookThreadId = (s_hForeHook != nullptr) ? GetCurrentThreadId() : 0;
}

void DimeOnStatusHookMessage(void* textService, UINT uMsg)
{
    if (uMsg == WM_DIME_INSTALL_FOREHOOK)
    {
        EnterCriticalSection(&Global::CS);
        BOOL wasNull = (s_hForeHook == nullptr);
        _InstallForegroundHookLocked();
        BOOL installed = wasNull && (s_hForeHook != nullptr);
        LeaveCriticalSection(&Global::CS);
        if (installed)
        {
            _PostToStatusWindows(WM_DIME_REFRESH_STATUS);
        }
        return;
    }

    if (uMsg == WM_DIME_REFRESH_STATUS && textService != nullptr)
    {
        reinterpret_cast<CDIME*>(textService)->_RefreshStatusWindow();
    }
}

//+---------------------------------------------------------------------------
//
// CreateInstance
//
//----------------------------------------------------------------------------

/* static */
HRESULT CDIME::CreateInstance(_In_ IUnknown *pUnkOuter, REFIID riid, _Outptr_ void **ppvObj)
{
    CDIME* pDIME = nullptr;
    HRESULT hr = S_OK;

    if (ppvObj == nullptr)
    {
        return E_INVALIDARG;
    }

    *ppvObj = nullptr;

    if (nullptr != pUnkOuter)
    {
        return CLASS_E_NOAGGREGATION;
    }

    pDIME = new (std::nothrow) CDIME();
    if (pDIME == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    hr = pDIME->QueryInterface(riid, ppvObj);

    pDIME->Release();

    return hr;
}

//+---------------------------------------------------------------------------
//
// ctor
//
//----------------------------------------------------------------------------

CDIME::CDIME()
{
    DllAddRef();

    _pThreadMgr = nullptr;
    _tfClientId = TF_CLIENTID_NULL;
    _dwActivateFlags = 0;

    _threadMgrEventSinkCookie = TF_INVALID_COOKIE;

    _pTextEditSinkContext = nullptr;
    _textEditSinkCookie = TF_INVALID_COOKIE;

    _activeLanguageProfileNotifySinkCookie = TF_INVALID_COOKIE;

    _dwThreadFocusSinkCookie = TF_INVALID_COOKIE;

    _pCompositionProcessorEngine = nullptr;

    _pLangBarItem = nullptr;

    _pComposition = nullptr;

    _gaDisplayAttributeInput = 0;
    _gaDisplayAttributeConverted = 0;

    _candidateMode = CANDIDATE_NONE;
    _pCandidateListUIPresenter = nullptr;
    _isCandidateWithWildcard = FALSE;

    _pStatusWindow = nullptr;
    _isThreadFocused = FALSE;

    _pDocMgrLastFocused = nullptr;

    _pContext = nullptr;

    _pSIPIMEOnOffCompartment = nullptr;
    _dwSIPIMEOnOffCompartmentSinkCookie = 0;
    _msgWndHandle = nullptr;

    _refCount = 1;

    _pITfFnSearchCandidateProvider = nullptr;
}

//+---------------------------------------------------------------------------
//
// dtor
//
//----------------------------------------------------------------------------

CDIME::~CDIME()
{
    if (_pCandidateListUIPresenter)
    {
        _pCandidateListUIPresenter->_EndCandidateList();
        _pCandidateListUIPresenter->Release();
        _pCandidateListUIPresenter = nullptr;
    }
    DllRelease();
}

//+---------------------------------------------------------------------------
//
// _ResetInputForModeChange
//
//    Clears any in-progress reading / candidate list so a persistent-mode
//    toggle (Ctrl+M "only common characters") takes effect immediately and
//    does not leave a stale candidate list on screen. The keystroke buffer is
//    purged and the composition is cancelled (discarded), leaving a clean
//    slate for the next keystroke.
//
//----------------------------------------------------------------------------

void CDIME::_ResetInputForModeChange()
{
    BOOL hasInput = (_pCandidateListUIPresenter != nullptr) ||
                    (_pComposition != nullptr) ||
                    (_pCompositionProcessorEngine && _pCompositionProcessorEngine->GetVirtualKeyLength() > 0);
    if (!hasInput)
    {
        return;
    }

    DIME_DEBUG_LOG(L"_ResetInputForModeChange clearing input (presenter=%d composing=%d keyLen=%llu)",
        _pCandidateListUIPresenter ? 1 : 0,
        _pComposition ? 1 : 0,
        _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0);

    // Purge the keystroke buffer AND tear down the candidate window.
    _DeleteCandidateList(TRUE, _pContext);

    // Cancel (discard) the in-progress composition so no half-typed reading
    // remains in the document.
    if (_pComposition && _pContext)
    {
        _CancelComposition(_pContext);
    }
}

//+---------------------------------------------------------------------------
//
// _InitStatusWindow
//
//  Create the floating status bar. Failure here is non-fatal: the IME still
//  works via the language bar / hotkeys; we simply skip the floating UI.
//
//----------------------------------------------------------------------------

BOOL CDIME::_InitStatusWindow()
{
    if (_pStatusWindow != nullptr)
    {
        return TRUE;
    }

    _pStatusWindow = new (std::nothrow) CStatusWindow(_StatusWndCallback, this);
    if (_pStatusWindow == nullptr)
    {
        return FALSE;
    }

    if (!_pStatusWindow->_Create(Global::AtomStatusWindow, nullptr))
    {
        delete _pStatusWindow;
        _pStatusWindow = nullptr;
        return FALSE;
    }

    _pStatusWindow->_RestorePosition();
    _RefreshStatusWindow();
    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _UninitStatusWindow
//
//----------------------------------------------------------------------------

void CDIME::_UninitStatusWindow()
{
    if (_pStatusWindow != nullptr)
    {
        _pStatusWindow->_Show(FALSE);
        _pStatusWindow->_Destroy();
        delete _pStatusWindow;
        _pStatusWindow = nullptr;
    }
}

//+---------------------------------------------------------------------------
//
// _RefreshStatusWindow
//
//  Show the bar (and sync its state) when the IME is on and the thread has
//  focus; hide it otherwise. The three segments are toggled by the user and
//  the resulting compartment change routes back through here to repaint.
//
//----------------------------------------------------------------------------

BOOL CDIME::_IsHostForeground() const
{
    HWND hwndFG = GetForegroundWindow();
    if (hwndFG == nullptr)
        return FALSE;

    DWORD dwFGpid = 0;
    GetWindowThreadProcessId(hwndFG, &dwFGpid);
    return (dwFGpid == GetCurrentProcessId());
}

void CDIME::_RefreshStatusWindow()
{
    if (_pStatusWindow == nullptr || _pThreadMgr == nullptr)
    {
        return;
    }

    // Re-read the persisted "hide" choice on every refresh. The IME runs as one
    // CDIME instance per thread/process, each with its own status window, so a
    // hide chosen in one place only sets that instance's in-memory flag. Reading
    // the registry here keeps every other instance in sync (and survives an IME
    // restart), so the bar stays hidden no matter where it was hidden from.
    _pStatusWindow->_LoadHiddenState();
    _pStatusWindow->_LoadOpacity();

    // Respect an explicit "hide" chosen from the context menu: keep the bar
    // hidden across refreshes until the user shows it again.
    if (_pStatusWindow->_IsHiddenByUser())
    {
        _pStatusWindow->_Show(FALSE);
        return;
    }

    // TSF 尚无值时返回 S_FALSE (FAILED 为假), 须用 != S_OK 避免误判为英文态.
    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(_pThreadMgr, _tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    if (CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen) != S_OK)
    {
        _pStatusWindow->_Show(FALSE);
        return;
    }

    // No thread focus: there is no active document, so hide the free-floating
    // bar entirely.
    if (!_isThreadFocused)
    {
        _pStatusWindow->_Show(FALSE);
        return;
    }

    // Only show while THIS process is the foreground application. TSF's
    // per-thread "focus" is independent of the desktop foreground window, so
    // without this gate every process that ever activated the IME would leave
    // its bar on screen and pile up duplicates across apps.
    if (!_IsHostForeground())
    {
        _pStatusWindow->_Show(FALSE);
        return;
    }

    // IME off (English mode, e.g. Ctrl+Space): keep the bar visible but gray
    // out every icon, and auto-dim opacity as an "inactive" hint.
    if (!isOpen)
    {
        _pStatusWindow->_SetGrayed(TRUE);
        _pStatusWindow->_Show(TRUE);
        return;
    }

    BOOL isFullWidth = FALSE;
    BOOL isChinesePunctuation = FALSE;
    BOOL isOnlyCommon = FALSE;

    CCompartment CompartmentDoubleSingleByte(_pThreadMgr, _tfClientId, Global::DIMEGuidCompartmentDoubleSingleByte);
    CCompartment CompartmentPunctuation(_pThreadMgr, _tfClientId, Global::DIMEGuidCompartmentPunctuation);
    CCompartment CompartmentOnlyCommon(_pThreadMgr, _tfClientId, Global::DIMEGuidCompartmentOnlyCommon);

    CompartmentDoubleSingleByte._GetCompartmentBOOL(isFullWidth);
    CompartmentPunctuation._GetCompartmentBOOL(isChinesePunctuation);
    CompartmentOnlyCommon._GetCompartmentBOOL(isOnlyCommon);

    _pStatusWindow->_SetStates(isFullWidth, isChinesePunctuation, isOnlyCommon);
    _pStatusWindow->_SetGrayed(FALSE);
    _pStatusWindow->_Show(TRUE);
}

//+---------------------------------------------------------------------------
//
// _StatusWndCallback
//
//  Click handler from the status bar: flip the compartment for the clicked
//  segment. The compartment change propagates back through CompartmentCallback
//  -> NotifyInputModeChanged -> _RefreshStatusWindow, which repaints the bar.
//
//----------------------------------------------------------------------------

/* static */
void CDIME::_StatusWndCallback(void *pv, int item)
{
    CDIME *self = reinterpret_cast<CDIME *>(pv);
    if (self == nullptr)
    {
        return;
    }

    CCompositionProcessorEngine *eng = self->GetCompositionProcessorEngine();
    if (eng == nullptr || self->_pThreadMgr == nullptr)
    {
        return;
    }

    switch (item)
    {
    case STATUS_ITEM_FULL_HALF:
        eng->ToggleDoubleSingleByte(self->_pThreadMgr, self->_tfClientId);
        break;
    case STATUS_ITEM_PUNCTUATION:
        eng->TogglePunctuation(self->_pThreadMgr, self->_tfClientId);
        break;
    case STATUS_ITEM_ONLY_COMMON:
        eng->ToggleOnlyCommon(self->_pThreadMgr, self->_tfClientId);
        break;
    default:
        break;
    }
}

//+---------------------------------------------------------------------------
//
// QueryInterface
//
//----------------------------------------------------------------------------

STDAPI CDIME::QueryInterface(REFIID riid, _Outptr_ void **ppvObj)
{
    if (ppvObj == nullptr)
    {
        return E_INVALIDARG;
    }

    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor))
    {
        *ppvObj = (ITfTextInputProcessor *)this;
    }
    else if (IsEqualIID(riid, IID_ITfTextInputProcessorEx))
    {
        *ppvObj = (ITfTextInputProcessorEx *)this;
    }
    else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink))
    {
        *ppvObj = (ITfThreadMgrEventSink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfTextEditSink))
    {
        *ppvObj = (ITfTextEditSink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfKeyEventSink))
    {
        *ppvObj = (ITfKeyEventSink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfActiveLanguageProfileNotifySink))
    {
        *ppvObj = (ITfActiveLanguageProfileNotifySink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfCompositionSink))
    {
        *ppvObj = (ITfCompositionSink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider))
    {
        *ppvObj = (ITfDisplayAttributeProvider *)this;
    }
    else if (IsEqualIID(riid, IID_ITfThreadFocusSink))
    {
        *ppvObj = (ITfThreadFocusSink *)this;
    }
    else if (IsEqualIID(riid, IID_ITfFunctionProvider))
    {
        *ppvObj = (ITfFunctionProvider *)this;
    }
    else if (IsEqualIID(riid, IID_ITfFnConfigure))
    {
        *ppvObj = (ITfFnConfigure *)this;
    }
    else if (IsEqualIID(riid, IID_ITfFunction))
    {
        *ppvObj = (ITfFunction *)(ITfFnConfigure *)this;
    }
    else if (IsEqualIID(riid, IID_ITfFnGetPreferredTouchKeyboardLayout))
    {
        *ppvObj = (ITfFnGetPreferredTouchKeyboardLayout *)this;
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
// AddRef
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CDIME::AddRef()
{
    return ++_refCount;
}

//+---------------------------------------------------------------------------
//
// Release
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CDIME::Release()
{
    LONG cr = --_refCount;

    assert(_refCount >= 0);

    if (_refCount == 0)
    {
        delete this;
    }

    return cr;
}

//+---------------------------------------------------------------------------
//
// ITfTextInputProcessorEx::ActivateEx
//
//----------------------------------------------------------------------------

STDAPI CDIME::ActivateEx(ITfThreadMgr *pThreadMgr, TfClientId tfClientId, DWORD dwFlags)
{
    _pThreadMgr = pThreadMgr;
    _pThreadMgr->AddRef();

    _tfClientId = tfClientId;
    _dwActivateFlags = dwFlags;

    if (!_InitThreadMgrEventSink())
    {
        goto ExitError;
    }

    ITfDocumentMgr* pDocMgrFocus = nullptr;
    if (SUCCEEDED(_pThreadMgr->GetFocus(&pDocMgrFocus)) && (pDocMgrFocus != nullptr))
    {
        _InitTextEditSink(pDocMgrFocus);
        pDocMgrFocus->Release();
    }

    if (!_InitKeyEventSink())
    {
        goto ExitError;
    }

    if (!_InitActiveLanguageProfileNotifySink())
    {
        goto ExitError;
    }

    if (!_InitThreadFocusSink())
    {
        goto ExitError;
    }

    if (!_InitDisplayAttributeGuidAtom())
    {
        goto ExitError;
    }

    if (!_InitFunctionProviderSink())
    {
        goto ExitError;
    }

    if (!_AddTextProcessorEngine())
    {
        goto ExitError;
    }

    // Floating status bar (non-fatal if it fails to create).
    _isThreadFocused = TRUE;
    _InitStatusWindow();

    // 登记本实例. 进程里还没有前台钩子时, 由本线程装上.
    EnterCriticalSection(&Global::CS);
    s_activeDIMEs.push_back(this);
    _InstallForegroundHookLocked();
    LeaveCriticalSection(&Global::CS);

    return S_OK;

ExitError:
    Deactivate();
    return E_FAIL;
}

//+---------------------------------------------------------------------------
//
// ITfTextInputProcessorEx::Deactivate
//
//----------------------------------------------------------------------------

STDAPI CDIME::Deactivate()
{
    // ActivateEx 失败时会自己调用一次. 宿主再调, 或对未激活对象调用, 直接返回.
    if (_pThreadMgr == nullptr)
    {
        return S_OK;
    }

    // 从列表摘掉自己. 最后一个实例卸钩; 装钩线程先走而其它实例还在时,
    // 卸钩并把重新装钩的请求投递给其余状态栏.
    HWND rehomeHwnds[kMaxStatusHwnds];
    int rehomeCount = 0;
    HWINEVENTHOOK hHookToUnhook = nullptr;
    EnterCriticalSection(&Global::CS);
    auto it = std::find(s_activeDIMEs.begin(), s_activeDIMEs.end(), this);
    if (it != s_activeDIMEs.end())
    {
        s_activeDIMEs.erase(it);
    }
    BOOL ownedHook = (s_hForeHook != nullptr && s_hookThreadId == GetCurrentThreadId());
    if (s_hForeHook != nullptr && (s_activeDIMEs.empty() || ownedHook))
    {
        hHookToUnhook = s_hForeHook;
        s_hForeHook = nullptr;
        s_hookThreadId = 0;
        if (!s_activeDIMEs.empty())
        {
            rehomeCount = _CollectStatusHwnds(rehomeHwnds, kMaxStatusHwnds);
        }
    }
    LeaveCriticalSection(&Global::CS);
    if (hHookToUnhook != nullptr)
    {
        UnhookWinEvent(hHookToUnhook);
    }
    for (int i = 0; i < rehomeCount; ++i)
    {
        PostMessage(rehomeHwnds[i], WM_DIME_INSTALL_FOREHOOK, 0, 0);
    }

    // 先卸掉文本编辑 sink, 停用后不再收到 OnEndEdit, 并解开和 context 的引用环.
    _InitTextEditSink(nullptr);

    _UninitStatusWindow();

    ITfContext* pContext = _pContext;
    if (pContext)
    {
        pContext->AddRef();
        _EndComposition(pContext);
    }

    if (_pCandidateListUIPresenter)
    {
        _pCandidateListUIPresenter->_EndCandidateList();
        _pCandidateListUIPresenter->Release();
        _pCandidateListUIPresenter = nullptr;
    }

    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->SetTextService(nullptr);
        delete _pCompositionProcessorEngine;
        _pCompositionProcessorEngine = nullptr;
    }

    // Drop ownership if async TerminateComposition has not cleared it yet.
    if (_pContext)
    {
        _pContext->Release();
        _pContext = nullptr;
    }

    if (pContext)
    {
        pContext->Release();
    }

    _candidateMode = CANDIDATE_NONE;
    _isCandidateWithWildcard = FALSE;

    _UninitFunctionProviderSink();

    _UninitThreadFocusSink();

    _UninitActiveLanguageProfileNotifySink();

    _UninitKeyEventSink();

    _UninitThreadMgrEventSink();

    CCompartment CompartmentKeyboardOpen(_pThreadMgr, _tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    CompartmentKeyboardOpen._ClearCompartment();

    CCompartment CompartmentDoubleSingleByte(_pThreadMgr, _tfClientId, Global::DIMEGuidCompartmentDoubleSingleByte);
    CompartmentDoubleSingleByte._ClearCompartment();

    CCompartment CompartmentPunctuation(_pThreadMgr, _tfClientId, Global::DIMEGuidCompartmentPunctuation);
    CompartmentPunctuation._ClearCompartment();

    if (_pThreadMgr != nullptr)
    {
        _pThreadMgr->Release();
        _pThreadMgr = nullptr;
    }

    _tfClientId = TF_CLIENTID_NULL;

    if (_pDocMgrLastFocused)
    {
        _pDocMgrLastFocused->Release();
		_pDocMgrLastFocused = nullptr;
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfFunctionProvider::GetType
//
//----------------------------------------------------------------------------
HRESULT CDIME::GetType(__RPC__out GUID *pguid)
{
    HRESULT hr = E_INVALIDARG;
    if (pguid)
    {
        *pguid = Global::DIMECLSID;
        hr = S_OK;
    }
    return hr;
}

//+---------------------------------------------------------------------------
//
// ITfFunctionProvider::::GetDescription
//
//----------------------------------------------------------------------------
HRESULT CDIME::GetDescription(__RPC__deref_out_opt BSTR *pbstrDesc)
{
    HRESULT hr = E_INVALIDARG;
    if (pbstrDesc != nullptr)
    {
        *pbstrDesc = nullptr;
        hr = E_NOTIMPL;
    }
    return hr;
}

//+---------------------------------------------------------------------------
//
// ITfFunctionProvider::::GetFunction
//
//----------------------------------------------------------------------------
HRESULT CDIME::GetFunction(__RPC__in REFGUID rguid, __RPC__in REFIID riid, __RPC__deref_out_opt IUnknown **ppunk)
{
    HRESULT hr = E_NOINTERFACE;

    if ((IsEqualGUID(rguid, GUID_NULL)) 
        && (IsEqualGUID(riid, __uuidof(ITfFnSearchCandidateProvider))))
    {
        if (!_pITfFnSearchCandidateProvider)
        {
            return E_NOINTERFACE;
        }
        hr = _pITfFnSearchCandidateProvider->QueryInterface(riid, (void**)ppunk);
    }
    else if (IsEqualGUID(rguid, GUID_NULL))
    {
        hr = QueryInterface(riid, (void **)ppunk);
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// ITfFunction::GetDisplayName
//
//----------------------------------------------------------------------------
HRESULT CDIME::GetDisplayName(_Out_ BSTR *pbstrDisplayName)
{
    if (pbstrDisplayName == nullptr)
    {
        return E_INVALIDARG;
    }

    *pbstrDisplayName = SysAllocString(L"迪弥五笔设置");
    return (*pbstrDisplayName != nullptr) ? S_OK : E_OUTOFMEMORY;
}

//+---------------------------------------------------------------------------
//
// ITfFnConfigure::Show
//
// Called from Windows language settings "Options". May CoCreate a fresh,
// unactivated CDIME; the config dialog falls back to the registry then.
//----------------------------------------------------------------------------

STDAPI CDIME::Show(HWND hwndParent, LANGID langid, REFGUID rguidProfile)
{
    langid;
    rguidProfile;

    DimeShowConfigDialog(hwndParent, this);
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfFnGetPreferredTouchKeyboardLayout::GetLayout
// The tkblayout will be Optimized layout.
//----------------------------------------------------------------------------
HRESULT CDIME::GetLayout(_Out_ TKBLayoutType *ptkblayoutType, _Out_ WORD *pwPreferredLayoutId)
{
    HRESULT hr = E_INVALIDARG;
    if ((ptkblayoutType != nullptr) && (pwPreferredLayoutId != nullptr))
    {
        *ptkblayoutType = TKBLT_UNDEFINED;
        *pwPreferredLayoutId = 0;
        hr = S_OK;
    }
    return hr;
}
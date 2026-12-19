// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "TfTextLayoutSink.h"
#include "DIME.h"
#include "GetTextExtentEditSession.h"
#include "DebugLog.h"

CTfTextLayoutSink::CTfTextLayoutSink(_In_ CDIME *pTextService)
{
    _pTextService = pTextService;
    _pTextService->AddRef();

    _pRangeComposition = nullptr;
    _pContextDocument = nullptr;

    _dwCookieTextLayoutSink = TF_INVALID_COOKIE;

    _refCount = 1;

    DllAddRef();
}

CTfTextLayoutSink::~CTfTextLayoutSink()
{
    if (_pTextService)
    {
        _pTextService->Release();
    }

    DllRelease();
}

STDAPI CTfTextLayoutSink::QueryInterface(REFIID riid, _Outptr_ void **ppvObj)
{
    if (ppvObj == nullptr)
    {
        return E_INVALIDARG;
    }

    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextLayoutSink))
    {
        *ppvObj = (ITfTextLayoutSink *)this;
    }

    if (*ppvObj)
    {
        AddRef();
        return S_OK;
    }

    return E_NOINTERFACE;
}

STDAPI_(ULONG) CTfTextLayoutSink::AddRef()
{
    return ++_refCount;
}

STDAPI_(ULONG) CTfTextLayoutSink::Release()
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
// ITfTextLayoutSink::OnLayoutChange
//
//----------------------------------------------------------------------------

STDAPI CTfTextLayoutSink::OnLayoutChange(_In_ ITfContext *pContext, TfLayoutCode lcode, _In_ ITfContextView *pContextView)
{
    (void)pContextView;
    if (pContext != _pContextDocument)
    {
        return S_OK;
    }

    switch (lcode)
    {
    case TF_LC_CREATE:
    case TF_LC_CHANGE:
        // Retrieve the active view inside the read lock, never retain the event's view.
        _RequestLayout(FALSE);
        break;

    case TF_LC_DESTROY:
        _LayoutDestroyNotification();
        break;

    }
    return S_OK;
}

HRESULT CTfTextLayoutSink::_StartLayout(_In_ ITfContext *pContextDocument, _In_opt_ ITfRange *pRangeComposition)
{
    if (!pContextDocument) return E_INVALIDARG;
    if (_pContextDocument)
    {
        _EndLayout();
    }

    _pContextDocument = pContextDocument;
    _pContextDocument->AddRef();

    _pRangeComposition = pRangeComposition;
    if (_pRangeComposition) _pRangeComposition->AddRef();

    // 宿主不支持布局监听时降级运行: 仍保留按键时主动读坐标及兜底显示能力, 不阻断候选窗创建。
    const HRESULT hr = _AdviseTextLayoutSink();
    if (FAILED(hr))
    {
        _dwCookieTextLayoutSink = TF_INVALID_COOKIE;
        DIME_WARNING_LOG(L"AdviseTextLayoutSink failed hr=0x%08X, continuing without sink", hr);
    }
    return S_OK;
}

VOID CTfTextLayoutSink::_EndLayout()
{
    _InvalidateLayoutRequests();
    if (_pRangeComposition)
    {
        _pRangeComposition->Release();
        _pRangeComposition = nullptr;
    }

    if (_pContextDocument)
    {
        _UnadviseTextLayoutSink();
        _pContextDocument->Release();
        _pContextDocument = nullptr;
    }
}

HRESULT CTfTextLayoutSink::_AdviseTextLayoutSink()
{
    HRESULT hr = S_OK;
    ITfSource* pSource = nullptr;

    hr = _pContextDocument->QueryInterface(IID_ITfSource, (void **)&pSource);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = pSource->AdviseSink(IID_ITfTextLayoutSink, (ITfTextLayoutSink *)this, &_dwCookieTextLayoutSink);
    if (FAILED(hr))
    {
        pSource->Release();
        return hr;
    }

    pSource->Release();

    return hr;
}

HRESULT CTfTextLayoutSink::_UnadviseTextLayoutSink()
{
    HRESULT hr = S_OK;
    ITfSource* pSource = nullptr;

    if (nullptr == _pContextDocument || _dwCookieTextLayoutSink == TF_INVALID_COOKIE)
    {
        return S_OK;
    }

    hr = _pContextDocument->QueryInterface(IID_ITfSource, (void **)&pSource);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = pSource->UnadviseSink(_dwCookieTextLayoutSink);
    _dwCookieTextLayoutSink = TF_INVALID_COOKIE;
    if (FAILED(hr))
    {
        pSource->Release();
        return hr;
    }

    pSource->Release();

    return hr;
}

void CTfTextLayoutSink::_InvalidateLayoutRequests()
{
    ++_layoutGeneration;
    _retryPending = false;
}

void CTfTextLayoutSink::_FinishLayoutRequest(ULONG generation)
{
    if (generation == _layoutGeneration) _retryPending = false;
}

static bool HasLayoutFocus(ITfThreadMgr* threadMgr, ITfContext* context)
{
    if (!threadMgr || !context) return false;
    BOOL focused = FALSE;
    if (SUCCEEDED(threadMgr->IsThreadFocus(&focused)) && !focused) return false;
    ITfDocumentMgr* doc = nullptr;
    if (threadMgr->GetFocus(&doc) != S_OK || !doc) return false;
    ITfContext* top = nullptr;
    doc->GetTop(&top);
    doc->Release();
    const bool current = top == context;
    if (top) top->Release();
    return current;
}

bool CTfTextLayoutSink::_HasLayoutFocus() const
{
    return _pTextService && HasLayoutFocus(_pTextService->_GetThreadMgr(), _pContextDocument);
}

void CTfTextLayoutSink::_RequestLayout(BOOL async)
{
    if (!_pContextDocument || _readingLayout)
    {
        if (async && _HasLayoutFocus()) _LayoutUnavailableNotification();
        return;
    }
    if (async && _retryPending) return;
    const ULONG generation = _layoutGeneration;
    auto session = new (std::nothrow) CGetTextExtentEditSession(
        _pTextService, _pContextDocument, this, generation, async);
    if (!session)
    {
        if (async && _HasLayoutFocus()) _LayoutUnavailableNotification();
        return;
    }
    if (async) _retryPending = true;
    HRESULT result = E_FAIL;
    const DWORD flags = TF_ES_READ | (async ? TF_ES_ASYNC : TF_ES_SYNC);
    const HRESULT request = _pContextDocument->RequestEditSession(
        _pTextService->_GetClientId(), session, flags, &result);
    DIME_DEBUG_LOG(L"layout async=%d request=0x%08X result=0x%08X", async, request, result);
    session->Release();
    if (generation != _layoutGeneration) return;
    // 请求本身或会话建立失败时, 只要仍持有焦点就立即兜底显示; 同步失败再追加一次异步校正。
    if (FAILED(request) || FAILED(result))
    {
        if (_HasLayoutFocus()) _LayoutUnavailableNotification();
        if (!async) _RequestLayout(TRUE);
    }
}

HRESULT CTfTextLayoutSink::_RunLayoutSession(ITfContext* context, TfEditCookie ec, ULONG generation, BOOL async)
{
    if (generation != _layoutGeneration || context != _pContextDocument)
    {
        DIME_DEBUG_LOG(L"layout ignored stale request");
        return S_FALSE;
    }
    const HRESULT hr = _RefreshLayout(ec);
    // _RefreshLayout 在焦点/上下文失效时返回 S_FALSE, 仅在仍持有焦点但读不到坐标时返回 FAILED。
    if (async && FAILED(hr) && generation == _layoutGeneration && context == _pContextDocument)
    {
        _LayoutUnavailableNotification();
    }
    return hr;
}

static bool ReadCaret(ITfContextView* view, RECT* rect)
{
    HWND host = nullptr;
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (FAILED(view->GetWnd(&host)) || !host || !GetGUIThreadInfo(0, &info) ||
        !info.hwndFocus || !info.hwndCaret ||
        GetWindowThreadProcessId(info.hwndFocus, nullptr) != GetCurrentThreadId() ||
        (host != info.hwndFocus && !IsChild(host, info.hwndFocus)) ||
        (info.hwndCaret != info.hwndFocus && !IsChild(info.hwndFocus, info.hwndCaret)))
        return false;
    POINT origin = {};
    if (!ClientToScreen(info.hwndCaret, &origin)) return false;
    *rect = info.rcCaret;
    OffsetRect(rect, origin.x, origin.y);
    return true;
}

static HRESULT ReadTextPosition(TfEditCookie ec, ITfContext* context, ITfContextView* view,
                                ITfRange* composition, RECT* rect, bool* usedClipped)
{
    *usedClipped = false;
    RECT bounds = {};
    const bool bounded = view->GetScreenExt(&bounds) == S_OK && !IsRectEmpty(&bounds);
    auto valid = [&](const RECT& r) {
        // A caret may be zero pixels wide. Negative monitor coordinates are legal.
        return r.right >= r.left && r.bottom > r.top &&
            (!bounded || (r.right >= bounds.left && r.left <= bounds.right &&
                          r.bottom > bounds.top && r.top < bounds.bottom));
    };
    RECT clippedFallback = {};
    bool hasClipped = false;
    auto read = [&](ITfRange* range) {
        BOOL clipped = FALSE;
        *rect = {};
        if (!range) return false;
        const HRESULT hr = view->GetTextExt(ec, range, rect, &clipped);
        if (hr == S_OK && valid(*rect))
        {
            if (!clipped) return true;
            // Prefer the live selection over the composition range when both are clipped.
            clippedFallback = *rect;
            hasClipped = true;
        }
        DIME_DEBUG_LOG(L"GetTextExt rejected hr=0x%08X clipped=%d rect=(%ld,%ld,%ld,%ld)",
            hr, clipped, rect->left, rect->top, rect->right, rect->bottom);
        return false;
    };
    if (read(composition))
    {
        DIME_DEBUG_LOG(L"position source=composition");
        return S_OK;
    }

    TF_SELECTION selection = {};
    ULONG fetched = 0;
    if (context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) == S_OK &&
        fetched == 1 && selection.range)
    {
        const bool found = read(selection.range);
        selection.range->Release();
        if (found)
        {
            DIME_DEBUG_LOG(L"position source=selection");
            return S_OK;
        }
    }
    if (ReadCaret(view, rect) && valid(*rect))
    {
        DIME_DEBUG_LOG(L"position source=system caret");
        return S_OK;
    }
    if (hasClipped)
    {
        *rect = clippedFallback;
        *usedClipped = true;
        DIME_DEBUG_LOG(L"position source=clipped fallback");
        return S_OK;
    }
    DIME_DEBUG_LOG(L"position unavailable in active view");
    return E_FAIL;
}

HRESULT CTfTextLayoutSink::_RefreshLayout(TfEditCookie ec)
{
    if (!_pContextDocument || _readingLayout) return S_FALSE;
    _readingLayout = true;
    const ULONG generation = _layoutGeneration;
    ITfContext* context = _pContextDocument;
    context->AddRef();
    ITfRange* range = _pRangeComposition;
    if (range) range->AddRef();
    ITfContextView* view = nullptr;
    RECT rect = {};
    bool usedClipped = false;
    HRESULT hr = context->GetActiveView(&view);
    if (SUCCEEDED(hr))
        hr = view ? ReadTextPosition(ec, context, view, range, &rect, &usedClipped) : E_FAIL;
    if (view) view->Release();
    if (range) range->Release();
    const bool stillCurrent = generation == _layoutGeneration &&
        context == _pContextDocument &&
        HasLayoutFocus(_pTextService->_GetThreadMgr(), context);
    if (!stillCurrent)
    {
        // 焦点或上下文已切走: 无论坐标是否读到都直接忽略, 返回 S_FALSE 避免触发兜底弹出旧候选窗。
        DIME_DEBUG_LOG(L"layout ignored after focus or context change");
        hr = S_FALSE;
    }
    else if (hr == S_OK)
    {
        _LayoutChangeNotification(&rect);
        if (usedClipped) hr = E_PENDING; // Schedule one async re-check after clipped fallback.
    }
    context->Release();
    _readingLayout = false;
    return hr;
}

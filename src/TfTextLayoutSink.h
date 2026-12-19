// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#pragma once

class CDIME;

class CTfTextLayoutSink : public ITfTextLayoutSink
{
public:
    CTfTextLayoutSink(_In_ CDIME *pTextService);
    virtual ~CTfTextLayoutSink();

    // IUnknown methods
    STDMETHODIMP QueryInterface(REFIID riid, _Outptr_ void **ppvObj);
    STDMETHODIMP_(ULONG) AddRef(void);
    STDMETHODIMP_(ULONG) Release(void);

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(_In_ ITfContext *pContext, TfLayoutCode lcode, _In_ ITfContextView *pContextView);

    HRESULT _StartLayout(_In_ ITfContext *pContextDocument, _In_opt_ ITfRange *pRangeComposition);
    VOID _EndLayout();

    ITfContext* _GetContextDocument() { return _pContextDocument; }

    HRESULT _RefreshLayout(TfEditCookie ec);
    void _RequestLayout(BOOL async);
    void _InvalidateLayoutRequests();
    HRESULT _RunLayoutSession(ITfContext* context, TfEditCookie ec, ULONG generation, BOOL async);
    void _FinishLayoutRequest(ULONG generation);
    bool _HasLayoutFocus() const;

    virtual VOID _LayoutChangeNotification(_In_ RECT *lpRect) = 0;
    virtual VOID _LayoutDestroyNotification() = 0;
    virtual VOID _LayoutUnavailableNotification() {}

private:
    HRESULT _AdviseTextLayoutSink();
    HRESULT _UnadviseTextLayoutSink();

private:
    ITfRange* _pRangeComposition;
    ITfContext* _pContextDocument;
    ULONG _layoutGeneration = 1;
    bool _retryPending = false;
    bool _readingLayout = false;
    CDIME* _pTextService;
    DWORD _dwCookieTextLayoutSink;
    LONG _refCount;
};

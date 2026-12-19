// Copyright (c) Microsoft Corporation.
// Copyright (c) 2026 cnDenis
//
// SPDX-License-Identifier: MIT


#include "Private.h"
#include "Globals.h"
#include "BaseWindow.h"
#include "CandidateWindow.h"
#include "StatusWindow.h"
#include "ContextMenu.h"
#include "ConfigDialog.h"
#include "DebugLog.h"

namespace
{
struct CStatusIconCacheSlot
{
    DWORD iconResId;
    COLORREF tintColor;
    int size;           // pixel size the cached bitmap was rendered at (DPI-scaled)
    HBITMAP hBitmap;
};

CStatusIconCacheSlot g_statusIconCache[4] = {};
const DWORD g_statusIconResourceIds[4] =
{
    IME_PUNCTUATION_ON_INDEX,
    IME_PUNCTUATION_OFF_INDEX,
    IME_DOUBLE_ON_INDEX,
    IME_DOUBLE_OFF_INDEX,
};
const COLORREF g_statusIconTintColors[4] =
{
    CANDWND_ACCENT_COLOR,
    CANDWND_ACCENT_COLOR,
    CANDWND_ACCENT_COLOR,
    CANDWND_ACCENT_COLOR,
};

HBITMAP CreateTintedStatusIconBitmap(int size, DWORD iconResId, COLORREF tintColor)
{
    if (!Global::dllInstanceHandle || size <= 0)
    {
        return nullptr;
    }

    HICON hIcon = reinterpret_cast<HICON>(LoadImage(
        Global::dllInstanceHandle,
        MAKEINTRESOURCE(iconResId),
        IMAGE_ICON,
        size,
        size,
        LR_DEFAULTCOLOR));
    if (!hIcon)
    {
        return nullptr;
    }

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen)
    {
        DestroyIcon(hIcon);
        return nullptr;
    }

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    ReleaseDC(nullptr, hdcScreen);
    if (!hdcMem)
    {
        DestroyIcon(hIcon);
        return nullptr;
    }

    BITMAPINFO bitmapInfo = {0};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = size;
    bitmapInfo.bmiHeader.biHeight = -size;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;

    void* pvBits = nullptr;
    HBITMAP hBitmap = CreateDIBSection(hdcMem, &bitmapInfo, DIB_RGB_COLORS, &pvBits, nullptr, 0);
    if (!hBitmap || !pvBits)
    {
        if (hBitmap)
        {
            DeleteObject(hBitmap);
        }
        DeleteDC(hdcMem);
        DestroyIcon(hIcon);
        return nullptr;
    }

    HBITMAP hOldBitmap = (HBITMAP)SelectObject(hdcMem, hBitmap);
    PatBlt(hdcMem, 0, 0, size, size, WHITENESS);
    DrawIconEx(hdcMem, 0, 0, hIcon, size, size, 0, NULL, DI_NORMAL);

    const BYTE fgR = GetRValue(tintColor);
    const BYTE fgG = GetGValue(tintColor);
    const BYTE fgB = GetBValue(tintColor);
    DWORD* pixels = static_cast<DWORD*>(pvBits);
    for (int i = 0; i < size * size; ++i)
    {
        const BYTE b = static_cast<BYTE>(pixels[i] & 0xFF);
        const BYTE g = static_cast<BYTE>((pixels[i] >> 8) & 0xFF);
        const BYTE r = static_cast<BYTE>((pixels[i] >> 16) & 0xFF);
        if (static_cast<int>(r) + g + b < 720)
        {
            // 32-bit DIB pixels are BGRA: low byte = Blue, then Green, Red, Alpha.
            // Pack the tint in that order so the on-screen color matches tintColor.
            pixels[i] = (0xFFu << 24) | (static_cast<DWORD>(fgR) << 16) | (static_cast<DWORD>(fgG) << 8) | fgB;
        }
        else
        {
            pixels[i] = 0;
        }
    }

    SelectObject(hdcMem, hOldBitmap);
    DeleteDC(hdcMem);
    DestroyIcon(hIcon);
    return hBitmap;
}

HBITMAP GetCachedStatusIconBitmap(DWORD iconResId, COLORREF tintColor, int size)
{
    if (size <= 0)
    {
        return nullptr;
    }

    for (int i = 0; i < ARRAYSIZE(g_statusIconCache); ++i)
    {
        if (g_statusIconCache[i].iconResId == iconResId &&
            g_statusIconCache[i].tintColor == tintColor &&
            g_statusIconCache[i].size == size &&
            g_statusIconCache[i].hBitmap != nullptr)
        {
            return g_statusIconCache[i].hBitmap;
        }
    }

    for (int i = 0; i < ARRAYSIZE(g_statusIconResourceIds); ++i)
    {
        if (g_statusIconResourceIds[i] != iconResId || g_statusIconTintColors[i] != tintColor)
        {
            continue;
        }

        // Re-render if empty or the DPI-scaled size changed (e.g. moved to a
        // monitor with a different scaling).
        if (g_statusIconCache[i].hBitmap == nullptr || g_statusIconCache[i].size != size)
        {
            if (g_statusIconCache[i].hBitmap != nullptr)
            {
                DeleteObject(g_statusIconCache[i].hBitmap);
                g_statusIconCache[i].hBitmap = nullptr;
            }
            g_statusIconCache[i].iconResId = iconResId;
            g_statusIconCache[i].tintColor = tintColor;
            g_statusIconCache[i].size = size;
            g_statusIconCache[i].hBitmap = CreateTintedStatusIconBitmap(size, iconResId, tintColor);
        }

        return g_statusIconCache[i].hBitmap;
    }

    return nullptr;
}
} // namespace

//+---------------------------------------------------------------------------
//
// ctor
//
//----------------------------------------------------------------------------

CCandidateWindow::CCandidateWindow(_In_ CANDWNDCALLBACK pfnCallback, _In_ void *pv, _In_ CCandidateRange *pIndexRange, _In_ BOOL isStoreAppMode)
{
    _currentSelection = 0;

    _SetTextColor(CANDWND_ITEM_COLOR, GetSysColor(COLOR_WINDOW));    // text color is black
    _SetFillColor((HBRUSH)(COLOR_WINDOW+1));

    _pIndexRange = pIndexRange;

    _pfnCallback = pfnCallback;
    _pObj = pv;

    _pShadowWnd = nullptr;

    _cyRow = CANDWND_ROW_WIDTH;
    _iconSize = 16;   // 125% reference (DPI 120); re-scaled in _ResizeWindow()
    _cxTitle = 0;

    _wndWidth = 0;

    _dontAdjustOnEmptyItemPage = FALSE;

    _isStoreAppMode = isStoreAppMode;
    _keystrokeCodeLen = 0;
    _keystrokeCode[0] = L'\0';
    _isFullWidth = FALSE;
    _isChinesePunctuation = TRUE;
    _isPinyinMode = FALSE;
    _hasPinyinPrefixZ = FALSE;
    _isEnglishMode = FALSE;
    _isOnlyCommon = FALSE;
}

//+---------------------------------------------------------------------------
//
// dtor
//
//----------------------------------------------------------------------------

CCandidateWindow::~CCandidateWindow()
{
    _ReleaseBuffer();
    if (_iconDC) DeleteDC(_iconDC);
    if (_tagFont) DeleteObject(_tagFont);
    _DeleteShadowWnd();
}

//+---------------------------------------------------------------------------
//
// _Create
//
// CandidateWinow is the top window
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_Create(ATOM atom, _In_ UINT wndWidth, _In_opt_ HWND parentWndHandle)
{
    BOOL ret = FALSE;
    _wndWidth = wndWidth;

    ret = _CreateMainWindow(atom, parentWndHandle);
    if (FALSE == ret)
    {
        goto Exit;
    }

    ret = _CreateBackGroundShadowWindow();
    if (FALSE == ret)
    {
        goto Exit;
    }

    _UpdateMetrics();

Exit:
    return ret;
}

BOOL CCandidateWindow::_CreateMainWindow(ATOM atom, _In_opt_ HWND parentWndHandle)
{
    _SetUIWnd(this);

    if (!CBaseWindow::_Create(atom,
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        WS_POPUP,
        NULL, 0, 0, parentWndHandle))
    {
        return FALSE;
    }

    return TRUE;
}

BOOL CCandidateWindow::_CreateBackGroundShadowWindow()
{
    _pShadowWnd = new (std::nothrow) CShadowWindow(this);
    if (_pShadowWnd == nullptr)
    {
        return FALSE;
    }

    if (!_pShadowWnd->_Create(Global::AtomShadowWindow,
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        WS_DISABLED | WS_POPUP, this))
    {
        _DeleteShadowWnd();
        return FALSE;
    }

    return TRUE;
}

// Scale the row height to the monitor DPI, using 125% (DPI 120) as the
// reference so the current good-looking size is preserved and other scalings
// stay proportional. We read the same DPI the global font is built from
// (primary monitor via GetDC(NULL)/LOGPIXELSX) so row height and font never
// diverge.
static UINT DimeGetWindowDpi(HWND)
{
    HDC dc = GetDC(NULL);
    UINT dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    return dpi ? dpi : 96;
}

// Icons pick a preferred pixel size per display-scaling tier (the same DPI
// tiers as the candidate font), never below 16px so they stay legible.
static int DimeSelectIconPixelHeight(UINT dpi)
{
    if (dpi <= 156) return 16;   // 100% / 125% / 150%
    if (dpi <= 180) return 20;   // 175%
    if (dpi <= 216) return 24;   // 200%
    return 32;                   // 250% and above
}

void CCandidateWindow::_UpdateMetrics()
{
    if (_layoutDpi && _measuredFont == Global::defaultlFontHandle) return;

    HDC dc = GetDC(_GetWnd());
    if (!dc) return;
    _layoutDpi = DimeGetWindowDpi(_GetWnd());
    _measuredFont = Global::defaultlFontHandle;
    _iconSize = DimeSelectIconPixelHeight(_layoutDpi);
    HFONT old = _measuredFont ? (HFONT)SelectObject(dc, _measuredFont) : nullptr;
    GetTextMetrics(dc, &_TextMetric);
    _cyRow = max(_TextMetric.tmHeight, static_cast<int>(
        CANDWND_ROW_WIDTH * (static_cast<float>(_layoutDpi) / DIME_REFERENCE_DPI) + 0.5f));

    for (int digit = 0; digit < 10; ++digit)
    {
        WCHAR label[] = {static_cast<WCHAR>(L'0' + digit), L'.', L' '};
        SIZE size = {};
        GetTextExtentPoint32W(dc, label, 3, &size);
        _numberWidths[digit] = size.cx;
    }

    if (_tagFont) DeleteObject(_tagFont);
    LOGFONTW lf = {};
    if (_measuredFont) GetObjectW(_measuredFont, sizeof(lf), &lf);
    lf.lfHeight = -_iconSize;
    lf.lfWidth = 0;
    _tagFont = CreateFontIndirectW(&lf);
    HFONT previous = _tagFont ? (HFONT)SelectObject(dc, _tagFont) : nullptr;
    GetTextExtentPoint32W(dc, L"全", 1, &_tagSizes[0]);
    GetTextExtentPoint32W(dc, L"常", 1, &_tagSizes[1]);
    if (previous) SelectObject(dc, previous);
    if (old) SelectObject(dc, old);
    ReleaseDC(_GetWnd(), dc);
}

void CCandidateWindow::_ResizeWindow()
{
    if (!_IsActiveInputLayout()) return;
    _UpdateMetrics();
    const UINT dpi = _layoutDpi ? _layoutDpi : 96;
    // 每次从基准宽度重算. 临时英文加宽后退出时要缩回去, 不能用上一帧的 _cxTitle 当下限.
    // Width is authored at 125% (CAND_WINDOW_WIDTH_PX); scale like _cyRow so
    // high-DPI displays stay proportional to the font instead of looking skinny.
    int baseWidth = (_wndWidth > 0) ? static_cast<int>(_wndWidth) : CAND_WINDOW_WIDTH_PX;
    int minWidth = static_cast<int>(baseWidth * (static_cast<float>(dpi) / DIME_REFERENCE_DPI) + 0.5f);
    if (_isEnglishMode && _keystrokeCodeLen > 0)
    {
        // 临时英文最多 32 字, 按平均字宽加宽, 避免裁切.
        int needed = _TextMetric.tmAveCharWidth * (static_cast<int>(_keystrokeCodeLen) + 2)
            + 2 * GetSystemMetrics(SM_CXFRAME);
        if (needed > minWidth)
        {
            minWidth = needed;
        }
    }
    _cxTitle = minWidth;

    const int height = _cyRow * (1 + _pIndexRange->Count());
    RECT rc = {};
    if (!_GetWindowRect(&rc)) return;
    if (rc.right - rc.left == _cxTitle && rc.bottom - rc.top == height) return;
    CBaseWindow::_Resize(rc.left, rc.top, _cxTitle, height, FALSE);
}

void CCandidateWindow::_UpdateLayout()
{
    _ResizeWindow();
}

//+---------------------------------------------------------------------------
//
// _Move
//
//----------------------------------------------------------------------------

void CCandidateWindow::_Move(int x, int y, BOOL fRedraw)
{
    RECT rc = {};
    if (_GetWindowRect(&rc) && rc.left == x && rc.top == y) return;
    CBaseWindow::_Move(x, y, fRedraw);
}

//+---------------------------------------------------------------------------
//
// _Show
//
//----------------------------------------------------------------------------

void CCandidateWindow::_Show(BOOL isShowWnd)
{
    CBaseWindow::_Show(isShowWnd);
    // WM_SHOWWINDOW normally synchronizes the shadow.
    if (_pShadowWnd && (_pShadowWnd->_IsWindowVisible() != FALSE) != (isShowWnd != FALSE))
        _pShadowWnd->_Show(isShowWnd);
}

//+---------------------------------------------------------------------------
//
// _SetTextColor
// _SetFillColor
//
//----------------------------------------------------------------------------

VOID CCandidateWindow::_SetTextColor(_In_ COLORREF crColor, _In_ COLORREF crBkColor)
{
    _crTextColor = _AdjustTextColor(crColor, crBkColor);
    _crBkColor = crBkColor;
}

VOID CCandidateWindow::_SetFillColor(_In_ HBRUSH hBrush)
{
    _brshBkColor = hBrush;
}

//+---------------------------------------------------------------------------
//
// _WindowProcCallback
//
// Cand window proc.
//----------------------------------------------------------------------------

const int PageCountPosition = 1;

LRESULT CALLBACK CCandidateWindow::_WindowProcCallback(_In_ HWND wndHandle, UINT uMsg, _In_ WPARAM wParam, _In_ LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
#ifdef WM_DPICHANGED
    case WM_DPICHANGED:
#endif
        _layoutDpi = 0;
        if (_iconDC) DeleteDC(_iconDC);
        _iconDC = nullptr;
        _ReleaseBuffer();
        _UpdateLayout();
        InvalidateRect(wndHandle, nullptr, FALSE);
        break;

    case WM_DESTROY:
        _DeleteShadowWnd();
        return 0;

    case WM_WINDOWPOSCHANGED:
        {
            WINDOWPOS* pWndPos = (WINDOWPOS*)lParam;

            // move shadow
            if (_pShadowWnd)
            {
                _pShadowWnd->_OnOwnerWndMoved((pWndPos->flags & SWP_NOSIZE) == 0);
            }

            _FireMessageToLightDismiss(wndHandle, pWndPos);
        }
        break;

    case WM_WINDOWPOSCHANGING:
        {
            WINDOWPOS* pWndPos = (WINDOWPOS*)lParam;

            // show/hide shadow
            if (_pShadowWnd)
            {
                if ((pWndPos->flags & SWP_HIDEWINDOW) != 0)
                {
                    _pShadowWnd->_Show(FALSE);
                }

                // don't go behaind of shadow
                if (((pWndPos->flags & SWP_NOZORDER) == 0) && (pWndPos->hwndInsertAfter == _pShadowWnd->_GetWnd()))
                {
                    pWndPos->flags |= SWP_NOZORDER;
                }
            }
        }
        break;

    case WM_SHOWWINDOW:
        // show/hide shadow
        if (_pShadowWnd)
        {
            _pShadowWnd->_Show((BOOL)wParam);
        }
        break;

    case WM_ERASEBKGND:
        return 1; // _OnPaint covers the entire invalid region.

    case WM_PAINT:
        {
            PAINTSTRUCT ps = {};
            HDC dc = BeginPaint(wndHandle, &ps);
            if (dc && !IsRectEmpty(&ps.rcPaint))
            {
                DIME_CANDIDATE_TIMER(L"paint");
                RECT client = {};
                GetClientRect(wndHandle, &client);
                if (_EnsureBuffer(dc, client.right, client.bottom))
                {
                    _OnPaint(_bufferDC, &ps);
                    const RECT& r = ps.rcPaint;
                    if (!BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                _bufferDC, r.left, r.top, SRCCOPY))
                        _OnPaint(dc, &ps);
                }
                else
                {
                    _OnPaint(dc, &ps);
                }
            }
            EndPaint(wndHandle, &ps);
        }
        return 0;

    case WM_SETCURSOR:
        // 只设箭头光标. 右键菜单走下面的 WM_RBUTTONUP, 不在这里弹
        // (本消息的高字就是随后的鼠标消息, 在这里弹会和抬起各走一次).
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        return 1;

    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
        {
            POINT point;

            POINTSTOPOINT(point, MAKEPOINTS(lParam));

            // handle mouse message
            _HandleMouseMsg(uMsg, point);
        }
		// we processes this message, it should return zero. 
        return 0;

    case WM_MOUSEACTIVATE:
        {
            WORD mouseEvent = HIWORD(lParam);
            if (mouseEvent == WM_LBUTTONDOWN || 
                mouseEvent == WM_RBUTTONDOWN || 
                mouseEvent == WM_MBUTTONDOWN) 
            {
                return MA_NOACTIVATE;
            }
        }
        break;

    case WM_POINTERACTIVATE:
        return PA_NOACTIVATE;
    }

    return DefWindowProc(wndHandle, uMsg, wParam, lParam);
}

//+---------------------------------------------------------------------------
//
// _HandleMouseMsg
//
//----------------------------------------------------------------------------

void CCandidateWindow::_HandleMouseMsg(_In_ UINT mouseMsg, _In_ POINT point)
{
    switch (mouseMsg)
    {
    case WM_MOUSEMOVE:
        _OnMouseMove(point);
        break;
    case WM_LBUTTONDOWN:
        _OnLButtonDown(point);
        break;
    case WM_LBUTTONUP:
        _OnLButtonUp(point);
        break;
    case WM_RBUTTONUP:
        _OnRButtonDown(point);
        break;
    }
}

//+---------------------------------------------------------------------------
//
// _OnPaint
//
//----------------------------------------------------------------------------

void CCandidateWindow::_ReleaseBuffer()
{
    if (_bufferDC && _bufferOldBitmap) SelectObject(_bufferDC, _bufferOldBitmap);
    if (_bufferDC) DeleteDC(_bufferDC);
    if (_bufferBitmap) DeleteObject(_bufferBitmap);
    _bufferDC = nullptr;
    _bufferBitmap = nullptr;
    _bufferOldBitmap = nullptr;
    _bufferSize = {};
}

bool CCandidateWindow::_EnsureBuffer(HDC dc, int width, int height)
{
    if (width <= 0 || height <= 0) return false;
    if (_bufferDC && _bufferSize.cx == width && _bufferSize.cy == height) return true;
    _ReleaseBuffer();
    _bufferDC = CreateCompatibleDC(dc);
    _bufferBitmap = CreateCompatibleBitmap(dc, width, height);
    if (!_bufferDC || !_bufferBitmap)
    {
        _ReleaseBuffer();
        return false;
    }
    _bufferOldBitmap = (HBITMAP)SelectObject(_bufferDC, _bufferBitmap);
    if (!_bufferOldBitmap)
    {
        _ReleaseBuffer();
        return false;
    }
    _bufferSize = {width, height};
    return true;
}

void CCandidateWindow::_InvalidateList()
{
    RECT rc = {};
    _GetClientRect(&rc);
    rc.top = _GetEncodingRowHeight();
    if (_GetWnd()) InvalidateRect(_GetWnd(), &rc, FALSE);
}

void CCandidateWindow::_InvalidateHeader()
{
    RECT rc = {};
    _GetClientRect(&rc);
    rc.bottom = _GetEncodingRowHeight();
    if (_GetWnd()) InvalidateRect(_GetWnd(), &rc, FALSE);
}

void CCandidateWindow::_OnPaint(_In_ HDC dcHandle, _In_ PAINTSTRUCT *pPaintStruct)
{
    _UpdateMetrics();
    SetBkMode(dcHandle, TRANSPARENT);

    HFONT hFontOld = (HFONT)SelectObject(dcHandle, Global::defaultlFontHandle);

    FillRect(dcHandle, &pPaintStruct->rcPaint, _brshBkColor);

    // Layout from the client origin. Only rcPaint is copied to the window,
    // so its top-left must not be used as the row origin.
    RECT rcClient = {0};
    _GetClientRect(&rcClient);

    int yOffset = _GetEncodingRowHeight();
    if (yOffset > 0 && pPaintStruct->rcPaint.top < yOffset)
    {
        _DrawHeaderRow(dcHandle, &rcClient);
    }

    if (_IsActiveInputLayout() && pPaintStruct->rcPaint.bottom > yOffset)
    {
        UINT currentPageIndex = 0;
        UINT currentPage = 0;

        if (_PageIndex.Count() > 0 && SUCCEEDED(_GetCurrentPage(&currentPage)))
        {
            _AdjustPageIndex(currentPage, currentPageIndex);
        }

        RECT listRect = rcClient;
        listRect.top += yOffset;
        _DrawList(dcHandle, currentPageIndex, &listRect, yOffset);
    }

    SelectObject(dcHandle, hFontOld);
    _DrawBorder(dcHandle, rcClient);
}

//+---------------------------------------------------------------------------
//
// _OnLButtonDown
//
//----------------------------------------------------------------------------

void CCandidateWindow::_OnLButtonDown(POINT pt)
{
    // Mouse interaction with the candidate window is disabled (no item
    // selection, no scrollbar).
    (void)pt;
}

//+---------------------------------------------------------------------------
//
// CCandidateWindow::_SetStatusWindow
//
//  Hands the candidate window a pointer to the floating status bar so its
//  context menu can show/hide that bar on request.
//
//----------------------------------------------------------------------------

void CCandidateWindow::_SetStatusWindow(_In_opt_ CStatusWindow* pStatusWnd)
{
    _pStatusWnd = pStatusWnd;
}

void CCandidateWindow::_SetTextService(_In_ CDIME* pTextService)
{
    _pTextService = pTextService;
}

//+---------------------------------------------------------------------------
//
// CCandidateWindow::_OnRButtonDown
//
//  Right-click context menu (shared with the status bar via
//  DimeShowImeContextMenu). "功能设置" is a placeholder; "隐藏状态栏" hides
//  the floating status bar through the pointer supplied by the presenter.
//
//----------------------------------------------------------------------------

void CCandidateWindow::_OnRButtonDown(POINT pt)
{
    POINT screenPt = pt;
    ClientToScreen(_GetWnd(), &screenPt);

    BOOL isVisible = (_pStatusWnd != nullptr) ? _pStatusWnd->_IsWindowVisible() : FALSE;
    switch (DimeShowImeContextMenu(_GetWnd(), screenPt, isVisible))
    {
        case DIME_CMD_SETTINGS:
        DimeShowConfigDialog(_GetWnd(), _pTextService);
        break;

    case DIME_CMD_TOGGLE_STATUSBAR:
        if (_pStatusWnd != nullptr)
        {
            _pStatusWnd->_SetHiddenByUser(isVisible);
            _pStatusWnd->_Show(!isVisible);
        }
        break;
    default:
        break;
    }
}

//+---------------------------------------------------------------------------
//
// _OnLButtonUp
//
//----------------------------------------------------------------------------

void CCandidateWindow::_OnLButtonUp(POINT pt)
{
    (void)pt;
}

//+---------------------------------------------------------------------------
//
// _OnMouseMove
//
//----------------------------------------------------------------------------

void CCandidateWindow::_OnMouseMove(POINT pt)
{
    (void)pt;
}

//+---------------------------------------------------------------------------
//
// _GetEncodingRowHeight
//
//----------------------------------------------------------------------------

int CCandidateWindow::_GetEncodingRowHeight() const
{
    return (_IsActiveInputLayout() ? _cyRow : 0);
}

//+---------------------------------------------------------------------------
//
// _SetInputModeStatus
//
//----------------------------------------------------------------------------

void CCandidateWindow::_SetInputModeStatus(BOOL isFullWidth, BOOL isChinesePunctuation)
{
    // The presenter paints once after all input state has been synchronized.
    _isFullWidth = isFullWidth;
    _isChinesePunctuation = isChinesePunctuation;
}

void CCandidateWindow::_SetPinyinMode(BOOL isPinyinMode)
{
    _isPinyinMode = isPinyinMode;
    if (!isPinyinMode) _hasPinyinPrefixZ = FALSE;
}

void CCandidateWindow::_SetPinyinPrefixZ(BOOL hasPinyinPrefixZ)
{
    _hasPinyinPrefixZ = hasPinyinPrefixZ;
}

void CCandidateWindow::_SetOnlyCommonMode(BOOL isOnlyCommon)
{
    _isOnlyCommon = isOnlyCommon;
}

void CCandidateWindow::_SetEnglishMode(BOOL isEnglishMode)
{
    _isEnglishMode = isEnglishMode;
}

//+---------------------------------------------------------------------------
//
// _DrawResourceIcon
//
//----------------------------------------------------------------------------

void CCandidateWindow::_DrawResourceIcon(_In_ HDC dcHandle, int x, int y, int size, DWORD iconResId, COLORREF tintColor)
{
    if (size <= 0)
    {
        return;
    }

    HBITMAP hBitmap = GetCachedStatusIconBitmap(iconResId, tintColor, size);
    if (!hBitmap)
    {
        return;
    }

    if (!_iconDC) _iconDC = CreateCompatibleDC(dcHandle);
    if (!_iconDC) return;
    HBITMAP old = (HBITMAP)SelectObject(_iconDC, hBitmap);
    if (!old) return;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    GdiAlphaBlend(dcHandle, x, y, size, size, _iconDC, 0, 0, size, size, blend);
    SelectObject(_iconDC, old);
}

//+---------------------------------------------------------------------------
//
// ClearStatusIconCache
//
//----------------------------------------------------------------------------

void CCandidateWindow::ClearStatusIconCache()
{
    for (int i = 0; i < ARRAYSIZE(g_statusIconCache); ++i)
    {
        if (g_statusIconCache[i].hBitmap != nullptr)
        {
            DeleteObject(g_statusIconCache[i].hBitmap);
            g_statusIconCache[i].hBitmap = nullptr;
        }
        g_statusIconCache[i].iconResId = 0;
        g_statusIconCache[i].tintColor = 0;
    }
}

//+---------------------------------------------------------------------------
//
// _DrawStatusIcons
//
//----------------------------------------------------------------------------

void CCandidateWindow::_DrawStatusIcons(_In_ HDC dcHandle, _In_ RECT *prc)
{
    // In temporary English mode the status icons are hidden; the "英" tag on
    // the left already signals the mode, so the three indicators are redundant.
    if (_isEnglishMode)
    {
        return;
    }

    // _iconSize is already DPI-scaled (16px at the 125% reference); the gap
    // scales proportionally so icons stay evenly spaced at any DPI.
    const int iconSize = _iconSize;
    const int iconGap = static_cast<int>(4.0f * static_cast<float>(iconSize) / 16.0f + 0.5f);
    const int rightMargin = CANDWND_BORDER_WIDTH + 2;
    const int cyLine = prc->bottom - prc->top;
    const int iconY = prc->top + (cyLine - iconSize) / 2;

    int x = prc->right - rightMargin;

    // "Only common characters" indicator: drawn at the far right, to the right
    // of the Chinese/English punctuation icon. "常" = common-only, "全" = all.
    {
        // The 常/全 tag sits right next to the status icons, so draw it at the
        // same pixel size as the icons. The global font may be smaller at low
        // DPI (e.g. 14px text vs 16px icon at 100%), which would look off.
        const WCHAR onlyCommonCh = _isOnlyCommon ? L'常' : L'全';
        HFONT hOldFont = _tagFont ? (HFONT)SelectObject(dcHandle, _tagFont) : nullptr;
        const SIZE charSize = _tagSizes[_isOnlyCommon ? 1 : 0];
        int textY = prc->top + (cyLine - charSize.cy) / 2;
        x -= charSize.cx;
        SetTextColor(dcHandle, CANDWND_ACCENT_COLOR);
        SetBkColor(dcHandle, GetSysColor(CANDWND_HEADER_BK_SYSCOLOR));
        ExtTextOut(dcHandle, x, textY, ETO_OPAQUE, nullptr, &onlyCommonCh, 1, NULL);
        if (hOldFont) SelectObject(dcHandle, hOldFont);
        x -= iconGap;
    }

    DWORD punctIcon = _isChinesePunctuation ? IME_PUNCTUATION_ON_INDEX : IME_PUNCTUATION_OFF_INDEX;
    x -= iconSize;
    _DrawResourceIcon(dcHandle, x, iconY, iconSize, punctIcon, CANDWND_ACCENT_COLOR);

    x -= iconGap;
    DWORD widthIcon = _isFullWidth ? IME_DOUBLE_ON_INDEX : IME_DOUBLE_OFF_INDEX;
    x -= iconSize;
    _DrawResourceIcon(dcHandle, x, iconY, iconSize, widthIcon, CANDWND_ACCENT_COLOR);
}

//+---------------------------------------------------------------------------
//
// _DrawHeaderRow
//
//----------------------------------------------------------------------------

static WCHAR _ToLowerChar(WCHAR ch)
{
    return (ch >= L'A' && ch <= L'Z') ? (WCHAR)(ch - L'A' + L'a') : ch;
}

void CCandidateWindow::_DrawHeaderRow(_In_ HDC dcHandle, _In_ RECT *prc)
{
    int cxLine = _TextMetric.tmAveCharWidth;
    int cyLine = max(_cyRow, _TextMetric.tmHeight);
    int cyOffset = (cyLine == _cyRow ? (cyLine - _TextMetric.tmHeight) / 2 : 0);

    RECT rcRow = {prc->left, prc->top, prc->right, prc->top + cyLine};
    FillRect(dcHandle, &rcRow, GetSysColorBrush(CANDWND_HEADER_BK_SYSCOLOR));

    int textLeft = PageCountPosition * cxLine + _numberWidths[8];

    // "拼" tag for the temporary pinyin input mode, drawn at the far-left corner.
    // It is laid out independently of the keystroke code, which keeps its normal
    // column and font so it does not overlap the tag.
    if (_isPinyinMode)
    {
        SetTextColor(dcHandle, CANDWND_NUM_COLOR);
        SetBkColor(dcHandle, GetSysColor(CANDWND_HEADER_BK_SYSCOLOR));
        int tagX = prc->left + 2;
        RECT rcTag = rcRow;
        rcTag.left = tagX;
        ExtTextOut(dcHandle, tagX, rcRow.top + cyOffset, ETO_OPAQUE, &rcTag, L"拼", 1, NULL);
    }

    // "英" tag for the temporary English input mode, drawn at the far-left corner.
    if (_isEnglishMode)
    {
        SetTextColor(dcHandle, CANDWND_NUM_COLOR);
        SetBkColor(dcHandle, GetSysColor(CANDWND_HEADER_BK_SYSCOLOR));
        int tagX = prc->left + 2;
        RECT rcTag = rcRow;
        rcTag.left = tagX;
        ExtTextOut(dcHandle, tagX, rcRow.top + cyOffset, ETO_OPAQUE, &rcTag, L"英", 1, NULL);
    }

    // 非英文态右侧有图标, 编码画到图标左侧为止, 避免长拼音压在图标上.
    // Reserve the wider tag so the clipping boundary does not jump.
    const int tagWidth = max(_iconSize, max(_tagSizes[0].cx, _tagSizes[1].cx));
    const int gap = (_iconSize + 2) / 4;
    const int iconsLeft = _isEnglishMode ? rcRow.right :
        rcRow.right - (CANDWND_BORDER_WIDTH + 2 + tagWidth + 2 * (gap + _iconSize));

    if (_hasPinyinPrefixZ || _keystrokeCodeLen > 0)
    {
        int drawX = prc->left + textLeft;
        SetBkColor(dcHandle, GetSysColor(CANDWND_HEADER_BK_SYSCOLOR));

        if (_hasPinyinPrefixZ)
        {
            // 前缀 z 近黑, 后续编码灰蓝; 不透明区只盖单字, 避免把后面编码刷成同色.
            WCHAR prefixZ = L'z';
            SIZE zSize = {0};
            GetTextExtentPoint32(dcHandle, &prefixZ, 1, &zSize);
            RECT rcZ = rcRow;
            rcZ.left = drawX;
            rcZ.right = drawX + zSize.cx;
            if (rcZ.right > iconsLeft)
            {
                rcZ.right = iconsLeft;
            }
            SetTextColor(dcHandle, CANDWND_PINYIN_PREFIX_COLOR);
            ExtTextOut(dcHandle, drawX, rcRow.top + cyOffset, ETO_OPAQUE | ETO_CLIPPED, &rcZ, &prefixZ, 1, NULL);
            drawX += zSize.cx;
        }

        RECT rcText = rcRow;
        rcText.left = drawX;
        rcText.right = iconsLeft;
        if (rcText.right < rcText.left)
        {
            rcText.right = rcText.left;
        }

        if (_keystrokeCodeLen > 0)
        {
            WCHAR drawKey[ENGLISH_MAX_CODE_LENGTH + 1] = {L'\0'};
            for (DWORD_PTR k = 0; k < _keystrokeCodeLen && k <= ENGLISH_MAX_CODE_LENGTH; k++)
            {
                // Preserve the user's casing for English input; lowercase the rest
                // (wubi/pinyin codes) for a consistent display.
                drawKey[k] = _isEnglishMode ? _keystrokeCode[k] : _ToLowerChar(_keystrokeCode[k]);
            }

            SetTextColor(dcHandle, CANDWND_NUM_COLOR);
            ExtTextOut(dcHandle, drawX, rcRow.top + cyOffset, ETO_OPAQUE | ETO_CLIPPED, &rcText, drawKey, (DWORD)_keystrokeCodeLen, NULL);
        }
        else
        {
            ExtTextOut(dcHandle, drawX, rcRow.top + cyOffset, ETO_OPAQUE | ETO_CLIPPED, &rcText, L"", 0, NULL);
        }
    }

    _DrawStatusIcons(dcHandle, &rcRow);
}

//+---------------------------------------------------------------------------
//
// _DrawList
//
//----------------------------------------------------------------------------

void CCandidateWindow::_DrawList(_In_ HDC dcHandle, _In_ UINT iIndex, _In_ RECT *prc, _In_ int yOffset)
{
    yOffset;

    // Temporary English mode has no candidates; show usage hints instead of
    // an empty box.
    if (_isEnglishMode && _candidateList.Count() == 0)
    {
        _DrawEnglishHint(dcHandle, prc);
        return;
    }

    int pageCount = 0;
    int candidateListPageCnt = _pIndexRange->Count();

    int cxLine = _TextMetric.tmAveCharWidth;
    int cyLine = max(_cyRow, _TextMetric.tmHeight);
    int cyOffset = (cyLine == _cyRow ? (cyLine-_TextMetric.tmHeight)/2 : 0);

    RECT rc;

    for (;
        (iIndex < _candidateList.Count()) && (pageCount < candidateListPageCnt);
        iIndex++, pageCount++)
    {
        const DWORD digit = *_pIndexRange->GetAt(pageCount);
        if (digit > 9) continue;
        const WCHAR pageCountString[] = {static_cast<WCHAR>(L'0' + digit), L'.', L' '};
        rc.top = prc->top + pageCount * cyLine;
        rc.bottom = rc.top + cyLine;
        const int textLeft = PageCountPosition * cxLine + _numberWidths[digit];

        rc.left = prc->left + PageCountPosition * cxLine;
        rc.right = prc->left + textLeft;

        // Number Font Color And BK
        SetTextColor(dcHandle, CANDWND_NUM_COLOR);
        SetBkColor(dcHandle, GetSysColor(COLOR_3DHIGHLIGHT));

        ExtTextOut(dcHandle, rc.left, rc.top + cyOffset, ETO_OPAQUE, &rc, pageCountString, 3, NULL);

        rc.left = prc->left + textLeft;
        rc.right = prc->right;

        const auto item = _candidateList.GetAt(iIndex);

        // Candidate Font Color And BK (no per-row selection highlight)
        SetTextColor(dcHandle, _crTextColor);
        SetBkColor(dcHandle, GetSysColor(COLOR_3DHIGHLIGHT));

        ExtTextOut(dcHandle, prc->left + textLeft, rc.top + cyOffset, ETO_OPAQUE, &rc,
                   item.text, static_cast<UINT>(item.length), nullptr);
        if (item.suffixLength)
        {
            SIZE itemSize = {};
            GetTextExtentPoint32(dcHandle, item.text, static_cast<int>(item.length), &itemSize);
            SetTextColor(dcHandle, CANDWND_NUM_COLOR);
            ExtTextOut(dcHandle, prc->left + textLeft + itemSize.cx, rc.top + cyOffset,
                       0, nullptr, item.suffix, static_cast<UINT>(item.suffixLength), nullptr);
        }
    }
    for (; (pageCount < candidateListPageCnt); pageCount++)
    {
        rc.top    = prc->top + pageCount * cyLine;
        rc.bottom = rc.top + cyLine;

        rc.left   = prc->left + PageCountPosition * cxLine;
        rc.right  = prc->left + PageCountPosition * cxLine + _numberWidths[8];

        FillRect(dcHandle, &rc, (HBRUSH)(COLOR_3DHIGHLIGHT+1));
    }
}

//+---------------------------------------------------------------------------
//
// _DrawEnglishHint
//
//  Temporary English mode has no candidate words, so the body of the box is
//  otherwise empty. Draw a short usage hint there instead.
//
//----------------------------------------------------------------------------

void CCandidateWindow::_DrawEnglishHint(_In_ HDC dcHandle, _In_ RECT *prc)
{
    int cyLine = _cyRow;
    int x = prc->left + 2 * _TextMetric.tmAveCharWidth;

    SetBkMode(dcHandle, TRANSPARENT);
    SetTextColor(dcHandle, GetSysColor(COLOR_GRAYTEXT));

    ExtTextOut(dcHandle, x, prc->top + 2, 0, nullptr, L"回车输出英文", 6, NULL);
    ExtTextOut(dcHandle, x, prc->top + cyLine + 2, 0, nullptr, L"Esc键取消", 6, NULL);
}

//+---------------------------------------------------------------------------
//
// _DrawBorder
//
//----------------------------------------------------------------------------
void CCandidateWindow::_DrawBorder(HDC dc, const RECT& client)
{
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    COLORREF oldColor = SetDCPenColor(dc, CANDWND_BORDER_COLOR);
    Rectangle(dc, client.left, client.top, client.right, client.bottom);
    SetDCPenColor(dc, oldColor);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
}

void CCandidateWindow::_AddString(_Inout_ CCandidateListItem *item, _In_ BOOL showCode)
{
    _candidateList.Append(item->_ItemString.Get(), item->_ItemString.GetLength(),
                          item->_FindKeyCode.Get(), showCode ? item->_FindKeyCode.GetLength() : 0);
}

//+---------------------------------------------------------------------------
//
// _SetKeystrokeCode
//
//----------------------------------------------------------------------------

void CCandidateWindow::_SetKeystrokeCode(_In_reads_(length) const WCHAR *pwch, DWORD_PTR length)
{
    _keystrokeCodeLen = 0;
    _keystrokeCode[0] = L'\0';

    if (pwch && length > 0)
    {
        DWORD_PTR copyLen = min(length, static_cast<DWORD_PTR>(ENGLISH_MAX_CODE_LENGTH));
        memcpy(_keystrokeCode, pwch, copyLen * sizeof(WCHAR));
        _keystrokeCode[copyLen] = L'\0';
        _keystrokeCodeLen = copyLen;
    }
}

void CCandidateWindow::_ClearList()
{
    _currentSelection = 0;
    _candidateList.Clear();
    _PageIndex.Clear();
}

//+---------------------------------------------------------------------------
//
// _SetScrollInfo
//
//----------------------------------------------------------------------------

void CCandidateWindow::_SetScrollInfo(_In_ int nMax, _In_ int nPage)
{
    // The candidate window no longer has a scrollbar; this is now a no-op.
    (void)nMax;
    (void)nPage;
}

//+---------------------------------------------------------------------------
//
// _GetCandidateString
//
//----------------------------------------------------------------------------

DWORD CCandidateWindow::_GetCandidateString(_In_ int iIndex, _Outptr_result_maybenull_z_ const WCHAR **ppwchCandidateString)
{
    if (!ppwchCandidateString) return 0;
    *ppwchCandidateString = nullptr;
    if (iIndex < 0 || static_cast<UINT>(iIndex) >= _candidateList.Count()) return 0;
    const auto item = _candidateList.GetAt(iIndex);
    *ppwchCandidateString = item.text;
    return static_cast<DWORD>(item.length);
}

DWORD CCandidateWindow::_GetSelectedCandidateString(_Outptr_result_maybenull_ const WCHAR **ppwchCandidateString)
{
    return _GetCandidateString(static_cast<int>(_currentSelection), ppwchCandidateString);
}

//+---------------------------------------------------------------------------
//
// _SetSelectionInPage
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_SetSelectionInPage(int nPos)
{
    if (nPos < 0)
    {
        return FALSE;
    }

    UINT pos = static_cast<UINT>(nPos);

    int currentPage = 0;
    if (FAILED(_GetCurrentPage(&currentPage)))
    {
        return FALSE;
    }

    if (currentPage < 0 || static_cast<UINT>(currentPage) >= _PageIndex.Count())
    {
        return FALSE;
    }

    UINT pageStart = *_PageIndex.GetAt(currentPage);
    UINT absoluteIndex = pageStart + pos;
    if (absoluteIndex >= _candidateList.Count())
    {
        return FALSE;
    }

    _currentSelection = absoluteIndex;

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _MoveSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_MoveSelection(_In_ int offSet, _In_ BOOL isNotify)
{
    if (_currentSelection + offSet >= _candidateList.Count())
    {
        return FALSE;
    }

    _currentSelection += offSet;

    _dontAdjustOnEmptyItemPage = TRUE;

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _SetSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_SetSelection(_In_ int selectedIndex, _In_ BOOL isNotify)
{
    if (selectedIndex == -1)
    {
        selectedIndex = _candidateList.Count() - 1;
    }

    if (selectedIndex < 0)
    {
        return FALSE;
    }

    int candCnt = static_cast<int>(_candidateList.Count());
    if (selectedIndex >= candCnt)
    {
        return FALSE;
    }

    _currentSelection = static_cast<UINT>(selectedIndex);

    BOOL ret = _AdjustPageIndexForSelection();

    return ret;
}

//+---------------------------------------------------------------------------
//
// _SetSelection
//
//----------------------------------------------------------------------------
void CCandidateWindow::_SetSelection(_In_ int nIndex)
{
    _currentSelection = nIndex;
}

//+---------------------------------------------------------------------------
//
// _MovePage
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_MovePage(_In_ int offSet, _In_ BOOL isNotify)
{
    if (offSet == 0)
    {
        return TRUE;
    }

    int currentPage = 0;
    int selectionOffset = 0;
    int newPage = 0;

    if (FAILED(_GetCurrentPage(&currentPage)))
    {
        return FALSE;
    }

    newPage = currentPage + offSet;
    if ((newPage < 0) || (newPage >= static_cast<int>(_PageIndex.Count())))
    {
        return FALSE;
    }

    // If current selection is at the top of the page AND 
    // we are on the "default" page border, then we don't
    // want adjustment to eliminate empty entries.
    //
    // We do this for keeping behavior inline with downlevel.
    if (_currentSelection % _pIndexRange->Count() == 0 && 
        _currentSelection == *_PageIndex.GetAt(currentPage)) 
    {
        _dontAdjustOnEmptyItemPage = TRUE;
    }

    selectionOffset = _currentSelection - *_PageIndex.GetAt(currentPage);
    _currentSelection = *_PageIndex.GetAt(newPage) + selectionOffset;
    _currentSelection = _candidateList.Count() > _currentSelection ? _currentSelection : _candidateList.Count() - 1;

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _SetSelectionOffset
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_SetSelectionOffset(_In_ int offSet)
{
	if (_currentSelection + offSet >= _candidateList.Count())
    {
        return FALSE;
    }

    BOOL fCurrentPageHasEmptyItems = FALSE;
    BOOL fAdjustPageIndex = TRUE;

    _CurrentPageHasEmptyItems(&fCurrentPageHasEmptyItems);

    int newOffset = _currentSelection + offSet;

    // For SB_LINEUP and SB_LINEDOWN, we need to special case if CurrentPageHasEmptyItems.
    // CurrentPageHasEmptyItems if we are on the last page.
    if ((offSet == 1 || offSet == -1) &&
        fCurrentPageHasEmptyItems && _PageIndex.Count() > 1)
    {
        int iPageIndex = *_PageIndex.GetAt(_PageIndex.Count() - 1);
        // Moving on the last page and last page has empty items.
        if (newOffset >= iPageIndex)
        {
            fAdjustPageIndex = FALSE;
        }
        // Moving across page border.
        else if (newOffset < iPageIndex)
        {
            fAdjustPageIndex = TRUE;
        }

        _dontAdjustOnEmptyItemPage = TRUE;
    }

    _currentSelection = newOffset;

    if (fAdjustPageIndex)
    {
        return _AdjustPageIndexForSelection();
    }

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _GetPageIndex
//
//----------------------------------------------------------------------------

HRESULT CCandidateWindow::_GetPageIndex(UINT *pIndex, _In_ UINT uSize, _Inout_ UINT *puPageCnt)
{
    HRESULT hr = S_OK;

    if (uSize > _PageIndex.Count())
    {
        uSize = _PageIndex.Count();
    }
    else
    {
        hr = S_FALSE;
    }

    if (pIndex)
    {
        for (UINT i = 0; i < uSize; i++)
        {
            *pIndex = *_PageIndex.GetAt(i);
            pIndex++;
        }
    }

    *puPageCnt = _PageIndex.Count();

    return hr;
}

//+---------------------------------------------------------------------------
//
// _SetPageIndex
//
//----------------------------------------------------------------------------

void CCandidateWindow::_ResetPageIndex(UINT perPage)
{
    // Reuse the page vector and keep page zero even for a code-only window.
    _PageIndex.Clear();
    if (!perPage) return;
    const UINT count = _candidateList.Count();
    const UINT pages = count ? 1 + (count - 1) / perPage : 1;
    for (UINT i = 0; i < pages; ++i)
        *_PageIndex.Append() = i * perPage;
}

HRESULT CCandidateWindow::_SetPageIndex(UINT *pIndex, _In_ UINT uPageCnt)
{
    uPageCnt;

    _PageIndex.Clear();

    for (UINT i = 0; i < uPageCnt; i++)
    {
        UINT *pLastNewPageIndex = _PageIndex.Append();
        if (pLastNewPageIndex != nullptr)
        {
            *pLastNewPageIndex = *pIndex;
            pIndex++;
        }
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _GetCurrentPage
//
//----------------------------------------------------------------------------

HRESULT CCandidateWindow::_GetCurrentPage(_Inout_ UINT *pCurrentPage)
{
    HRESULT hr = S_OK;

    if (pCurrentPage == nullptr)
    {
        hr = E_INVALIDARG;
        goto Exit;
    }

    *pCurrentPage = 0;

    if (_PageIndex.Count() == 0)
    {
        hr = E_UNEXPECTED;
        goto Exit;
    }

    if (_PageIndex.Count() == 1)
    {
        *pCurrentPage = 0;
         goto Exit;
    }

    UINT i = 0;
    for (i = 1; i < _PageIndex.Count(); i++)
    {
        UINT uPageIndex = *_PageIndex.GetAt(i);

        if (uPageIndex > _currentSelection)
        {
            break;
        }
    }

    *pCurrentPage = i - 1;

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _GetCurrentPage
//
//----------------------------------------------------------------------------

HRESULT CCandidateWindow::_GetCurrentPage(_Inout_ int *pCurrentPage)
{
    HRESULT hr = E_FAIL;
    UINT needCastCurrentPage = 0;
    
    if (nullptr == pCurrentPage)
    {
        goto Exit;
    }

    *pCurrentPage = 0;

    hr = _GetCurrentPage(&needCastCurrentPage);
    if (FAILED(hr))
    {
       goto Exit;
    }

    hr = UIntToInt(needCastCurrentPage, pCurrentPage);
    if (FAILED(hr))
    {
        goto Exit;
    }

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _AdjustPageIndexForSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateWindow::_AdjustPageIndexForSelection()
{
    UINT candidateListPageCnt = _pIndexRange->Count();
    UINT* pNewPageIndex = nullptr;
    UINT newPageCnt = 0;

    if (_candidateList.Count() < candidateListPageCnt)
    {
        // no needed to restruct page index
        return TRUE;
    }

    // B is number of pages before the current page
    // A is number of pages after the current page
    // uNewPageCount is A + B + 1;
    // A is (uItemsAfter - 1) / candidateListPageCnt + 1 -> 
    //      (_CandidateListCount - _currentSelection - CandidateListPageCount - 1) / candidateListPageCnt + 1->
    //      (_CandidateListCount - _currentSelection - 1) / candidateListPageCnt
    // B is (uItemsBefore - 1) / candidateListPageCnt + 1 ->
    //      (_currentSelection - 1) / candidateListPageCnt + 1
    // A + B is (_CandidateListCount - 2) / candidateListPageCnt + 1

    BOOL isBefore = _currentSelection;
    BOOL isAfter = _candidateList.Count() > _currentSelection + candidateListPageCnt;

    // only have current page
    if (!isBefore && !isAfter) 
    {
        newPageCnt = 1;
    }
    // only have after pages; just count the total number of pages
    else if (!isBefore && isAfter)
    {
        newPageCnt = (_candidateList.Count() - 1) / candidateListPageCnt + 1;
    }
    // we are at the last page
    else if (isBefore && !isAfter)
    {
        newPageCnt = 2 + (_currentSelection - 1) / candidateListPageCnt;
    }
    else if (isBefore && isAfter)
    {
        newPageCnt = (_candidateList.Count() - 2) / candidateListPageCnt + 2;
    }

    pNewPageIndex = new (std::nothrow) UINT[ newPageCnt ];
    if (pNewPageIndex == nullptr)
    {
        return FALSE;
    }
    pNewPageIndex[0] = 0;
    UINT firstPage = _currentSelection % candidateListPageCnt;
    if (firstPage && newPageCnt > 1) 
    {
        pNewPageIndex[1] = firstPage;
    }

    for (UINT i = firstPage ? 2 : 1; i < newPageCnt; ++i)
    {
        pNewPageIndex[i] = pNewPageIndex[i - 1] + candidateListPageCnt;
    }

    _SetPageIndex(pNewPageIndex, newPageCnt);

    delete [] pNewPageIndex;

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _AdjustTextColor
//
//----------------------------------------------------------------------------

COLORREF _AdjustTextColor(_In_ COLORREF crColor, _In_ COLORREF crBkColor)
{
    if (!Global::IsTooSimilar(crColor, crBkColor))
    {
        return crColor;
    }
    else
    {
        return crColor ^ RGB(255, 255, 255);
    }
}

//+---------------------------------------------------------------------------
//
// _CurrentPageHasEmptyItems
//
//----------------------------------------------------------------------------

HRESULT CCandidateWindow::_CurrentPageHasEmptyItems(_Inout_ BOOL *hasEmptyItems)
{
    int candidateListPageCnt = _pIndexRange->Count();
    UINT currentPage = 0;

    if (FAILED(_GetCurrentPage(&currentPage)))
    {
        return S_FALSE;
    }

    if ((currentPage == 0 || currentPage == _PageIndex.Count()-1) &&
        (_PageIndex.Count() > 0) &&
        (*_PageIndex.GetAt(currentPage) > (UINT)(_candidateList.Count() - candidateListPageCnt)))
    {
        *hasEmptyItems = TRUE;
    }
    else 
    {
        *hasEmptyItems = FALSE;
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _FireMessageToLightDismiss
//      fire EVENT_OBJECT_IME_xxx to let LightDismiss know about IME window.
//----------------------------------------------------------------------------

void CCandidateWindow::_FireMessageToLightDismiss(_In_ HWND wndHandle, _In_ WINDOWPOS *pWndPos)
{
    if (nullptr == pWndPos)
    {
        return;
    }

    BOOL isShowWnd = ((pWndPos->flags & SWP_SHOWWINDOW) != 0);
    BOOL isHide = ((pWndPos->flags & SWP_HIDEWINDOW) != 0);
    BOOL needResize = ((pWndPos->flags & SWP_NOSIZE) == 0);
    BOOL needMove = ((pWndPos->flags & SWP_NOMOVE) == 0);
    BOOL needRedraw = ((pWndPos->flags & SWP_NOREDRAW) == 0);

    if (isShowWnd)
    {
        NotifyWinEvent(EVENT_OBJECT_IME_SHOW, wndHandle, OBJID_CLIENT, CHILDID_SELF);
    }
    else if (isHide)
    {
        NotifyWinEvent(EVENT_OBJECT_IME_HIDE, wndHandle, OBJID_CLIENT, CHILDID_SELF);
    }
    else if (needResize || needMove || needRedraw)
    {
        if (IsWindowVisible(wndHandle))
        {
            NotifyWinEvent(EVENT_OBJECT_IME_CHANGE, wndHandle, OBJID_CLIENT, CHILDID_SELF);
        }
    }

}

HRESULT CCandidateWindow::_AdjustPageIndex(_Inout_ UINT & currentPage, _Inout_ UINT & currentPageIndex)
{
    HRESULT hr = E_FAIL;
    UINT candidateListPageCnt = _pIndexRange->Count();

    currentPageIndex = *_PageIndex.GetAt(currentPage);

    BOOL hasEmptyItems = FALSE;
    if (FAILED(_CurrentPageHasEmptyItems(&hasEmptyItems)))
    {
        goto Exit; 
    }

    if (FALSE == hasEmptyItems)
    {
        goto Exit;
    }

    if (TRUE == _dontAdjustOnEmptyItemPage)
    {
        goto Exit;
    }

    UINT tempSelection = _currentSelection;

    // Last page
    UINT candNum = _candidateList.Count();
    UINT pageNum = _PageIndex.Count();

    if ((currentPageIndex > candNum - candidateListPageCnt) && (pageNum > 0) && (currentPage == (pageNum - 1)))
    {
        _currentSelection = candNum - candidateListPageCnt;

        _AdjustPageIndexForSelection();

        _currentSelection = tempSelection;

        if (FAILED(_GetCurrentPage(&currentPage)))
        {
            goto Exit;
        }

        currentPageIndex = *_PageIndex.GetAt(currentPage);
    }
    // First page
    else if ((currentPageIndex < candidateListPageCnt) && (currentPage == 0))
    {
        _currentSelection = 0;

        _AdjustPageIndexForSelection();

        _currentSelection = tempSelection;
    }

    _dontAdjustOnEmptyItemPage = FALSE;
    hr = S_OK;

Exit:
    return hr;
}
void CCandidateWindow::_DeleteShadowWnd()
{
    if (nullptr != _pShadowWnd)
    {
        delete _pShadowWnd;
        _pShadowWnd = nullptr;
    }
}


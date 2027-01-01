#include "Theme.h"
#include <commctrl.h>
#include <string>
#include <windowsx.h>

// 디자인 규칙 (2027-01-01 사용자 확정, clearMax v1.46):
// 흰 배경(회색 다이얼로그 금지), 네모 모서리(반경 0), 버튼·카드 그림자 없음,
// 옅은 테두리만으로 구분, 주요 버튼 파랑, 일반 버튼 흰색+옅은 테두리,
// 체크박스 파란 채움+흰 체크, 본문 #1F2937, 보조 #6B7280, 연보라 금지.
// 커스텀 그리기는 더블 버퍼링(메모리 DC 완성 후 한 번 복사), 배경 지우기로
// 중간 단계를 노출하지 않고 변경 영역만 무효화한다.
namespace {
const wchar_t* kAppliedProp = L"EasyThemeApplied";
const wchar_t* kDefProp = L"EasyThemeDefault";
const wchar_t* kDefIdProp = L"EasyThemeDefId";
const wchar_t* kSubclassProp = L"EasyThemeSubclassed";
const wchar_t* kHotProp = L"EasyThemeHot";
const wchar_t* kSecondaryProp = L"EasyThemeSecondary";

const COLORREF kWhite = RGB(255, 255, 255);
const COLORREF kHover = RGB(249, 250, 251);        // #F9FAFB
const COLORREF kPressed = RGB(243, 244, 246);      // #F3F4F6 진행바 트랙/눌림
const COLORREF kBorder = RGB(229, 231, 235);       // #E5E7EB 카드 테두리
const COLORREF kBorderStrong = RGB(209, 213, 219); // #D1D5DB 버튼/입력 테두리
const COLORREF kText = RGB(31, 41, 55);            // #1F2937 본문
const COLORREF kTextSub = RGB(107, 114, 128);      // #6B7280 보조
const COLORREF kTextDisabled = RGB(156, 163, 175); // #9CA3AF
const COLORREF kAccent = RGB(47, 111, 237);        // 파란 주요 색
const COLORREF kAccentHover = RGB(37, 99, 205);
const COLORREF kAccentPressed = RGB(29, 78, 216);

HBRUSH WhiteBrush() {
    static HBRUSH brush = CreateSolidBrush(kWhite);
    return brush;
}
HBRUSH HoverBrush() {
    static HBRUSH brush = CreateSolidBrush(kHover);
    return brush;
}

bool ClassIs(HWND hWnd, const wchar_t* name) {
    wchar_t cls[64] = {};
    return GetClassNameW(hWnd, cls, 64) && lstrcmpiW(cls, name) == 0;
}
LONG_PTR BtnType(HWND hWnd) {
    return GetWindowLongPtrW(hWnd, GWL_STYLE) & BS_TYPEMASK;
}
bool IsPushButton(HWND hWnd) {
    if (!ClassIs(hWnd, L"Button")) return false;
    LONG_PTR type = BtnType(hWnd);
    return type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON || type == BS_OWNERDRAW;
}
bool IsGroupBox(HWND hWnd) {
    return ClassIs(hWnd, L"Button") && BtnType(hWnd) == BS_GROUPBOX;
}
bool IsCheckOrRadio(HWND hWnd) {
    if (!ClassIs(hWnd, L"Button")) return false;
    LONG_PTR type = BtnType(hWnd);
    return type == BS_CHECKBOX || type == BS_AUTOCHECKBOX || type == BS_3STATE ||
           type == BS_AUTO3STATE || type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON;
}
bool IsRadio(HWND hWnd) {
    LONG_PTR type = BtnType(hWnd);
    return type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON;
}

void FillColor(HDC dc, const RECT& rc, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rc, brush);
    DeleteObject(brush);
}
void FrameColor(HDC dc, const RECT& rc, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FrameRect(dc, &rc, brush);
    DeleteObject(brush);
}
// 네모 상자: 채움 + 1px 테두리 (그림자·둥근 모서리 없음)
void SquareBox(HDC dc, const RECT& rc, COLORREF fill, COLORREF border) {
    FillColor(dc, rc, fill);
    FrameColor(dc, rc, border);
}

HGDIOBJ SelectControlFont(HDC dc, HWND hWnd) {
    HFONT font = (HFONT)SendMessageW(hWnd, WM_GETFONT, 0, 0);
    return font ? SelectObject(dc, font) : nullptr;
}
void DrawLabel(HDC dc, HWND hWnd, const wchar_t* text, RECT rc, UINT format, COLORREF color) {
    HGDIOBJ oldFont = SelectControlFont(dc, hWnd);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rc, format | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (oldFont) SelectObject(dc, oldFont);
}

// 클라이언트 영역 더블 버퍼링 페인트: 메모리 DC에 완성한 뒤 무효 영역만 복사한다.
template <typename DrawFn>
void PaintClient(HWND hWnd, DrawFn&& draw) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hWnd, &ps);
    RECT rc;
    GetClientRect(hWnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w > 0 && h > 0) {
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        draw(mem, rc);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top,
               ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
               mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    EndPaint(hWnd, &ps);
}

bool SubclassOnce(HWND hWnd, SUBCLASSPROC proc, UINT_PTR id) {
    if (GetPropW(hWnd, kSubclassProp)) return false;
    if (!SetWindowSubclass(hWnd, proc, id, 0)) return false;
    SetPropW(hWnd, kSubclassProp, (HANDLE)1);
    return true;
}
void CleanupProps(HWND hWnd) {
    RemovePropW(hWnd, kAppliedProp);
    RemovePropW(hWnd, kDefProp);
    RemovePropW(hWnd, kSubclassProp);
    RemovePropW(hWnd, kHotProp);
    RemovePropW(hWnd, kSecondaryProp);
}

// ---- 푸시버튼 (오너드로우) ----
// 기본 버튼 표시가 바뀌어도(BM_SETSTYLE) 오너드로우가 풀리지 않게 지킨다.
LRESULT CALLBACK ButtonSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                    UINT_PTR, DWORD_PTR) {
    if (msg == BM_SETSTYLE) {
        LONG_PTR type = (LONG_PTR)wParam & BS_TYPEMASK;
        if (type == BS_DEFPUSHBUTTON) {
            SetPropW(hWnd, kDefProp, (HANDLE)1);
            if (GetParent(hWnd))
                SetPropW(GetParent(hWnd), kDefIdProp, (HANDLE)(INT_PTR)GetDlgCtrlID(hWnd));
        } else if (type == BS_PUSHBUTTON) {
            RemovePropW(hWnd, kDefProp);
        }
        wParam = (WPARAM)(((LONG_PTR)wParam & ~BS_TYPEMASK) | BS_OWNERDRAW);
        LRESULT r = DefSubclassProc(hWnd, msg, wParam, lParam);
        InvalidateRect(hWnd, nullptr, FALSE);
        return r;
    }
    if (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE) {
        bool hot = msg == WM_MOUSEMOVE;
        if (hot) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hWnd, 0};
            TrackMouseEvent(&tme);
        }
        if ((GetPropW(hWnd, kHotProp) != nullptr) != hot) {
            if (hot) SetPropW(hWnd, kHotProp, (HANDLE)1);
            else RemovePropW(hWnd, kHotProp);
            InvalidateRect(hWnd, nullptr, FALSE);
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ButtonSubclassProc, 1);
        CleanupProps(hWnd);
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

void DrawButton(const DRAWITEMSTRUCT& dis) {
    RECT rc = dis.rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    HDC mem = CreateCompatibleDC(dis.hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis.hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    FillColor(mem, rc, kWhite);

    bool disabled = (dis.itemState & ODS_DISABLED) != 0;
    bool pressed = (dis.itemState & ODS_SELECTED) != 0;
    bool focused = (dis.itemState & ODS_FOCUS) != 0;
    bool isDefault = GetPropW(dis.hwndItem, kDefProp) != nullptr;
    bool hot = GetPropW(dis.hwndItem, kHotProp) != nullptr;

    COLORREF fill, border, textColor;
    if (disabled) {
        fill = isDefault ? kPressed : kWhite;
        border = kBorder;
        textColor = kTextDisabled;
    } else if (isDefault) {
        fill = pressed ? kAccentPressed : (hot ? kAccentHover : kAccent);
        border = focused ? kAccentPressed : fill;
        textColor = kWhite;
    } else {
        fill = pressed ? kPressed : (hot ? kHover : kWhite);
        border = focused ? kAccent : kBorderStrong;
        textColor = kText;
    }
    SquareBox(mem, rc, fill, border);

    wchar_t text[256] = {};
    GetWindowTextW(dis.hwndItem, text, 256);
    RECT textRc = rc;
    if (pressed && !disabled) OffsetRect(&textRc, 0, 1);
    DrawLabel(mem, dis.hwndItem, text, textRc, DT_CENTER | DT_VCENTER, textColor);

    BitBlt(dis.hDC, rc.left, rc.top, w, h, mem, rc.left, rc.top, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---- 체크박스/라디오: 파란 채움 + 흰 체크 (자동 토글 동작 유지) ----
void PaintCheck(HWND hWnd, HDC dc, const RECT& rc) {
    FillColor(dc, rc, kWhite);
    bool enabled = IsWindowEnabled(hWnd) != FALSE;
    LRESULT state = SendMessageW(hWnd, BM_GETCHECK, 0, 0);
    int h = rc.bottom - rc.top;
    int box = h - 4;
    if (box > 18) box = 18;
    if (box < 12) box = 12;
    int top = rc.top + (h - box) / 2;
    RECT boxRc{rc.left + 1, top, rc.left + 1 + box, top + box};
    if (IsRadio(hWnd)) {
        // 라디오만 원형 유지 (선택 표시 자체가 원)
        COLORREF border = state == BST_CHECKED ? kAccent : kBorderStrong;
        if (!enabled) border = kBorder;
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HBRUSH brush = CreateSolidBrush(kWhite);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        Ellipse(dc, boxRc.left, boxRc.top, boxRc.right, boxRc.bottom);
        if (state == BST_CHECKED) {
            RECT dot = boxRc;
            InflateRect(&dot, -box / 4, -box / 4);
            HBRUSH dotBrush = CreateSolidBrush(enabled ? kAccent : kTextDisabled);
            HPEN dotPen = CreatePen(PS_SOLID, 1, enabled ? kAccent : kTextDisabled);
            SelectObject(dc, dotBrush);
            SelectObject(dc, dotPen);
            Ellipse(dc, dot.left, dot.top, dot.right, dot.bottom);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(dotBrush);
            DeleteObject(dotPen);
        } else {
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
        }
        DeleteObject(brush);
        DeleteObject(pen);
    } else if (state == BST_CHECKED || state == BST_INDETERMINATE) {
        COLORREF fill = enabled ? kAccent : kTextDisabled;
        SquareBox(dc, boxRc, fill, fill);
        // 체크 모양은 손으로 선을 긋지 않고 윈도우 기본 글리프
        // (Segoe MDL2 Assets CheckMark U+E73E)를 쓴다.
        HFONT glyphFont = CreateFontW(-box, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH | FF_DONTCARE,
                                      L"Segoe MDL2 Assets");
        if (glyphFont) {
            HGDIOBJ oldFont = SelectObject(dc, glyphFont);
            int oldBk = SetBkMode(dc, TRANSPARENT);
            COLORREF oldColor = SetTextColor(dc, kWhite);
            const wchar_t* glyph = state == BST_CHECKED ? L"\uE73E" : L"\uE73C";
            RECT glyphRc = boxRc;
            DrawTextW(dc, glyph, 1, &glyphRc,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SetTextColor(dc, oldColor);
            SetBkMode(dc, oldBk);
            SelectObject(dc, oldFont);
            DeleteObject(glyphFont);
        }
    } else {
        SquareBox(dc, boxRc, kWhite, enabled ? kBorderStrong : kBorder);
    }
    wchar_t text[256] = {};
    GetWindowTextW(hWnd, text, 256);
    RECT textRc{boxRc.right + 7, rc.top, rc.right, rc.bottom};
    DrawLabel(dc, hWnd, text, textRc, DT_LEFT | DT_VCENTER,
              enabled ? kText : kTextDisabled);
    if (GetFocus() == hWnd && enabled) {
        RECT focus{rc.left, rc.top + 1, rc.right - 1, rc.bottom - 1};
        FrameColor(dc, focus, kAccent);
    }
}
LRESULT CALLBACK CheckSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintClient(hWnd, [&](HDC dc, const RECT& rc) { PaintCheck(hWnd, dc, rc); });
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, CheckSubclassProc, 2);
        CleanupProps(hWnd);
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
    switch (msg) {
        case BM_SETCHECK:
        case WM_LBUTTONUP:
        case WM_KEYUP:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ENABLE:
        case WM_SETTEXT:
            InvalidateRect(hWnd, nullptr, FALSE);
            break;
        default:
            break;
    }
    return result;
}

// ---- 그룹박스: 흰 카드(옅은 테두리) + 작은 회색 제목 ----
void PaintGroupBox(HWND hWnd, HDC dc, const RECT& rc) {
    FillColor(dc, rc, kWhite);
    wchar_t text[256] = {};
    GetWindowTextW(hWnd, text, 256);

    HFONT font = (HFONT)SendMessageW(hWnd, WM_GETFONT, 0, 0);
    LOGFONTW lf{};
    HFONT smallFont = nullptr;
    int titleH = 16;
    if (font && GetObjectW(font, sizeof(lf), &lf)) {
        titleH = (lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight) + 3;
        lf.lfHeight = (LONG)(lf.lfHeight * 0.92);
        smallFont = CreateFontIndirectW(&lf);
    }
    // 제목이 위 테두리 선 위에 앉는 카드
    RECT card{rc.left, rc.top + titleH / 2, rc.right, rc.bottom};
    FrameColor(dc, card, kBorder);
    if (text[0]) {
        HGDIOBJ oldFont = smallFont ? SelectObject(dc, smallFont)
                                    : SelectControlFont(dc, hWnd);
        SIZE sz{};
        GetTextExtentPoint32W(dc, text, lstrlenW(text), &sz);
        RECT titleBg{rc.left + 6, rc.top, rc.left + 6 + sz.cx + 8, rc.top + titleH};
        FillColor(dc, titleBg, kWhite);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, IsWindowEnabled(hWnd) ? kTextSub : kTextDisabled);
        RECT textRc{rc.left + 10, rc.top, rc.right - 4, rc.top + titleH};
        DrawTextW(dc, text, -1, &textRc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (oldFont) SelectObject(dc, oldFont);
    }
    if (smallFont) DeleteObject(smallFont);
}
LRESULT CALLBACK GroupBoxSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                      UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintClient(hWnd, [&](HDC dc, const RECT& rc) { PaintGroupBox(hWnd, dc, rc); });
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, GroupBoxSubclassProc, 3);
        CleanupProps(hWnd);
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

// ---- 콤보박스(닫힌 상태): 흰 네모 입력칸. 드롭다운 목록은 WM_CTLCOLORLISTBOX ----
void PaintCombo(HWND hWnd, HDC dc, const RECT& rc) {
    FillColor(dc, rc, kWhite);
    bool enabled = IsWindowEnabled(hWnd) != FALSE;
    bool open = SendMessageW(hWnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
    bool focused = GetFocus() == hWnd;
    COLORREF fill = enabled ? kWhite : kHover;
    COLORREF border = !enabled ? kBorder : ((focused || open) ? kAccent : kBorderStrong);
    SquareBox(dc, rc, fill, border);

    wchar_t text[512] = {};
    int sel = (int)SendMessageW(hWnd, CB_GETCURSEL, 0, 0);
    if (sel >= 0) {
        int len = (int)SendMessageW(hWnd, CB_GETLBTEXTLEN, sel, 0);
        if (len > 0 && len < 512) SendMessageW(hWnd, CB_GETLBTEXT, sel, (LPARAM)text);
    }
    if (!text[0]) GetWindowTextW(hWnd, text, 512);
    int btnW = GetSystemMetrics(SM_CXVSCROLL);
    RECT textRc{rc.left + 8, rc.top, rc.right - btnW - 2, rc.bottom};
    DrawLabel(dc, hWnd, text, textRc, DT_LEFT | DT_VCENTER,
              enabled ? kText : kTextDisabled);
    int cx = rc.right - btnW / 2;
    int cy = (rc.top + rc.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, 2, enabled ? kTextSub : kTextDisabled);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    POINT pts[3] = {{cx - 4, cy - 2}, {cx, cy + 2}, {cx + 4, cy - 2}};
    Polyline(dc, pts, 3);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}
LRESULT CALLBACK ComboSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintClient(hWnd, [&](HDC dc, const RECT& rc) { PaintCombo(hWnd, dc, rc); });
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ComboSubclassProc, 4);
        CleanupProps(hWnd);
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
    switch (msg) {
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_ENABLE:
        case WM_SETTEXT:
        case CB_SETCURSEL:
        case CB_SHOWDROPDOWN:
            InvalidateRect(hWnd, nullptr, FALSE);
            break;
        default:
            break;
    }
    return result;
}

// ---- 진행바: 옅은 회색 트랙 + 파란 채움 (네모) ----
void PaintProgress(HWND hWnd, HDC dc, const RECT& rc) {
    FillColor(dc, rc, kWhite);
    SquareBox(dc, rc, kPressed, kBorder);
    PBRANGE range{};
    SendMessageW(hWnd, PBM_GETRANGE, 0, (LPARAM)&range);
    int pos = (int)SendMessageW(hWnd, PBM_GETPOS, 0, 0);
    int span = range.iHigh - range.iLow;
    if (span > 0 && pos > range.iLow) {
        RECT inner{rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1};
        int innerW = inner.right - inner.left;
        int fillW = innerW * (pos - range.iLow) / span;
        if (fillW > innerW) fillW = innerW;
        if (fillW > 0) {
            RECT fill{inner.left, inner.top, inner.left + fillW, inner.bottom};
            FillColor(dc, fill, IsWindowEnabled(hWnd) ? kAccent : kBorderStrong);
        }
    }
}
LRESULT CALLBACK ProgressSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                      UINT_PTR, DWORD_PTR) {
    if (GetWindowLongPtrW(hWnd, GWL_STYLE) & PBS_MARQUEE)
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintClient(hWnd, [&](HDC dc, const RECT& rc) { PaintProgress(hWnd, dc, rc); });
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ProgressSubclassProc, 5);
        CleanupProps(hWnd);
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
    if (msg == PBM_SETPOS || msg == PBM_SETRANGE || msg == PBM_SETRANGE32 ||
        msg == PBM_DELTAPOS || msg == PBM_STEPIT || msg == WM_ENABLE)
        InvalidateRect(hWnd, nullptr, FALSE);
    return result;
}

// ---- 입력칸: 옅은 테두리 + 글자 세로 가운데 ----
// 단일행 EDIT는 EM_SETRECT top을 무시하므로(실측) 리소스에서 ES_MULTILINE으로
// 만들고 여기서 포맷 사각형을 세로 가운데로 맞춘다. 줄바꿈 입력/붙여넣기는 막는다.
void CenterEditText(HWND hWnd) {
    RECT rc;
    GetClientRect(hWnd, &rc);
    HDC dc = GetDC(hWnd);
    HGDIOBJ oldFont = SelectControlFont(dc, hWnd);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    if (oldFont) SelectObject(dc, oldFont);
    ReleaseDC(hWnd, dc);
    int top = ((rc.bottom - rc.top) - tm.tmHeight) / 2;
    if (top < 0) top = 0;
    RECT fmt{0, top, rc.right - rc.left, rc.bottom - rc.top};
    SendMessageW(hWnd, EM_SETRECT, 0, (LPARAM)&fmt);
}
void DrawEditBorder(HWND hWnd) {
    RECT rc;
    GetClientRect(hWnd, &rc);
    HDC dc = GetDC(hWnd);
    bool enabled = IsWindowEnabled(hWnd) != FALSE;
    COLORREF border = !enabled ? kBorder
                               : (GetFocus() == hWnd ? kAccent : kBorderStrong);
    FrameColor(dc, rc, border);
    ReleaseDC(hWnd, dc);
}
LRESULT CALLBACK EditSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                  UINT_PTR, DWORD_PTR) {
    if (msg == WM_NCPAINT) return 0;
    if (msg == WM_CHAR && (wParam == L'\r' || wParam == L'\n')) return 0;
    if (msg == WM_PASTE) {
        // 붙여넣은 텍스트의 줄바꿈만 제거하고 나머지는 기본 동작과 같게 넣는다.
        if (OpenClipboard(hWnd)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                const wchar_t* src = (const wchar_t*)GlobalLock(h);
                if (src) {
                    std::wstring text = src;
                    GlobalUnlock(h);
                    std::wstring clean;
                    clean.reserve(text.size());
                    for (wchar_t c : text)
                        if (c != L'\r' && c != L'\n') clean += c;
                    CloseClipboard();
                    if (clean.size() != text.size()) {
                        SendMessageW(hWnd, EM_REPLACESEL, TRUE, (LPARAM)clean.c_str());
                        return 0;
                    }
                    return DefSubclassProc(hWnd, msg, wParam, lParam);
                }
            }
            CloseClipboard();
        }
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, EditSubclassProc, 6);
        CleanupProps(hWnd);
        return DefSubclassProc(hWnd, msg, wParam, lParam);
    }
    LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
    if (msg == WM_SIZE || msg == WM_SETFONT) CenterEditText(hWnd);
    if (msg == WM_PAINT || msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
        msg == WM_ENABLE)
        DrawEditBorder(hWnd);
    return result;
}

// ---- 구분선(SS_ETCHEDHORZ): 옅은 회색 1px ----
LRESULT CALLBACK LineSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                  UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintClient(hWnd, [](HDC dc, const RECT& rc) {
            FillColor(dc, rc, kWhite);
            RECT line{rc.left, rc.top, rc.right, rc.top + 1};
            FillColor(dc, line, kBorder);
        });
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, LineSubclassProc, 7);
        CleanupProps(hWnd);
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

void ApplyToChild(HWND hWnd) {
    if (IsPushButton(hWnd)) {
        if (GetPropW(hWnd, kAppliedProp)) return;
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        if ((style & BS_TYPEMASK) == BS_DEFPUSHBUTTON) {
            SetPropW(hWnd, kDefProp, (HANDLE)1);
            // 오너드로우로 바꾸면 기본 버튼(Enter)이 사라지므로 ID를 부모에 기록한다.
            if (GetParent(hWnd))
                SetPropW(GetParent(hWnd), kDefIdProp, (HANDLE)(INT_PTR)GetDlgCtrlID(hWnd));
        }
        SetWindowLongPtrW(hWnd, GWL_STYLE, (style & ~BS_TYPEMASK) | BS_OWNERDRAW);
        SetPropW(hWnd, kAppliedProp, (HANDLE)1);
        SubclassOnce(hWnd, ButtonSubclassProc, 1);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (IsGroupBox(hWnd)) {
        // 카드 채움이 안쪽 컨트롤을 덮지 않게 형제 클리핑
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        if (!(style & WS_CLIPSIBLINGS))
            SetWindowLongPtrW(hWnd, GWL_STYLE, style | WS_CLIPSIBLINGS);
        SubclassOnce(hWnd, GroupBoxSubclassProc, 3);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (IsCheckOrRadio(hWnd)) {
        SubclassOnce(hWnd, CheckSubclassProc, 2);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (ClassIs(hWnd, L"ComboBox")) {
        SubclassOnce(hWnd, ComboSubclassProc, 4);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (ClassIs(hWnd, L"msctls_progress32")) {
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        SetWindowLongPtrW(hWnd, GWL_STYLE, style & ~WS_BORDER);
        LONG_PTR ex = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
        if (ex & WS_EX_CLIENTEDGE)
            SetWindowLongPtrW(hWnd, GWL_EXSTYLE, ex & ~WS_EX_CLIENTEDGE);
        SubclassOnce(hWnd, ProgressSubclassProc, 5);
        SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (ClassIs(hWnd, L"Edit")) {
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        SetWindowLongPtrW(hWnd, GWL_STYLE, style & ~WS_BORDER);
        LONG_PTR ex = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
        if (ex & WS_EX_CLIENTEDGE)
            SetWindowLongPtrW(hWnd, GWL_EXSTYLE, ex & ~WS_EX_CLIENTEDGE);
        SendMessageW(hWnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                     MAKELPARAM(7, 7));
        SubclassOnce(hWnd, EditSubclassProc, 6);
        SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        CenterEditText(hWnd);
        InvalidateRect(hWnd, nullptr, FALSE);
    } else if (ClassIs(hWnd, L"Static")) {
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        if ((style & SS_TYPEMASK) == SS_ETCHEDHORZ) {
            SubclassOnce(hWnd, LineSubclassProc, 7);
            InvalidateRect(hWnd, nullptr, FALSE);
        }
    }
}
BOOL CALLBACK ApplyChildProc(HWND hWnd, LPARAM) {
    ApplyToChild(hWnd);
    return TRUE;
}
BOOL CALLBACK ClearDefProc(HWND hWnd, LPARAM lParam) {
    if (IsPushButton(hWnd) && GetPropW(hWnd, kAppliedProp)) {
        if (GetDlgCtrlID(hWnd) == (int)lParam) SetPropW(hWnd, kDefProp, (HANDLE)1);
        else RemovePropW(hWnd, kDefProp);
        InvalidateRect(hWnd, nullptr, FALSE);
    }
    return TRUE;
}
}  // namespace

namespace EasyTheme {

void Apply(HWND hDlg, std::initializer_list<int> secondaryIds) {
    if (!hDlg) return;
    for (int id : secondaryIds) {
        if (HWND ctrl = GetDlgItem(hDlg, id))
            SetPropW(ctrl, kSecondaryProp, (HANDLE)1);
    }
    EnumChildWindows(hDlg, ApplyChildProc, 0);
}

bool HandleMessage(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam, INT_PTR& result) {
    switch (message) {
        case WM_ERASEBKGND: {
            RECT rc;
            GetClientRect(hWnd, &rc);
            FillRect((HDC)wParam, &rc, WhiteBrush());
            result = TRUE;
            return true;
        }
        case WM_CTLCOLORLISTBOX: {
            // 콤보 드롭다운 목록: 흰 배경. 여기서 무효화/스타일 적용 금지
            // (그릴 때마다 다시 무효화하면 호버 깜빡임 무한 반복, clearMax 실측).
            HDC hdc = (HDC)wParam;
            SetBkColor(hdc, kWhite);
            SetTextColor(hdc, kText);
            result = (INT_PTR)WhiteBrush();
            return true;
        }
        case WM_CTLCOLOREDIT: {
            HWND ctrl = (HWND)lParam;
            HDC hdc = (HDC)wParam;
            bool enabled = ctrl && IsWindowEnabled(ctrl);
            SetBkColor(hdc, enabled ? kWhite : kHover);
            SetTextColor(hdc, enabled ? kText : kTextDisabled);
            result = (INT_PTR)(enabled ? WhiteBrush() : HoverBrush());
            return true;
        }
        case WM_CTLCOLORBTN: {
            HWND ctrl = (HWND)lParam;
            HDC hdc = (HDC)wParam;
            SetBkColor(hdc, kWhite);
            SetTextColor(hdc, (ctrl && IsWindowEnabled(ctrl)) ? kText : kTextDisabled);
            result = (INT_PTR)WhiteBrush();
            return true;
        }
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC: {
            HWND ctrl = (HWND)lParam;
            HDC hdc = (HDC)wParam;
            SetBkColor(hdc, kWhite);
            bool enabled = message == WM_CTLCOLORDLG || (ctrl && IsWindowEnabled(ctrl));
            bool secondary = ctrl && GetPropW(ctrl, kSecondaryProp) != nullptr;
            SetTextColor(hdc, !enabled ? kTextDisabled
                                       : (secondary ? kTextSub : kText));
            result = (INT_PTR)WhiteBrush();
            return true;
        }
        case DM_GETDEFID: {
            INT_PTR defId = (INT_PTR)GetPropW(hWnd, kDefIdProp);
            if (defId) {
                result = MAKELONG((WORD)defId, DC_HASDEFID);
                return true;
            }
            return false;
        }
        case DM_SETDEFID:
            SetPropW(hWnd, kDefIdProp, (HANDLE)(INT_PTR)wParam);
            EnumChildWindows(hWnd, ClearDefProc, (LPARAM)(int)wParam);
            result = TRUE;
            return true;
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT* dis = (const DRAWITEMSTRUCT*)lParam;
            if (dis && dis->CtlType == ODT_BUTTON && GetPropW(dis->hwndItem, kAppliedProp)) {
                DrawButton(*dis);
                result = TRUE;
                return true;
            }
            return false;
        }
        default:
            return false;
    }
}

}  // namespace EasyTheme

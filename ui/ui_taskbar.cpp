#include "ui_taskbar.h"
#include "ui_fonts.h"
#include "ui_i18n.h"
#include "ui_theme.h"
#include <oleacc.h>
#include <uiautomationclient.h>
#include <algorithm>
#include <stdio.h>

namespace octans_ui {

static constexpr UINT_PTR kTimerRefresh = 1;
static constexpr UINT_PTR kTimerTooltip = 2;

struct BatteryCapsule {
    HICON source = nullptr;
    HICON icon = nullptr;
    int percent = -1;
    bool estimated = false;
    bool is_logo = false;
    char device_id[64] = {};
    wchar_t tooltip[128] = {};
};

struct TaskbarWidget {
    HWND window = nullptr;
    HWND tip_window = nullptr;
    HWND tracked_bar = nullptr;
    HWINEVENTHOOK fg_hook = nullptr;

    wchar_t display[CCHDEVICENAME] = {};
    BatteryCapsule items[MAX_DEVICES];
    size_t count = 0;
    size_t visible = 0;
    int cell_w = 0;
    int cell_h = 0;
    int gap = 0;
    int icon_px = 0;

    bool dark = false;
    bool dirty = true;
    bool available = false;
    bool hidden_by_fullscreen = false;
    bool has_layout = false;
    RECT bounds = {};
    RECT bar_rect = {};
    RECT monitor_rect = {};
    UINT dpi = 0;
    bool vertical = false;

    bool mouse_tracked = false;
    int hover_index = -1;
    int pressed_index = -1;
    int rpressed_index = -1;
    int tip_index = -1;
    bool tip_visible = false;

    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> text;
    ComPtr<IDWriteTextFormat> tip_fmt;
    ComPtr<IUIAutomation> automation;
};

static TaskbarWidget g_widget;

struct Span {
    LONG first;
    LONG end;
};

static constexpr size_t FitCapsules(Span space, int cell, int gap, size_t count) {
    LONG slots = (space.end - space.first - gap) / (cell + gap);
    return slots > 0 ? std::min(count, static_cast<size_t>(slots)) : 0;
}

static_assert(FitCapsules({-500, -72}, 68, 4, 16) == 5 && FitCapsules({-80, -72}, 68, 4, 16) == 0);

static constexpr int HitTestCapsuleCoord(int x, int y, size_t visible, int cell_w, int cell_h, int gap, bool vertical) {
    if (visible == 0 || cell_w <= 0 || cell_h <= 0 || x < 0 || y < 0) return -1;
    int stride = (vertical ? cell_h : cell_w) + gap;
    if (stride <= 0) return -1;
    if (vertical) {
        if (x >= cell_w) return -1;
        int idx = y / stride;
        int rem = y % stride;
        if (idx < 0 || static_cast<size_t>(idx) >= visible || rem >= cell_h) return -1;
        return idx;
    }
    if (y >= cell_h) return -1;
    int idx = x / stride;
    int rem = x % stride;
    if (idx < 0 || static_cast<size_t>(idx) >= visible || rem >= cell_w) return -1;
    return idx;
}

static_assert(HitTestCapsuleCoord(10, 10, 2, 68, 26, 4, false) == 0);
static_assert(HitTestCapsuleCoord(69, 10, 2, 68, 26, 4, false) == -1);
static_assert(HitTestCapsuleCoord(72, 10, 2, 68, 26, 4, false) == 1);
static_assert(HitTestCapsuleCoord(150, 10, 2, 68, 26, 4, false) == -1);
static_assert(HitTestCapsuleCoord(10, 40, 2, 54, 39, 4, true) == -1);
static_assert(HitTestCapsuleCoord(10, 44, 2, 54, 39, 4, true) == 1);

static HWND FindSelectedTaskbar(MONITORINFOEXW &monitor) {
    auto matches = [&](HWND bar) {
        if (!bar) return false;
        monitor.cbSize = sizeof(monitor);
        HMONITOR screen = MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST);
        return GetMonitorInfoW(screen, reinterpret_cast<MONITORINFO *>(&monitor)) &&
               _wcsicmp(monitor.szDevice, g_widget.display) == 0;
    };
    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (matches(primary)) return primary;
    HWND secondary = nullptr;
    while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        if (matches(secondary)) return secondary;
    }
    return nullptr;
}

static Span AlongTaskbar(const RECT &rect, bool vertical) {
    return vertical ? Span{rect.top, rect.bottom} : Span{rect.left, rect.right};
}

static BOOL CALLBACK FindClassicTaskList(HWND child, LPARAM result) {
    wchar_t name[32] = {};
    if (IsWindowVisible(child) && GetClassNameW(child, name, ARRAYSIZE(name)) &&
        wcscmp(name, L"MSTaskListWClass") == 0) {
        *reinterpret_cast<HWND *>(result) = child;
        return FALSE;
    }
    return TRUE;
}

static Span FindClassicSpace(HWND task_list, const RECT &bar, bool vertical) {
    RECT task_list_rect = {};
    if (!GetWindowRect(task_list, &task_list_rect) || !IntersectRect(&task_list_rect, &task_list_rect, &bar)) return {};
    Span gap = AlongTaskbar(task_list_rect, vertical);
    ComPtr<IAccessible> accessible;
    LONG count = 0;
    if (FAILED(AccessibleObjectFromWindow(task_list, OBJID_CLIENT, __uuidof(IAccessible), accessible.PutVoid())) ||
        FAILED(accessible->get_accChildCount(&count))) return {};

    VARIANT child = {};
    child.vt = VT_I4;
    for (child.lVal = 1; child.lVal <= count; ++child.lVal) {
        LONG x = 0, y = 0, width = 0, height = 0;
        if (FAILED(accessible->accLocation(&x, &y, &width, &height, child))) return {};
        RECT rect = { x, y, x + width, y + height };
        if (IntersectRect(&rect, &rect, &task_list_rect)) {
            gap.first = std::max(gap.first, AlongTaskbar(rect, vertical).end);
        }
    }
    return gap;
}

static Span FindModernSpace(HWND taskbar, const RECT &bar, bool vertical) {
    if (!g_widget.automation && FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr,
        CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), g_widget.automation.PutVoid()))) return {};
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> condition;
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationElementArray> controls;
    auto *automation = g_widget.automation.Get();
    if (FAILED(automation->ElementFromHandle(taskbar, root.Put())) ||
        FAILED(automation->get_ControlViewCondition(condition.Put())) ||
        FAILED(automation->CreateCacheRequest(cache.Put())) ||
        FAILED(cache->AddProperty(UIA_ControlTypePropertyId)) ||
        FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) ||
        FAILED(cache->AddProperty(UIA_IsOffscreenPropertyId)) ||
        FAILED(root->FindAllBuildCache(TreeScope_Descendants, condition.Get(), cache.Get(), controls.Put()))) return {};

    int count = 0;
    if (FAILED(controls->get_Length(&count))) return {};
    Span occupied[256];
    size_t used = 0;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> element;
        CONTROLTYPEID type = 0;
        BOOL offscreen = TRUE;
        if (FAILED(controls->GetElement(i, element.Put())) ||
            FAILED(element->get_CachedControlType(&type)) ||
            FAILED(element->get_CachedIsOffscreen(&offscreen)) || offscreen) continue;
        switch (type) {
            case UIA_ButtonControlTypeId:
            case UIA_CheckBoxControlTypeId:
            case UIA_ComboBoxControlTypeId:
            case UIA_EditControlTypeId:
            case UIA_ListItemControlTypeId:
            case UIA_MenuItemControlTypeId:
            case UIA_SplitButtonControlTypeId:
            case UIA_TabItemControlTypeId:
            case UIA_TextControlTypeId:
                break;
            default:
                continue;
        }
        RECT rect = {};
        if (SUCCEEDED(element->get_CachedBoundingRectangle(&rect)) && IntersectRect(&rect, &rect, &bar)) {
            if (used == ARRAYSIZE(occupied)) return {};
            occupied[used++] = AlongTaskbar(rect, vertical);
        }
    }
    if (!used) return {};
    std::sort(occupied, occupied + used, [](Span a, Span b) { return a.first < b.first; });
    Span full = AlongTaskbar(bar, vertical);
    Span best = {};
    LONG first = full.first;
    for (size_t i = 0; i <= used; ++i) {
        LONG end = i < used ? occupied[i].first : full.end;
        if (end - first >= best.end - best.first) best = { first, end };
        if (i < used) first = std::max(first, occupied[i].end);
    }
    return best;
}

static bool EnsureRenderResources() {
    if (!g_widget.factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory), nullptr, g_widget.factory.PutVoid()))) return false;
    if (!g_widget.dwrite && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(g_widget.dwrite.Put())))) return false;
    if (!g_widget.text && !CreateOctansTextFormat(g_widget.dwrite.Get(), DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.0f,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_FONT_STRETCH_NORMAL, false, g_widget.text)) return false;
    if (!g_widget.tip_fmt) {
        if (CreateOctansTextFormat(g_widget.dwrite.Get(), DWRITE_FONT_WEIGHT_REGULAR, 11.8f,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_STRETCH_NORMAL, false, g_widget.tip_fmt)) {
            g_widget.tip_fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            g_widget.tip_fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
    return true;
}

static RECT GetCapsuleScreenRect(int idx) {
    RECT rc = g_widget.bounds;
    if (idx < 0 || static_cast<size_t>(idx) >= g_widget.visible) return rc;
    int stride = (g_widget.vertical ? g_widget.cell_h : g_widget.cell_w) + g_widget.gap;
    int offset = idx * stride;
    if (g_widget.vertical) {
        rc.top = g_widget.bounds.top + offset;
        rc.bottom = rc.top + g_widget.cell_h;
    } else {
        rc.left = g_widget.bounds.left + offset;
        rc.right = rc.left + g_widget.cell_w;
    }
    return rc;
}

static void HideCapsuleTooltip() {
    if (g_widget.window) {
        KillTimer(g_widget.window, kTimerTooltip);
    }
    g_widget.tip_index = -1;
    if (g_widget.tip_visible && g_widget.tip_window) {
        ShowWindow(g_widget.tip_window, SW_HIDE);
    }
    g_widget.tip_visible = false;
}

static bool EnsureTooltipWindow() {
    if (g_widget.tip_window) return true;
    static const wchar_t *kTipClass = L"OctansTaskbarTip";
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = instance;
        wc.lpszClassName = kTipClass;
        registered = RegisterClassW(&wc) != 0;
        if (!registered) return false;
    }
    g_widget.tip_window = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kTipClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g_widget.tip_window) {
        DisableWindowIme(g_widget.tip_window);
    }
    return g_widget.tip_window != nullptr;
}

static void ShowCapsuleTooltip(int idx) {
    if (idx < 0 || static_cast<size_t>(idx) >= g_widget.visible || GetState().modal_open || !g_widget.has_layout) {
        HideCapsuleTooltip();
        return;
    }
    const wchar_t *tip_txt = g_widget.items[idx].tooltip;
    if (!tip_txt[0]) tip_txt = L"Octans";
    if (!EnsureRenderResources() || !g_widget.tip_fmt || !EnsureTooltipWindow()) return;

    UINT dpi = g_widget.dpi >= 72 ? g_widget.dpi : 96;
    float scale = static_cast<float>(dpi) / 96.0f;
    UINT32 len = static_cast<UINT32>(wcslen(tip_txt));

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(g_widget.dwrite->CreateTextLayout(tip_txt, len, g_widget.tip_fmt.Get(), 260.0f, 180.0f, layout.Put()))) {
        return;
    }
    DWRITE_TEXT_METRICS tm = {};
    if (FAILED(layout->GetMetrics(&tm))) return;

    const float pad_x = 10.0f;
    const float pad_y = 6.5f;
    float dip_w = ceilf(std::max(tm.widthIncludingTrailingWhitespace, 32.0f) + pad_x * 2.0f);
    float dip_h = ceilf(std::max(tm.height, 14.0f) + pad_y * 2.0f);
    SIZE size = {
        static_cast<LONG>(ceilf(dip_w * scale)),
        static_cast<LONG>(ceilf(dip_h * scale))
    };
    if (size.cx < 2 || size.cy < 2) return;

    BITMAPINFO bitmap = {};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = size.cx;
    bitmap.bmiHeader.biHeight = -size.cy;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    void *pixels = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    HBITMAP dib = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!dib) { DeleteDC(dc); return; }
    HGDIOBJ prev = SelectObject(dc, dib);

    D2D1_RENDER_TARGET_PROPERTIES props = {};
    props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
    props.pixelFormat = { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED };
    props.dpiX = props.dpiY = static_cast<float>(dpi);
    RECT surface = { 0, 0, size.cx, size.cy };
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    bool ok = false;
    if (SUCCEEDED(g_widget.factory->CreateDCRenderTarget(&props, target.Put())) &&
        SUCCEEDED(target->BindDC(dc, &surface)) &&
        SUCCEEDED(target->CreateSolidColorBrush(HexColor(0xFFFFFF), brush.Put()))) {
        bool dk = g_widget.dark;
        ThemePalette pal = GetThemePalette(dk);
        target->BeginDraw();
        target->Clear(MakeColor(0, 0, 0, 0));
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ApplyCrispTextRenderingParams(g_widget.dwrite.Get(), target.Get());

        brush->SetColor(dk ? HexColor(0x232328, 0.97f) : HexColor(0xFFFFFF, 0.98f));
        target->FillRoundedRectangle(MakeRoundedRect(MakeRect(0.0f, 0.0f, dip_w, dip_h), 8.0f, 8.0f), brush.Get());

        brush->SetColor(dk ? MakeColor(1, 1, 1, 0.14f) : MakeColor(0, 0, 0, 0.10f));
        target->DrawRoundedRectangle(
            MakeRoundedRect(MakeRect(0.5f, 0.5f, dip_w - 0.5f, dip_h - 0.5f), 7.5f, 7.5f),
            brush.Get(), 1.0f);

        brush->SetColor(pal.text_primary);
        target->DrawTextLayout(MakePt(pad_x, pad_y), layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

        if (SUCCEEDED(target->EndDraw())) {
            RECT cap_rc = GetCapsuleScreenRect(idx);
            int margin = MulDiv(6, dpi, 96);
            int gap_px = MulDiv(8, dpi, 96);
            int x = 0, y = 0;
            LONG mon_mid_x = (g_widget.monitor_rect.left + g_widget.monitor_rect.right) / 2;
            LONG mon_mid_y = (g_widget.monitor_rect.top + g_widget.monitor_rect.bottom) / 2;

            if (g_widget.vertical) {
                y = (cap_rc.top + cap_rc.bottom - size.cy) / 2;
                if (g_widget.bar_rect.left < mon_mid_x) {
                    x = g_widget.bar_rect.right + gap_px;
                } else {
                    x = g_widget.bar_rect.left - gap_px - size.cx;
                }
            } else {
                x = (cap_rc.left + cap_rc.right - size.cx) / 2;
                if (g_widget.bar_rect.top < mon_mid_y) {
                    y = g_widget.bar_rect.bottom + gap_px;
                } else {
                    y = g_widget.bar_rect.top - gap_px - size.cy;
                }
            }
            if (x + size.cx > g_widget.monitor_rect.right - margin) x = g_widget.monitor_rect.right - margin - size.cx;
            if (x < g_widget.monitor_rect.left + margin) x = g_widget.monitor_rect.left + margin;
            if (y + size.cy > g_widget.monitor_rect.bottom - margin) y = g_widget.monitor_rect.bottom - margin - size.cy;
            if (y < g_widget.monitor_rect.top + margin) y = g_widget.monitor_rect.top + margin;

            POINT at = { x, y };
            POINT origin = {};
            BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            ok = UpdateLayeredWindow(g_widget.tip_window, nullptr, &at, &size, dc, &origin, 0, &blend, ULW_ALPHA) != FALSE;
            if (ok) {
                SetWindowPos(g_widget.tip_window, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
            }
        }
    }
    brush.Reset();
    target.Reset();
    SelectObject(dc, prev);
    DeleteObject(dib);
    DeleteDC(dc);

    if (ok) {
        g_widget.tip_index = idx;
        g_widget.tip_visible = true;
    }
}

static bool DrawWidget(const RECT &bounds, int cell_w, int cell_h, int gap, int icon_px,
                       size_t visible, UINT dpi, bool vertical) {
    if (!EnsureRenderResources()) return false;
    SIZE size = { bounds.right - bounds.left, bounds.bottom - bounds.top };
    if (size.cx < 2 || size.cy < 2) return false;
    BITMAPINFO bitmap = {};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = size.cx;
    bitmap.bmiHeader.biHeight = -size.cy;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    void *pixels = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HBITMAP dib = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!dib) { DeleteDC(dc); return false; }
    HGDIOBJ previous = SelectObject(dc, dib);
    bool drawn = false;

    D2D1_RENDER_TARGET_PROPERTIES props = {};
    props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
    props.pixelFormat = { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED };
    props.dpiX = props.dpiY = static_cast<float>(dpi);
    RECT surface = { 0, 0, size.cx, size.cy };
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(g_widget.factory->CreateDCRenderTarget(&props, target.Put())) &&
        SUCCEEDED(target->BindDC(dc, &surface)) &&
        SUCCEEDED(target->CreateSolidColorBrush(HexColor(0xFFFFFF), brush.Put()))) {
        const float to_dip = 96.0f / static_cast<float>(dpi);
        const auto palette = GetThemePalette(g_widget.dark);
        const auto fill_idle = g_widget.dark ? HexColor(0x303034) : HexColor(0xF7F7F9);
        const auto fill_hov  = g_widget.dark ? HexColor(0x3E3E45) : HexColor(0xEAECEF);
        const auto bd_hov    = g_widget.dark ? MakeColor(1, 1, 1, 0.16f) : MakeColor(0, 0, 0, 0.12f);
        target->BeginDraw();
        target->Clear(MakeColor(0, 0, 0, 0));
        target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        for (size_t i = 0; i < visible; ++i) {
            const BatteryCapsule &item = g_widget.items[i];
            bool hovered = (static_cast<int>(i) == g_widget.hover_index);
            int offset = static_cast<int>(i) * ((vertical ? cell_h : cell_w) + gap);
            float x = vertical ? 0.0f : offset * to_dip;
            float y = vertical ? offset * to_dip : 0.0f;
            float width = cell_w * to_dip;
            float height = cell_h * to_dip;
            float radius = std::min(width, height) * 0.5f;
            brush->SetColor(hovered ? fill_hov : fill_idle);
            target->FillRoundedRectangle(MakeRoundedRect(MakeRect(x, y, x + width, y + height), radius, radius), brush.Get());
            if (hovered) {
                brush->SetColor(bd_hov);
                target->DrawRoundedRectangle(
                    MakeRoundedRect(MakeRect(x + 0.5f, y + 0.5f, x + width - 0.5f, y + height - 0.5f),
                                    std::max(1.0f, radius - 0.5f), std::max(1.0f, radius - 0.5f)),
                    brush.Get(), 1.0f);
            }
            if (!item.is_logo) {
                wchar_t value[12] = L"--";
                if (item.percent >= 0) _snwprintf(value, ARRAYSIZE(value) - 1, L"%ls%d%%", item.estimated ? L"~" : L"", item.percent);
                brush->SetColor(palette.text_primary);
                D2D1_RECT_F text_bounds = vertical ? MakeRect(x, y + 20, x + width, y + height - 1)
                    : MakeRect(x + (item.icon ? 25.0f : 0.0f), y, x + width - 4, y + height);
                target->DrawText(value, static_cast<UINT32>(wcslen(value)), g_widget.text.Get(), text_bounds, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        if (SUCCEEDED(target->EndDraw())) {
            for (size_t i = 0; i < visible; ++i) {
                const BatteryCapsule &item = g_widget.items[i];
                HICON icon = item.icon;
                if (!icon) continue;
                int offset = static_cast<int>(i) * ((vertical ? cell_h : cell_w) + gap);
                int x = 0, y = 0;
                if (item.is_logo) {
                    x = vertical ? (cell_w - icon_px) / 2 : offset + (cell_w - icon_px) / 2;
                    y = vertical ? offset + (cell_h - icon_px) / 2 : (cell_h - icon_px) / 2;
                } else {
                    x = vertical ? (cell_w - icon_px) / 2 : offset + MulDiv(6, dpi, 96);
                    y = vertical ? offset + MulDiv(3, dpi, 96) : (cell_h - icon_px) / 2;
                }
                DrawIconEx(dc, x, y, icon, icon_px, icon_px, 0, nullptr, DI_NORMAL);
            }
            POINT at = { bounds.left, bounds.top };
            POINT origin = {};
            BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            drawn = UpdateLayeredWindow(g_widget.window, nullptr, &at, &size, dc, &origin, 0, &blend, ULW_ALPHA) != FALSE;
        }
    }
    brush.Reset();
    target.Reset();
    SelectObject(dc, previous);
    DeleteObject(dib);
    DeleteDC(dc);
    return drawn;
}

static bool IsMonitorCoveredByFullscreen(HWND bar, const RECT &monitor_rect) {
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == GetShellWindow() || foreground == bar ||
        foreground == g_widget.window || !IsWindowVisible(foreground) || IsZoomed(foreground)) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    wchar_t cls[32] = {};
    if (GetClassNameW(foreground, cls, ARRAYSIZE(cls))) {
        if (wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Progman") == 0 ||
            wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
            return false;
        }
    }
    RECT foreground_rect = {}, intersection = {};
    return GetWindowRect(foreground, &foreground_rect) &&
           IntersectRect(&intersection, &foreground_rect, &monitor_rect) &&
           EqualRect(&intersection, &monitor_rect);
}

static bool IsWindowAbove(HWND top, HWND bottom) {
    HWND cur = GetWindow(bottom, GW_HWNDPREV);
    for (int steps = 0; cur && steps < 256; ++steps) {
        if (cur == top) return true;
        cur = GetWindow(cur, GW_HWNDPREV);
    }
    return false;
}

static HWND FindInsertAfterTaskbar(HWND bar, HWND self) {
    HWND cur = GetWindow(bar, GW_HWNDPREV);
    for (int steps = 0; cur && steps < 256; ++steps) {
        if (cur != self && cur != g_widget.tip_window && GetWindow(cur, GW_OWNER) != self) {
            return (GetWindowLongPtrW(cur, GWL_EXSTYLE) & WS_EX_TOPMOST) ? cur : HWND_TOPMOST;
        }
        cur = GetWindow(cur, GW_HWNDPREV);
    }
    return HWND_TOPMOST;
}

static void SetWidgetOwner(HWND owner_bar) {
    if (!g_widget.window) return;
    LONG_PTR want = reinterpret_cast<LONG_PTR>(owner_bar);
    if (GetWindowLongPtrW(g_widget.window, GWLP_HWNDPARENT) != want) {
        SetWindowLongPtrW(g_widget.window, GWLP_HWNDPARENT, want);
    }
}

static void EnsureAboveTaskbar(HWND bar) {
    if (!g_widget.window || !bar || !IsWindowVisible(bar)) return;
    if (g_widget.hidden_by_fullscreen || !g_widget.has_layout) return;

    /* Owning g_widget.window to Explorer's taskbar makes Win32k/DWM keep the capsule
     * atomically above the taskbar on every frame when the taskbar is clicked (zero flicker). */
    SetWidgetOwner(bar);

    bool visible = IsWindowVisible(g_widget.window) != FALSE;
    bool above = IsWindowAbove(g_widget.window, bar);
    if (visible && above) return;

    UINT flags = SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE;
    if (above) {
        /* Already positioned above the taskbar (e.g. hidden while a fullscreen/screenshot
         * overlay was active): show in-place instead of passing insert_after == self,
         * which Win32 silently ignores without applying SWP_SHOWWINDOW. */
        SetWindowPos(g_widget.window, nullptr, 0, 0, 0, 0, flags | SWP_NOZORDER);
    } else {
        HWND insert_after = FindInsertAfterTaskbar(bar, g_widget.window);
        SetWindowPos(g_widget.window, insert_after, 0, 0, 0, 0, flags);
    }

    if (!IsWindowVisible(g_widget.window) || !IsWindowAbove(g_widget.window, bar)) {
        SetWindowPos(g_widget.window, HWND_TOPMOST, 0, 0, 0, 0, flags);
    }
}

static void CALLBACK TaskbarWinEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND,
    LONG,
    LONG,
    DWORD,
    DWORD
) {
    if (!g_widget.window || !g_widget.tracked_bar || !g_widget.has_layout) return;
    if (event == EVENT_SYSTEM_FOREGROUND) {
        bool fs = IsMonitorCoveredByFullscreen(g_widget.tracked_bar, g_widget.monitor_rect);
        if (fs != g_widget.hidden_by_fullscreen) {
            g_widget.hidden_by_fullscreen = fs;
            if (fs) {
                HideCapsuleTooltip();
                ShowWindow(g_widget.window, SW_HIDE);
            } else {
                EnsureAboveTaskbar(g_widget.tracked_bar);
            }
        }
    }
}

static void EnsureBarHooks(HWND bar) {
    if (!g_widget.fg_hook) {
        g_widget.fg_hook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
            nullptr, TaskbarWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    g_widget.tracked_bar = bar;
}

static void RefreshWidget(bool notify_availability_change) {
    bool prev_available = g_widget.available;
    MONITORINFOEXW monitor = {};
    HWND bar = FindSelectedTaskbar(monitor);
    RECT bar_rect = {};
    if (!bar || !IsWindowVisible(bar) || !GetWindowRect(bar, &bar_rect) ||
        !IntersectRect(&bar_rect, &bar_rect, &monitor.rcMonitor)) {
        g_widget.available = false;
        g_widget.has_layout = false;
        g_widget.hidden_by_fullscreen = false;
        g_widget.tracked_bar = nullptr;
        SetWidgetOwner(nullptr);
        HideCapsuleTooltip();
        ShowWindow(g_widget.window, SW_HIDE);
        if (notify_availability_change && prev_available != g_widget.available) {
            ActionTaskbarAvailabilityChanged();
        }
        return;
    }

    EnsureBarHooks(bar);
    g_widget.bar_rect = bar_rect;
    g_widget.monitor_rect = monitor.rcMonitor;

    const bool vertical = bar_rect.bottom - bar_rect.top > bar_rect.right - bar_rect.left;
    const LONG thickness = vertical ? bar_rect.right - bar_rect.left : bar_rect.bottom - bar_rect.top;
    UINT dpi = GetWindowDpiSafe(bar);
    bool logo_only = (g_widget.count == 1 && g_widget.items[0].is_logo);
    int cell_w = vertical
        ? std::min<LONG>(MulDiv(logo_only ? 36 : 54, dpi, 96), thickness - MulDiv(6, dpi, 96))
        : MulDiv(logo_only ? 30 : 68, dpi, 96);
    int cell_h = MulDiv(vertical ? (logo_only ? 30 : 39) : 26, dpi, 96);
    if (thickness < MulDiv(vertical ? (logo_only ? 30 : 39) : 30, dpi, 96) || cell_w < 16) {
        g_widget.available = false;
        g_widget.has_layout = false;
        g_widget.hidden_by_fullscreen = false;
        HideCapsuleTooltip();
        ShowWindow(g_widget.window, SW_HIDE);
        if (notify_availability_change && prev_available != g_widget.available) {
            ActionTaskbarAvailabilityChanged();
        }
        return;
    }

    HWND classic_list = nullptr;
    EnumChildWindows(bar, FindClassicTaskList, reinterpret_cast<LPARAM>(&classic_list));
    const Span space = classic_list ? FindClassicSpace(classic_list, bar_rect, vertical) : FindModernSpace(bar, bar_rect, vertical);
    const int gap = MulDiv(4, dpi, 96);
    const int cell = vertical ? cell_h : cell_w;
    size_t visible = FitCapsules(space, cell, gap, g_widget.count);
    if (!visible) {
        g_widget.available = false;
        g_widget.has_layout = false;
        g_widget.hidden_by_fullscreen = false;
        HideCapsuleTooltip();
        ShowWindow(g_widget.window, SW_HIDE);
        if (notify_availability_change && prev_available != g_widget.available) {
            ActionTaskbarAvailabilityChanged();
        }
        return;
    }

    LONG extent = static_cast<LONG>(visible) * (cell + gap) - gap;
    RECT bounds = {};
    if (vertical) {
        LONG x = bar_rect.left + (thickness - cell_w) / 2;
        bounds = { x, space.end - gap - extent, x + cell_w, space.end - gap };
    } else {
        LONG y = bar_rect.top + (thickness - cell_h) / 2;
        bounds = { space.end - gap - extent, y, space.end - gap, y + cell_h };
    }

    int icon_px = MulDiv(17, dpi, 96);
    bool layout_changed = (g_widget.dirty || g_widget.dpi != dpi || g_widget.vertical != vertical ||
                           g_widget.visible != visible || g_widget.cell_w != cell_w || g_widget.cell_h != cell_h ||
                           !EqualRect(&g_widget.bounds, &bounds));
    if (layout_changed) {
        if (!DrawWidget(bounds, cell_w, cell_h, gap, icon_px, visible, dpi, vertical)) {
            g_widget.available = false;
            g_widget.has_layout = false;
            HideCapsuleTooltip();
            ShowWindow(g_widget.window, SW_HIDE);
            if (notify_availability_change && prev_available != g_widget.available) {
                ActionTaskbarAvailabilityChanged();
            }
            return;
        }
        g_widget.bounds = bounds;
        g_widget.dpi = dpi;
        g_widget.vertical = vertical;
        g_widget.visible = visible;
        g_widget.cell_w = cell_w;
        g_widget.cell_h = cell_h;
        g_widget.gap = gap;
        g_widget.icon_px = icon_px;
        g_widget.dirty = false;
    }

    g_widget.available = true;
    g_widget.has_layout = true;
    if (g_widget.hover_index >= static_cast<int>(visible)) {
        g_widget.hover_index = -1;
        HideCapsuleTooltip();
    }

    bool fs = IsMonitorCoveredByFullscreen(bar, monitor.rcMonitor);
    g_widget.hidden_by_fullscreen = fs;
    if (fs) {
        HideCapsuleTooltip();
        ShowWindow(g_widget.window, SW_HIDE);
    } else {
        EnsureAboveTaskbar(bar);
        if (g_widget.tip_visible && g_widget.tip_index >= 0 &&
            static_cast<size_t>(g_widget.tip_index) < g_widget.visible && layout_changed) {
            ShowCapsuleTooltip(g_widget.tip_index);
        }
    }

    if (notify_availability_change && prev_available != g_widget.available) {
        ActionTaskbarAvailabilityChanged();
    }
}

static void RedrawWidgetNow() {
    if (!g_widget.window || !g_widget.has_layout || !g_widget.visible) return;
    DrawWidget(g_widget.bounds, g_widget.cell_w, g_widget.cell_h, g_widget.gap,
               g_widget.icon_px, g_widget.visible, g_widget.dpi, g_widget.vertical);
    g_widget.dirty = false;
}

static LRESULT CALLBACK WidgetWindowProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kTimerRefresh) {
                RefreshWidget(true);
                return 0;
            }
            if (wp == kTimerTooltip) {
                KillTimer(window, kTimerTooltip);
                if (g_widget.hover_index >= 0 && !GetState().modal_open) {
                    ShowCapsuleTooltip(g_widget.hover_index);
                }
                return 0;
            }
            break;

        case WM_NCDESTROY:
            if (window == g_widget.window) {
                g_widget.window = nullptr;
                g_widget.tracked_bar = nullptr;
                g_widget.has_layout = false;
                g_widget.available = false;
                g_widget.hidden_by_fullscreen = false;
            }
            break;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (g_widget.hover_index >= 0) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!g_widget.mouse_tracked) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, window, 0 };
                g_widget.mouse_tracked = (TrackMouseEvent(&tme) != FALSE);
            }
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            int idx = HitTestCapsuleCoord(x, y, g_widget.visible, g_widget.cell_w, g_widget.cell_h, g_widget.gap, g_widget.vertical);
            if (idx != g_widget.hover_index) {
                g_widget.hover_index = idx;
                SetCursor(LoadCursorW(nullptr, (idx >= 0) ? IDC_HAND : IDC_ARROW));
                RedrawWidgetNow();
                if (idx < 0 || GetState().modal_open) {
                    HideCapsuleTooltip();
                } else if (g_widget.tip_visible) {
                    ShowCapsuleTooltip(idx);
                } else {
                    SetTimer(window, kTimerTooltip, 260, nullptr);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_widget.mouse_tracked = false;
            g_widget.pressed_index = -1;
            g_widget.rpressed_index = -1;
            HideCapsuleTooltip();
            if (g_widget.hover_index != -1) {
                g_widget.hover_index = -1;
                RedrawWidgetNow();
            }
            return 0;

        case WM_LBUTTONDOWN: {
            HideCapsuleTooltip();
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            g_widget.pressed_index = HitTestCapsuleCoord(x, y, g_widget.visible, g_widget.cell_w, g_widget.cell_h, g_widget.gap, g_widget.vertical);
            return 0;
        }

        case WM_LBUTTONUP: {
            HideCapsuleTooltip();
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            int idx = HitTestCapsuleCoord(x, y, g_widget.visible, g_widget.cell_w, g_widget.cell_h, g_widget.gap, g_widget.vertical);
            int pressed = g_widget.pressed_index;
            g_widget.pressed_index = -1;
            if (idx >= 0 && idx == pressed) {
                RECT cap_rc = GetCapsuleScreenRect(idx);
                LONG mon_mid_y = (g_widget.monitor_rect.top + g_widget.monitor_rect.bottom) / 2;
                int ax = (cap_rc.left + cap_rc.right) / 2;
                int ay = g_widget.vertical
                    ? ((cap_rc.top + cap_rc.bottom) / 2)
                    : ((g_widget.bar_rect.top < mon_mid_y) ? cap_rc.bottom : cap_rc.top);
                ActionTaskbarLeftClick(ax, ay);
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            HideCapsuleTooltip();
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            g_widget.rpressed_index = HitTestCapsuleCoord(x, y, g_widget.visible, g_widget.cell_w, g_widget.cell_h, g_widget.gap, g_widget.vertical);
            return 0;
        }

        case WM_RBUTTONUP: {
            HideCapsuleTooltip();
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            int idx = HitTestCapsuleCoord(x, y, g_widget.visible, g_widget.cell_w, g_widget.cell_h, g_widget.gap, g_widget.vertical);
            int pressed = g_widget.rpressed_index;
            g_widget.rpressed_index = -1;
            if (idx >= 0 && idx == pressed && static_cast<size_t>(idx) < g_widget.count) {
                RECT cap_rc = GetCapsuleScreenRect(idx);
                const char *dev_id = g_widget.items[idx].is_logo ? nullptr : g_widget.items[idx].device_id;
                ActionTaskbarRightClick(cap_rc.left, cap_rc.top, dev_id);
            }
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

void ShutdownTaskbarBattery() {
    if (g_widget.fg_hook) {
        UnhookWinEvent(g_widget.fg_hook);
        g_widget.fg_hook = nullptr;
    }
    g_widget.tracked_bar = nullptr;

    HideCapsuleTooltip();
    if (g_widget.tip_window) {
        DestroyWindow(g_widget.tip_window);
        g_widget.tip_window = nullptr;
    }
    if (g_widget.window) {
        SetWidgetOwner(nullptr);
        DestroyWindow(g_widget.window);
        g_widget.window = nullptr;
    }
    for (BatteryCapsule &item : g_widget.items) {
        if (item.icon) DestroyIcon(item.icon);
        item = {};
    }
    g_widget.count = 0;
    g_widget.visible = 0;
    g_widget.available = false;
    g_widget.has_layout = false;
    g_widget.hidden_by_fullscreen = false;
    g_widget.mouse_tracked = false;
    g_widget.hover_index = -1;
    g_widget.pressed_index = -1;
    g_widget.rpressed_index = -1;
    g_widget.bounds = {};
    g_widget.tip_fmt.Reset();
    g_widget.text.Reset();
    g_widget.dwrite.Reset();
    g_widget.factory.Reset();
    g_widget.automation.Reset();
}

bool IsTaskbarBatteryAvailable() {
    return g_widget.available;
}

bool TaskbarGetAnchorPoint(POINT *out_pt) {
    if (!out_pt || !g_widget.available || !g_widget.has_layout) return false;
    LONG mon_mid_y = (g_widget.monitor_rect.top + g_widget.monitor_rect.bottom) / 2;
    out_pt->x = (g_widget.bounds.left + g_widget.bounds.right) / 2;
    if (g_widget.vertical) {
        out_pt->y = (g_widget.bounds.top + g_widget.bounds.bottom) / 2;
    } else {
        out_pt->y = (g_widget.bar_rect.top < mon_mid_y) ? g_widget.bounds.bottom : g_widget.bounds.top;
    }
    return true;
}

bool SyncTaskbarBattery(const TaskbarBatteryView *items, size_t count, bool dark) {
    const UiState &st = GetState();
    const wchar_t *display = st.taskbar_display;
    if (st.display_mode == DISPLAY_MODE_TRAY_ONLY || !display[0] || !count || !items) {
        if (g_widget.window) ShutdownTaskbarBattery();
        return false;
    }
    if (count > MAX_DEVICES) count = MAX_DEVICES;

    bool changed = count != g_widget.count || dark != g_widget.dark || wcscmp(display, g_widget.display) != 0;
    bool tip_changed = false;
    if (!g_widget.window) {
        HINSTANCE instance = GetModuleHandleW(nullptr);
        static const wchar_t *kClass = L"OctansTaskbarBattery";
        static bool registered = false;
        if (!registered) {
            WNDCLASSW window_class = {};
            window_class.lpfnWndProc = WidgetWindowProc;
            window_class.hInstance = instance;
            window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            window_class.lpszClassName = kClass;
            registered = RegisterClassW(&window_class) != 0;
            if (!registered) return false;
        }
        g_widget.window = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            kClass, Tr(STR_TASKBAR_BATTERY), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
        if (!g_widget.window) return false;
        DisableWindowIme(g_widget.window);
        SetTimer(g_widget.window, kTimerRefresh, 750, nullptr);
        changed = true;
    }

    wcsncpy(g_widget.display, display, CCHDEVICENAME - 1);
    g_widget.display[CCHDEVICENAME - 1] = L'\0';
    g_widget.dark = dark;

    for (size_t i = 0; i < count; ++i) {
        BatteryCapsule &item = g_widget.items[i];
        bool is_logo = (items[i].device == nullptr);
        int percent = -1;
        bool estimated = false;
        const char *dev_id = "";
        if (!is_logo) {
            const octans_device_view_t &device = *items[i].device;
            percent = device.power_state == OCTANS_PWR_OFFLINE ? -1 : device.battery_percent;
            estimated = device.is_estimated != 0;
            dev_id = device.id;
        }
        if (item.is_logo != is_logo || item.percent != percent || item.estimated != estimated) {
            changed = true;
        }
        item.is_logo = is_logo;
        item.percent = percent;
        item.estimated = estimated;
        strncpy(item.device_id, dev_id, sizeof(item.device_id) - 1);
        item.device_id[sizeof(item.device_id) - 1] = '\0';

        const wchar_t *new_tip = (items[i].tooltip && items[i].tooltip[0]) ? items[i].tooltip : L"Octans";
        if (wcscmp(item.tooltip, new_tip) != 0) {
            wcsncpy(item.tooltip, new_tip, ARRAYSIZE(item.tooltip) - 1);
            item.tooltip[ARRAYSIZE(item.tooltip) - 1] = L'\0';
            tip_changed = true;
        }
        if (item.source != items[i].icon) {
            if (item.icon) DestroyIcon(item.icon);
            item.icon = items[i].icon ? CopyIcon(items[i].icon) : nullptr;
            item.source = item.icon ? items[i].icon : nullptr;
            changed = true;
        }
    }
    for (size_t i = count; i < g_widget.count; ++i) {
        if (g_widget.items[i].icon) DestroyIcon(g_widget.items[i].icon);
        g_widget.items[i] = {};
    }
    g_widget.count = count;

    if (changed || !g_widget.available) {
        g_widget.dirty = true;
        RefreshWidget(false);
    }
    if (tip_changed && g_widget.tip_visible && g_widget.tip_index >= 0 &&
        static_cast<size_t>(g_widget.tip_index) < g_widget.visible) {
        ShowCapsuleTooltip(g_widget.tip_index);
    }
    return g_widget.available;
}

} /* namespace octans_ui */

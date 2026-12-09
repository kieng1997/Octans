#include "ui_taskbar.h"
#include "ui_fonts.h"
#include "ui_i18n.h"
#include "ui_theme.h"
#include <oleacc.h>
#include <uiautomationclient.h>
#include <algorithm>
#include <stdio.h>

namespace octans_ui {

struct BatteryCapsule {
    HICON source = nullptr;
    HICON icon = nullptr;
    int percent = -1;
    bool estimated = false;
};

struct TaskbarWidget {
    HWND window = nullptr;
    wchar_t display[CCHDEVICENAME] = {};
    BatteryCapsule items[MAX_DEVICES];
    size_t count = 0;
    bool dark = false;
    bool dirty = true;
    RECT bounds = {};
    UINT dpi = 0;
    bool vertical = false;
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteTextFormat> text;
    ComPtr<IUIAutomation> automation;
};

static TaskbarWidget g_widget;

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

struct Span {
    LONG first;
    LONG end;
};

static constexpr size_t FitCapsules(Span space, int cell, int gap, size_t count) {
    LONG slots = (space.end - space.first - gap) / (cell + gap);
    return slots > 0 ? std::min(count, static_cast<size_t>(slots)) : 0;
}

static_assert(FitCapsules({-500, -72}, 68, 4, 16) == 5 && FitCapsules({-80, -72}, 68, 4, 16) == 0);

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
    if (!g_widget.text) {
        ComPtr<IDWriteFactory> dwrite;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown **>(dwrite.Put()))) ||
            !CreateOctansTextFormat(dwrite.Get(), DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.0f,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_FONT_STRETCH_NORMAL, false, g_widget.text)) return false;
    }
    return true;
}

static bool DrawWidget(const RECT &bounds, int cell_w, int cell_h, int gap, int icon_px,
                       size_t visible, UINT dpi, bool vertical) {
    if (!EnsureRenderResources()) return false;
    SIZE size = { bounds.right - bounds.left, bounds.bottom - bounds.top };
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
        const auto fill = g_widget.dark ? HexColor(0x303034) : HexColor(0xF7F7F9);
        target->BeginDraw();
        target->Clear(MakeColor(0, 0, 0, 0));
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        for (size_t i = 0; i < visible; ++i) {
            int offset = static_cast<int>(i) * ((vertical ? cell_h : cell_w) + gap);
            float x = vertical ? 0.0f : offset * to_dip;
            float y = vertical ? offset * to_dip : 0.0f;
            float width = cell_w * to_dip;
            float height = cell_h * to_dip;
            float radius = std::min(width, height) * 0.5f;
            brush->SetColor(fill);
            target->FillRoundedRectangle(MakeRoundedRect(MakeRect(x, y, x + width, y + height), radius, radius), brush.Get());
            const BatteryCapsule &item = g_widget.items[i];
            wchar_t value[12] = L"--";
            if (item.percent >= 0) _snwprintf(value, ARRAYSIZE(value) - 1, L"%ls%d%%", item.estimated ? L"~" : L"", item.percent);
            brush->SetColor(palette.text_primary);
            D2D1_RECT_F text_bounds = vertical ? MakeRect(x, y + 20, x + width, y + height - 1)
                : MakeRect(x + (item.icon ? 25.0f : 0.0f), y, x + width - 4, y + height);
            target->DrawText(value, static_cast<UINT32>(wcslen(value)), g_widget.text.Get(), text_bounds, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (SUCCEEDED(target->EndDraw())) {
            for (size_t i = 0; i < visible; ++i) {
                HICON icon = g_widget.items[i].icon;
                if (!icon) continue;
                int offset = static_cast<int>(i) * ((vertical ? cell_h : cell_w) + gap);
                int x = vertical ? (cell_w - icon_px) / 2 : offset + MulDiv(6, dpi, 96);
                int y = vertical ? offset + MulDiv(3, dpi, 96) : (cell_h - icon_px) / 2;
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

static void RefreshWidget() {
    MONITORINFOEXW monitor = {};
    HWND bar = FindSelectedTaskbar(monitor);
    HWND foreground = GetForegroundWindow();
    RECT bar_rect = {}, foreground_rect = {}, intersection = {};
    if (!bar || !IsWindowVisible(bar) || !GetWindowRect(bar, &bar_rect) ||
        !IntersectRect(&bar_rect, &bar_rect, &monitor.rcMonitor) ||
        (foreground && foreground != GetShellWindow() && foreground != bar && !IsZoomed(foreground) &&
         GetWindowRect(foreground, &foreground_rect) &&
         IntersectRect(&intersection, &foreground_rect, &monitor.rcMonitor) &&
         EqualRect(&intersection, &monitor.rcMonitor))) {
        ShowWindow(g_widget.window, SW_HIDE);
        return;
    }

    const bool vertical = bar_rect.bottom - bar_rect.top > bar_rect.right - bar_rect.left;
    const LONG thickness = vertical ? bar_rect.right - bar_rect.left : bar_rect.bottom - bar_rect.top;
    UINT dpi = GetWindowDpiSafe(bar);
    int cell_w = vertical ? std::min<LONG>(MulDiv(54, dpi, 96), thickness - MulDiv(6, dpi, 96)) : MulDiv(68, dpi, 96);
    int cell_h = MulDiv(vertical ? 39 : 26, dpi, 96);
    if (thickness < MulDiv(vertical ? 39 : 30, dpi, 96)) {
        ShowWindow(g_widget.window, SW_HIDE);
        return;
    }

    HWND classic_list = nullptr;
    EnumChildWindows(bar, FindClassicTaskList, reinterpret_cast<LPARAM>(&classic_list));
    const Span space = classic_list ? FindClassicSpace(classic_list, bar_rect, vertical) : FindModernSpace(bar, bar_rect, vertical);
    const int gap = MulDiv(4, dpi, 96);
    const int cell = vertical ? cell_h : cell_w;
    size_t visible = FitCapsules(space, cell, gap, g_widget.count);
    if (!visible) {
        ShowWindow(g_widget.window, SW_HIDE);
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
    if (g_widget.dirty || g_widget.dpi != dpi || g_widget.vertical != vertical || !EqualRect(&g_widget.bounds, &bounds)) {
        if (!DrawWidget(bounds, cell_w, cell_h, gap, MulDiv(17, dpi, 96), visible, dpi, vertical)) {
            ShowWindow(g_widget.window, SW_HIDE);
            return;
        }
        g_widget.bounds = bounds;
        g_widget.dpi = dpi;
        g_widget.vertical = vertical;
        g_widget.dirty = false;
    }
    /* Stay immediately above Explorer's bar without covering unrelated topmost windows. */
    HWND above_bar = GetWindow(bar, GW_HWNDPREV);
    if (above_bar != g_widget.window || !IsWindowVisible(g_widget.window)) {
        UINT flags = SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE;
        if (above_bar == g_widget.window) flags |= SWP_NOZORDER;
        SetWindowPos(g_widget.window, above_bar ? above_bar : HWND_TOPMOST, 0, 0, 0, 0, flags);
    }
}

static LRESULT CALLBACK WidgetWindowProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == 1) {
        RefreshWidget();
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

void ShutdownTaskbarBattery() {
    if (g_widget.window) {
        DestroyWindow(g_widget.window);
        g_widget.window = nullptr;
    }
    for (BatteryCapsule &item : g_widget.items) {
        if (item.icon) DestroyIcon(item.icon);
        item = {};
    }
    g_widget.count = 0;
    g_widget.factory.Reset();
    g_widget.text.Reset();
    g_widget.automation.Reset();
}

void SyncTaskbarBattery(const TaskbarBatteryView *items, size_t count, bool dark) {
    const wchar_t *display = GetState().taskbar_display;
    if (!display[0] || !count) {
        if (g_widget.window) ShutdownTaskbarBattery();
        return;
    }
    bool changed = count != g_widget.count || dark != g_widget.dark || wcscmp(display, g_widget.display) != 0;
    if (!g_widget.window) {
        HINSTANCE instance = GetModuleHandleW(nullptr);
        static const wchar_t *kClass = L"OctansTaskbarBattery";
        static bool registered = false;
        if (!registered) {
            WNDCLASSW window_class = {};
            window_class.lpfnWndProc = WidgetWindowProc;
            window_class.hInstance = instance;
            window_class.lpszClassName = kClass;
            registered = RegisterClassW(&window_class) != 0;
            if (!registered) return;
        }
        g_widget.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            kClass, Tr(STR_TASKBAR_BATTERY), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
        if (!g_widget.window) return;
        DisableWindowIme(g_widget.window);
        SetTimer(g_widget.window, 1, 750, nullptr);
        changed = true;
    }
    wcscpy(g_widget.display, display);
    g_widget.dark = dark;
    for (size_t i = 0; i < count; ++i) {
        BatteryCapsule &item = g_widget.items[i];
        const octans_device_view_t &device = *items[i].device;
        int percent = device.power_state == OCTANS_PWR_OFFLINE ? -1 : device.battery_percent;
        bool estimated = device.is_estimated != 0;
        if (item.percent != percent || item.estimated != estimated) changed = true;
        item.percent = percent;
        item.estimated = estimated;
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
    if (changed) {
        g_widget.dirty = true;
        RefreshWidget();
    }
}

} /* namespace octans_ui */

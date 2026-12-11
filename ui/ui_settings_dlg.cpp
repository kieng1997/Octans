#include "ui_settings_dlg.h"
#include "ui_i18n.h"
#include "ui_theme.h"
#include "ui_fonts.h"
#include <mmsystem.h>
#include <stdio.h>

namespace octans_ui {

static constexpr UINT_PTR TIMER_SETTINGS_ANIM = 1;

struct DropdownPopupState;

enum SettingsHit : int {
    SET_HIT_NONE = 0,
    SET_HIT_CLOSE,
    SET_HIT_THEME_AUTO,
    SET_HIT_THEME_LIGHT,
    SET_HIT_THEME_DARK,
    SET_HIT_AUTOSTART,
    SET_HIT_AUTO_UPDATE,
    SET_HIT_DISPLAY_MODE,
    SET_HIT_TASKBAR_MONITOR,
    SET_HIT_LANG_0,
    SET_HIT_LANG_1,
    SET_HIT_LANG_2,
    SET_HIT_LANG_3,
    SET_HIT_LANG_4,
    SET_HIT_LANG_5
};

struct SettingsState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    UINT dpi = 96;
    float logical_w = 280.0f;
    float logical_h = 396.0f;

    bool ready_for_dismiss = false;
    bool dropdown_open = false;
    DropdownPopupState *active_dropdown = nullptr;
    int open_dropdown_hit = SET_HIT_NONE;
    bool close_parent_chain = false;
    bool done = false;
    bool mouse_tracked = false;
    int focused_hit = SET_HIT_NONE;
    int hover_zone = SET_HIT_NONE;

    bool anim_active = false;
    bool anim_period_active = false;
    LARGE_INTEGER qpc_freq = {};
    LARGE_INTEGER qpc_last = {};
    float auto_pos = 0.0f;
    float auto_target = 0.0f;
    float upd_pos = 0.0f;
    float upd_target = 0.0f;
    float close_ht = 0.0f;
    float theme_seg_pos = 0.0f;
    float theme_seg_target = 0.0f;
    float theme_blend = 0.0f;
    float theme_blend_target = 0.0f;
    float theme_press_t = 0.0f;

    D2D1_RECT_F rc_header = {};
    D2D1_RECT_F rc_close = {};
    D2D1_RECT_F rc_gen_card = {};
    D2D1_RECT_F rc_theme_row = {};
    D2D1_RECT_F rc_theme_track = {};
    D2D1_RECT_F rc_theme_seg[3] = {};
    D2D1_RECT_F rc_autostart = {};
    D2D1_RECT_F rc_auto_update = {};
    D2D1_RECT_F rc_display_mode = {};
    D2D1_RECT_F rc_taskbar_monitor = {};
    D2D1_RECT_F rc_lang_card = {};
    D2D1_RECT_F rc_lang[UI_LANG_COUNT] = {};

    ComPtr<ID2D1Factory> d2d_factory;
    ComPtr<ID2D1DCRenderTarget> rt;
    ComPtr<ID2D1StrokeStyle> round_stroke;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> fmt_title;
    ComPtr<IDWriteTextFormat> fmt_sec;
    ComPtr<IDWriteTextFormat> fmt_item;
    ComPtr<IDWriteTextFormat> fmt_sub;
    ComPtr<IDWriteTextFormat> fmt_hint;
    ComPtr<IDWriteTextFormat> fmt_pill;
};

static bool PtInS(const D2D1_RECT_F &r, float x, float y) {
    return (r.right > r.left) && (r.bottom > r.top) &&
           x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

static D2D1_COLOR_F LerpColorS(const D2D1_COLOR_F &a, const D2D1_COLOR_F &b, float t) {
    float k = ClampF(t, 0.0f, 1.0f);
    return MakeColor(
        LerpF(a.r, b.r, k),
        LerpF(a.g, b.g, k),
        LerpF(a.b, b.b, k),
        LerpF(a.a, b.a, k)
    );
}

static void LayoutSettings(SettingsState &s, float max_logical_h = 0.0f) {
    const float w = 280.0f;
    s.logical_w = w;

    bool show_monitor = (GetState().display_mode != DISPLAY_MODE_TRAY_ONLY);
    float normal_h = show_monitor ? 538.0f : 448.0f;
    bool compact = (max_logical_h > 0.0f && normal_h > max_logical_h);

    float header_h = compact ? 38.0f : 46.0f;
    float close_sz = compact ? 24.0f : 28.0f;
    float close_y  = (header_h - close_sz) * 0.5f;
    s.rc_header = MakeRect(0.0f, 0.0f, w, header_h);
    s.rc_close  = MakeRect(w - 10.0f - close_sz, close_y, w - 10.0f, close_y + close_sz);

    const float pad_x = 14.0f;
    const float card_l = pad_x;
    const float card_r = w - pad_x;

    float y = compact ? 56.0f : 66.0f;
    float theme_h = compact ? 54.0f : 62.0f;
    s.rc_theme_row = MakeRect(card_l + 4.0f, y + (compact ? 2.0f : 4.0f), card_r - 4.0f, y + theme_h - 2.0f);
    float tr_l = s.rc_theme_row.left + 8.0f;
    float tr_r = s.rc_theme_row.right - 8.0f;
    float tr_t = s.rc_theme_row.top + (compact ? 20.0f : 24.0f);
    float tr_b = s.rc_theme_row.bottom - (compact ? 2.0f : 3.0f);
    s.rc_theme_track = MakeRect(tr_l, tr_t, tr_r, tr_b);
    float inner_seg_w = (tr_r - tr_l - 4.0f) / 3.0f;
    for (int i = 0; i < 3; ++i) {
        float sx0 = tr_l + 2.0f + inner_seg_w * static_cast<float>(i);
        s.rc_theme_seg[i] = MakeRect(sx0, tr_t + 2.0f, sx0 + inner_seg_w, tr_b - 2.0f);
    }

    float gen_y = y + theme_h;
    float row_h = compact ? 44.0f : 52.0f;
    float mode_y = gen_y + row_h * 2.0f;
    float dd_h = compact ? 40.0f : 46.0f;

    s.rc_autostart    = MakeRect(card_l + 4.0f, gen_y + 2.0f, card_r - 4.0f, gen_y + row_h - 2.0f);
    s.rc_auto_update  = MakeRect(card_l + 4.0f, gen_y + row_h + 2.0f, card_r - 4.0f, mode_y - 2.0f);
    s.rc_display_mode = MakeRect(card_l + 4.0f, mode_y + 2.0f, card_r - 4.0f, mode_y + 2.0f + dd_h);

    if (show_monitor) {
        float mon_y = mode_y + (compact ? 44.0f : 50.0f);
        s.rc_taskbar_monitor = MakeRect(card_l + 4.0f, mon_y + 2.0f, card_r - 4.0f, mon_y + 2.0f + dd_h);
        s.rc_gen_card        = MakeRect(card_l, y, card_r, mon_y + (compact ? 74.0f : 92.0f));
    } else {
        s.rc_taskbar_monitor = {};
        s.rc_gen_card        = MakeRect(card_l, y, card_r, mode_y + dd_h + 4.0f);
    }
    y = s.rc_gen_card.bottom + (compact ? 22.0f : 32.0f);

    /* 3 rows x 2 columns language selector grid inside its own rounded card */
    float cell_pad = compact ? 5.0f : 7.0f;
    float col_gap = 6.0f;
    float row_gap = compact ? 4.0f : 6.0f;
    float cell_h = compact ? 25.0f : 30.0f;
    float inner_w = (card_r - card_l) - cell_pad * 2.0f;
    float cell_w = (inner_w - col_gap) / 2.0f;
    float card_h = cell_pad * 2.0f + cell_h * 3.0f + row_gap * 2.0f;
    s.rc_lang_card = MakeRect(card_l, y, card_r, y + card_h);

    for (int i = 0; i < UI_LANG_COUNT; ++i) {
        int row = i / 2;
        int col = i % 2;
        float x0 = card_l + cell_pad + static_cast<float>(col) * (cell_w + col_gap);
        float y0 = y + cell_pad + static_cast<float>(row) * (cell_h + row_gap);
        s.rc_lang[i] = MakeRect(x0, y0, x0 + cell_w, y0 + cell_h);
    }

    s.logical_h = y + card_h + (compact ? 10.0f : 16.0f);
}

static bool EnsureSettingsResources(SettingsState &s) {
    if (!s.d2d_factory) {
        D2D1_FACTORY_OPTIONS fo = {};
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                __uuidof(ID2D1Factory),
                &fo,
                s.d2d_factory.PutVoid()))) {
            return false;
        }
        D2D1_STROKE_STYLE_PROPERTIES sp = {};
        sp.startCap = D2D1_CAP_STYLE_ROUND;
        sp.endCap = D2D1_CAP_STYLE_ROUND;
        sp.lineJoin = D2D1_LINE_JOIN_ROUND;
        s.d2d_factory->CreateStrokeStyle(sp, nullptr, 0, s.round_stroke.Put());
    }
    if (!s.dwrite) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown **>(s.dwrite.Put())))) {
            return false;
        }
        auto mk = [&](ComPtr<IDWriteTextFormat> &out, DWRITE_FONT_WEIGHT wt, float sz, DWRITE_TEXT_ALIGNMENT al) {
            CreateOctansTextFormat(s.dwrite.Get(), wt, sz, al, DWRITE_FONT_STRETCH_NORMAL, true, out);
        };
        mk(s.fmt_title, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(s.fmt_sec,   DWRITE_FONT_WEIGHT_REGULAR,   11.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(s.fmt_item,  DWRITE_FONT_WEIGHT_REGULAR,   12.6f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(s.fmt_sub,   DWRITE_FONT_WEIGHT_REGULAR,   10.2f, DWRITE_TEXT_ALIGNMENT_LEADING);
        CreateOctansTextFormat(s.dwrite.Get(), DWRITE_FONT_WEIGHT_REGULAR, 10.2f,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_STRETCH_NORMAL, false, s.fmt_hint);
        if (s.fmt_hint) s.fmt_hint->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        mk(s.fmt_pill,  DWRITE_FONT_WEIGHT_REGULAR,   11.6f, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (!s.rt) {
        D2D1_RENDER_TARGET_PROPERTIES rtp = {};
        rtp.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        rtp.dpiX = static_cast<float>(s.dpi);
        rtp.dpiY = static_cast<float>(s.dpi);
        if (FAILED(s.d2d_factory->CreateDCRenderTarget(&rtp, s.rt.Put()))) {
            return false;
        }
    }
    return s.rt.Get() != nullptr;
}

static void RepaintSettings(SettingsState &s) {
    if (s.hwnd) {
        InvalidateRect(s.hwnd, nullptr, FALSE);
    }
}

static const wchar_t *DescribeDisplayMode(BatteryDisplayMode mode) {
    switch (mode) {
        case DISPLAY_MODE_TASKBAR_ONLY: return Tr(STR_TASKBAR_ONLY);
        case DISPLAY_MODE_BOTH:         return Tr(STR_TASKBAR_BOTH);
        case DISPLAY_MODE_TRAY_ONLY:
        default:                        return Tr(STR_TASKBAR_TRAY_ONLY);
    }
}

static void FormatDisplayName(const wchar_t *device, wchar_t (&name)[64]) {
    static constexpr wchar_t prefix[] = L"\\\\.\\DISPLAY";
    constexpr size_t prefix_len = ARRAYSIZE(prefix) - 1;
    const wchar_t *number = _wcsnicmp(device, prefix, prefix_len) == 0 ? device + prefix_len : device;
    _snwprintf(name, ARRAYSIZE(name) - 1, Tr(STR_TASKBAR_DISPLAY_FMT), number);
    name[ARRAYSIZE(name) - 1] = L'\0';
}

/* Unified Apple/Octans Direct2D custom dropdown popup (matches Settings & Popover Menu theme). */
static constexpr int kMaxDropdownItems = 12;

struct DropdownItem {
    wchar_t label[96] = {};
    wchar_t meta[48] = {};
    wchar_t value[CCHDEVICENAME] = {};
    bool selected = false;
};

struct DropdownPopupState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    UINT dpi = 96;
    float logical_w = 244.0f;
    float logical_h = 44.0f;
    const DropdownItem *items = nullptr;
    int count = 0;
    int hover_index = -1;
    int chosen_index = -1;
    bool ready_for_dismiss = false;
    bool done = false;
    bool dismissed_outside_owner = false;
    bool mouse_tracked = false;
    D2D1_RECT_F item_rc[kMaxDropdownItems] = {};

    ComPtr<ID2D1Factory> d2d_factory;
    ComPtr<ID2D1DCRenderTarget> rt;
    ComPtr<ID2D1StrokeStyle> round_stroke;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> fmt_item;
    ComPtr<IDWriteTextFormat> fmt_meta;
};

static bool EnsureDropdownResources(DropdownPopupState &d) {
    if (!d.d2d_factory) {
        D2D1_FACTORY_OPTIONS fo = {};
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                __uuidof(ID2D1Factory),
                &fo,
                d.d2d_factory.PutVoid()))) {
            return false;
        }
        D2D1_STROKE_STYLE_PROPERTIES sp = {};
        sp.startCap = D2D1_CAP_STYLE_ROUND;
        sp.endCap = D2D1_CAP_STYLE_ROUND;
        sp.lineJoin = D2D1_LINE_JOIN_ROUND;
        d.d2d_factory->CreateStrokeStyle(sp, nullptr, 0, d.round_stroke.Put());
    }
    if (!d.dwrite) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown **>(d.dwrite.Put())))) {
            return false;
        }
        CreateOctansTextFormat(d.dwrite.Get(), DWRITE_FONT_WEIGHT_REGULAR, 12.2f,
                               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_STRETCH_NORMAL, true, d.fmt_item);
        CreateOctansTextFormat(d.dwrite.Get(), DWRITE_FONT_WEIGHT_REGULAR, 10.4f,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_FONT_STRETCH_NORMAL, true, d.fmt_meta);
    }
    if (!d.rt) {
        D2D1_RENDER_TARGET_PROPERTIES rtp = {};
        rtp.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        rtp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        rtp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        rtp.dpiX = static_cast<float>(d.dpi);
        rtp.dpiY = static_cast<float>(d.dpi);
        if (FAILED(d.d2d_factory->CreateDCRenderTarget(&rtp, d.rt.Put()))) {
            return false;
        }
    }
    return d.rt.Get() != nullptr;
}

static void RenderDropdownToDC(DropdownPopupState &d, HDC target_dc) {
    if (!target_dc || !d.hwnd || !EnsureDropdownResources(d)) return;

    RECT crc = {};
    GetClientRect(d.hwnd, &crc);
    int pw = crc.right - crc.left;
    int ph = crc.bottom - crc.top;
    if (pw < 2 || ph < 2) return;

    HDC mem_dc = CreateCompatibleDC(target_dc);
    HBITMAP bmp = CreateCompatibleBitmap(target_dc, pw, ph);
    if (!mem_dc || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mem_dc) DeleteDC(mem_dc);
        return;
    }
    HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);

    bool dk = GetState().is_dark;
    ThemePalette pal = GetThemePalette(dk);
    ID2D1DCRenderTarget *rt = d.rt.Get();

    if (SUCCEEDED(rt->BindDC(mem_dc, &crc))) {
        rt->BeginDraw();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ApplyCrispTextRenderingParams(d.dwrite.Get(), rt);

        D2D1_COLOR_F bg_col  = dk ? HexColor(0x242429, 1.0f) : HexColor(0xFFFFFF, 1.0f);
        D2D1_COLOR_F bd_col  = dk ? MakeColor(1, 1, 1, 0.14f) : MakeColor(0, 0, 0, 0.10f);
        D2D1_COLOR_F row_hov = dk ? MakeColor(1, 1, 1, 0.085f) : MakeColor(0, 0, 0, 0.048f);
        D2D1_COLOR_F accent  = dk ? HexColor(0x30D158, 1.0f) : HexColor(0x28B857, 1.0f);

        rt->Clear(bg_col);

        ComPtr<ID2D1SolidColorBrush> b;
        rt->CreateSolidColorBrush(pal.text_primary, b.Put());
        if (b) {
            b->SetColor(bd_col);
            rt->DrawRoundedRectangle(
                MakeRoundedRect(MakeRect(0.5f, 0.5f, d.logical_w - 0.5f, d.logical_h - 0.5f), 7.5f, 7.5f),
                b.Get(), 1.0f
            );

            for (int i = 0; i < d.count && i < kMaxDropdownItems; ++i) {
                const DropdownItem &it = d.items[i];
                const D2D1_RECT_F &r = d.item_rc[i];
                bool hov = (d.hover_index == i);

                if (it.selected) {
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, dk ? (hov ? 0.24f : 0.17f) : (hov ? 0.16f : 0.11f)));
                    rt->FillRoundedRectangle(MakeRoundedRect(r, 6.5f, 6.5f), b.Get());
                } else if (hov) {
                    b->SetColor(row_hov);
                    rt->FillRoundedRectangle(MakeRoundedRect(r, 6.5f, 6.5f), b.Get());
                }

                float right_limit = r.right - (it.selected ? 26.0f : 10.0f);
                if (it.meta[0] && d.fmt_meta) {
                    float meta_w = 72.0f;
                    b->SetColor(pal.text_muted);
                    rt->DrawText(it.meta, static_cast<UINT32>(wcslen(it.meta)), d.fmt_meta.Get(),
                                 MakeRect(right_limit - meta_w, r.top, right_limit, r.bottom), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    right_limit -= (meta_w + 4.0f);
                }

                if (d.fmt_item) {
                    b->SetColor(it.selected ? accent : pal.text_primary);
                    rt->DrawText(it.label, static_cast<UINT32>(wcslen(it.label)), d.fmt_item.Get(),
                                 MakeRect(r.left + 10.0f, r.top, right_limit, r.bottom), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }

                if (it.selected) {
                    float cx = r.right - 14.0f;
                    float cy = (r.top + r.bottom) * 0.5f;
                    b->SetColor(accent);
                    rt->DrawLine(MakePt(cx - 3.6f, cy + 0.2f), MakePt(cx - 1.0f, cy + 2.8f), b.Get(), 1.55f, d.round_stroke.Get());
                    rt->DrawLine(MakePt(cx - 1.0f, cy + 2.8f), MakePt(cx + 3.8f, cy - 2.6f), b.Get(), 1.55f, d.round_stroke.Get());
                }
            }
        }

        HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            d.rt.Reset();
        }
    }

    BitBlt(target_dc, 0, 0, pw, ph, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
}

static int HitTestDropdown(const DropdownPopupState &d, float dx, float dy) {
    for (int i = 0; i < d.count && i < kMaxDropdownItems; ++i) {
        if (PtInS(d.item_rc[i], dx, dy)) return i;
    }
    return -1;
}

static void DismissDropdown(DropdownPopupState &d, bool outside_owner) {
    if (d.done) return;
    d.done = true;
    d.dismissed_outside_owner = outside_owner;
    if (d.hwnd) {
        ShowWindow(d.hwnd, SW_HIDE);
        PostMessageW(d.hwnd, WM_NULL, 0, 0);
    }
}

static LRESULT CALLBACK DropdownWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *d = reinterpret_cast<DropdownPopupState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        case WM_SETCURSOR:
            if (d && LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (d->hover_index >= 0) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
            if (d) {
                if (!d->mouse_tracked) {
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                    d->mouse_tracked = (TrackMouseEvent(&tme) != FALSE);
                }
                float scale = static_cast<float>(d->dpi) / 96.0f;
                float dx = static_cast<float>(static_cast<short>(LOWORD(lp))) / scale;
                float dy = static_cast<float>(static_cast<short>(HIWORD(lp))) / scale;
                int hz = HitTestDropdown(*d, dx, dy);
                if (hz != d->hover_index) {
                    d->hover_index = hz;
                    SetCursor(LoadCursorW(nullptr, (hz >= 0) ? IDC_HAND : IDC_ARROW));
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;

        case WM_MOUSELEAVE:
            if (d) {
                d->mouse_tracked = false;
                if (d->hover_index != -1) {
                    d->hover_index = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;

        case WM_LBUTTONUP:
            if (d) {
                float scale = static_cast<float>(d->dpi) / 96.0f;
                float dx = static_cast<float>(static_cast<short>(LOWORD(lp))) / scale;
                float dy = static_cast<float>(static_cast<short>(HIWORD(lp))) / scale;
                int hz = HitTestDropdown(*d, dx, dy);
                if (hz >= 0 && hz < d->count) {
                    d->chosen_index = hz;
                    DismissDropdown(*d, false);
                }
            }
            return 0;

        case WM_KEYDOWN:
            if (d) {
                if (wp == VK_ESCAPE) {
                    DismissDropdown(*d, false);
                    return 0;
                }
                if (wp == VK_DOWN && d->count > 0) {
                    d->hover_index = (d->hover_index + 1) % d->count;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wp == VK_UP && d->count > 0) {
                    d->hover_index = (d->hover_index <= 0) ? (d->count - 1) : (d->hover_index - 1);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if ((wp == VK_RETURN || wp == VK_SPACE) && d->hover_index >= 0 && d->hover_index < d->count) {
                    d->chosen_index = d->hover_index;
                    DismissDropdown(*d, false);
                    return 0;
                }
            }
            break;

        case WM_ACTIVATE:
            if (d && LOWORD(wp) == WA_INACTIVE && d->ready_for_dismiss) {
                HWND activated = reinterpret_cast<HWND>(lp);
                bool over_owner = false;
                if (d->owner) {
                    POINT cur = {};
                    RECT orc = {};
                    over_owner = GetCursorPos(&cur) && GetWindowRect(d->owner, &orc) &&
                                 PtInRect(&orc, cur) != FALSE;
                }
                /* Clicking the settings window that owns this popup: keep the popup
                 * alive so the owner's WM_LBUTTONUP can close it. Dismissing it here
                 * would make the same mouse release immediately re-open it, so the
                 * trigger row could never be toggled off. */
                if (activated == d->owner ||
                    (over_owner && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0)) {
                    return 0;
                }
                DismissDropdown(*d, activated != d->owner && !over_owner);
            }
            return 0;

        case WM_ACTIVATEAPP:
            if (d && wp == FALSE && d->ready_for_dismiss) {
                DismissDropdown(*d, true);
            }
            return 0;

        case WM_CANCELMODE:
            if (d && d->ready_for_dismiss) {
                DismissDropdown(*d, false);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (d) RenderDropdownToDC(*d, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int ShowSettingsDropdown(
    SettingsState &s,
    const D2D1_RECT_F &trigger_rc,
    const DropdownItem *items,
    int count,
    bool *out_outside_owner
) {
    if (out_outside_owner) *out_outside_owner = false;
    if (!s.hwnd || !items || count <= 0) return -1;
    if (count > kMaxDropdownItems) count = kMaxDropdownItems;

    static const wchar_t *kDropdownClass = L"OctansSettingsDropdownWnd";
    static bool registered = false;
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = DropdownWndProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kDropdownClass;
        RegisterClassExW(&wc);
        registered = true;
    }

    DropdownPopupState d = {};
    d.owner = s.hwnd;
    d.dpi = s.dpi;
    d.items = items;
    d.count = count;
    d.logical_w = trigger_rc.right - trigger_rc.left;
    if (d.logical_w < 180.0f) d.logical_w = 180.0f;

    const float pad = 5.0f;
    const float row_h = 31.0f;
    const float gap = 2.0f;
    float y = pad;
    for (int i = 0; i < count; ++i) {
        d.item_rc[i] = MakeRect(pad, y, d.logical_w - pad, y + row_h);
        if (items[i].selected) d.hover_index = i;
        y += row_h + ((i + 1 < count) ? gap : 0.0f);
    }
    d.logical_h = y + pad;

    float scale = static_cast<float>(d.dpi) / 96.0f;
    int px_w = static_cast<int>(ceilf(d.logical_w * scale));
    int px_h = static_cast<int>(ceilf(d.logical_h * scale));
    int gap_px = static_cast<int>(ceilf(4.0f * scale));
    int margin = static_cast<int>(ceilf(6.0f * scale));

    POINT tl = { static_cast<LONG>(roundf(trigger_rc.left * scale)), static_cast<LONG>(roundf(trigger_rc.top * scale)) };
    POINT bl = { static_cast<LONG>(roundf(trigger_rc.left * scale)), static_cast<LONG>(roundf(trigger_rc.bottom * scale)) };
    ClientToScreen(s.hwnd, &tl);
    ClientToScreen(s.hwnd, &bl);

    int x = bl.x;
    int py = bl.y + gap_px;
    HMONITOR mon = MonitorFromWindow(s.hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        if (py + px_h > mi.rcWork.bottom - margin) {
            py = tl.y - gap_px - px_h;
        }
        if (py < mi.rcWork.top + margin) py = mi.rcWork.top + margin;
        if (x + px_w > mi.rcWork.right - margin) x = mi.rcWork.right - margin - px_w;
        if (x < mi.rcWork.left + margin) x = mi.rcWork.left + margin;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kDropdownClass,
        L"OctansDropdown",
        WS_POPUP,
        x, py, px_w, px_h,
        s.hwnd,
        nullptr,
        hinst,
        &d
    );
    if (!hwnd) return -1;
    d.hwnd = hwnd;
    DisableWindowIme(hwnd);

    BOOL dark_val = GetState().is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark_val, sizeof(dark_val));
    DWORD corner = 2; /* DWMWCP_ROUND */
    DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner));

    s.dropdown_open = true;
    s.active_dropdown = &d;
    RepaintSettings(s);

    d.ready_for_dismiss = false;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    d.ready_for_dismiss = true;

    MSG msg = {};
    BOOL gm = 0;
    bool saw_wm_quit = false;
    WPARAM quit_wp = 0;
    while (!d.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (d.done) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            DismissDropdown(d, false);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (gm == 0 && !d.done) {
        saw_wm_quit = true;
        quit_wp = msg.wParam;
    }

    int chosen = d.chosen_index;
    bool outside = d.dismissed_outside_owner;

    d.rt.Reset();
    d.round_stroke.Reset();
    d.fmt_meta.Reset();
    d.fmt_item.Reset();
    d.dwrite.Reset();
    d.d2d_factory.Reset();
    DestroyWindow(hwnd);

    s.dropdown_open = false;
    s.active_dropdown = nullptr;
    s.open_dropdown_hit = SET_HIT_NONE;

    if (saw_wm_quit) {
        PostQuitMessage(static_cast<int>(quit_wp));
    }
    if (out_outside_owner) *out_outside_owner = outside;
    return chosen;
}

struct MonitorCollectCtx {
    DropdownItem *items;
    int count;
    int cap;
};

static BOOL CALLBACK CollectMonitorOption(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto *ctx = reinterpret_cast<MonitorCollectCtx *>(data);
    if (!ctx || ctx->count >= ctx->cap) return FALSE;
    MONITORINFOEXW info = {};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO *>(&info))) return TRUE;

    DropdownItem &it = ctx->items[ctx->count++];
    it = {};
    wchar_t name[64] = {};
    FormatDisplayName(info.szDevice, name);
    wcsncpy(it.label, name, ARRAYSIZE(it.label) - 1);
    _snwprintf(it.meta, ARRAYSIZE(it.meta) - 1, L"%ld\u00d7%ld",
               info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top);
    wcsncpy(it.value, info.szDevice, CCHDEVICENAME - 1);
    it.selected = (_wcsicmp(info.szDevice, GetState().taskbar_display) == 0);
    return TRUE;
}

static void DismissSettings(SettingsState &s);

static void ShowDisplayModeDropdown(SettingsState &s) {
    const BatteryDisplayMode cur = GetState().display_mode;
    DropdownItem items[3] = {};
    wcsncpy(items[0].label, Tr(STR_TASKBAR_TRAY_ONLY), ARRAYSIZE(items[0].label) - 1);
    items[0].selected = (cur == DISPLAY_MODE_TRAY_ONLY);
    wcsncpy(items[1].label, Tr(STR_TASKBAR_ONLY), ARRAYSIZE(items[1].label) - 1);
    items[1].selected = (cur == DISPLAY_MODE_TASKBAR_ONLY);
    wcsncpy(items[2].label, Tr(STR_TASKBAR_BOTH), ARRAYSIZE(items[2].label) - 1);
    items[2].selected = (cur == DISPLAY_MODE_BOTH);

    s.open_dropdown_hit = SET_HIT_DISPLAY_MODE;
    bool outside = false;
    int chosen = ShowSettingsDropdown(s, s.rc_display_mode, items, 3, &outside);
    if (chosen >= 0 && chosen <= 2) {
        BatteryDisplayMode next_mode = static_cast<BatteryDisplayMode>(chosen);
        if (next_mode != cur) {
            ActionSetDisplayMode(next_mode);
            s.close_parent_chain = true;
            DismissSettings(s);
            return;
        }
    }
    if (outside && chosen < 0) {
        DismissSettings(s);
        return;
    }
    if (!s.done && s.hwnd) {
        SetForegroundWindow(s.hwnd);
        SetActiveWindow(s.hwnd);
        RepaintSettings(s);
    }
}

static void ShowTaskbarMonitorDropdown(SettingsState &s) {
    DropdownItem items[kMaxDropdownItems] = {};
    MonitorCollectCtx ctx = { items, 0, kMaxDropdownItems };
    EnumDisplayMonitors(nullptr, nullptr, CollectMonitorOption, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.count <= 0) return;

    s.open_dropdown_hit = SET_HIT_TASKBAR_MONITOR;
    bool outside = false;
    int chosen = ShowSettingsDropdown(s, s.rc_taskbar_monitor, items, ctx.count, &outside);
    if (chosen >= 0 && chosen < ctx.count && items[chosen].value[0]) {
        if (_wcsicmp(items[chosen].value, GetState().taskbar_display) != 0) {
            ActionSetTaskbarDisplay(items[chosen].value);
            s.close_parent_chain = true;
            DismissSettings(s);
            return;
        }
    }
    if (outside && chosen < 0) {
        DismissSettings(s);
        return;
    }
    if (!s.done && s.hwnd) {
        SetForegroundWindow(s.hwnd);
        SetActiveWindow(s.hwnd);
        RepaintSettings(s);
    }
}

static void DrawSettingsSlidersGlyph(
    ID2D1RenderTarget *rt,
    ID2D1Brush *brush,
    ID2D1StrokeStyle *stroke,
    float cx, float cy,
    float r
) {
    float x0 = cx - r;
    float x1 = cx + r;
    float y1 = cy - r * 0.46f;
    float y2 = cy + r * 0.46f;
    float kr = r * 0.31f;
    float kx1 = cx + r * 0.30f;
    float kx2 = cx - r * 0.30f;

    rt->DrawLine(MakePt(x0, y1), MakePt(kx1 - kr, y1), brush, 1.35f, stroke);
    rt->DrawLine(MakePt(kx1 + kr, y1), MakePt(x1, y1), brush, 1.35f, stroke);
    rt->DrawEllipse(MakeEllipse(kx1, y1, kr, kr), brush, 1.35f);

    rt->DrawLine(MakePt(x0, y2), MakePt(kx2 - kr, y2), brush, 1.35f, stroke);
    rt->DrawLine(MakePt(kx2 + kr, y2), MakePt(x1, y2), brush, 1.35f, stroke);
    rt->DrawEllipse(MakeEllipse(kx2, y2, kr, kr), brush, 1.35f);
}

static void DrawThemeSegGlyph(
    ID2D1Factory *factory,
    ID2D1RenderTarget *rt,
    ID2D1SolidColorBrush *b,
    ID2D1StrokeStyle *stroke,
    int idx,
    float cx, float cy,
    float tb
) {
    if (idx == 0) {
        /* Auto: crisp contrast half-filled circle */
        float r = 4.6f;
        rt->DrawEllipse(MakeEllipse(cx, cy, r, r), b, 1.2f);
        if (factory) {
            ComPtr<ID2D1PathGeometry> geo;
            if (SUCCEEDED(factory->CreatePathGeometry(geo.Put()))) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(geo->Open(sink.Put()))) {
                    sink->BeginFigure(MakePt(cx, cy - r), D2D1_FIGURE_BEGIN_FILLED);
                    D2D1_ARC_SEGMENT arc = {};
                    arc.point = MakePt(cx, cy + r);
                    arc.size = { r, r };
                    arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                    arc.arcSize = D2D1_ARC_SIZE_SMALL;
                    sink->AddArc(arc);
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    rt->FillGeometry(geo.Get(), b);
                }
            }
        }
    } else if (idx == 1) {
        /* Light: mini sun with gently rotating rays */
        float rot_rad = (1.0f - tb) * 0.44f;
        rt->DrawEllipse(MakeEllipse(cx, cy, 2.35f, 2.35f), b, 1.15f);
        for (int k = 0; k < 8; ++k) {
            float a = rot_rad + static_cast<float>(k) * (3.14159265f * 0.25f);
            float ca = cosf(a), sa = sinf(a);
            rt->DrawLine(
                MakePt(cx + ca * 3.7f, cy + sa * 3.7f),
                MakePt(cx + ca * 5.1f, cy + sa * 5.1f),
                b, 1.1f, stroke
            );
        }
    } else if (factory) {
        /* Dark: tilted crescent moon + subtle star glint */
        D2D1_MATRIX_3X2_F prev_xf = {};
        rt->GetTransform(&prev_xf);
        float tilt_deg = LerpF(-18.0f, 0.0f, tb);
        rt->SetTransform(MatrixRotation(tilt_deg, cx, cy));
        ComPtr<ID2D1PathGeometry> moon;
        if (SUCCEEDED(factory->CreatePathGeometry(moon.Put()))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(moon->Open(sink.Put()))) {
                sink->BeginFigure(MakePt(cx + 0.6f, cy - 4.7f), D2D1_FIGURE_BEGIN_FILLED);
                D2D1_ARC_SEGMENT outer_arc = {};
                outer_arc.point = MakePt(cx + 3.9f, cy + 2.9f);
                outer_arc.size = { 4.8f, 4.8f };
                outer_arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
                outer_arc.arcSize = D2D1_ARC_SIZE_LARGE;
                sink->AddArc(outer_arc);
                D2D1_ARC_SEGMENT inner_arc = {};
                inner_arc.point = MakePt(cx + 0.6f, cy - 4.7f);
                inner_arc.size = { 3.7f, 3.7f };
                inner_arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                inner_arc.arcSize = D2D1_ARC_SIZE_SMALL;
                sink->AddArc(inner_arc);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                rt->FillGeometry(moon.Get(), b);
            }
        }
        rt->FillEllipse(MakeEllipse(cx + 3.2f, cy - 2.3f, 0.85f, 0.85f), b);
        rt->SetTransform(prev_xf);
    }
}

static void RenderSettingsToDC(SettingsState &s, HDC target_dc) {
    if (!target_dc || !s.hwnd || !EnsureSettingsResources(s)) return;

    RECT crc = {};
    GetClientRect(s.hwnd, &crc);
    int pw = crc.right - crc.left;
    int ph = crc.bottom - crc.top;
    if (pw < 2 || ph < 2) return;

    HDC mem_dc = CreateCompatibleDC(target_dc);
    HBITMAP bmp = CreateCompatibleBitmap(target_dc, pw, ph);
    if (!mem_dc || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mem_dc) DeleteDC(mem_dc);
        return;
    }
    HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);

    const UiState &st = GetState();
    float tb = ClampF(s.theme_blend, 0.0f, 1.0f);
    ThemePalette pal = LerpThemePalette(GetThemePalette(false), GetThemePalette(true), tb);
    ID2D1DCRenderTarget *rt = s.rt.Get();

    if (SUCCEEDED(rt->BindDC(mem_dc, &crc))) {
        rt->BeginDraw();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ApplyCrispTextRenderingParams(s.dwrite.Get(), rt);

        D2D1_COLOR_F bg_col   = LerpColorS(HexColor(0xF3F4F7, 1.0f), HexColor(0x1C1C20, 1.0f), tb);
        D2D1_COLOR_F card_col = LerpColorS(HexColor(0xFFFFFF, 1.0f), MakeColor(1, 1, 1, 0.055f), tb);
        D2D1_COLOR_F card_bd  = LerpColorS(MakeColor(0, 0, 0, 0.068f), MakeColor(1, 1, 1, 0.095f), tb);
        D2D1_COLOR_F row_hov  = LerpColorS(MakeColor(0, 0, 0, 0.045f), MakeColor(1, 1, 1, 0.075f), tb);
        D2D1_COLOR_F div_col  = LerpColorS(MakeColor(0, 0, 0, 0.065f), MakeColor(1, 1, 1, 0.085f), tb);
        D2D1_COLOR_F accent   = LerpColorS(HexColor(0x28B857, 1.0f), HexColor(0x30D158, 1.0f), tb);

        rt->Clear(bg_col);

        ComPtr<ID2D1SolidColorBrush> b;
        rt->CreateSolidColorBrush(pal.text_primary, b.Put());
        if (b) {
            /* Outer window border & subtle top specular */
            b->SetColor(LerpColorS(MakeColor(0, 0, 0, 0.085f), MakeColor(1, 1, 1, 0.11f), tb));
            rt->DrawRoundedRectangle(
                MakeRoundedRect(MakeRect(0.5f, 0.5f, s.logical_w - 0.5f, s.logical_h - 0.5f), 7.5f, 7.5f),
                b.Get(), 1.0f
            );
            b->SetColor(LerpColorS(MakeColor(1, 1, 1, 0.90f), MakeColor(1, 1, 1, 0.055f), tb));
            rt->DrawLine(MakePt(10.0f, 1.5f), MakePt(s.logical_w - 10.0f, 1.5f), b.Get(), 1.0f);

            /* Header title + horizontal sliders icon */
            float hcy = (s.rc_header.top + s.rc_header.bottom) * 0.5f;
            b->SetColor(accent);
            DrawSettingsSlidersGlyph(rt, b.Get(), s.round_stroke.Get(), 22.0f, hcy + 1.0f, 5.8f);
            b->SetColor(pal.text_primary);
            const wchar_t *hdr_txt = Tr(STR_SETTINGS);
            rt->DrawText(hdr_txt, static_cast<UINT32>(wcslen(hdr_txt)), s.fmt_title.Get(),
                         MakeRect(34.0f, s.rc_header.top + 4.0f, s.rc_close.left - 8.0f, s.rc_header.bottom - 2.0f), b.Get());

            /* Top-right close 'X' button */
            {
                float ccx = (s.rc_close.left + s.rc_close.right) * 0.5f;
                float ccy = (s.rc_close.top + s.rc_close.bottom) * 0.5f;
                if (s.close_ht > 0.004f) {
                    D2D1_COLOR_F c_hov = LerpColorS(MakeColor(0, 0, 0, 0.060f), MakeColor(1, 1, 1, 0.095f), tb);
                    c_hov.a *= s.close_ht;
                    b->SetColor(c_hov);
                    rt->FillEllipse(MakeEllipse(ccx, ccy, 12.0f, 12.0f), b.Get());
                }
                D2D1_COLOR_F base_ink = LerpColorS(HexColor(0x6E6E78, 0.85f), HexColor(0x9898A2, 0.85f), tb);
                D2D1_COLOR_F hov_ink  = LerpColorS(HexColor(0x1C1C1E, 1.0f),  HexColor(0xF5F5F7, 1.0f), tb);
                b->SetColor(LerpColorS(base_ink, hov_ink, s.close_ht));
                float d = 4.1f;
                rt->DrawLine(MakePt(ccx - d, ccy - d), MakePt(ccx + d, ccy + d), b.Get(), 1.35f, s.round_stroke.Get());
                rt->DrawLine(MakePt(ccx + d, ccy - d), MakePt(ccx - d, ccy + d), b.Get(), 1.35f, s.round_stroke.Get());
            }

            /* Section 1: General Card */
            b->SetColor(pal.text_secondary);
            const wchar_t *sec1 = Tr(STR_SETTINGS_GENERAL);
            rt->DrawText(sec1, static_cast<UINT32>(wcslen(sec1)), s.fmt_sec.Get(),
                         MakeRect(18.0f, s.rc_header.bottom, s.logical_w - 18.0f, s.rc_gen_card.top - 2.0f), b.Get());

            auto draw_card = [&](const D2D1_RECT_F &rc) {
                if (tb < 0.99f) {
                    D2D1_RECT_F sh = MakeRect(rc.left, rc.top + 1.0f, rc.right, rc.bottom + 1.0f);
                    b->SetColor(MakeColor(0, 0, 0, 0.032f * (1.0f - tb)));
                    rt->FillRoundedRectangle(MakeRoundedRect(sh, 10.0f, 10.0f), b.Get());
                }
                b->SetColor(card_col);
                rt->FillRoundedRectangle(MakeRoundedRect(rc, 10.0f, 10.0f), b.Get());
                b->SetColor(card_bd);
                rt->DrawRoundedRectangle(
                    MakeRoundedRect(MakeRect(rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f), 9.5f, 9.5f),
                    b.Get(), 1.0f
                );
            };
            draw_card(s.rc_gen_card);

            /* Theme Switcher Row (Auto / Light / Dark) with silky sliding pill thumb & color crossfade */
            {
                const wchar_t *th_lbl = Tr(STR_THEME_MODE);
                b->SetColor(pal.text_primary);
                rt->DrawText(th_lbl, static_cast<UINT32>(wcslen(th_lbl)), s.fmt_item.Get(),
                             MakeRect(s.rc_theme_row.left + 10.0f, s.rc_theme_row.top + 1.0f, s.rc_theme_row.right - 10.0f, s.rc_theme_track.top - 1.0f), b.Get());

                D2D1_COLOR_F track_bg = LerpColorS(MakeColor(0, 0, 0, 0.055f), MakeColor(1, 1, 1, 0.068f), tb);
                D2D1_COLOR_F track_bd = LerpColorS(MakeColor(0, 0, 0, 0.045f), MakeColor(1, 1, 1, 0.080f), tb);
                b->SetColor(track_bg);
                rt->FillRoundedRectangle(MakeRoundedRect(s.rc_theme_track, 8.0f, 8.0f), b.Get());
                b->SetColor(track_bd);
                rt->DrawRoundedRectangle(
                    MakeRoundedRect(MakeRect(s.rc_theme_track.left + 0.5f, s.rc_theme_track.top + 0.5f, s.rc_theme_track.right - 0.5f, s.rc_theme_track.bottom - 0.5f), 7.5f, 7.5f),
                    b.Get(), 1.0f
                );

                /* Hovered segment subtle backdrop */
                for (int i = 0; i < 3; ++i) {
                    int hit = SET_HIT_THEME_AUTO + i;
                    float act = ClampF(1.0f - fabsf(s.theme_seg_pos - static_cast<float>(i)), 0.0f, 1.0f);
                    if (s.hover_zone == hit && act < 0.35f) {
                        b->SetColor(row_hov);
                        rt->FillRoundedRectangle(MakeRoundedRect(s.rc_theme_seg[i], 6.5f, 6.5f), b.Get());
                    }
                }

                /* Sliding pill thumb with tactile press squeeze */
                float seg_w = s.rc_theme_seg[0].right - s.rc_theme_seg[0].left;
                float thumb_l = LerpF(s.rc_theme_seg[0].left, s.rc_theme_seg[2].left, ClampF(s.theme_seg_pos * 0.5f, 0.0f, 1.0f));
                float press_d = ClampF(s.theme_press_t, 0.0f, 1.0f) * 1.0f;
                D2D1_RECT_F thumb_rc = MakeRect(
                    thumb_l + press_d,
                    s.rc_theme_seg[0].top + press_d * 0.6f,
                    thumb_l + seg_w - press_d,
                    s.rc_theme_seg[0].bottom - press_d * 0.6f
                );
                if (tb < 0.99f) {
                    b->SetColor(MakeColor(0, 0, 0, 0.075f * (1.0f - tb)));
                    rt->FillRoundedRectangle(MakeRoundedRect(MakeRect(thumb_rc.left, thumb_rc.top + 1.0f, thumb_rc.right, thumb_rc.bottom + 1.0f), 6.5f, 6.5f), b.Get());
                }
                b->SetColor(LerpColorS(HexColor(0xFFFFFF, 0.99f), MakeColor(1, 1, 1, 0.155f), tb));
                rt->FillRoundedRectangle(MakeRoundedRect(thumb_rc, 6.5f, 6.5f), b.Get());
                b->SetColor(LerpColorS(MakeColor(0, 0, 0, 0.06f), MakeColor(1, 1, 1, 0.14f), tb));
                rt->DrawRoundedRectangle(
                    MakeRoundedRect(MakeRect(thumb_rc.left + 0.5f, thumb_rc.top + 0.5f, thumb_rc.right - 0.5f, thumb_rc.bottom - 0.5f), 6.0f, 6.0f),
                    b.Get(), 1.0f
                );
                if (s.focused_hit >= SET_HIT_THEME_AUTO && s.focused_hit <= SET_HIT_THEME_DARK) {
                    int fi = s.focused_hit - SET_HIT_THEME_AUTO;
                    const D2D1_RECT_F &fr = s.rc_theme_seg[fi];
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, 0.85f));
                    rt->DrawRoundedRectangle(MakeRoundedRect(fr, 6.5f, 6.5f), b.Get(), 1.2f);
                }

                static const StrId kThemeLabels[3] = { STR_THEME_AUTO, STR_THEME_LIGHT, STR_THEME_DARK };
                for (int i = 0; i < 3; ++i) {
                    const D2D1_RECT_F &sr = s.rc_theme_seg[i];
                    float act = ClampF(1.0f - fabsf(s.theme_seg_pos - static_cast<float>(i)), 0.0f, 1.0f);
                    bool hov = (s.hover_zone == (SET_HIT_THEME_AUTO + i));
                    D2D1_COLOR_F ink = LerpColorS(hov ? pal.text_primary : pal.text_secondary, pal.text_primary, act);
                    D2D1_COLOR_F glyph_col = LerpColorS(ink, accent, act * 0.42f);

                    const wchar_t *txt = Tr(kThemeLabels[i]);
                    UINT32 tlen = static_cast<UINT32>(wcslen(txt));
                    float text_w = 24.0f;
                    ComPtr<IDWriteTextLayout> tlay;
                    if (s.dwrite && SUCCEEDED(s.dwrite->CreateTextLayout(txt, tlen, s.fmt_sub.Get(), (sr.right - sr.left) - 18.0f, sr.bottom - sr.top, tlay.Put()))) {
                        DWRITE_TEXT_METRICS tm = {};
                        if (SUCCEEDED(tlay->GetMetrics(&tm))) {
                            text_w = tm.widthIncludingTrailingWhitespace;
                        }
                        tlay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                    float glyph_w = 10.0f;
                    float gap = 4.0f;
                    float total_w = glyph_w + gap + text_w;
                    float scx = (sr.left + sr.right) * 0.5f;
                    float scy = (sr.top + sr.bottom) * 0.5f;
                    float start_x = scx - total_w * 0.5f;
                    if (start_x < sr.left + 4.0f) start_x = sr.left + 4.0f;

                    b->SetColor(glyph_col);
                    DrawThemeSegGlyph(s.d2d_factory.Get(), rt, b.Get(), s.round_stroke.Get(), i, start_x + 5.0f, scy, tb);

                    b->SetColor(ink);
                    if (tlay) {
                        rt->DrawTextLayout(MakePt(start_x + glyph_w + gap, sr.top), tlay.Get(), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    } else {
                        rt->DrawText(txt, tlen, s.fmt_sub.Get(), MakeRect(start_x + glyph_w + gap, sr.top, sr.right - 2.0f, sr.bottom), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }

                float top_div = (s.rc_theme_row.bottom + s.rc_autostart.top) * 0.5f;
                b->SetColor(div_col);
                rt->DrawLine(MakePt(s.rc_gen_card.left + 12.0f, top_div), MakePt(s.rc_gen_card.right - 12.0f, top_div), b.Get(), 1.0f);
            }

            auto draw_switch_row = [&](const D2D1_RECT_F &r, int hit, const wchar_t *title, const wchar_t *desc, float pos) {
                if (s.hover_zone == hit) {
                    b->SetColor(row_hov);
                    rt->FillRoundedRectangle(MakeRoundedRect(r, 7.5f, 7.5f), b.Get());
                }
                float title_t = ((r.bottom - r.top) >= 44.0f) ? (r.top + 6.0f) : (r.top + 3.0f);
                float desc_t  = ((r.bottom - r.top) >= 44.0f) ? (r.top + 24.0f) : (r.top + 20.0f);
                b->SetColor(pal.text_primary);
                rt->DrawText(title, static_cast<UINT32>(wcslen(title)), s.fmt_item.Get(),
                             MakeRect(r.left + 10.0f, title_t, r.right - 50.0f, title_t + 19.0f), b.Get());
                b->SetColor(pal.text_muted);
                rt->DrawText(desc, static_cast<UINT32>(wcslen(desc)), s.fmt_sub.Get(),
                             MakeRect(r.left + 10.0f, desc_t, r.right - 50.0f, r.bottom - 2.0f), b.Get());

                float ap = ClampF(pos, 0.0f, 1.0f);
                float sw_w = 34.0f, sw_h = 19.0f;
                float sw_r = r.right - 10.0f;
                float sw_l = sw_r - sw_w;
                float sw_cy = (r.top + r.bottom) * 0.5f;
                D2D1_RECT_F sw_rc = MakeRect(sw_l, sw_cy - sw_h * 0.5f, sw_r, sw_cy + sw_h * 0.5f);
                D2D1_COLOR_F off_col = LerpColorS(MakeColor(0, 0, 0, 0.16f), MakeColor(1, 1, 1, 0.18f), tb);
                b->SetColor(LerpColorS(off_col, accent, ap));
                rt->FillRoundedRectangle(MakeRoundedRect(sw_rc, sw_h * 0.5f, sw_h * 0.5f), b.Get());

                float knob_r = 7.2f;
                float knob_cx = LerpF(sw_l + knob_r + 2.3f, sw_r - knob_r - 2.3f, ap);
                b->SetColor(HexColor(0xFFFFFF, 0.99f));
                rt->FillEllipse(MakeEllipse(knob_cx, sw_cy, knob_r, knob_r), b.Get());
            };

            draw_switch_row(s.rc_autostart, SET_HIT_AUTOSTART, Tr(STR_AUTOSTART), Tr(STR_AUTOSTART_DESC), s.auto_pos);
            float mid_y = (s.rc_autostart.bottom + s.rc_auto_update.top) * 0.5f;
            b->SetColor(div_col);
            rt->DrawLine(MakePt(s.rc_gen_card.left + 12.0f, mid_y), MakePt(s.rc_gen_card.right - 12.0f, mid_y), b.Get(), 1.0f);
            draw_switch_row(s.rc_auto_update, SET_HIT_AUTO_UPDATE, Tr(STR_AUTO_UPDATE), Tr(STR_AUTO_UPDATE_DESC), s.upd_pos);

            auto draw_dropdown_row = [&](const D2D1_RECT_F &r, int hit, const wchar_t *title, const wchar_t *value) {
                bool is_open = (s.open_dropdown_hit == hit);
                bool is_focused = (s.focused_hit == hit);
                if (is_open) {
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, LerpF(0.09f, 0.14f, tb)));
                    rt->FillRoundedRectangle(MakeRoundedRect(r, 7.5f, 7.5f), b.Get());
                } else if (s.hover_zone == hit) {
                    b->SetColor(row_hov);
                    rt->FillRoundedRectangle(MakeRoundedRect(r, 7.5f, 7.5f), b.Get());
                }
                if (is_open || is_focused) {
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, is_open ? 0.65f : 0.90f));
                    rt->DrawRoundedRectangle(
                        MakeRoundedRect(MakeRect(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 7.0f, 7.0f),
                        b.Get(), 1.0f
                    );
                }
                float dd_title_t = ((r.bottom - r.top) >= 43.0f) ? (r.top + 6.0f) : (r.top + 3.0f);
                float dd_val_t   = ((r.bottom - r.top) >= 43.0f) ? (r.top + 24.0f) : (r.top + 20.0f);
                b->SetColor(pal.text_primary);
                rt->DrawText(title, static_cast<UINT32>(wcslen(title)), s.fmt_item.Get(),
                             MakeRect(r.left + 10.0f, dd_title_t, r.right - 28.0f, dd_title_t + 19.0f), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                b->SetColor(is_open ? accent : pal.text_muted);
                rt->DrawText(value, static_cast<UINT32>(wcslen(value)), s.fmt_sub.Get(),
                             MakeRect(r.left + 10.0f, dd_val_t, r.right - 28.0f, r.bottom - 2.0f), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                float arrow_x = r.right - 16.0f;
                float arrow_y = (r.top + r.bottom) * 0.5f;
                float dir = is_open ? -1.0f : 1.0f;
                b->SetColor(is_open ? accent : pal.text_muted);
                rt->DrawLine(MakePt(arrow_x - 3.8f, arrow_y - 1.8f * dir), MakePt(arrow_x, arrow_y + 2.0f * dir), b.Get(), 1.35f, s.round_stroke.Get());
                rt->DrawLine(MakePt(arrow_x, arrow_y + 2.0f * dir), MakePt(arrow_x + 3.8f, arrow_y - 1.8f * dir), b.Get(), 1.35f, s.round_stroke.Get());
            };

            float mode_divider = (s.rc_auto_update.bottom + s.rc_display_mode.top) * 0.5f;
            b->SetColor(div_col);
            rt->DrawLine(MakePt(s.rc_gen_card.left + 12.0f, mode_divider), MakePt(s.rc_gen_card.right - 12.0f, mode_divider), b.Get(), 1.0f);
            draw_dropdown_row(s.rc_display_mode, SET_HIT_DISPLAY_MODE, Tr(STR_TASKBAR_BATTERY), DescribeDisplayMode(st.display_mode));

            if (st.display_mode != DISPLAY_MODE_TRAY_ONLY && s.rc_taskbar_monitor.bottom > s.rc_taskbar_monitor.top) {
                float mon_divider = (s.rc_display_mode.bottom + s.rc_taskbar_monitor.top) * 0.5f;
                b->SetColor(div_col);
                rt->DrawLine(MakePt(s.rc_gen_card.left + 12.0f, mon_divider), MakePt(s.rc_gen_card.right - 12.0f, mon_divider), b.Get(), 1.0f);
                wchar_t monitor_name[64] = {};
                if (st.taskbar_display[0]) {
                    FormatDisplayName(st.taskbar_display, monitor_name);
                } else {
                    FormatDisplayName(L"1", monitor_name);
                }
                draw_dropdown_row(s.rc_taskbar_monitor, SET_HIT_TASKBAR_MONITOR, Tr(STR_TASKBAR_MONITOR), monitor_name);

                const wchar_t *display_hint = Tr(STR_TASKBAR_MULTI_MONITOR_HINT);
                if (s.fmt_hint) {
                    b->SetColor(pal.text_muted);
                    rt->DrawText(display_hint, static_cast<UINT32>(wcslen(display_hint)), s.fmt_hint.Get(),
                                 MakeRect(s.rc_taskbar_monitor.left + 10.0f, s.rc_taskbar_monitor.bottom,
                                          s.rc_taskbar_monitor.right - 10.0f, s.rc_gen_card.bottom - 4.0f), b.Get());
                }
            }

            /* Section 2: Interface Language Card */
            b->SetColor(pal.text_secondary);
            const wchar_t *sec2 = Tr(STR_SETTINGS_LANGUAGE);
            float sec2_y = s.rc_gen_card.bottom + (s.rc_lang_card.top - s.rc_gen_card.bottom) * 0.22f;
            rt->DrawText(sec2, static_cast<UINT32>(wcslen(sec2)), s.fmt_sec.Get(),
                         MakeRect(18.0f, sec2_y, s.logical_w - 18.0f, s.rc_lang_card.top - 2.0f), b.Get());

            draw_card(s.rc_lang_card);

            for (int i = 0; i < UI_LANG_COUNT; ++i) {
                UiLanguage lang = static_cast<UiLanguage>(i);
                bool active = (st.language == lang);
                bool hov = (s.hover_zone == (SET_HIT_LANG_0 + i));
                const D2D1_RECT_F &lr = s.rc_lang[i];

                if (active) {
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, LerpF(0.14f, 0.22f, tb)));
                    rt->FillRoundedRectangle(MakeRoundedRect(lr, 7.5f, 7.5f), b.Get());
                    b->SetColor(MakeColor(accent.r, accent.g, accent.b, LerpF(0.62f, 0.70f, tb)));
                    rt->DrawRoundedRectangle(
                        MakeRoundedRect(MakeRect(lr.left + 0.5f, lr.top + 0.5f, lr.right - 0.5f, lr.bottom - 0.5f), 7.0f, 7.0f),
                        b.Get(), 1.0f
                    );
                } else if (hov) {
                    b->SetColor(row_hov);
                    rt->FillRoundedRectangle(MakeRoundedRect(lr, 7.5f, 7.5f), b.Get());
                } else {
                    b->SetColor(LerpColorS(MakeColor(0, 0, 0, 0.032f), MakeColor(1, 1, 1, 0.045f), tb));
                    rt->FillRoundedRectangle(MakeRoundedRect(lr, 7.5f, 7.5f), b.Get());
                }

                const wchar_t *lname = GetLanguageNativeName(lang);
                b->SetColor(active ? accent : (hov ? pal.text_primary : pal.text_secondary));
                rt->DrawText(lname, static_cast<UINT32>(wcslen(lname)), s.fmt_pill.Get(), lr, b.Get());
            }
        }

        HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            s.rt.Reset();
        }
    }

    BitBlt(target_dc, 0, 0, pw, ph, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
}

static void StopSettingsAnim(SettingsState &s) {
    if (s.anim_active && s.hwnd) {
        KillTimer(s.hwnd, TIMER_SETTINGS_ANIM);
        s.anim_active = false;
    }
    if (s.anim_period_active) {
        timeEndPeriod(1);
        s.anim_period_active = false;
    }
}

static void StartSettingsAnim(SettingsState &s) {
    if (!s.hwnd || s.anim_active) return;
    QueryPerformanceCounter(&s.qpc_last);
    if (!s.anim_period_active) {
        timeBeginPeriod(1);
        s.anim_period_active = true;
    }
    SetTimer(s.hwnd, TIMER_SETTINGS_ANIM, 8, nullptr);
    s.anim_active = true;
}

static void StepSettingsAnim(SettingsState &s) {
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    float dt = (s.qpc_freq.QuadPart > 0)
        ? static_cast<float>(now.QuadPart - s.qpc_last.QuadPart) / static_cast<float>(s.qpc_freq.QuadPart)
        : 0.016f;
    s.qpc_last = now;
    dt = ClampF(dt, 0.001f, 0.050f);

    float k_fast = 1.0f - expf(-dt * 20.0f);
    float k_seg  = 1.0f - expf(-dt * 18.0f);
    float k_col  = 1.0f - expf(-dt * 13.0f);
    bool active = false;

    auto step_val = [&](float &pos, float target, float k, float eps) {
        if (fabsf(pos - target) > eps) {
            pos = LerpF(pos, target, k);
            active = true;
        } else {
            pos = target;
        }
    };
    step_val(s.auto_pos, s.auto_target, k_fast, 0.004f);
    step_val(s.upd_pos, s.upd_target, k_fast, 0.004f);
    step_val(s.close_ht, (s.hover_zone == SET_HIT_CLOSE) ? 1.0f : 0.0f, k_fast, 0.004f);
    step_val(s.theme_seg_pos, s.theme_seg_target, k_seg, 0.002f);
    step_val(s.theme_blend, s.theme_blend_target, k_col, 0.002f);
    step_val(s.theme_press_t, 0.0f, k_fast, 0.004f);

    RepaintSettings(s);
    if (!active) {
        StopSettingsAnim(s);
    }
}

static int HitTestSettings(const SettingsState &s, float dx, float dy) {
    if (PtInS(s.rc_close, dx, dy)) return SET_HIT_CLOSE;
    for (int i = 0; i < 3; ++i) {
        if (PtInS(s.rc_theme_seg[i], dx, dy)) return SET_HIT_THEME_AUTO + i;
    }
    if (PtInS(s.rc_autostart, dx, dy)) return SET_HIT_AUTOSTART;
    if (PtInS(s.rc_auto_update, dx, dy)) return SET_HIT_AUTO_UPDATE;
    if (PtInS(s.rc_display_mode, dx, dy)) return SET_HIT_DISPLAY_MODE;
    if (PtInS(s.rc_taskbar_monitor, dx, dy)) return SET_HIT_TASKBAR_MONITOR;
    for (int i = 0; i < UI_LANG_COUNT; ++i) {
        if (PtInS(s.rc_lang[i], dx, dy)) return SET_HIT_LANG_0 + i;
    }
    return SET_HIT_NONE;
}

static void ApplySettingsThemeSelection(SettingsState &s, ThemeMode mode) {
    ActionSetThemeMode(mode);
    const UiState &st = GetState();
    s.theme_seg_target = static_cast<float>(st.theme_mode);
    s.theme_blend_target = st.is_dark ? 1.0f : 0.0f;
    s.theme_press_t = 1.0f;
    if (s.hwnd) {
        BOOL dark_val = st.is_dark ? TRUE : FALSE;
        DwmSetWindowAttribute(s.hwnd, 20, &dark_val, sizeof(dark_val));
    }
    StartSettingsAnim(s);
}

static void DismissSettings(SettingsState &s) {
    if (s.done) return;
    s.done = true;
    if (s.hwnd) {
        ShowWindow(s.hwnd, SW_HIDE);
        PostMessageW(s.hwnd, WM_NULL, 0, 0);
    }
}

static LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = reinterpret_cast<SettingsState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        case WM_TIMER:
            if (s && wp == TIMER_SETTINGS_ANIM) {
                StepSettingsAnim(*s);
                return 0;
            }
            break;

        case WM_SETCURSOR:
            if (s && LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (s->hover_zone != SET_HIT_NONE) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
            if (s) {
                if (!s->mouse_tracked) {
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                    s->mouse_tracked = (TrackMouseEvent(&tme) != FALSE);
                }
                float scale = static_cast<float>(s->dpi) / 96.0f;
                float dx = static_cast<float>(static_cast<short>(LOWORD(lp))) / scale;
                float dy = static_cast<float>(static_cast<short>(HIWORD(lp))) / scale;
                int hz = HitTestSettings(*s, dx, dy);
                if (hz != s->hover_zone) {
                    int prev = s->hover_zone;
                    s->hover_zone = hz;
                    SetCursor(LoadCursorW(nullptr, (hz != SET_HIT_NONE) ? IDC_HAND : IDC_ARROW));
                    if (prev == SET_HIT_CLOSE || hz == SET_HIT_CLOSE) {
                        StartSettingsAnim(*s);
                    }
                    RepaintSettings(*s);
                }
            }
            return 0;

        case WM_MOUSELEAVE:
            if (s) {
                s->mouse_tracked = false;
                if (s->hover_zone != SET_HIT_NONE) {
                    int prev = s->hover_zone;
                    s->hover_zone = SET_HIT_NONE;
                    if (prev == SET_HIT_CLOSE) StartSettingsAnim(*s);
                    RepaintSettings(*s);
                }
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (s) {
                if (s->dropdown_open) {
                    /* Hold the press so the matching release always lands here and
                     * toggles the open dropdown closed instead of re-opening it. */
                    SetCapture(hwnd);
                    return 0;
                }
                float scale = static_cast<float>(s->dpi) / 96.0f;
                float dx = static_cast<float>(static_cast<short>(LOWORD(lp))) / scale;
                float dy = static_cast<float>(static_cast<short>(HIWORD(lp))) / scale;
                int hz = HitTestSettings(*s, dx, dy);
                if (hz == SET_HIT_NONE && PtInS(s->rc_header, dx, dy)) {
                    SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                }
            }
            return 0;

        case WM_LBUTTONUP:
            if (s) {
                if (s->dropdown_open && s->active_dropdown) {
                    if (GetCapture() == hwnd) ReleaseCapture();
                    DismissDropdown(*s->active_dropdown, false);
                    return 0;
                }
                float scale = static_cast<float>(s->dpi) / 96.0f;
                float dx = static_cast<float>(static_cast<short>(LOWORD(lp))) / scale;
                float dy = static_cast<float>(static_cast<short>(HIWORD(lp))) / scale;
                int hz = HitTestSettings(*s, dx, dy);
                if (hz == SET_HIT_CLOSE) {
                    DismissSettings(*s);
                } else if (hz >= SET_HIT_THEME_AUTO && hz <= SET_HIT_THEME_DARK) {
                    ApplySettingsThemeSelection(*s, static_cast<ThemeMode>(hz - SET_HIT_THEME_AUTO));
                } else if (hz == SET_HIT_AUTOSTART) {
                    ActionToggleAutostart();
                    const UiState &st = GetState();
                    bool on = (st.ops.get_autostart && st.ops.get_autostart(st.backend_ctx) != 0);
                    s->auto_target = on ? 1.0f : 0.0f;
                    StartSettingsAnim(*s);
                } else if (hz == SET_HIT_AUTO_UPDATE) {
                    ActionToggleAutoCheckUpdates();
                    s->upd_target = GetState().auto_check_updates ? 1.0f : 0.0f;
                    StartSettingsAnim(*s);
                } else if (hz == SET_HIT_DISPLAY_MODE) {
                    ShowDisplayModeDropdown(*s);
                } else if (hz == SET_HIT_TASKBAR_MONITOR) {
                    ShowTaskbarMonitorDropdown(*s);
                } else if (hz >= SET_HIT_LANG_0 && hz < SET_HIT_LANG_0 + UI_LANG_COUNT) {
                    ActionSetLanguage(static_cast<UiLanguage>(hz - SET_HIT_LANG_0));
                    RepaintSettings(*s);
                }
            }
            return 0;

        case WM_KEYDOWN:
            if (s && wp == VK_ESCAPE) {
                DismissSettings(*s);
                return 0;
            }
            if (s && wp == VK_TAB) {
                bool has_mon = (GetState().display_mode != DISPLAY_MODE_TRAY_ONLY);
                if (s->focused_hit == SET_HIT_NONE) {
                    s->focused_hit = SET_HIT_THEME_AUTO + static_cast<int>(GetState().theme_mode);
                } else if (s->focused_hit >= SET_HIT_THEME_AUTO && s->focused_hit <= SET_HIT_THEME_DARK) {
                    s->focused_hit = SET_HIT_DISPLAY_MODE;
                } else if (s->focused_hit == SET_HIT_DISPLAY_MODE && has_mon) {
                    s->focused_hit = SET_HIT_TASKBAR_MONITOR;
                } else {
                    s->focused_hit = SET_HIT_NONE;
                }
                RepaintSettings(*s);
                return 0;
            }
            if (s && (wp == VK_LEFT || wp == VK_RIGHT) &&
                s->focused_hit >= SET_HIT_THEME_AUTO && s->focused_hit <= SET_HIT_THEME_DARK) {
                int idx = s->focused_hit - SET_HIT_THEME_AUTO + ((wp == VK_RIGHT) ? 1 : 2);
                idx %= 3;
                s->focused_hit = SET_HIT_THEME_AUTO + idx;
                ApplySettingsThemeSelection(*s, static_cast<ThemeMode>(idx));
                return 0;
            }
            if (s && (wp == VK_RETURN || wp == VK_SPACE)) {
                if (s->focused_hit >= SET_HIT_THEME_AUTO && s->focused_hit <= SET_HIT_THEME_DARK) {
                    ApplySettingsThemeSelection(*s, static_cast<ThemeMode>(s->focused_hit - SET_HIT_THEME_AUTO));
                    return 0;
                }
                if (s->focused_hit == SET_HIT_DISPLAY_MODE) {
                    ShowDisplayModeDropdown(*s);
                    return 0;
                }
                if (s->focused_hit == SET_HIT_TASKBAR_MONITOR && GetState().display_mode != DISPLAY_MODE_TRAY_ONLY) {
                    ShowTaskbarMonitorDropdown(*s);
                    return 0;
                }
            }
            break;

        case WM_ACTIVATE:
            if (s && LOWORD(wp) == WA_INACTIVE && s->ready_for_dismiss && !s->dropdown_open) {
                DismissSettings(*s);
            }
            return 0;

        case WM_ACTIVATEAPP:
            if (s && wp == FALSE && s->ready_for_dismiss && !s->dropdown_open) {
                DismissSettings(*s);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s) RenderSettingsToDC(*s, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_SETTINGCHANGE:
            if (s && lp && wcscmp(reinterpret_cast<const wchar_t *>(lp), L"ImmersiveColorSet") == 0) {
                if (GetState().theme_mode == THEME_MODE_SYSTEM) {
                    ActionSetThemeMode(THEME_MODE_SYSTEM);
                    const UiState &cur_st = GetState();
                    s->theme_blend_target = cur_st.is_dark ? 1.0f : 0.0f;
                    BOOL dark_val = cur_st.is_dark ? TRUE : FALSE;
                    DwmSetWindowAttribute(hwnd, 20, &dark_val, sizeof(dark_val));
                    StartSettingsAnim(*s);
                }
            }
            return 0;

        case WM_CLOSE:
            if (s) DismissSettings(*s);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ShowSettingsDialog(HWND owner) {
    static const wchar_t *kClassName = L"OctansSettingsWnd";
    static bool registered = false;
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
        registered = true;
    }

    const UiState &st = GetState();
    SettingsState s = {};
    s.owner = owner;
    s.dpi = GetWindowDpiSafe(owner);
    QueryPerformanceFrequency(&s.qpc_freq);
    QueryPerformanceCounter(&s.qpc_last);
    bool auto_on = (st.ops.get_autostart && st.ops.get_autostart(st.backend_ctx) != 0);
    s.auto_pos = s.auto_target = auto_on ? 1.0f : 0.0f;
    s.upd_pos = s.upd_target = st.auto_check_updates ? 1.0f : 0.0f;
    s.theme_seg_pos = s.theme_seg_target = static_cast<float>(st.theme_mode);
    s.theme_blend = s.theme_blend_target = st.is_dark ? 1.0f : 0.0f;

    float scale = static_cast<float>(s.dpi) / 96.0f;
    int margin = static_cast<int>(ceilf(8.0f * scale));

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    RECT anchor_rc = {};
    bool has_owner_rc = (owner && IsWindowVisible(owner) && GetWindowRect(owner, &anchor_rc));
    if (has_owner_rc) {
        HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(mon, &mi);
    } else {
        POINT cur = {};
        GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(mon, &mi);
    }

    float max_logical_h = (static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) - static_cast<float>(margin * 2)) / scale;
    LayoutSettings(s, max_logical_h);

    int px_w = static_cast<int>(ceilf(s.logical_w * scale));
    int px_h = static_cast<int>(ceilf(s.logical_h * scale));
    int x = 0, y = 0;

    if (has_owner_rc) {
        /* Open beside the menu so language switches visibly update the menu/panel live. */
        if (anchor_rc.left - margin - px_w >= mi.rcWork.left + margin) {
            x = anchor_rc.left - margin - px_w;
        } else if (anchor_rc.right + margin + px_w <= mi.rcWork.right - margin) {
            x = anchor_rc.right + margin;
        } else {
            x = (anchor_rc.left + anchor_rc.right - px_w) / 2;
        }
        y = anchor_rc.bottom - px_h;
    } else {
        x = (mi.rcWork.left + mi.rcWork.right - px_w) / 2;
        y = (mi.rcWork.top + mi.rcWork.bottom - px_h) / 2;
    }
    if (y + px_h > mi.rcWork.bottom - margin) y = mi.rcWork.bottom - margin - px_h;
    if (y < mi.rcWork.top + margin) y = mi.rcWork.top + margin;
    if (x + px_w > mi.rcWork.right - margin) x = mi.rcWork.right - margin - px_w;
    if (x < mi.rcWork.left + margin) x = mi.rcWork.left + margin;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kClassName,
        Tr(STR_SETTINGS),
        WS_POPUP,
        x, y, px_w, px_h,
        owner,
        nullptr,
        hinst,
        &s
    );
    if (!hwnd) return false;
    s.hwnd = hwnd;
    DisableWindowIme(hwnd);

    BOOL dark_val = st.is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark_val, sizeof(dark_val));
    DWORD corner = 2; /* DWMWCP_ROUND */
    DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner));

    s.ready_for_dismiss = false;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    s.ready_for_dismiss = true;

    MSG msg = {};
    BOOL gm = 0;
    bool saw_wm_quit = false;
    WPARAM quit_wp = 0;
    while (!s.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (s.done) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            DismissSettings(s);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (gm == 0 && !s.done) {
        saw_wm_quit = true;
        quit_wp = msg.wParam;
    }

    StopSettingsAnim(s);
    s.rt.Reset();
    s.round_stroke.Reset();
    s.fmt_pill.Reset();
    s.fmt_hint.Reset();
    s.fmt_sub.Reset();
    s.fmt_item.Reset();
    s.fmt_sec.Reset();
    s.fmt_title.Reset();
    s.dwrite.Reset();
    s.d2d_factory.Reset();
    DestroyWindow(hwnd);

    if (saw_wm_quit) {
        PostQuitMessage(static_cast<int>(quit_wp));
    } else if (!s.close_parent_chain && owner && IsWindow(owner) && IsWindowVisible(owner)) {
        SetForegroundWindow(owner);
        SetActiveWindow(owner);
    }
    return s.close_parent_chain;
}

} /* namespace octans_ui */
